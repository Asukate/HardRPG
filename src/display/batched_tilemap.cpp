#include "batched_tilemap.h"

#include "bitmap.h"
#include "viewport.h"
#include "sharedstate.h"
#include "glstate.h"
#include "gl-meta.h"
#include "global-ibo.h"
#include "shader.h"
#include "quad.h"
#include "quadarray.h"
#include "transform.h"

#include "sigslot/signal.hpp"

#include <algorithm>
#include <memory>
#include <string.h>
#include <vector>

bool g_batchedTilemapFast = true;
uint64_t g_btmRebuilds = 0;
uint64_t g_btmVboUploads = 0;
uint64_t g_btmDraws = 0;
uint64_t g_btmMergedLayers = 0;

struct TileBatch
{
	Bitmap *bitmap;
	SimpleQuadArray quads;
	size_t sharedQuadBase;
	size_t sharedQuadCount;
	bool dirty;

	explicit TileBatch(Bitmap *bmp)
	    : bitmap(bmp),
	      sharedQuadBase(0),
	      sharedQuadCount(0),
	      dirty(true)
	{}
	TileBatch(const TileBatch &) = delete;
	TileBatch &operator=(const TileBatch &) = delete;
};

struct ZBatchLayer : public ViewportElement
{
	BatchedTilemapPrivate *owner;
	std::vector<std::unique_ptr<TileBatch>> batches;
	int baseZ;
	int layerZ;
	bool zScrolls;
	bool active;

	/* Adjacent-layer coalescing state (updated in prepareDraw) */
	bool batchedFlag;
	int liveBatchCount;
	Bitmap *singleBitmap;
	size_t singleQuadBase;
	size_t singleQuadCount;
	size_t mergedQuadCount;

	ZBatchLayer(BatchedTilemapPrivate *owner, Viewport *viewport);
	void clearBatches();
	void addQuad(Bitmap *bmp, const FloatRect &tex, const FloatRect &pos);
	void commitBatches();
	void draw();
	void onGeometryChange(const Scene::Geometry &geo);
	IntruListLink<SceneElement> *getSceneLink() { return &link; }

	ABOUT_TO_ACCESS_NOOP
};

struct WatchedBitmap
{
	Bitmap *bitmap;
	sigslot::connection dispCon;
};

struct BatchedTilemapPrivate
{
	Viewport *viewport;
	bool visible;
	Vec4 tone;
	Vec4 color;
	Transform trans;
	Scene::Geometry sceneGeo;

	std::vector<std::unique_ptr<ZBatchLayer>> layers;
	std::vector<ZBatchLayer *> sortedActive;
	std::vector<WatchedBitmap> watched;
	bool hasGeo;
	int zScrollDelta;

	/* Single shared VBO (3-slot ring) used when g_batchedTilemapFast is enabled */
	static const size_t vboRingSize = 3;
	VBO::ID vbos[vboRingSize];
	GLMeta::VAO vaos[vboRingSize];
	size_t vboCaps[vboRingSize];
	size_t ringIdx;
	bool usingSharedVbo;
	std::vector<SVertex> uploadStaging;

	sigslot::connection prepareCon;

	explicit BatchedTilemapPrivate(Viewport *vp)
	    : viewport(vp),
	      visible(true),
	      tone(0, 0, 0, 0),
	      color(0, 0, 0, 0),
	      hasGeo(false),
	      zScrollDelta(0),
	      ringIdx(0),
	      usingSharedVbo(false)
	{
		for (size_t i = 0; i < vboRingSize; ++i)
		{
			vbos[i] = VBO::gen();
			vboCaps[i] = 0;
			GLMeta::vaoFillInVertexData<SVertex>(vaos[i]);
			vaos[i].vbo = vbos[i];
			vaos[i].ibo = shState->globalIBO().ibo;
			GLMeta::vaoInit(vaos[i]);
		}
		prepareCon = shState->prepareDraw.connect(&BatchedTilemapPrivate::prepareBatches, this);
	}

