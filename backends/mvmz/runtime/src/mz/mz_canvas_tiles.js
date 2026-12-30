/* Cache unchanged MZ tile layers in local coordinates for GPU Canvas. */
(function () {
    // CPU rasterization still scans these surfaces; avoid extra memory there.
    if (!globalThis.__vitaGpuCanvas) return;
    const proto = Tilemap.Layer.prototype, perTile = proto._renderCanvas;
    const limit = 8 * 1024 * 1024;
    let liveBytes = 0;
    let shadowCanvas = null;
    function getShadowCanvas() {
        if (!shadowCanvas) {
            shadowCanvas = document.createElement('canvas');
            shadowCanvas.width = 16;
            shadowCanvas.height = 16;
            const sctx = shadowCanvas.getContext('2d');
            sctx.fillStyle = 'rgba(0,0,0,0.5)';
            sctx.fillRect(0, 0, 16, 16);
        }
        return shadowCanvas;
    }
    let batchRec = new Float64Array(2048 * 16);
    const batchSrcs = [];
    function ensureBatchCap(n) {
        if (n * 16 > batchRec.length) {
            let len = batchRec.length;
            while (len < n * 16) len *= 2;
            batchRec = new Float64Array(len);
        }
    }
    function release(layer) {
        const cache = layer._vitaTileCache;
        if (!cache) return;
        liveBytes -= cache.bytes;
        // Leave backing retirement to the native Canvas finalizer. Resizing a
        // recently sampled cache here can retire its FBO during scene teardown.
        layer._vitaTileCache = null;
    }
    const destroy = proto.destroy;
    proto.destroy = function () { release(this); this._hrpgElemPool = null; return destroy.apply(this, arguments); };
    const origClear = proto.clear, origAddRect = proto.addRect, origSetBitmaps = proto.setBitmaps;
    const stockAddRect = typeof origAddRect === 'function' &&
        String(origAddRect).replace(/\s+/g, '') === 'function(setNumber,sx,sy,dx,dy,w,h){this._elements.push([setNumber,sx,sy,dx,dy,w,h]);}';
    if (typeof origClear === 'function') {
        proto.clear = function () {
            this._vitaLayerGen = (this._vitaLayerGen || 0) + 1;
            return origClear.call(this);
        };
    }
    if (typeof origAddRect === 'function') {
        proto.addRect = function (setNumber, sx, sy, dx, dy, w, h) {
            this._vitaLayerGen = (this._vitaLayerGen || 0) + 1;
            const flags = globalThis.__hrpgFlags;
            if (stockAddRect && !(flags && flags.noMzTileSkip)) {
                const elems = this._elements;
                const idx = elems.length;
                let pool = this._hrpgElemPool;
                if (!pool) pool = this._hrpgElemPool = [];
                let e = pool[idx];
                if (e) {
                    e[0] = setNumber; e[1] = sx; e[2] = sy; e[3] = dx; e[4] = dy; e[5] = w; e[6] = h;
                } else {
                    e = [setNumber, sx, sy, dx, dy, w, h];
                    pool[idx] = e;
                }
                elems[idx] = e;
                return;
            }
            return origAddRect.call(this, setNumber, sx, sy, dx, dy, w, h);
        };
    }
    if (typeof origSetBitmaps === 'function') {
        proto.setBitmaps = function (bitmaps) {
            this._vitaLayerGen = (this._vitaLayerGen || 0) + 1;
            return origSetBitmaps.call(this, bitmaps);
        };
    }
    // A layer too big to be kept as a picture (any 1280x720 game) is drawn tile
    // by tile each frame: its quads in one call, instead of a script call each.
    // Off: window.__hrpgFlags = {noLayerQuads: true}.
    function quadsOf(layer, gen) {
        const elements = layer._elements, n = elements.length, held = layer._vitaTileQuads;
        if (held && held.gen === gen && held.n === n && held.from === elements) return held;
        let shade = 0;   // the shadow's place in the list of pictures: after every set in use
        for (let i = 0; i < n; i++) if (elements[i][0] >= shade) shade = elements[i][0] + 1;
        if (shade > 64) return null;
        const quads = held && held.quads.length >= n * 9 ? held.quads : new Int32Array(n * 9);
        let side = 1;
        for (let i = 0, o = 0; i < n; i++, o += 9) {
            const e = elements[i], shadow = e[0] < 0;
            quads[o] = shadow ? 0 : e[1]; quads[o + 1] = shadow ? 0 : e[2];
            quads[o + 2] = e[3]; quads[o + 3] = e[4]; quads[o + 4] = e[5]; quads[o + 5] = e[6];
            quads[o + 6] = quads[o + 7] = 0;
            quads[o + 8] = shadow ? shade : e[0];
            if (quads[o + 2] !== e[3] || quads[o + 3] !== e[4] || quads[o + 4] !== e[5] || quads[o + 5] !== e[6] ||
                quads[o + 8] !== (shadow ? shade : e[0]) || (!shadow && (quads[o] !== e[1] || quads[o + 1] !== e[2])) ||
                e[5] < 0 || e[6] < 0) return null;
            if (shadow) side = Math.max(side, e[5], e[6]);
        }
        if (side > 256) return null;
        return layer._vitaTileQuads = {gen: gen, n: n, from: elements, shade: shade, side: side, quads: quads};
    }
    let shadowQuad = null;
    const quadSrcs = [];
    function drawQuads(layer, renderer) {
        const ctx = renderer.context, wt = layer.worldTransform;
        const flags = globalThis.__hrpgFlags;
        if ((flags && flags.noLayerQuads) || !ctx || typeof ctx.__hrpgDrawTileQuads !== 'function' || !wt ||
            typeof origClear !== 'function' || typeof origAddRect !== 'function' || !layer._images ||
            !layer.visible || !(layer.worldAlpha > 0) || !layer._elements.length ||
            ctx.globalCompositeOperation !== 'source-over') return false;
        const held = quadsOf(layer, layer._vitaLayerGen || 0);
        if (!held) return false;
        if (!shadowQuad || shadowQuad.width < held.side) {
            shadowQuad = document.createElement('canvas');
            shadowQuad.width = shadowQuad.height = Math.max(48, held.side);
            const sctx = shadowQuad.getContext('2d');
            sctx.fillStyle = 'rgba(0,0,0,0.5)';
            sctx.fillRect(0, 0, shadowQuad.width, shadowQuad.height);
        }
        const needLen = held.shade + 1;
        for (let i = 0; i < held.shade; i++) quadSrcs[i] = layer._images[i] || null;
        quadSrcs[held.shade] = shadowQuad;
        if (quadSrcs.length > needLen) quadSrcs.length = needLen;
        ctx.save();
        try {
            ctx.__hrpgDrawTileQuads(quadSrcs, held.quads, held.n, 0, 0, wt.a, wt.b, wt.c, wt.d, wt.tx, wt.ty, layer.worldAlpha, 0);
        } finally {
            ctx.restore();
            for (let i = 0; i < needLen; i++) quadSrcs[i] = null;
        }
        return true;
    }
    function direct(renderer) {
        return drawQuads(this, renderer) ? undefined : perTile.call(this, renderer);
    }
    function sources(layer) {
        return layer._images.map((image, i) => [image,
            layer._bitmaps && layer._bitmaps[i] && layer._bitmaps[i]._baseTexture ?
                layer._bitmaps[i]._baseTexture.dirtyId : 0]);
    }
    function imagesStillMatch(cache, layer) {
        const imgs = layer._images, bms = layer._bitmaps, ci = cache.images;
        if (!imgs || !ci || ci.length !== imgs.length) return false;
        for (let i = 0; i < imgs.length; i++) {
            const did = bms && bms[i] && bms[i]._baseTexture ? bms[i]._baseTexture.dirtyId : 0;
            if (ci[i][0] !== imgs[i] || ci[i][1] !== did) return false;
        }
        return true;
    }
    proto._renderCanvas = function (renderer) {
        const ctx = renderer.context, wt = this.worldTransform, elements = this._elements;
        // Flattening overlapping translucent quads changes their compositing.
        // Allow axis-aligned zoom (wt.a > 0, wt.d > 0) so encounter transitions
        // render the cached tilemap in one GPU draw instead of 1,500 unbatched tiles.
        if (!ctx || this.worldAlpha !== 1 || !this.visible || !elements.length ||
            wt.a <= 0 || wt.d <= 0 || wt.b !== 0 || wt.c !== 0 ||
            ctx.globalCompositeOperation !== 'source-over')
            return direct.call(this, renderer);
        let cache = this._vitaTileCache;
        const gen = this._vitaLayerGen || 0;
        const fastHit = cache && cache.gen === gen && cache.len === elements.length && imagesStillMatch(cache, this);
        if (!fastHit) {
            if (!this.isReady()) return direct.call(this, renderer);
            let x = Infinity, y = Infinity, right = -Infinity, bottom = -Infinity;
            const n = elements.length;
            for (let i = 0; i < n; i++) {
                const e = elements[i];
                if (!Number.isInteger(e[3]) || !Number.isInteger(e[4]) ||
                    !Number.isInteger(e[5]) || !Number.isInteger(e[6]) || e[5] <= 0 || e[6] <= 0)
                    return direct.call(this, renderer);
                if (e[3] < x) x = e[3];
                if (e[4] < y) y = e[4];
                if (e[3] + e[5] > right) right = e[3] + e[5];
                if (e[4] + e[6] > bottom) bottom = e[4] + e[6];
            }
            const rawW = right - x, rawH = bottom - y;
            // Pad small room tile caches (e.g. Look Outside Map024) to at least
            // 512x512 (262,144 px) so VitaBackend keeps all tile batch draws on
            // the GPU instead of falling back to CPU rasterization + readback.
            let width = rawW, height = rawH;
            if (width * height < 262144) {
                width = Math.max(width, 512);
                height = Math.max(height, 512);
            }
            const bytes = width * height * 4;
            if (width > 1024 || height > 1024 || bytes > limit / 2 ||
                liveBytes - (cache ? cache.bytes : 0) + bytes > limit)
                return direct.call(this, renderer);
            if (!cache || cache.canvas.width !== width || cache.canvas.height !== height) {
                release(this);
                const canvas = document.createElement('canvas');
                canvas.width = width; canvas.height = height;
                cache = this._vitaTileCache = {canvas: canvas, bytes: bytes}; liveBytes += bytes;
            }
            const off = cache.canvas.getContext('2d');
            try {
                if (typeof globalThis.__hrpgMzPaintTileLayer === 'function' && !globalThis.__hrpgNoNativeTilemap &&
                    globalThis.__hrpgMzPaintTileLayer(cache.canvas, this._images, getShadowCanvas(), elements, -x, -y, width, height)) {
                    // Painted and cleared in one native V8 pass.
                } else if (typeof off.__hrpgDrawBatch === 'function') {
                    off.setTransform(1, 0, 0, 1, 0, 0); off.clearRect(0, 0, width, height);
                    off.globalAlpha = 1;
                    off.globalCompositeOperation = 'source-over';
                    ensureBatchCap(n);
                    const imgs = this._images;
                    const rec = batchRec;
                    let cnt = 0;
                    const ox = -x, oy = -y;
                    let shc = null;
                    for (let i = 0; i < n; i++) {
                        const e = elements[i];
                        const set = e[0];
                        let img, sx, sy, sw, sh;
                        if (set < 0) {
                            if (!shc) shc = getShadowCanvas();
                            img = shc; sx = 0; sy = 0; sw = 16; sh = 16;
                        } else {
                            img = imgs[set];
                            if (!img) continue;
                            sx = e[1]; sy = e[2]; sw = e[5]; sh = e[6];
                        }
                        const o = cnt * 16;
                        rec[o] = sx; rec[o + 1] = sy; rec[o + 2] = sw; rec[o + 3] = sh;
                        rec[o + 4] = e[3]; rec[o + 5] = e[4]; rec[o + 6] = e[5]; rec[o + 7] = e[6];
                        rec[o + 8] = 1; rec[o + 9] = 0; rec[o + 10] = 0; rec[o + 11] = 1;
                        rec[o + 12] = ox; rec[o + 13] = oy;
                        rec[o + 14] = 1; rec[o + 15] = 0;
                        batchSrcs[cnt] = img;
                        cnt++;
                    }
                    if (cnt > 0) {
                        off.__hrpgDrawBatch(batchSrcs, rec, cnt);
                        for (let i = 0; i < cnt; i++) batchSrcs[i] = null;
                    }
                } else {
                    off.setTransform(1, 0, 0, 1, 0, 0); off.clearRect(0, 0, width, height);
                    off.globalAlpha = 1;
                    off.globalCompositeOperation = 'source-over';
                    off.setTransform(1, 0, 0, 1, -x, -y);
                    for (let i = 0; i < n; i++) {
                        const e = elements[i];
                        if (e[0] < 0) {
                            off.fillStyle = 'rgba(0,0,0,0.5)'; off.fillRect(e[3], e[4], e[5], e[6]);
                        } else if (this._images[e[0]]) {
                            off.drawImage(this._images[e[0]], e[1], e[2], e[5], e[6], e[3], e[4], e[5], e[6]);
                        }
                    }
                }
            } catch (_) {
                release(this);
                return direct.call(this, renderer);
            }
            cache.x = x; cache.y = y; cache.drawW = rawW; cache.drawH = rawH; cache.images = sources(this);
            cache.gen = gen;
            cache.len = n;
        }
        ctx.save();
        try {
            ctx.setTransform(wt.a, wt.b, wt.c, wt.d, wt.tx, wt.ty); ctx.globalAlpha = 1;
            ctx.drawImage(cache.canvas, 0, 0, cache.drawW, cache.drawH,
                          cache.x, cache.y, cache.drawW, cache.drawH);
        } finally { ctx.restore(); }
    };
})();
