// HardRPG: let a big loaded Bitmap use its image's own canvas.
//
// The first access to bitmap.canvas / .context (blt, getPixel, a sprite's
// tint flash, ...) makes stock MV create a second canvas the size of the
// image and copy the image into it. Our Image already holds its pixels in a
// native canvas (Image.__canvas), so for a big sheet (F&H's 2074x1382 side
// view battlers) that copy is 11 MB of GPU or heap memory for nothing, and on
// a fragmented heap the copy itself ran the Vita out of memory.
//
// Sharing is safe: the image canvas belongs to that Image alone, and an Image
// put back in Bitmap._reuseImages gets a new canvas object when its src is set
// again, so the bitmap keeps its pixels. Applied only while _createCanvas is
// still the stock one (checked at the first Scene_Boot start, after plugins).
//
// MV 1.4 and older have no _createCanvas: Bitmap._onLoad copies EVERY loaded
// image into the bitmap's own canvas, so each picture was held twice, once as
// a 16-bit image and once as a full 32-bit canvas. Once Ever After (MV 1.2,
// #77) ran out of memory with ~105 MB of such copies on its first map.
(function() {
    if (typeof Bitmap === 'undefined' || typeof Scene_Boot === 'undefined') return;
    var stock = Bitmap.prototype._createCanvas;
    var kMinPixels = 131072;
    var stats = window.__hrpgImageAdopt = { adopted: 0 };

    // The image's native canvas when it can stand in for a same-size copy.
    function imageCanvas(image, bitmap) {
        if (!image || image.complete === false) return null;
        var canvas = image.__canvas;
        if (!canvas || typeof canvas.getContext !== 'function') return null;
        if (canvas.__hrpgAdoptedBy && canvas.__hrpgAdoptedBy !== bitmap) return null;
        var w = image.width | 0, h = image.height | 0;
        if (w * h < kMinPixels || canvas.width !== w || canvas.height !== h) return null;
        return canvas;
    }
    function note(bitmap, canvas) {
        stats.adopted++;
        if (stats.adopted <= 20)
            console.log('[img-adopt] ' + canvas.width + 'x' + canvas.height + ' ' + (bitmap._url || ''));
    }

    if (typeof stock !== 'function') {
        adoptOnLoad();
        repeatWithoutCopy();
        return;
    }

    // MV <= 1.4. Installed before the plugins, so a plugin that wraps _onLoad
    // wraps this one and a plugin that replaces it wins.
    function adoptOnLoad() {
        var proto = Bitmap.prototype;
        var onLoad = proto._onLoad, resize = proto.resize;
        if (typeof onLoad !== 'function' || typeof resize !== 'function') return;
        var body = String(onLoad).replace(/\/\/[^\n]*/g, '').replace(/\s+/g, '');
        var revokes = 'if(Decrypter.hasEncryptedImages){window.URL.revokeObjectURL(this._image.src);}';
        var rest = 'this._isLoading=false;this.resize(this._image.width,this._image.height);' +
            'this._context.drawImage(this._image,0,0);this._setDirty();this._callLoadListeners();}';
        var encrypted = body === 'function(){' + revokes + rest;
        if (!encrypted && body !== 'function(){' + rest) {
            console.log('[img-adopt] off: unknown Bitmap._onLoad');
            return;
        }
        proto._onLoad = function() {
            // A plugin's own resize() must see the load: take the stock path.
            // mv_window_release.js wraps resize too; that wrapper is ours.
            var now = this.resize;
            if (now && now.__hrpgOrig) now = now.__hrpgOrig;
            var canvas = now === resize && this._canvas && this._baseTexture &&
                this._baseTexture.source === this._canvas ? imageCanvas(this._image, this) : null;
            if (!canvas) return onLoad.apply(this, arguments);
            if (encrypted && Decrypter.hasEncryptedImages)
                window.URL.revokeObjectURL(this._image.src);
            canvas.__hrpgAdoptedBy = this;
            this._isLoading = false;
            this._canvas = canvas;
            this._context = canvas.getContext('2d');
            this._baseTexture.source = canvas;
            this._baseTexture.width = canvas.width;
            this._baseTexture.height = canvas.height;
            note(this, canvas);
            this._setDirty();
            this._callLoadListeners();
        };
        console.log('[img-adopt] on (load)');
    }

    // MV <= 1.2 (Pixi 2) backgrounds. MV's updateTransform asks Pixi for a
    // power-of-two copy, which only WebGL needs: a 2592x2784 parallax became a
    // 4096x4096 canvas, and the canvas renderer then drew that stretched copy
    // as if it were the picture. Use the picture itself, repeated with
    // drawImage (pictures over 2048 are GPU tiles, which a pattern cannot read).
    function repeatWithoutCopy() {
        var proto = typeof PIXI !== 'undefined' && PIXI.TilingSprite && PIXI.TilingSprite.prototype;
        if (!proto || !/^v?2\./.test(String(PIXI.VERSION)) ||
            typeof proto.generateTilingTexture !== 'function' ||
            typeof proto._renderCanvas !== 'function') return;
        var generate = proto.generateTilingTexture, render = proto._renderCanvas;
        function webgl() {
            return typeof Graphics !== 'undefined' && Graphics.isWebGL && Graphics.isWebGL();
        }
        proto.generateTilingTexture = function(powerOfTwo) {
            if (webgl()) return generate.call(this, powerOfTwo);
            var texture = this.originalTexture || this.texture, frame = texture && texture.frame;
            if (!frame || !(frame.width > 0 && frame.height > 0)) return;
            // Pixi's pattern outlives a change of picture; draw the new one.
            this.__tilePattern = null;
            return generate.call(this, false);
        };
        proto._renderCanvas = function(session) {
            if (this.visible === false || this.alpha === 0) return;
            if (!this.tilingTexture || this.refreshTexture) this.generateTilingTexture(false);
            var base = this.tilingTexture && this.tilingTexture.baseTexture;
            var source = base && base.source;
            var w = base ? base.width : 0, h = base ? base.height : 0;
            var sx = this.tileScale.x, sy = this.tileScale.y;
            if (!source || !(w > 0 && h > 0)) return;
            var tp = this.tilePosition, x = tp.x % w, y = tp.y % h;
            var x0 = -x, y0 = -y, x1 = x0 + this._width / sx, y1 = y0 + this._height / sy;
            var c0 = Math.floor(x0 / w), r0 = Math.floor(y0 / h);
            var cells = (Math.ceil(x1 / w) - c0) * (Math.ceil(y1 / h) - r0);
            if (!(sx > 0 && sy > 0) || !(cells <= 64)) return render.call(this, session);
            tp.x = x; tp.y = y;
            var context = session.context, t = this.worldTransform, res = session.resolution;
            if (this._mask) session.maskManager.pushMask(this._mask, session);
            context.globalAlpha = this.worldAlpha;
            context.setTransform(t.a * res, t.b * res, t.c * res, t.d * res, t.tx * res, t.ty * res);
            if (this.blendMode !== session.currentBlendMode) {
                session.currentBlendMode = this.blendMode;
                context.globalCompositeOperation = PIXI.blendModesCanvas[session.currentBlendMode];
            }
            context.scale(sx, sy);
            context.translate(x - this.anchor.x * this._width, y - this.anchor.y * this._height);
            for (var ty = r0 * h; ty < y1; ty += h) {
                var top = Math.max(ty, y0), bottom = Math.min(ty + h, y1);
                if (bottom <= top) continue;
                for (var tx = c0 * w; tx < x1; tx += w) {
                    var left = Math.max(tx, x0), right = Math.min(tx + w, x1);
                    if (right > left)
                        context.drawImage(source, left - tx, top - ty, right - left, bottom - top,
                                          left, top, right - left, bottom - top);
                }
            }
            if (this._mask) session.maskManager.popMask(session);
            for (var i = 0; i < this.children.length; i++) this.children[i]._renderCanvas(session);
        };
        console.log('[img-adopt] on (repeat)');
    }

    function adopt(bitmap) {
        var old = bitmap.__canvas;
        var replacing = false;
        if (old) {
            if (window.__hrpgNoRenewAdopt || (window.__hrpgFlags && window.__hrpgFlags.noRenewAdopt))
                return false;
            if (old !== bitmap.__hrpgPlaceholder || old.width !== 1 || old.height !== 1)
                return false;
            replacing = true;
        }
        var canvas = imageCanvas(bitmap._image, bitmap);
        if (!canvas) return false;
        canvas.__hrpgAdoptedBy = bitmap;
        bitmap.__hrpgPlaceholder = null;
        bitmap.__canvas = canvas;
        bitmap.__context = canvas.getContext('2d');
        if (bitmap.__context && typeof bitmap._paintOpacity === 'number')
            bitmap.__context.globalAlpha = bitmap._paintOpacity / 255;
        var bt = bitmap.__baseTexture;
        if (replacing && bt) {
            if (bt.resource && 'source' in bt.resource) {
                bt.resource.source = canvas;
                if (typeof bt.resource.update === 'function') bt.resource.update();
            } else {
                bt.source = canvas;
                bt.width = canvas.width;
                bt.height = canvas.height;
                if (typeof bt.update === 'function') bt.update();
            }
        } else {
            bitmap._createBaseTexture(canvas);
        }
        if (replacing && typeof old.__hrpgRelease === 'function') old.__hrpgRelease();
        bitmap._setDirty();
        if (replacing) stats.renewAdopted = (stats.renewAdopted || 0) + 1;
        note(bitmap, canvas);
        return true;
    }

    // Checked once, after plugins load: at SceneManager.run and as fallback at
    // Scene_Boot.start (handles splash-screen plugins that replace Scene_Boot.start).
    function applyOnce() {
        if (Bitmap.__hrpgAdoptApplied) return;
        Bitmap.__hrpgAdoptApplied = true;
        if (Bitmap.prototype._createCanvas === stock) {
            Bitmap.prototype._createCanvas = function(width, height) {
                if (width === undefined && height === undefined && adopt(this)) return;
                var had = !!this.__canvas;
                var r = stock.call(this, width, height);
                if (!had && width === undefined && height === undefined && this._url &&
                    this.__canvas && this.__canvas.width === 1 && this.__canvas.height === 1 &&
                    (!this._image || !this._image.width || !this._image.height)) {
                    this.__hrpgPlaceholder = this.__canvas;
                } else if (this.__hrpgPlaceholder && this.__canvas !== this.__hrpgPlaceholder) {
                    this.__hrpgPlaceholder = null;
                }
                return r;
            };
            if (typeof Bitmap.prototype.resize === 'function' && !Bitmap.prototype.resize.__hrpgAdoptResize) {
                var origResize = Bitmap.prototype.resize;
                var wrappedResize = function(width, height) {
                    // Resizing an adopted bitmap must not mutate or clear Image.__canvas.
                    if (this.__canvas && this._image && this.__canvas === this._image.__canvas &&
                        typeof document !== 'undefined' && typeof document.createElement === 'function') {
                        var fresh = document.createElement('canvas');
                        this.__canvas = fresh;
                        this.__context = fresh.getContext('2d');
                        if (this.__context && typeof this._paintOpacity === 'number')
                            this.__context.globalAlpha = this._paintOpacity / 255;
                        var bt = this.__baseTexture;
                        if (bt) {
                            if (bt.resource && 'source' in bt.resource) bt.resource.source = fresh;
                            else bt.source = fresh;
                        }
                    }
                    return origResize.apply(this, arguments);
                };
                wrappedResize.__hrpgAdoptResize = true;
                wrappedResize.__hrpgOrig = origResize.__hrpgOrig || origResize;
                Bitmap.prototype.resize = wrappedResize;
            }
            console.log('[img-adopt] on');
        } else {
            console.log('[img-adopt] off: _createCanvas replaced by a plugin');
        }
    }
    if (typeof SceneManager !== 'undefined' && typeof SceneManager.run === 'function') {
        var run = SceneManager.run;
        SceneManager.run = function() {
            applyOnce();
            return run.apply(this, arguments);
        };
    }
    var bootStart = Scene_Boot.prototype.start;
    Scene_Boot.prototype.start = function() {
        applyOnce();
        return bootStart.apply(this, arguments);
    };
})();