	~BatchedTilemapPrivate()
	{
		prepareCon.disconnect();
		clearWatches();
		layers.clear();
		for (size_t i = 0; i < vboRingSize; ++i)
		{
			GLMeta::vaoFini(vaos[i]);
			VBO::del(vbos[i]);
		}
	}

	void clearWatches()
	{
		for (auto &w : watched)
			w.dispCon.disconnect();
		watched.clear();
	}

	void watchBitmap(Bitmap *bmp)
	{
		for (const auto &w : watched)
			if (w.bitmap == bmp)
				return;
		WatchedBitmap wb;
		wb.bitmap = bmp;
		wb.dispCon = bmp->wasDisposed.connect(&BatchedTilemapPrivate::onBitmapDisposed, this);
		watched.push_back(std::move(wb));
	}

	void onBitmapDisposed()
	{
		for (auto &layer : layers)
		{
			if (layer->singleBitmap && layer->singleBitmap->isDisposed())
				layer->singleBitmap = 0;
			for (auto &b : layer->batches)
				if (b->bitmap && b->bitmap->isDisposed())
					b->bitmap = 0;
		}
	}

	ZBatchLayer *findOrCreateLayer(int z, bool zScrolls)
	{
		for (auto &l : layers)
		{
			if (l->active && l->baseZ == z && l->zScrolls == zScrolls)
				return l.get();
		}
		for (auto &l : layers)
		{
			if (!l->active)
			{
				l->active = true;
				l->baseZ = z;
				l->layerZ = z;
				l->zScrolls = zScrolls;
				return l.get();
			}
		}
		std::unique_ptr<ZBatchLayer> nl(new ZBatchLayer(this, viewport));
		nl->active = true;
		nl->baseZ = z;
		nl->layerZ = z;
		nl->zScrolls = zScrolls;
		ZBatchLayer *raw = nl.get();
		layers.push_back(std::move(nl));
		return raw;
	}

	void updateGeo(const Scene::Geometry &geo)
	{
		sceneGeo = geo;
		hasGeo = true;
		trans.setGlobalOffset(geo.offset());
	}

	bool hasEffect() const
	{
		return (tone.x != 0 || tone.y != 0 || tone.z != 0 || tone.w != 0 || color.w != 0);
	}

	void prepareBatches()
	{
		if (!visible || sortedActive.empty())
			return;

		for (size_t i = 0; i < sortedActive.size(); ++i)
		{
			ZBatchLayer *head = sortedActive[i];
			head->batchedFlag = false;
			head->mergedQuadCount = 0;

			if (!g_batchedTilemapFast || !usingSharedVbo ||
			    head->liveBatchCount != 1 || !head->singleBitmap ||
			    head->singleBitmap->isDisposed() || head->singleBitmap->isMega())
				continue;

			Bitmap *headBmp = head->singleBitmap;
			size_t totalQ = head->singleQuadCount;
			size_t nextExpectedBase = head->singleQuadBase + totalQ;
			IntruListLink<SceneElement> *iter = head->getSceneLink();

			size_t j = i + 1;
			for (; j < sortedActive.size(); ++j)
			{
				iter = iter->next;
				ZBatchLayer *nextLayer = sortedActive[j];
				if (iter != nextLayer->getSceneLink())
					break;
				if (nextLayer->liveBatchCount != 1 ||
				    nextLayer->singleBitmap != headBmp ||
				    nextLayer->singleQuadBase != nextExpectedBase)
					break;
				totalQ += nextLayer->singleQuadCount;
				nextExpectedBase += nextLayer->singleQuadCount;
				nextLayer->batchedFlag = true;
				nextLayer->mergedQuadCount = 0;
				++g_btmMergedLayers;
			}

			if (totalQ > head->singleQuadCount)
				head->mergedQuadCount = totalQ;
			i = j - 1;
		}
	}
};

ZBatchLayer::ZBatchLayer(BatchedTilemapPrivate *owner, Viewport *viewport)
    : ViewportElement(viewport, 0),
      owner(owner),
      baseZ(0),
      layerZ(0),
      zScrolls(false),
      active(false),
      batchedFlag(false),
      liveBatchCount(0),
      singleBitmap(0),
      singleQuadBase(0),
      singleQuadCount(0),
      mergedQuadCount(0)
{
	setVisible(false);
	onGeometryChange(scene->getGeometry());
}

