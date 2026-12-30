#ifndef BATCHED_TILEMAP_H
#define BATCHED_TILEMAP_H

#include "disposable.h"
#include "etc-internal.h"

class Viewport;
class Bitmap;

struct BatchedTilemapPrivate;

/* Multi-texture, Z-layered batched tile renderer for Pokemon Essentials v19+
 * TilemapRenderer. Replaces hundreds/thousands of per-tile Ruby Sprite objects
 * with one pooled ViewportElement per active Z layer and one GPU draw call per
 * (z, bitmap) batch, with O(1) translation updates on sub-tile scroll frames. */
class BatchedTilemap : public Disposable
{
public:
	explicit BatchedTilemap(Viewport *viewport = 0);
	~BatchedTilemap();

	void setVisible(bool visible);
	bool getVisible() const;

	void setTone(const Vec4 &tone);
	void setColor(const Vec4 &color);
	void setTranslation(int x, int y);
	void setScrollOffset(int x, int y, int zDelta);

	void beginFrame();
	void addTile(Bitmap *bitmap,
	             float sx, float sy, float sw, float sh,
	             float dx, float dy, float dw, float dh,
	             int z, bool zScrolls = false);
	void endFrame();

private:
	BatchedTilemapPrivate *p;

	void releaseResources();
	const char *klassName() const { return "batched_tilemap"; }
};

#endif // BATCHED_TILEMAP_H
