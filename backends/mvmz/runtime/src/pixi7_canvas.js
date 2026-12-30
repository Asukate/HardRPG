// HardRPG: PixiJS v6/v7 Canvas2D renderer shim for upgraded MV games
// (e.g. Karryn's Prison using PixiJS v7.4.2 without @pixi/canvas-renderer).
// Activates only when PIXI exists without PIXI.CanvasRenderer.
(function (G) {
    'use strict';
    if (typeof G.PIXI === 'undefined' || !G.PIXI || G.PIXI.CanvasRenderer || typeof G.PIXI.Renderer !== 'function') {
        return;
    }
    var PIXI = G.PIXI;

    // Ensure MV-expected constants/aliases exist on Pixi v7.
    if (!PIXI.RENDERER_TYPE) PIXI.RENDERER_TYPE = { UNKNOWN: 0, WEBGL: 1, CANVAS: 2 };
    if (PIXI.RENDERER_TYPE.CANVAS === undefined) PIXI.RENDERER_TYPE.CANVAS = 2;
    if (!PIXI.blendModes && PIXI.BLEND_MODES) PIXI.blendModes = PIXI.BLEND_MODES;
    if (!PIXI.loaders) {
        PIXI.loaders = {
            Loader: function () {
                this.resources = {};
                this.add = function () { return this; };
                this.load = function (cb) { if (typeof cb === 'function') cb(this, this.resources); return this; };
            }
        };
    }
    if (!PIXI.Loader) PIXI.Loader = PIXI.loaders.Loader;

    // Allow native canvas backing objects (e.g. Image.__canvas adopted by
    // mv_image_adopt.js) to pass Pixi v7's CanvasResource.test(source) check,
    // which otherwise strictly requires `source instanceof HTMLCanvasElement`.
    if (PIXI.CanvasResource && typeof PIXI.CanvasResource.test === 'function') {
        var origCanvasResourceTest = PIXI.CanvasResource.test;
        PIXI.CanvasResource.test = function (source) {
            if (origCanvasResourceTest.call(this, source)) return true;
            return !!(source && typeof source === 'object' &&
                      typeof source.getContext === 'function' &&
                      typeof source.width === 'number' &&
                      typeof source.height === 'number');
        };
    }

    // Pixi's WebGL blend table, which these games use on a PC: modes 4-16
    // (overlay, darken, soft light, hue ...) are the normal blend there, not
    // the canvas modes of the same names (see pixi_walk_fast.js).
    var BLEND_TO_GCO = [
        'source-over', // 0 NORMAL
        'lighter',     // 1 ADD
        'multiply',    // 2 MULTIPLY
        'screen'       // 3 SCREEN
    ];
    while (BLEND_TO_GCO.length <= 16) BLEND_TO_GCO.push('source-over');

    function hexColor(num) {
        var n = (num | 0) & 0xffffff;
        var s = n.toString(16);
        while (s.length < 6) s = '0' + s;
        return '#' + s;
    }

    function getTextureSource(tex) {
        if (!tex || !tex.baseTexture) return null;
        var bt = tex.baseTexture;
        var src = (bt.resource && bt.resource.source) || bt.source || null;
        if (!src) return null;
        if ((src.width | 0) <= 0 || (src.height | 0) <= 0) return null;
        return src;
    }

    // ---- CanvasTinter ------------------------------------------------------
    if (!PIXI.CanvasTinter) {
        PIXI.CanvasTinter = {
            cacheStepsPerColorChannel: 8,
            convertTintToImage: false,
            canUseMultiply: true,
            getTintedTexture: function (sprite, color) {
                var tex = sprite.texture;
                var src = getTextureSource(tex);
                if (!src) return null;
                var canvas = sprite._tintedCanvas || document.createElement('canvas');
                var res = tex.baseTexture.resolution || 1;
                var frame = tex._frame || tex.frame;
                var w = Math.max(1, Math.round(frame.width * res));
                var h = Math.max(1, Math.round(frame.height * res));
                if (canvas.width !== w || canvas.height !== h) {
                    canvas.width = w;
                    canvas.height = h;
                }
                var ctx = canvas.getContext('2d');
                ctx.setTransform(1, 0, 0, 1, 0, 0);
                ctx.globalAlpha = 1;
                ctx.globalCompositeOperation = 'source-over';
                ctx.clearRect(0, 0, w, h);
                ctx.fillStyle = hexColor(color);
                ctx.fillRect(0, 0, w, h);
                ctx.globalCompositeOperation = 'multiply';
                ctx.drawImage(src, frame.x * res, frame.y * res, w, h, 0, 0, w, h);
                ctx.globalCompositeOperation = 'destination-in';
                ctx.drawImage(src, frame.x * res, frame.y * res, w, h, 0, 0, w, h);
                ctx.globalCompositeOperation = 'source-over';
                sprite._tintedCanvas = canvas;
                return canvas;
            }
        };
    }

    // ---- Mask Manager ------------------------------------------------------
    function CanvasMaskManager() {}
    CanvasMaskManager.prototype.pushMask = function (maskData, renderer) {
        var r = renderer || this._renderer;
        var ctx = r && r.context;
        if (!ctx) return;
        ctx.save();
        var mask = maskData && maskData.maskObject ? maskData.maskObject : maskData;
        if (mask && mask.geometry && mask.geometry.graphicsData) {
            var wt = mask.worldTransform;
            var res = r.resolution || 1;
            ctx.setTransform(wt.a * res, wt.b * res, wt.c * res, wt.d * res, wt.tx * res, wt.ty * res);
            ctx.beginPath();
            var list = mask.geometry.graphicsData;
            for (var i = 0; i < list.length; i++) {
                traceShape(ctx, list[i].shape);
            }
            ctx.clip();
        }
    };
    CanvasMaskManager.prototype.popMask = function (renderer) {
        var r = renderer || this._renderer;
        if (r && r.context) r.context.restore();
    };

    function traceShape(ctx, shape) {
        if (!shape) return;
        var t = shape.type;
        if (t === 1) { // PIXI.SHAPES.RECT
            ctx.rect(shape.x, shape.y, shape.width, shape.height);
        } else if (t === 2) { // CIRC
            ctx.moveTo(shape.x + shape.radius, shape.y);
            ctx.arc(shape.x, shape.y, shape.radius, 0, Math.PI * 2);
        } else if (t === 3) { // ELIP
            if (typeof ctx.ellipse === 'function') {
                ctx.ellipse(shape.x, shape.y, shape.width, shape.height, 0, 0, Math.PI * 2);
            } else {
                ctx.rect(shape.x - shape.width, shape.y - shape.height, shape.width * 2, shape.height * 2);
            }
        } else if (t === 4) { // RREC
            var x = shape.x, y = shape.y, w = shape.width, h = shape.height;
            var r = Math.min(shape.radius || 0, w * 0.5, h * 0.5);
            ctx.moveTo(x + r, y);
            ctx.lineTo(x + w - r, y);
            ctx.quadraticCurveTo(x + w, y, x + w, y + r);
            ctx.lineTo(x + w, y + h - r);
            ctx.quadraticCurveTo(x + w, y + h, x + w - r, y + h);
            ctx.lineTo(x + r, y + h);
            ctx.quadraticCurveTo(x, y + h, x, y + h - r);
            ctx.lineTo(x, y + r);
            ctx.quadraticCurveTo(x, y, x + r, y);
            ctx.closePath();
        } else if (t === 0 && shape.points && shape.points.length >= 4) { // POLY
            var pts = shape.points;
            ctx.moveTo(pts[0], pts[1]);
            for (var i = 2; i < pts.length; i += 2) {
                ctx.lineTo(pts[i], pts[i + 1]);
            }
            if (shape.closeStroke !== false) ctx.closePath();
        }
    }

    // ---- Container.renderCanvas --------------------------------------------
    if (PIXI.DisplayObject && PIXI.DisplayObject.prototype) {
        if (!PIXI.DisplayObject.prototype.renderCanvas) {
            PIXI.DisplayObject.prototype.renderCanvas = function (renderer) {
                if (!this.visible || this.worldAlpha <= 0 || !this.renderable) return;
                if (this._renderCanvas) this._renderCanvas(renderer);
            };
        }
        if (!PIXI.DisplayObject.prototype._renderCanvas) {
            PIXI.DisplayObject.prototype._renderCanvas = function () {};
        }
    }

    if (PIXI.Container && PIXI.Container.prototype) {
        PIXI.Container.prototype._renderCanvas = function () {};
        PIXI.Container.prototype.renderCanvas = function (renderer) {
            if (!this.visible || this.worldAlpha <= 0 || !this.renderable) return;
            if (this._mask) renderer.maskManager.pushMask(this._mask, renderer);
            this._renderCanvas(renderer);
            var ch = this.children;
            for (var i = 0, n = ch.length; i < n; i++) {
                var c = ch[i];
                if (c && c.visible && c.worldAlpha > 0 && c.renderable) {
                    c.renderCanvas(renderer);
                }
            }
            if (this._mask) renderer.maskManager.popMask(renderer);
        };
        PIXI.Container.prototype.renderCanvas.__hrpgPixi7 = true;
    }

    // ---- Sprite._renderCanvas ----------------------------------------------
    function renderSpriteCanvas(sprite, renderer) {
        var tex = sprite._texture || sprite.texture;
        if (!tex || !tex.valid) return;
        var src = getTextureSource(tex);
        if (!src) return;
        var frame = tex._frame || tex.frame;
        if (!frame || frame.width <= 0 || frame.height <= 0) return;

        var ctx = renderer.context;
        var wt = sprite.worldTransform;
        var res = renderer.resolution || 1;
        var texRes = tex.baseTexture.resolution || 1;
        var anchor = sprite._anchor || sprite.anchor;
        var ax = anchor ? anchor._x : 0;
        var ay = anchor ? anchor._y : 0;
        var dx = -ax * frame.width;
        var dy = -ay * frame.height;
        var sx = frame.x * texRes;
        var sy = frame.y * texRes;
        var sw = frame.width * texRes;
        var sh = frame.height * texRes;
        var dw = frame.width;
        var dh = frame.height;

        var tintVal = typeof sprite.tint === 'number' ? sprite.tint : 0xffffff;
        if (tintVal !== 0xffffff) {
            if (sprite._cachedTint !== tintVal || !sprite._tintedCanvas ||
                sprite._cachedTintTex !== tex) {
                sprite._cachedTint = tintVal;
                sprite._cachedTintTex = tex;
                PIXI.CanvasTinter.getTintedTexture(sprite, tintVal);
            }
            if (sprite._tintedCanvas) {
                src = sprite._tintedCanvas;
                sx = 0; sy = 0;
                sw = src.width; sh = src.height;
            }
        }

        ctx.globalAlpha = sprite.worldAlpha;
        ctx.globalCompositeOperation = BLEND_TO_GCO[sprite.blendMode | 0] || 'source-over';
        ctx.setTransform(wt.a * res, wt.b * res, wt.c * res, wt.d * res, wt.tx * res, wt.ty * res);
        ctx.imageSmoothingEnabled = tex.baseTexture.scaleMode !== PIXI.SCALE_MODES.NEAREST;
        ctx.drawImage(src, sx, sy, sw, sh, dx, dy, dw, dh);
    }

    if (PIXI.Sprite && PIXI.Sprite.prototype) {
        PIXI.Sprite.prototype._renderCanvas = function (t) {
            t.plugins.sprite.render(this);
        };
    }

    // ---- Text._renderCanvas ------------------------------------------------
    if (PIXI.Text && PIXI.Text.prototype) {
        // The picture is made at resolution 1 and then shrunk to the Vita's
        // screen: a text texture made at 2 would only take four times the memory.
        var textRes = Object.getOwnPropertyDescriptor(PIXI.Text.prototype, 'resolution');
        if (textRes && textRes.set) {
            Object.defineProperty(PIXI.Text.prototype, 'resolution', {
                get: textRes.get,
                set: function (v) { textRes.set.call(this, Math.min(v, 1)); },
                configurable: true
            });
        }
        PIXI.Text.prototype._renderCanvas = function (renderer) {
            if (this.dirty && typeof this.updateText === 'function') {
                this.updateText(true);
            }
            renderSpriteCanvas(this, renderer);
        };
    }

    // ---- Text pictures kept for the next window ----------------------------
    //
    // A game that writes with PIXI.Text makes a canvas, measures and draws for
    // every piece of text each time a window is drawn (Karryn's Prison: about
    // 150 per menu change), and destroys them all with the window. The picture
    // of a destroyed text waits here for the next text with the same words,
    // style and resolution. Off: window.__hrpgNoKeptText = true.
    if (PIXI.Text && PIXI.Text.prototype && PIXI.TextStyle && PIXI.TextStyle.defaultStyle &&
        typeof PIXI.Text.prototype.updateTexture === 'function' &&
        PIXI.settings && PIXI.settings.ADAPTER && typeof PIXI.settings.ADAPTER.createCanvas === 'function') {
        var kKeptPixels = 600000, kKeptOne = 60000, kBlanks = 64;
        var textProto = PIXI.Text.prototype;
        var stockUpdateText = textProto.updateText, stockDestroyText = textProto.destroy;
        var stockCreateCanvas = PIXI.settings.ADAPTER.createCanvas;
        var styleKeys = Object.keys(PIXI.TextStyle.defaultStyle);
        var kept = new Map(), keptPixels = 0, blanks = [];
        var textStats = G.__hrpgKeptText = { hits: 0, misses: 0, kept: 0, dropped: 0 };

        var textKey = function (t) {
            var st = t._style, k = t._resolution + '\u0001' + t._text;
            for (var i = 0; i < styleKeys.length; i++) k += '\u0001' + st[styleKeys[i]];
            return k;
        };
        var dropOldest = function () {
            var first = kept.entries().next().value, e = first[1].shift();
            if (!first[1].length) kept.delete(first[0]);
            keptPixels -= e.px;
            textStats.dropped++;
            e.canvas.width = e.canvas.height = 0;
        };
        G.__hrpgDropKeptText = function () { while (kept.size) dropOldest(); blanks.length = 0; };

        PIXI.settings.ADAPTER.createCanvas = function () {
            if (arguments.length === 0 && blanks.length) return blanks.pop();
            return stockCreateCanvas.apply(this, arguments);
        };
        textProto.updateText = function (respectDirty) {
            var st = this._style;
            if (this.__hrpgDrawn || !this._ownCanvas || !st || st.trim || G.__hrpgNoKeptText)
                return stockUpdateText.apply(this, arguments);
            this.__hrpgDrawn = true;
            var bt = this._texture && this._texture.baseTexture, res = bt && bt.resource;
            if (kept.size && res && res.source === this.canvas) {
                var key = textKey(this), list = kept.get(key);
                if (list) {
                    var e = list.pop(), blank = this.canvas;
                    if (!list.length) kept.delete(key);
                    keptPixels -= e.px;
                    textStats.hits++;
                    res.source = this.canvas = e.canvas;
                    this.context = e.context;
                    this._font = st.toFontString();
                    this.localStyleID = st.styleID;
                    this.updateTexture();
                    // Pixi finds a canvas's texture by this name.
                    blank._pixiId = undefined;
                    if (blanks.length < kBlanks) blanks.push(blank);
                    return;
                }
            }
            textStats.misses++;
            return stockUpdateText.apply(this, arguments);
        };
        textProto.destroy = function (options) {
            var c = this.canvas, st = this._style;
            var whole = !options || typeof options !== 'object' ||
                        (options.texture !== false && options.baseTexture !== false);
            if (whole && this.__hrpgDrawn && this._ownCanvas && c && st && !st.trim && !this.dirty &&
                this.localStyleID === st.styleID && !G.__hrpgNoKeptText) {
                var px = c.width * c.height;
                if (px > 0 && px <= kKeptOne) {
                    var key = textKey(this), list = kept.get(key);
                    // Newest last: the list moves to the end with it.
                    if (list) kept.delete(key); else list = [];
                    list.push({ canvas: c, context: this.context, px: px });
                    kept.set(key, list);
                    keptPixels += px;
                    textStats.kept++;
                    this._ownCanvas = false;   // so that Pixi does not empty it
                    while (keptPixels > kKeptPixels) dropOldest();
                }
            }
            return stockDestroyText.apply(this, arguments);
        };
    }

    // ---- TilingSprite._renderCanvas ----------------------------------------
    if (PIXI.TilingSprite && PIXI.TilingSprite.prototype) {
        PIXI.TilingSprite.prototype._renderCanvas = function (renderer) {
            var tex = this._texture || this.texture;
            if (!tex || !tex.valid) return;
            var src = getTextureSource(tex);
            if (!src) return;
            var frame = tex._frame || tex.frame;
            if (!frame || frame.width <= 0 || frame.height <= 0) return;

            var ctx = renderer.context;
            var wt = this.worldTransform;
            var res = renderer.resolution || 1;
            var texRes = tex.baseTexture.resolution || 1;
            var w = this._width || this.width || 0;
            var h = this._height || this.height || 0;
            if (w <= 0 || h <= 0) return;

            var anchor = this._anchor || this.anchor;
            var ax = anchor ? anchor._x : 0;
            var ay = anchor ? anchor._y : 0;
            var ox = -ax * w;
            var oy = -ay * h;

            var ts = this.tileScale || { x: 1, y: 1 };
            var tp = this.tilePosition || { x: 0, y: 0 };
            var tw = frame.width * (ts.x || 1);
            var th = frame.height * (ts.y || 1);
            if (tw <= 0 || th <= 0) return;

            var sx = frame.x * texRes, sy = frame.y * texRes;
            var sw = frame.width * texRes, sh = frame.height * texRes;

            // A 1x1 (or 1px-axis) tiled texture is constant along that axis.
            // RPG Maker MV's empty parallax TilingSprite starts with a 1x1
            // placeholder bitmap; looping 1px steps across 1440x810 emits
            // >1.16M drawImage calls in one frame and triggers a Vita GPU crash.
            if (frame.width <= 1 && frame.height <= 1) {
                if (this.bitmap && this.bitmap._loadingState === 'none') return;
                ctx.globalAlpha = this.worldAlpha;
                ctx.globalCompositeOperation = BLEND_TO_GCO[this.blendMode | 0] || 'source-over';
                ctx.setTransform(wt.a * res, wt.b * res, wt.c * res, wt.d * res, wt.tx * res, wt.ty * res);
                ctx.drawImage(src, sx, sy, sw, sh, ox, oy, w, h);
                return;
            }

            var modX = ((tp.x % tw) + tw) % tw;
            var modY = ((tp.y % th) + th) % th;
            var startX = (frame.width <= 1) ? ox : (ox + modX - tw);
            var startY = (frame.height <= 1) ? oy : (oy + modY - th);
            var stepX = (frame.width <= 1) ? w : tw;
            var stepY = (frame.height <= 1) ? h : th;
            var endX = ox + w;
            var endY = oy + h;

            ctx.save();
            ctx.globalAlpha = this.worldAlpha;
            ctx.globalCompositeOperation = BLEND_TO_GCO[this.blendMode | 0] || 'source-over';
            ctx.setTransform(wt.a * res, wt.b * res, wt.c * res, wt.d * res, wt.tx * res, wt.ty * res);
            ctx.beginPath();
            ctx.rect(ox, oy, w, h);
            ctx.clip();
            for (var y = startY; y < endY; y += stepY) {
                for (var x = startX; x < endX; x += stepX) {
                    ctx.drawImage(src, sx, sy, sw, sh, x, y, stepX, stepY);
                }
            }
            ctx.restore();
        };
    }

    // ---- Graphics._renderCanvas --------------------------------------------
    if (PIXI.Graphics && PIXI.Graphics.prototype) {
        PIXI.Graphics.prototype._renderCanvas = function (renderer) {
            var geom = this.geometry;
            var list = geom && geom.graphicsData;
            if (!list || list.length === 0) return;
            var ctx = renderer.context;
            var wt = this.worldTransform;
            var res = renderer.resolution || 1;

            ctx.save();
            ctx.setTransform(wt.a * res, wt.b * res, wt.c * res, wt.d * res, wt.tx * res, wt.ty * res);
            ctx.globalCompositeOperation = BLEND_TO_GCO[this.blendMode | 0] || 'source-over';
            for (var i = 0; i < list.length; i++) {
                var d = list[i];
                var fill = d.fillStyle;
                var line = d.lineStyle;
                var hasFill = !!(fill && fill.visible && fill.alpha > 0);
                var hasLine = !!(line && line.visible && line.width > 0 && line.alpha > 0);
                if (!hasFill && !hasLine) continue;
                // A rectangle is filled without a path, as Pixi 4 does: the Vita
                // queues that, and waits for a filled path to be drawn.
                var rect = d.shape && d.shape.type === 1;
                if (!rect || hasLine) {
                    ctx.beginPath();
                    traceShape(ctx, d.shape);
                }
                if (hasFill) {
                    ctx.globalAlpha = fill.alpha * this.worldAlpha;
                    ctx.fillStyle = hexColor(fill.color);
                    if (rect) ctx.fillRect(d.shape.x, d.shape.y, d.shape.width, d.shape.height);
                    else ctx.fill();
                }
                if (hasLine) {
                    ctx.globalAlpha = line.alpha * this.worldAlpha;
                    ctx.lineWidth = line.width;
                    ctx.strokeStyle = hexColor(line.color);
                    ctx.stroke();
                }
            }
            ctx.restore();
        };
    }

    // ---- Canvas2D PIXI.Renderer replacement --------------------------------
    var identityParent = {
        transform: new PIXI.Transform(),
        worldTransform: new PIXI.Matrix(),
        worldAlpha: 1,
        _worldID: 0
    };

    function HrpgCanvasRenderer(options) {
        options = options || {};
        this.type = PIXI.RENDERER_TYPE.CANVAS;
        this.resolution = options.resolution || 1;
        this.view = options.view || document.createElement('canvas');
        var w = options.width || this.view.width || 816;
        var h = options.height || this.view.height || 624;
        this.width = w;
        this.height = h;
        if (this.view.width !== w) this.view.width = w;
        if (this.view.height !== h) this.view.height = h;
        this.screen = new PIXI.Rectangle(0, 0, w, h);
        this.context = this.view.getContext('2d');
        this.rootContext = this.context;
        this.clearBeforeRender = options.clearBeforeRender !== false;
        this.backgroundColor = options.backgroundColor !== undefined ? options.backgroundColor : 0x000000;
        this.backgroundAlpha = options.backgroundAlpha !== undefined ? options.backgroundAlpha : 1;
        this.transparent = !!options.transparent || this.backgroundAlpha === 0;
        this.roundPixels = !!options.roundPixels;
        this.renderingToScreen = true;
        this.gl = null;
        this.blendModes = BLEND_TO_GCO;
        this.maskManager = new CanvasMaskManager();
        this.maskManager._renderer = this;
        this.textureGC = { maxIdle: 3600, checkCountMax: 600, run: function () {} };
        this.plugins = {
            sprite: { __hrpgCanvasSprite: true, render: function (sp) { renderSpriteCanvas(sp, this); }.bind(this) },
            picture: { drawModes: {} }
        };
        this.plugins.batch = this.plugins.sprite;
        for (var pk in HrpgCanvasRenderer.__plugins) {
            if (Object.prototype.hasOwnProperty.call(HrpgCanvasRenderer.__plugins, pk) && !this.plugins[pk]) {
                try {
                    this.plugins[pk] = new HrpgCanvasRenderer.__plugins[pk](this);
                } catch (e) {
                    this.plugins[pk] = {};
                }
            }
        }
        this.events = { destroy: function () {} };
        this._lastObjectRendered = null;
    }

    HrpgCanvasRenderer.prototype.resize = function (w, h) {
        this.width = w;
        this.height = h;
        this.screen.width = w;
        this.screen.height = h;
        if (this.view) {
            this.view.width = Math.round(w * this.resolution);
            this.view.height = Math.round(h * this.resolution);
        }
    };

    HrpgCanvasRenderer.prototype.render = function (displayObject, options) {
        if (!displayObject) return;
        var renderTexture = null;
        var clear = this.clearBeforeRender;
        if (options) {
            if (options.baseTexture) {
                renderTexture = options;
            } else {
                if (options.renderTexture) renderTexture = options.renderTexture;
                if (options.clear !== undefined) clear = !!options.clear;
            }
        }

        var prevCtx = this.context;
        var prevScreen = this.renderingToScreen;
        var targetW = this.width, targetH = this.height;
        if (renderTexture && renderTexture.baseTexture) {
            var bt = renderTexture.baseTexture;
            var rtCanvas = (bt.resource && bt.resource.source) || bt._hrpgCanvas;
            if (!rtCanvas || typeof rtCanvas.getContext !== 'function') {
                rtCanvas = document.createElement('canvas');
                rtCanvas.width = Math.max(1, renderTexture.width | 0);
                rtCanvas.height = Math.max(1, renderTexture.height | 0);
                bt._hrpgCanvas = rtCanvas;
                if (bt.resource) bt.resource.source = rtCanvas;
                else bt.resource = { source: rtCanvas, update: function () {} };
                bt.valid = true;
            }
            this.context = rtCanvas.getContext('2d');
            if (rtCanvas.__hrpgDrawnInto) rtCanvas.__hrpgDrawnInto();   // see pixi_walk_fast.js
            this.renderingToScreen = false;
            targetW = rtCanvas.width;
            targetH = rtCanvas.height;
        } else {
            this.context = this.rootContext;
            this.renderingToScreen = true;
        }

        var ctx = this.context;
        var cacheParent = displayObject.parent;
        displayObject.parent = identityParent;
        displayObject.updateTransform();
        displayObject.parent = cacheParent;

        ctx.setTransform(1, 0, 0, 1, 0, 0);
        ctx.globalAlpha = 1;
        ctx.globalCompositeOperation = 'source-over';
        if (clear) {
            if (this.renderingToScreen && !this.transparent) {
                ctx.fillStyle = hexColor(this.backgroundColor);
                ctx.fillRect(0, 0, targetW, targetH);
            } else {
                ctx.clearRect(0, 0, targetW, targetH);
            }
        }

        displayObject.renderCanvas(this);
        if (typeof G.__hrpgDrawFlush === 'function') G.__hrpgDrawFlush();
        this._lastObjectRendered = displayObject;
        this.context = prevCtx;
        this.renderingToScreen = prevScreen;
    };

    HrpgCanvasRenderer.prototype.destroy = function () {
        this.context = null;
        this.rootContext = null;
        this.view = null;
    };

    HrpgCanvasRenderer.__plugins = {};
    HrpgCanvasRenderer.registerPlugin = function (pluginName, ctor) {
        if (pluginName && typeof ctor === 'function') {
            HrpgCanvasRenderer.__plugins[pluginName] = ctor;
        }
    };

    PIXI.Renderer = HrpgCanvasRenderer;
    PIXI.CanvasRenderer = HrpgCanvasRenderer;
    PIXI.autoDetectRenderer = function (options) { return new HrpgCanvasRenderer(options); };

    console.log('[pixi7-canvas] PixiJS ' + (PIXI.VERSION || 'v7') + ' Canvas2D renderer installed');
})(typeof globalThis !== 'undefined' ? globalThis : window);