void ZBatchLayer::clearBatches()
{
	for (auto &b : batches)
	{
		b->bitmap = 0;
		b->quads.vertices.clear();
		b->quads.quadCount = 0;
		b->sharedQuadBase = 0;
		b->sharedQuadCount = 0;
		b->dirty = false;
	}
	active = false;
	batchedFlag = false;
	liveBatchCount = 0;
	singleBitmap = 0;
	singleQuadBase = 0;
	singleQuadCount = 0;
	mergedQuadCount = 0;
}

void ZBatchLayer::addQuad(Bitmap *bmp, const FloatRect &tex, const FloatRect &pos)
{
	TileBatch *target = 0;
	for (auto &b : batches)
	{
		if (b->bitmap == bmp)
		{
			target = b.get();
			break;
		}
	}
	if (!target)
	{
		for (auto &b : batches)
		{
			if (b->bitmap == 0 && b->quads.vertices.empty())
			{
				b->bitmap = bmp;
				target = b.get();
				break;
			}
		}
	}
	if (!target)
	{
		std::unique_ptr<TileBatch> nb(new TileBatch(bmp));
		nb->quads.vertices.reserve(256);
		target = nb.get();
		batches.push_back(std::move(nb));
	}

	const size_t base = target->quads.vertices.size();
	target->quads.vertices.resize(base + 4);
	Quad::setTexPosRect(&target->quads.vertices[base], tex, pos);
	target->dirty = true;
}

void ZBatchLayer::commitBatches()
{
	for (auto &b : batches)
	{
		if (!b->bitmap || b->quads.vertices.empty())
		{
			b->quads.quadCount = 0;
			continue;
		}
		b->quads.quadCount = b->quads.vertices.size() / 4;
		if (b->dirty)
		{
			b->quads.commit();
			b->dirty = false;
			++g_btmVboUploads;
		}
	}
}

void ZBatchLayer::draw()
{
	if (!active || !owner->visible || batchedFlag)
		return;

	const bool useShared = owner->usingSharedVbo;
	bool any = false;
	if (useShared)
	{
		if (mergedQuadCount > 0)
			any = (singleBitmap && !singleBitmap->isDisposed() && !singleBitmap->isMega());
		else
		{
			for (const auto &b : batches)
				if (b->bitmap && !b->bitmap->isDisposed() && !b->bitmap->isMega() && b->sharedQuadCount > 0)
				{
					any = true;
					break;
				}
		}
	}
	else
	{
		for (const auto &b : batches)
			if (b->bitmap && !b->bitmap->isDisposed() && !b->bitmap->isMega() && b->quads.quadCount > 0)
			{
				any = true;
				break;
			}
	}
	if (!any)
		return;

	const bool useEffect = owner->hasEffect();
	ShaderBase *base = 0;
	if (useEffect)
	{
		if (g_batchedTilemapFast)
		{
			ToneSpriteShader &shader = shState->shaders().toneSprite;
			shader.bind();
			shader.applyViewportProj();
			shader.setSpriteMat(owner->trans.getMatrix());
			shader.setTone(owner->tone);
			shader.setColor(owner->color);
			shader.setOpacity(1.0f);
			base = &shader;
		}
		else
		{
			SpriteShader &shader = shState->shaders().sprite;
			shader.bind();
			shader.applyViewportProj();
			shader.setSpriteMat(owner->trans.getMatrix());
			shader.setTone(owner->tone);
			shader.setColor(owner->color);
			shader.setOpacity(1.0f);
			shader.setBushDepth(false, false, 0.0f, 0.0f);
			shader.setBushOpacity(1.0f);
			shader.setShouldRenderPattern(false);
			shader.setInvert(false);
			base = &shader;
		}
	}
	else
	{
		SimpleSpriteShader &shader = shState->shaders().simpleSprite;
		shader.bind();
		shader.applyViewportProj();
		shader.setSpriteMat(owner->trans.getMatrix());
		base = &shader;
	}

	glState.blendMode.pushSet(BlendNormal);

	if (useShared)
	{
		GLMeta::vaoBind(owner->vaos[owner->ringIdx]);
		if (mergedQuadCount > 0 && singleBitmap && !singleBitmap->isDisposed() && !singleBitmap->isMega())
		{
			singleBitmap->bindTex(*base, false, false);
			TEX::setSmooth(false);
			const GLintptr off = (GLintptr)(singleQuadBase * sizeof(index_t) * 6);
			gl.DrawElements(GL_TRIANGLES, (GLsizei)(mergedQuadCount * 6), _GL_INDEX_TYPE, (GLvoid *)off);
			++g_btmDraws;
		}
		else
		{
			for (auto &b : batches)
			{
				if (!b->bitmap || b->bitmap->isDisposed() || b->bitmap->isMega() || b->sharedQuadCount == 0)
					continue;
				if (useEffect && !g_batchedTilemapFast)
				{
					static_cast<SpriteShader *>(base)->setSourceRegion(
						Vec2(0, 0), Vec2((float)b->bitmap->width(), (float)b->bitmap->height()));
				}
				b->bitmap->bindTex(*base, false, false);
				TEX::setSmooth(false);
				const GLintptr off = (GLintptr)(b->sharedQuadBase * sizeof(index_t) * 6);
				gl.DrawElements(GL_TRIANGLES, (GLsizei)(b->sharedQuadCount * 6), _GL_INDEX_TYPE, (GLvoid *)off);
				++g_btmDraws;
			}
		}
		GLMeta::vaoUnbind(owner->vaos[owner->ringIdx]);
	}
	else
	{
		for (auto &b : batches)
		{
			if (!b->bitmap || b->bitmap->isDisposed() || b->bitmap->isMega() || b->quads.quadCount == 0)
				continue;
			if (useEffect && !g_batchedTilemapFast)
			{
				static_cast<SpriteShader *>(base)->setSourceRegion(
					Vec2(0, 0), Vec2((float)b->bitmap->width(), (float)b->bitmap->height()));
			}
			b->bitmap->bindTex(*base, false, false);
			TEX::setSmooth(false);
			b->quads.draw();
			++g_btmDraws;
		}
	}

	glState.blendMode.pop();
}

void ZBatchLayer::onGeometryChange(const Scene::Geometry &geo)
{
	owner->updateGeo(geo);
}

BatchedTilemap::BatchedTilemap(Viewport *viewport)
{
	p = new BatchedTilemapPrivate(viewport);
}

BatchedTilemap::~BatchedTilemap()
{
	dispose();
}

void BatchedTilemap::setVisible(bool visible)
{
	guardDisposed();
	if (p->visible == visible)
		return;
	p->visible = visible;
	for (auto &l : p->layers)
		l->setVisible(l->active && visible);
}

bool BatchedTilemap::getVisible() const
{
	guardDisposed();
	return p->visible;
}

void BatchedTilemap::setTone(const Vec4 &tone)
{
	guardDisposed();
	p->tone = tone;
}

void BatchedTilemap::setColor(const Vec4 &color)
{
	guardDisposed();
	p->color = color;
}

void BatchedTilemap::setTranslation(int x, int y)
{
	guardDisposed();
	p->trans.setPosition(Vec2((float)x, (float)y));
}

void BatchedTilemap::setScrollOffset(int x, int y, int zDelta)
{
	guardDisposed();
	p->trans.setPosition(Vec2((float)x, (float)y));
	if (zDelta != p->zScrollDelta)
	{
		p->zScrollDelta = zDelta;
		for (ZBatchLayer *l : p->sortedActive)
		{
			if (l->zScrolls)
			{
				l->layerZ = l->baseZ + zDelta;
				l->setZ(l->layerZ);
			}
		}
	}
}

void BatchedTilemap::beginFrame()
{
	guardDisposed();
	p->clearWatches();
	p->sortedActive.clear();
	p->zScrollDelta = 0;
	for (auto &l : p->layers)
		l->clearBatches();
}

void BatchedTilemap::addTile(Bitmap *bitmap,
                             float sx, float sy, float sw, float sh,
                             float dx, float dy, float dw, float dh,
                             int z, bool zScrolls)
{
	guardDisposed();
	if (!bitmap || bitmap->isDisposed() || bitmap->isMega())
		return;
	p->watchBitmap(bitmap);
	ZBatchLayer *layer = p->findOrCreateLayer(z, zScrolls);
	layer->addQuad(bitmap, FloatRect(sx, sy, sw, sh), FloatRect(dx, dy, dw, dh));
}

void BatchedTilemap::endFrame()
{
	guardDisposed();
	++g_btmRebuilds;

	p->sortedActive.clear();
	for (auto &l : p->layers)
	{
		if (l->active)
		{
			l->setZ(l->layerZ);
			l->setVisible(p->visible);
			p->sortedActive.push_back(l.get());
		}
		else
		{
			l->setVisible(false);
		}
	}

	std::stable_sort(p->sortedActive.begin(), p->sortedActive.end(),
	                 [](const ZBatchLayer *a, const ZBatchLayer *b) {
		                 return a->layerZ < b->layerZ;
	                 });

	if (g_batchedTilemapFast)
	{
		p->usingSharedVbo = true;
		size_t totalVerts = 0;
		for (ZBatchLayer *l : p->sortedActive)
		{
			int live = 0;
			Bitmap *onlyBmp = 0;
			size_t onlyBase = 0;
			size_t onlyCount = 0;
			for (auto &b : l->batches)
			{
				if (!b->bitmap || b->quads.vertices.empty())
				{
					b->sharedQuadBase = 0;
					b->sharedQuadCount = 0;
					continue;
				}
				const size_t q = b->quads.vertices.size() / 4;
				b->sharedQuadBase = totalVerts / 4;
				b->sharedQuadCount = q;
				totalVerts += b->quads.vertices.size();
				++live;
				if (live == 1)
				{
					onlyBmp = b->bitmap;
					onlyBase = b->sharedQuadBase;
					onlyCount = q;
				}
			}
			l->liveBatchCount = live;
			l->singleBitmap = (live == 1) ? onlyBmp : 0;
			l->singleQuadBase = (live == 1) ? onlyBase : 0;
			l->singleQuadCount = (live == 1) ? onlyCount : 0;
			l->batchedFlag = false;
			l->mergedQuadCount = 0;
		}

		const size_t totalQuads = totalVerts / 4;
		if (totalQuads > 0)
		{
			p->uploadStaging.resize(totalVerts);
			SVertex *dst = &p->uploadStaging[0];
			for (ZBatchLayer *l : p->sortedActive)
			{
				for (auto &b : l->batches)
				{
					if (b->sharedQuadCount == 0)
						continue;
					const size_t nv = b->quads.vertices.size();
					memcpy(dst, &b->quads.vertices[0], nv * sizeof(SVertex));
					dst += nv;
					b->dirty = false;
				}
			}

			p->ringIdx = (p->ringIdx + 1) % BatchedTilemapPrivate::vboRingSize;
			VBO::ID &curVbo = p->vbos[p->ringIdx];
			size_t &curCap = p->vboCaps[p->ringIdx];
			const size_t totalBytes = totalVerts * sizeof(SVertex);

			VBO::bind(curVbo);
			if (totalBytes > curCap)
			{
				VBO::uploadData(totalBytes, &p->uploadStaging[0], GL_DYNAMIC_DRAW);
				curCap = totalBytes;
			}
			else
			{
				VBO::uploadSubData(0, totalBytes, &p->uploadStaging[0]);
			}
			VBO::unbind();
			++g_btmVboUploads;

			shState->ensureQuadIBO(totalQuads);
		}
	}
	else
	{
		p->usingSharedVbo = false;
		for (ZBatchLayer *l : p->sortedActive)
			l->commitBatches();
	}
}

void BatchedTilemap::releaseResources()
{
	delete p;
	p = 0;
}
