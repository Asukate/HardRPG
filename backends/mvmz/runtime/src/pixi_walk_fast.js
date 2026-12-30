// HardRPG: same-result Pixi display-tree walk for the canvas renderer.
//
// Every frame Pixi visits the whole scene twice: updateTransform() on every
// visible node, then renderCanvas() on every child. On a map most of those
// nodes draw nothing (100 hidden picture sprites, events with no image), and
// on the Vita each visit is a full JS call. These versions do the same work
// but check the cheap "nothing to do" cases in the parent's loop instead of
// calling into the child:
//  - renderCanvas: a hidden / transparent / non-renderable child is skipped;
//    a leaf child (no children, no mask) runs only its _renderCanvas; an MV
//    Sprite leaf with an unready bitmap or an empty frame is skipped.
//  - updateTransform: a leaf child's transform is updated in the loop.
// Only stock Pixi 4 (MV) and Pixi 5 (MZ) versions are replaced, and a child
// takes the fast path only while its method is the replaced stock one, so
// plugin overrides run exactly as before.
(function() {
    if (typeof PIXI === 'undefined' || !PIXI.Container) return;
    var C = PIXI.Container.prototype;
    function norm(f) {
        return String(f).replace(/\/\/[^\n]*/g, '').replace(/\/\*[\s\S]*?\*\//g, '').replace(/\s+/g, '');
    }
    var RC4 = 'functionrenderCanvas(renderer){if(!this.visible||this.worldAlpha<=0||!this.renderable){return;}if(this._mask){renderer.maskManager.pushMask(this._mask);}this._renderCanvas(renderer);for(vari=0,j=this.children.length;i<j;++i){this.children[i].renderCanvas(renderer);}if(this._mask){renderer.maskManager.popMask(renderer);}}';
    // Pixi 4.0.3 (MV 1.3, 1.4) tests its own alpha instead of worldAlpha. What
    // lies under an invisible parent has worldAlpha 0 and draws nothing in both.
    var RC403 = RC4.replace('this.worldAlpha<=0', 'this.alpha<=0');
    var RC5 = 'function(t){if(this.visible&&!(this.worldAlpha<=0)&&this.renderable){this._mask&&t.maskManager.pushMask(this._mask),this._renderCanvas(t);for(vare=0,r=this.children.length;e<r;++e)this.children[e].renderCanvas(t);this._mask&&t.maskManager.popMask(t)}}';
    var UT4 = 'functionupdateTransform(){this._boundsID++;this.transform.updateTransform(this.parent.transform);this.worldAlpha=this.alpha*this.parent.worldAlpha;for(vari=0,j=this.children.length;i<j;++i){varchild=this.children[i];if(child.visible){child.updateTransform();}}}';
    var UT5 = 'function(){this.sortableChildren&&this.sortDirty&&this.sortChildren(),this._boundsID++,this.transform.updateTransform(this.parent.transform),this.worldAlpha=this.alpha*this.parent.worldAlpha;for(vart=0,e=this.children.length;t<e;++t){varr=this.children[t];r.visible&&r.updateTransform()}}';
    var MVSPRITE = 'function(renderer){if(this.bitmap){this.bitmap.touch();}if(this.bitmap&&!this.bitmap.isReady()){return;}if(this.texture.frame.width>0&&this.texture.frame.height>0){this._renderCanvas_PIXI(renderer);}}';

    // MV 1.3/1.4: the same without the isReady() test.
    var MVSPRITE13 = MVSPRITE.replace('if(this.bitmap&&!this.bitmap.isReady()){return;}', '');

    var drawing = 0;

    // On a PC these games draw with WebGL, where Pixi has no real overlay,
    // darken, soft light, hue ...: its table gives modes 4-16 the normal
    // blend. The canvas renderer asks the canvas for them instead. That is
    // not the PC's picture, and most have no GPU path here: one full-screen
    // layer in such a mode meant reading the screen back and blending it on
    // the CPU every frame (#126).
    (function() {
        var CRP = PIXI.CanvasRenderer && PIXI.CanvasRenderer.prototype, render = CRP && CRP.render;
        if (typeof render !== 'function') return;
        // The canvas behind a texture Pixi draws into: 'multiply' has to darken
        // there as in WebGL (canvas2d.cpp, drawnInto).
        function told(canvas) { if (canvas && canvas.__hrpgDrawnInto) canvas.__hrpgDrawnInto(); }
        function tell(base) {
            var made = base._canvasRenderTarget;
            if (made) return told(made.canvas);
            // render() makes it: heard of before the first drawing.
            Object.defineProperty(base, '_canvasRenderTarget', {
                configurable: true, enumerable: true,
                get: function() { return undefined; },
                set: function(v) {
                    Object.defineProperty(base, '_canvasRenderTarget', { configurable: true, enumerable: true, writable: true, value: v });
                    if (v) told(v.canvas);
                }
            });
        }
        // Asked to clear a texture first, Pixi's canvas renderer did nothing before
        // 5.3; its WebGL renderer always cleared. A light drawn anew for each step
        // kept the light of the steps before (#130).
        // Off: window.__hrpgFlags.noTextureClear = true
        // (ux0:/data/runtime_no_texture_clear.flag).
        var FL = window.__hrpgFlags || (window.__hrpgFlags = {});
        var clears = /_canvasRenderTarget\.clear\(/.test(String(render));
        CRP.render = function(what, into, clear) {
            if (into) {
                var base = into.baseTexture || (into.castToBaseTexture && into);
                if (base) {
                    tell(base);
                    var made = base._canvasRenderTarget;
                    if (made && !clears && !FL.noTextureClear && this.view &&
                        (clear !== undefined ? clear : this.clearBeforeRender)) made.clear();
                }
            }
            var t = this.blendModes;
            if (t && !t.__hrpgWebglModes) {
                for (var i = 4; i <= 16; i++) if (t[i]) t[i] = t[0];
                Object.defineProperty(t, '__hrpgWebglModes', { value: true });
            }
            // Only a drawing pass may leave unseen window frames behind; a plugin
            // that asks for bounds in between gets everything worked out.
            drawing++;
            try { return render.apply(this, arguments); } finally { drawing--; }
        };
    })();

    var stats = window.__hrpgWalkFast = { renderCanvas: false, updateTransform: false, mvSprite: false };
    var rcSrc = norm(C.renderCanvas), utSrc = norm(C.updateTransform);
    var mvSpriteRC = null, mvNoReadyTest = false;
    if (typeof Sprite === 'function' && Sprite.prototype && Sprite.prototype._renderCanvas &&
        Sprite.prototype._renderCanvas_PIXI) {
        var mvs = norm(Sprite.prototype._renderCanvas);
        if (mvs === MVSPRITE || mvs === MVSPRITE13) {
            mvSpriteRC = Sprite.prototype._renderCanvas;
            mvNoReadyTest = mvs === MVSPRITE13;
        }
    }

    // ---- Batched sprite draws ---------------------------------------------
    // Each plain sprite draw is setTransform + globalAlpha + composite +
    // drawImage: four calls into native code, and on the GPU path a separate
    // target bind and draw call. Instead the stock sprite renderer runs
    // against a small JS recorder standing in for renderer.context, so Pixi's
    // own math decides every value; the recorded draws go to native code in
    // one ctx.__hrpgDrawBatch call, which merges same-texture neighbours into
    // one GPU draw. The queue is sent before anything else touches the real
    // context (masks, tilemaps, graphics, plugin renderers, the end of the
    // walk), so the drawing order and final context state are unchanged.
    // Pixi 5.2.4 (MZ 1.0-1.3) and 5.3.12: the same code, other minified names.
    var CSR4 = 3986696674, CSR5 = 3115471391, CSR52 = 317296099, CSR403 = 1469045043;
    function hash(t) { var x = 5381; for (var i = 0; i < t.length; i++) x = ((x * 33) ^ t.charCodeAt(i)) | 0; return x >>> 0; }
    var PS = PIXI.Sprite && PIXI.Sprite.prototype;
    // Pixi 4 draws through plugins[this.pluginName]; Pixi 5 always through
    // plugins.sprite (its pluginName is 'batch', the WebGL one).
    var pixiSpriteRC = null, emptyRC = null, byPluginName = false;
    if (PS && PS._renderCanvas) {
        var ps = norm(PS._renderCanvas);
        if (ps === 'function_renderCanvas(renderer){renderer.plugins[this.pluginName].render(this);}') { pixiSpriteRC = PS._renderCanvas; byPluginName = true; }
        else if (ps === 'function_renderCanvas(renderer){renderer.plugins.sprite.render(this);}' ||
                 ps === 'function(t){t.plugins.sprite.render(this)}' ||
                 ps === 'function(t){t.plugins.sprite.render(this);}') pixiSpriteRC = PS._renderCanvas;
    }
    if (C._renderCanvas && /^function(_renderCanvas)?\(\w*\)\{\}$/.test(norm(C._renderCanvas))) emptyRC = C._renderCanvas;
    var OUTER = PIXI.BLEND_MODES ? [PIXI.BLEND_MODES.SRC_IN, PIXI.BLEND_MODES.SRC_OUT,
        PIXI.BLEND_MODES.DST_IN, PIXI.BLEND_MODES.DST_ATOP].filter(function(m) { return m !== undefined; }) : [];
    var GCO = { 'source-over': 0, 'lighter': 1, 'multiply': 2, 'screen': 3, 'difference': 4,
        'darken': 5, 'darker': 5, 'copy': 6, 'source-atop': 7, 'destination-in': 8 };
    var GCO_NAMES = ['source-over', 'lighter', 'multiply', 'screen'];
    var B = {
        on: !window.__hrpgNoDrawBatch && !!pixiSpriteRC,
        depth: 0, paused: 0, n: 0, real: null, vw: 0, vh: 0, srcs: [], rec: new Float64Array(256 * 16),
        csr: null, csrOk: false, bmStd: false, bmRef: null, used: false, gco0: '', lastAlpha: 1, tAfter: false, sent: 0, flushes: 0, culled: 0, inlined: 0, swarmed: 0, id: 0
    };
    stats.drawBatch = B;
    var hasNativePixi = typeof window.__hrpgPixiRender === 'function' && !!window.__hrpgNativeRender;
    stats.nativeRender = hasNativePixi && B.on && !!emptyRC && !!pixiSpriteRC;
    window.__hrpgDrawFlush = function() {
        if (typeof window.__hrpgPixiFlush === 'function') window.__hrpgPixiFlush();
        if (B.on) flush();
    };
    // Beside the blend number: the texture is a smooth one (scaleMode LINEAR),
    // so the picture is filtered where the transform resizes it.
    var SMOOTH = 0x10000000, SAME_PICTURE = 0x20000000;   // bits of canvas_args.h
    var LINEAR = PIXI.SCALE_MODES ? PIXI.SCALE_MODES.LINEAR : -1;   // 0 in Pixi 4, 1 later
    // Stand-in context: holds state like a real one and records drawImage.
    var REC = {
        globalAlpha: 1, globalCompositeOperation: 'source-over',
        imageSmoothingEnabled: true, webkitImageSmoothingEnabled: true, mozImageSmoothingEnabled: true,
        msImageSmoothingEnabled: true, oImageSmoothingEnabled: true,
        a: 1, b: 0, c: 0, d: 1, e: 0, f: 0,
        setTransform: function(a, b, c, d, e, f) {
            this.a = a; this.b = b; this.c = c; this.d = d; this.e = e; this.f = f; B.tAfter = true;
        },
        drawImage: function(img, sx, sy, sw, sh, dx, dy, dw, dh) {
            if (arguments.length !== 9) {
                // Not the stock sprite call: send the queue, then draw directly.
                flush();
                var r = B.real;
                r.setTransform(this.a, this.b, this.c, this.d, this.e, this.f);
                r.globalAlpha = this.globalAlpha;
                r.globalCompositeOperation = this.globalCompositeOperation;
                r.drawImage.apply(r, arguments);
                return;
            }
            var n = B.n, rec = B.rec;
            if ((n + 1) * 16 > rec.length) {
                var bigger = new Float64Array(rec.length * 2);
                bigger.set(rec);
                rec = B.rec = bigger;
            }
            var o = n * 16, g = GCO[this.globalCompositeOperation];
            rec[o] = sx; rec[o + 1] = sy; rec[o + 2] = sw; rec[o + 3] = sh;
            rec[o + 4] = dx; rec[o + 5] = dy; rec[o + 6] = dw; rec[o + 7] = dh;
            rec[o + 8] = this.a; rec[o + 9] = this.b; rec[o + 10] = this.c;
            rec[o + 11] = this.d; rec[o + 12] = this.e; rec[o + 13] = this.f;
            rec[o + 14] = this.globalAlpha; rec[o + 15] = (g === undefined ? 9 : g) + (recSmooth(this) ? SMOOTH : 0);
            B.srcs[n] = img;
            B.n = n + 1;
            B.lastAlpha = this.globalAlpha;
            B.tAfter = false;
        }
    };
    // Pixi sets the property its context has, by the texture's scaleMode.
    function recSmooth(rec) { return rec[B.smoothProp] !== false; }
    var tileCompRC = null;
    var tileCtxDirty = true;
    function flush() {
        tileCtxDirty = true;
        if (!B.used) return;
        var n = B.n, r = B.real;
        B.used = false;
        B.n = 0;
        if (n === 0) {
            // Stock code changed state but drew nothing (an invalid texture):
            // the real context still gets that state, as it would have.
            if (REC.globalCompositeOperation !== B.gco0) r.globalCompositeOperation = REC.globalCompositeOperation;
            if (REC.globalAlpha !== B.lastAlpha) r.globalAlpha = REC.globalAlpha;
            if (B.tAfter) r.setTransform(REC.a, REC.b, REC.c, REC.d, REC.e, REC.f);
            return;
        }
        r.__hrpgDrawBatch(B.srcs, B.rec, n, window.__hrpgNoAdditiveGroups === true);
        // The native side leaves the last draw's transform, alpha and
        // composite; bring the rest of the real state up to the recorder's.
        r.globalCompositeOperation = REC.globalCompositeOperation;
        if (REC.globalAlpha !== B.lastAlpha) r.globalAlpha = REC.globalAlpha;
        if (B.tAfter) r.setTransform(REC.a, REC.b, REC.c, REC.d, REC.e, REC.f);
        for (var i = 0; i < n; i++) B.srcs[i] = null;
        B.sent += n;
        B.id++;
        B.flushes++;
    }
    // A sprite can be queued when the stock sprite renderer will draw it with
    // nothing but transform, alpha, composite and one drawImage.
    function queueable(c, renderer) {
        if (B.paused !== 0 || (byPluginName && c.pluginName !== 'sprite')) return false;
        var p = renderer.plugins.sprite;
        if (!p) return false;
        if (B.csr !== p.render) {
            var h = hash(norm(p.render));
            B.csr = p.render;
            B.csrOk = (h === CSR4 || h === CSR5 || h === CSR52 || h === CSR403 || !!p.__hrpgCanvasSprite);
        }
        if (!B.csrOk) return false;
        if (renderer._outerBlend || (c.blendMode > 3 && OUTER.indexOf(c.blendMode) >= 0)) return false;
        var real = renderer.context;
        if (!real || !real.__hrpgDrawBatch) return false;
        return true;
    }
    // Draws one sprite whose _renderCanvas is the stock Pixi one.
    function drawSprite(c, renderer) {
        if (!queueable(c, renderer)) { flush(); pixiSpriteRC.call(c, renderer); return; }
        var real = renderer.context;
        if (real !== B.real) {
            flush();
            B.real = real;
            var cv = real.canvas || real.__canvasOwner;
            B.vw = cv ? (cv.width | 0) : 0;
            B.vh = cv ? (cv.height | 0) : 0;
        }
        var vw = B.vw, vh = B.vh;
        var tex = c._texture;
        var bm = c.blendMode;
        if (!renderer._projTransform && bm >= 0 && bm <= 3) {
            if (!tex || !tex.valid) return;
            var orig = tex.orig;
            if (!orig || orig.width <= 0 || orig.height <= 0) return;
            var bt = tex.baseTexture;
            var src = bt && (bt.source || (bt.resource && bt.resource.source));
            if (!src) return;
            var tr = c.transform, wt = tr ? tr.worldTransform : c.worldTransform;
            var anc = c._anchor || c.anchor;
            var ax = anc ? (anc._x !== undefined ? anc._x : anc.x) : 0;
            var ay = anc ? (anc._y !== undefined ? anc._y : anc.y) : 0;
            var trim = tex.trim;
            var rRes = renderer.resolution || 1;
            if (vw > 0 && vh > 0 && wt && !tex.rotate && wt.b === 0 && wt.c === 0) {
                var x0 = trim ? (trim.x - ax * orig.width) : (-ax * orig.width);
                var y0 = trim ? (trim.y - ay * orig.height) : (-ay * orig.height);
                var cw = trim ? trim.width : orig.width;
                var ch = trim ? trim.height : orig.height;
                var dx0 = (wt.a * x0 + wt.tx) * rRes, dx1 = (wt.a * (x0 + cw) + wt.tx) * rRes;
                if ((dx0 < -2 && dx1 < -2) || (dx0 > vw + 2 && dx1 > vw + 2)) { B.culled++; return; }
                var dy0 = (wt.d * y0 + wt.ty) * rRes, dy1 = (wt.d * (y0 + ch) + wt.ty) * rRes;
                if ((dy0 < -2 && dy1 < -2) || (dy0 > vh + 2 && dy1 > vh + 2)) { B.culled++; return; }
            }
            // Fast inline path for unrotated sprites (99% of MV/MZ sprites; a tint is
            // the picture's colours multiplied, as Pixi's tinted copy has them):
            // writes directly to the draw batch without try/finally or CanvasSpriteRenderer.render.
            var tint = c.tint;
            if (wt && !tex.rotate && (tint === 0xFFFFFF || (tint >= 0 && tint < 0xFFFFFF && vw * vh >= 262144))) {
                var rbm = renderer.blendModes;
                if (rbm !== B.bmRef) {
                    B.bmRef = rbm;
                    B.bmStd = !!rbm && rbm[0] === 'source-over' && rbm[1] === 'lighter' &&
                              rbm[2] === 'multiply' && rbm[3] === 'screen';
                }
                if (B.bmStd) {
                    var fr = tex._frame;
                    var fw = fr.width, fh = fr.height;
                    var dx = trim ? (trim.width * 0.5 + trim.x - ax * orig.width) : ((0.5 - ax) * orig.width);
                    var dy = trim ? (trim.height * 0.5 + trim.y - ay * orig.height) : ((0.5 - ay) * orig.height);
                    dx -= fw * 0.5;
                    dy -= fh * 0.5;
                    var tx = wt.tx * rRes, ty = wt.ty * rRes;
                    if (renderer.roundPixels) {
                        tx = tx | 0; ty = ty | 0;
                        dx = dx | 0; dy = dy | 0;
                    }
                    var bRes = bt.resolution || 1;
                    if (!B.used) {
                        B.gco0 = real.globalCompositeOperation;
                        B.used = true;
                    }
                    var n = B.n, rec = B.rec;
                    if ((n + 1) * 16 > rec.length) {
                        var bigger = new Float64Array(rec.length * 2);
                        bigger.set(rec);
                        rec = B.rec = bigger;
                    }
                    var o = n * 16, wa = c.worldAlpha;
                    rec[o] = fr.x * bRes; rec[o + 1] = fr.y * bRes;
                    rec[o + 2] = fw * bRes; rec[o + 3] = fh * bRes;
                    rec[o + 4] = dx * rRes; rec[o + 5] = dy * rRes;
                    rec[o + 6] = fw * rRes; rec[o + 7] = fh * rRes;
                    rec[o + 8] = wt.a; rec[o + 9] = wt.b;
                    rec[o + 10] = wt.c; rec[o + 11] = wt.d;
                    rec[o + 12] = tx; rec[o + 13] = ty;
                    rec[o + 14] = wa; rec[o + 15] = bm + (0xFFFFFF ^ tint) * 16 + (bt.scaleMode === LINEAR ? SMOOTH : 0);
                    B.srcs[n] = src;
                    B.n = n + 1;
                    REC.globalAlpha = B.lastAlpha = wa;
                    REC.globalCompositeOperation = GCO_NAMES[bm];
                    if (typeof renderer._activeBlendMode === 'number')
                        renderer._activeBlendMode = bm;
                    B.tAfter = false;
                    B.inlined++;
                    return;
                }
            }
        }
        if (!B.used) {
            REC.globalAlpha = real.globalAlpha;
            REC.globalCompositeOperation = B.gco0 = real.globalCompositeOperation;
            B.lastAlpha = REC.globalAlpha;
            B.tAfter = false;
            B.used = true;
        }
        B.smoothProp = renderer.smoothProperty || renderer._smoothProperty || 'imageSmoothingEnabled';
        renderer.context = REC;
        try { pixiSpriteRC.call(c, renderer); } finally { renderer.context = real; }
    }

    // ---- Particles --------------------------------------------------------
    // A fire is a plain container with a hundred sprites of the pixi-particles
    // library, all of them moving. Placing them in one walk and drawing them in
    // another costs two visits with a dozen checks each. While drawing, such a
    // container is only placed itself; its particles are worked out and queued
    // in one loop when it is their turn, with the same formulas and values.
    // Anything a particle does differently from the library sends that particle
    // the ordinary way. Whoever asks for bounds in between gets all of them placed.
    // Off, at any time: window.__hrpgNoSwarm = true.
    var Particle = PIXI.particles && PIXI.particles.Particle;
    var swarmOn = !!Particle && B.on && !!pixiSpriteRC, swarmUT = null, swarmRC = null, swarmTS = null;
    var swarmKinds = typeof WeakMap === 'function' ? new WeakMap() : null, lastKind = null;
    function particleKind(ctor) {
        if (ctor === lastKind) return true;
        if (!swarmKinds || typeof ctor !== 'function') return false;
        var k = swarmKinds.get(ctor), p = ctor.prototype;
        if (k === undefined) {
            k = (ctor === Particle || p instanceof Particle) && p.updateTransform === swarmUT &&
                p.renderCanvas === swarmRC && p._renderCanvas === pixiSpriteRC;
            swarmKinds.set(ctor, k);
        }
        if (k) lastKind = ctor;
        return k;
    }
    function isSwarm(box) {
        var chs = box.children, wt = box.transform.worldTransform;
        // Only what the walk will reach: elsewhere nobody would place them.
        if (!box.renderable || !(box.worldAlpha > 0) || !(wt.a || wt.b) || !(wt.c || wt.d)) return false;
        return chs.length >= 4 && box.constructor === PIXI.Container && particleKind(chs[0].constructor) &&
            swarmTS !== null && !box._mask && !(box.sortableChildren && box.sortDirty) &&
            (box.renderCanvas === swarmRC || !!box.renderCanvas.__hrpgBatchSafe) && !window.__hrpgNoSwarm;
    }
    function placeSwarm(box) {
        var d = drawing;
        drawing = 0;
        try { swarmUT.call(box); } finally { drawing = d; }
    }
    if (swarmOn && typeof C.calculateBounds === 'function') {
        var stockBounds = C.calculateBounds;
        C.calculateBounds = function() {
            if (this.__hrpgLate === true) placeSwarm(this);
            return stockBounds.apply(this, arguments);
        };
    } else swarmOn = false;
    // What a picture's particles share. The last eight are kept.
    var looks = [], lookAt = 0;
    function Look() { this.tex = null; this.frame = null; this.ax = this.ay = 0; this.id = -1; this.n = 0; this.src = null; this.smooth = 0;
        this.x0 = this.y0 = this.cw = this.ch = this.sx = this.sy = this.sw = this.sh = this.dx = this.dy = this.dw = this.dh = 0; }
    function lookOf(tex, ax, ay, rRes, round) {
        var orig = tex.orig, trim = tex.trim, fr = tex._frame, bt = tex.baseTexture;
        var src = bt && (bt.source || (bt.resource && bt.resource.source));
        if (!tex.valid || tex.rotate || !src || !orig || orig.width <= 0 || orig.height <= 0) return null;
        var L = looks[lookAt] || (looks[lookAt] = new Look());
        lookAt = (lookAt + 1) & 7;
        var fw = fr.width, fh = fr.height, bRes = bt.resolution || 1;
        var dx = trim ? (trim.width * 0.5 + trim.x - ax * orig.width) : ((0.5 - ax) * orig.width);
        var dy = trim ? (trim.height * 0.5 + trim.y - ay * orig.height) : ((0.5 - ay) * orig.height);
        dx -= fw * 0.5; dy -= fh * 0.5;
        if (round) { dx = dx | 0; dy = dy | 0; }
        L.tex = tex; L.frame = fr; L.ax = ax; L.ay = ay; L.id = -1; L.src = src;
        L.x0 = trim ? (trim.x - ax * orig.width) : (-ax * orig.width);
        L.y0 = trim ? (trim.y - ay * orig.height) : (-ay * orig.height);
        L.cw = trim ? trim.width : orig.width; L.ch = trim ? trim.height : orig.height;
        L.sx = fr.x * bRes; L.sy = fr.y * bRes; L.sw = fw * bRes; L.sh = fh * bRes;
        L.dx = dx * rRes; L.dy = dy * rRes; L.dw = fw * rRes; L.dh = fh * rRes;
        L.smooth = bt.scaleMode === LINEAR ? SMOOTH : 0;
        return L;
    }
    // One particle the ordinary way.
    function plainParticle(p, renderer) {
        p.updateTransform();
        if (p.renderCanvas === swarmRC) { p.renderCanvas(renderer); return; }
        if (p.renderCanvas.__hrpgBatchSafe) { p.renderCanvas(renderer); return; }
        flush(); B.paused++;
        try { p.renderCanvas(renderer); } finally { B.paused--; }
    }
    // False: nothing was drawn, the particles are placed and take the walk.
    function drawSwarm(box, renderer) {
        var chs = box.children;
        if (chs.length === 0) return true;
        var real = renderer.context, rbm = renderer.blendModes;
        if (rbm !== B.bmRef) {
            B.bmRef = rbm;
            B.bmStd = !!rbm && rbm[0] === 'source-over' && rbm[1] === 'lighter' &&
                      rbm[2] === 'multiply' && rbm[3] === 'screen';
        }
        if (!queueable(chs[0], renderer) || renderer._projTransform || !B.bmStd) { placeSwarm(box); return false; }
        if (real !== B.real) {
            flush();
            B.real = real;
            var cv = real.canvas || real.__canvasOwner;
            B.vw = cv ? (cv.width | 0) : 0;
            B.vh = cv ? (cv.height | 0) : 0;
        }
        var vw = B.vw, vh = B.vh, tints = vw * vh >= 262144, cull = vw > 0 && vh > 0;
        var rRes = renderer.resolution || 1, round = !!renderer.roundPixels, boxAlpha = box.worldAlpha;
        var pt = box.transform.worldTransform, pa = pt.a, pb = pt.b, pc = pt.c, pd = pt.d, ptx = pt.tx, pty = pt.ty;
        var active = typeof renderer._activeBlendMode === 'number';
        var L = null, bm = 0, wa = 1, queued = false;
        for (var k = 0; k < looks.length; k++) looks[k].tex = null;
        for (var i = 0, j = chs.length; i < j; ++i) {
            var p = chs[i];
            if (!p.visible) continue;
            var t = p.transform, tint = p.tint;
            bm = p.blendMode;
            if (p.updateTransform !== swarmUT || p.renderCanvas !== swarmRC || p._renderCanvas !== pixiSpriteRC ||
                p.children.length !== 0 || p._mask || p._frame !== undefined || t.updateTransform !== swarmTS ||
                (byPluginName && p.pluginName !== 'sprite') || !(bm >= 0 && bm <= 3) ||
                !(tint === 0xFFFFFF || (tint >= 0 && tint < 0xFFFFFF && tints))) {
                plainParticle(p, renderer);
                j = chs.length;
                continue;
            }
            var alpha = p.alpha * boxAlpha;
            if (alpha <= 0 || !p.renderable) continue;
            var a, b, c, d, x, y;
            if (t._localID !== t._currentLocalID) {
                var sx = t.scale._x, sy = t.scale._y, vx = t.pivot._x, vy = t.pivot._y;
                a = t._cx * sx; b = t._sx * sx; c = t._cy * sy; d = t._sy * sy;
                x = t.position._x - (vx * a + vy * c);
                y = t.position._y - (vx * b + vy * d);
            } else {
                var l = t.localTransform;
                a = l.a; b = l.b; c = l.c; d = l.d; x = l.tx; y = l.ty;
            }
            var ma = a * pa + b * pc, mb = a * pb + b * pd, mc = c * pa + d * pc, md = c * pb + d * pd;
            var tx = x * pa + y * pc + ptx, ty = x * pb + y * pd + pty;
            if (!(ma || mb) || !(mc || md)) continue;
            var tex = p._texture, an = p._anchor || p.anchor;
            if (!tex) continue;
            var ax = an ? (an._x !== undefined ? an._x : an.x) : 0, ay = an ? (an._y !== undefined ? an._y : an.y) : 0;
            if (L === null || L.tex !== tex || L.ax !== ax || L.ay !== ay || L.frame !== tex._frame) {
                L = null;
                for (k = 0; k < looks.length; k++) {
                    var q = looks[k];
                    if (q.tex === tex && q.ax === ax && q.ay === ay && q.frame === tex._frame) { L = q; break; }
                }
                if (L === null && (L = lookOf(tex, ax, ay, rRes, round)) === null) { plainParticle(p, renderer); continue; }
            }
            if (cull) {
                // Outside of the screen, turned or not. NaN is never outside.
                var x0 = L.x0, y0 = L.y0, x1 = x0 + L.cw, y1 = y0 + L.ch;
                var hx = (Math.abs(ma) * L.cw + Math.abs(mc) * L.ch) * 0.5 * rRes, hy = (Math.abs(mb) * L.cw + Math.abs(md) * L.ch) * 0.5 * rRes;
                var ox = (ma * (x0 + x1) * 0.5 + mc * (y0 + y1) * 0.5 + tx) * rRes, oy = (mb * (x0 + x1) * 0.5 + md * (y0 + y1) * 0.5 + ty) * rRes;
                if (ox + hx < -3 || ox - hx > vw + 3 || oy + hy < -3 || oy - hy > vh + 3) { B.culled++; continue; }
            }
            if (!B.used) { B.gco0 = real.globalCompositeOperation; B.used = true; }
            var n = B.n, rec = B.rec;
            if ((n + 1) * 16 > rec.length) {
                var bigger = new Float64Array(rec.length * 2);
                bigger.set(rec);
                rec = B.rec = bigger;
            }
            var o = n * 16, code = bm + (0xFFFFFF ^ tint) * 16 + L.smooth;
            if (L.id === B.id && L.n < n) code += (n - L.n) * SAME_PICTURE;   // the same picture that many draws back
            else B.srcs[n] = L.src;
            L.id = B.id; L.n = n;
            rec[o] = L.sx; rec[o + 1] = L.sy; rec[o + 2] = L.sw; rec[o + 3] = L.sh;
            rec[o + 4] = L.dx; rec[o + 5] = L.dy; rec[o + 6] = L.dw; rec[o + 7] = L.dh;
            rec[o + 8] = ma; rec[o + 9] = mb; rec[o + 10] = mc; rec[o + 11] = md;
            rec[o + 12] = round ? (tx * rRes) | 0 : tx * rRes; rec[o + 13] = round ? (ty * rRes) | 0 : ty * rRes;
            rec[o + 14] = alpha; rec[o + 15] = code;
            B.n = n + 1;
            REC.globalAlpha = B.lastAlpha = alpha;
            REC.globalCompositeOperation = GCO_NAMES[bm];
            if (active) renderer._activeBlendMode = bm;
            B.tAfter = false;
            B.swarmed++;
        }
        return true;
    }
    var emptyBmCache = null;
    function isEmptyBitmap(bm) {
        if (!bm) return true;
        if (bm === emptyBmCache) return true;
        if (bm.width === 0 && bm.height === 0) return true;
        if (bm.width <= 1 && bm.height <= 1 && bm._url === '') {
            if (!emptyBmCache && typeof ImageManager === 'function' &&
                ImageManager._imageCache && ImageManager._imageCache.get) {
                emptyBmCache = ImageManager._imageCache.get('empty') || null;
            }
            return true;
        }
        return false;
    }
    // MV's Sprite._renderCanvas: skip an unready bitmap or empty frame,
    // then the Pixi sprite draw.
    function drawMV(c, renderer) {
        var b = c._bitmap !== undefined ? c._bitmap : c.bitmap;
        if (b) {
            if (b === emptyBmCache && c._frame && !(c._frame.width > 0 && c._frame.height > 0)) return;
            var fc = typeof Graphics !== 'undefined' ? Graphics.frameCount : -1;
            if (b._hrpgTouchFrame !== fc) {
                b._hrpgTouchFrame = fc;
                b.touch();
            }
            if (!mvNoReadyTest && b._loadingState !== 'loaded' && b._loadingState !== 'none' && !b.isReady()) return;
        }
        var tex = c._texture || c.texture;
        var fr = tex._frame || tex.frame;
        if (!(fr.width > 0 && fr.height > 0)) return;
        if (B.on && c._renderCanvas_PIXI === pixiSpriteRC) drawSprite(c, renderer);
        else { if (B.on) flush(); c._renderCanvas_PIXI(renderer); }
    }
    // Batched TilingSprite draw (both MV Pixi 4 & MZ Pixi 5):
    // Untinted full-frame tiling sprites (parallaxes, fog layers, battlebacks)
    // emit their 1-32 repeated quads straight into B.rec (__hrpgDrawBatch) with
    // zero batch flushes, zero createPattern, and zero temp canvases.
    var tsPixiProto = (PIXI.TilingSprite && PIXI.TilingSprite.prototype) ||
                      (PIXI.extras && PIXI.extras.TilingSprite && PIXI.extras.TilingSprite.prototype) || null;
    var tsPixiRC = tsPixiProto && typeof tsPixiProto._renderCanvas === 'function' ? tsPixiProto._renderCanvas : null;
    var tsMvRC = (typeof TilingSprite === 'function' && TilingSprite.prototype &&
                  typeof TilingSprite.prototype._renderCanvas === 'function' &&
                  TilingSprite.prototype._renderCanvas !== tsPixiRC &&
                  norm(TilingSprite.prototype._renderCanvas) === 'function(renderer){if(this._bitmap){this._bitmap.touch();}if(this.texture.frame.width>0&&this.texture.frame.height>0){this._renderCanvas_PIXI(renderer);}}')
                 ? TilingSprite.prototype._renderCanvas : null;
    var tsPixiStockRef = tsPixiRC;
    B.tilingBatched = 0;
    function drawTilingBatched(c, renderer, isMvWrap) {
        if (window.__hrpgNoBatchTiling || B.paused !== 0 || renderer._projTransform || renderer._outerBlend) return false;
        if (isMvWrap) {
            var bm0 = c._bitmap;
            if (bm0) {
                var fc0 = typeof Graphics !== 'undefined' ? Graphics.frameCount : -1;
                if (bm0._hrpgTouchFrame !== fc0) { bm0._hrpgTouchFrame = fc0; bm0.touch(); }
            }
            var frCheck = c.texture && c.texture.frame;
            if (!frCheck || !(frCheck.width > 0 && frCheck.height > 0)) return true;
            if (c._renderCanvas_PIXI !== tsPixiStockRef &&
                (!c._renderCanvas_PIXI || !c._renderCanvas_PIXI.__hrpgStockTiling)) return false;
        }
        var tex = c._texture;
        if (!tex || !tex.baseTexture) return false;
        var bt = tex.baseTexture;
        if (!(bt.valid !== undefined ? bt.valid : bt.hasLoaded)) return true;
        var sw = c._width, sh = c._height;
        if (sw <= 0 || sh <= 0) return true;
        if (c.tint !== 0xFFFFFF) return false;
        var bm = c.blendMode;
        if (bm < 0 || bm > 3) return false;
        var fr = tex._frame;
        if (!fr || fr.width <= 0 || fr.height <= 0 || fr.x < 0 || fr.y < 0) return false;
        var bRes = bt.resolution || 1;
        if (bRes !== 1) return false;
        var src = (bt.resource && bt.resource.source) || bt.source;
        var fx = fr.x, fy = fr.y, fw = fr.width, fh = fr.height;
        if (!src || fx + fw > src.width || fy + fh > src.height) return false;
        var ts = c.tileScale, tp = c.tilePosition;
        if (!ts || !tp) return false;
        var sx = ts._x !== undefined ? ts._x : ts.x;
        var sy = ts._y !== undefined ? ts._y : ts.y;
        if (!(sx > 0 && sy > 0)) return false;
        var rbm = renderer.blendModes;
        if (rbm !== B.bmRef) {
            B.bmRef = rbm;
            B.bmStd = !!rbm && rbm[0] === 'source-over' && rbm[1] === 'lighter' &&
                      rbm[2] === 'multiply' && rbm[3] === 'screen';
        }
        if (!B.bmStd) return false;
        var real = renderer.context;
        if (!real || !real.__hrpgDrawBatch) return false;
        var wt = c.worldTransform || (c.transform && c.transform.worldTransform);
        if (!wt) return false;
        var px = tp._x !== undefined ? tp._x : tp.x;
        var py = tp._y !== undefined ? tp._y : tp.y;
        var modX = (px / sx) % fw, modY = (py / sy) % fh;
        var anc = c._anchor || c.anchor;
        var ax = (anc ? (anc._x !== undefined ? anc._x : anc.x) : 0) * -sw;
        var ay = (anc ? (anc._y !== undefined ? anc._y : anc.y) : 0) * -sh;
        var W = sw / sx, H = sh / sy;
        var u0, v0, txOff, tyOff;
        if (c.uvRespectAnchor) {
            txOff = modX; tyOff = modY;
            u0 = -modX + ax; v0 = -modY + ay;
        } else {
            txOff = modX + ax; tyOff = modY + ay;
            u0 = -modX; v0 = -modY;
        }
        var x0 = Math.floor(u0), y0 = Math.floor(v0);
        var x1 = Math.ceil(u0 + W), y1 = Math.ceil(v0 + H);
        var txStart = Math.floor(x0 / fw) * fw, tyStart = Math.floor(y0 / fh) * fh;
        var cols = Math.ceil((x1 - txStart) / fw), rows = Math.ceil((y1 - tyStart) / fh);
        if (cols <= 0 || rows <= 0 || cols * rows > 64) return false;
        if (real !== B.real) {
            flush();
            B.real = real;
            var cv = real.canvas || real.__canvasOwner;
            B.vw = cv ? (cv.width | 0) : 0;
            B.vh = cv ? (cv.height | 0) : 0;
        }
        if (!B.used) {
            B.gco0 = real.globalCompositeOperation;
            B.used = true;
        }
        var rRes = renderer.resolution || 1;
        var a0 = wt.a * rRes, b0 = wt.b * rRes, c0 = wt.c * rRes, d0 = wt.d * rRes;
        var e0 = wt.tx * rRes, f0 = wt.ty * rRes;
        var a1 = a0 * sx, b1 = b0 * sx, c1 = c0 * sy, d1 = d0 * sy;
        var e1 = e0 + a1 * txOff + c1 * tyOff;
        var f1 = f0 + b1 * txOff + d1 * tyOff;
        var wa = c.worldAlpha;
        for (var ty = tyStart; ty < y1; ty += fh) {
            var iy0 = ty > y0 ? ty : y0;
            var iy1 = (ty + fh) < y1 ? (ty + fh) : y1;
            if (iy1 <= iy0) continue;
            for (var tx = txStart; tx < x1; tx += fw) {
                var ix0 = tx > x0 ? tx : x0;
                var ix1 = (tx + fw) < x1 ? (tx + fw) : x1;
                if (ix1 <= ix0) continue;
                var n = B.n, rec = B.rec;
                if ((n + 1) * 16 > rec.length) {
                    var bigger = new Float64Array(rec.length * 2);
                    bigger.set(rec);
                    rec = B.rec = bigger;
                }
                var o = n * 16, qw = ix1 - ix0, qh = iy1 - iy0;
                rec[o] = fx + (ix0 - tx); rec[o + 1] = fy + (iy0 - ty);
                rec[o + 2] = qw; rec[o + 3] = qh;
                rec[o + 4] = ix0; rec[o + 5] = iy0;
                rec[o + 6] = qw; rec[o + 7] = qh;
                rec[o + 8] = a1; rec[o + 9] = b1;
                rec[o + 10] = c1; rec[o + 11] = d1;
                rec[o + 12] = e1; rec[o + 13] = f1;
                rec[o + 14] = wa; rec[o + 15] = bm;
                B.srcs[n] = src;
                B.n = n + 1;
            }
        }
        REC.globalAlpha = B.lastAlpha = wa;
        REC.globalCompositeOperation = GCO_NAMES[bm];
        if (typeof renderer._activeBlendMode === 'number')
            renderer._activeBlendMode = bm;
        B.tAfter = false;
        B.tilingBatched++;
        return true;
    }
    // A node's own draw (its _renderCanvas) while batching is on.
    function drawOwn(c, renderer) {
        var rc = c._renderCanvas;
        if (rc === emptyRC) return;
        if (rc === pixiSpriteRC) { drawSprite(c, renderer); return; }
        if (rc === mvSpriteRC) { drawMV(c, renderer); return; }
        if (rc === tsMvRC && drawTilingBatched(c, renderer, true)) return;
        if (rc === tsPixiRC && drawTilingBatched(c, renderer, false)) return;
        flush();
        rc.call(c, renderer);
    }

    if (rcSrc === RC4 || rcSrc === RC403 || rcSrc === RC5 || (C.renderCanvas && C.renderCanvas.__hrpgPixi7)) {
        var useNativeRender = hasNativePixi && B.on && !!emptyRC && !!pixiSpriteRC;
        var renderCanvas = function(renderer) {
            if (useNativeRender && !window.__hrpgNoNativeRender) {
                if (!emptyBmCache && typeof ImageManager === 'function' &&
                    ImageManager._imageCache && ImageManager._imageCache.get) {
                    emptyBmCache = ImageManager._imageCache.get('empty') || null;
                }
                var fc = typeof Graphics !== 'undefined' ? (Graphics.frameCount | 0) : -1;
                window.__hrpgPixiRender(this, renderer, renderCanvas, emptyRC, pixiSpriteRC,
                                        mvSpriteRC, emptyBmCache, fc, byPluginName,
                                        tsMvRC, tsPixiRC, tsPixiStockRef, mvNoReadyTest, LINEAR);
                return;
            }
            if (!this.visible || this.worldAlpha <= 0 || !this.renderable) return;
            var tr0 = this.transform, wt = tr0 ? tr0.worldTransform : this.worldTransform;
            if (wt && (!(wt.a || wt.b) || !(wt.c || wt.d))) return;
            if (!B.on) return walk(this, renderer);
            if (B.depth !== 0) { B.depth++; try { walk(this, renderer); } finally { B.depth--; } return; }
            B.depth = 1;
            B.real = null;
            tileCtxDirty = true;
            try { walk(this, renderer); flush(); }
            finally { B.depth = 0; B.paused = 0; B.n = 0; B.used = false; B.real = null; }
        };
        var walk = function(self, renderer) {
            var on = B.on;
            if (self._mask) { if (on) flush(); renderer.maskManager.pushMask(self._mask); }
            if (on) drawOwn(self, renderer); else self._renderCanvas(renderer);
            var chs = self.children;
            // Its particles still wait for their places.
            if (swarmOn && self.constructor === PIXI.Container && self.__hrpgLate === true) {
                if (on && drawSwarm(self, renderer)) return;
                if (!on) placeSwarm(self);
            }
            for (var i = 0, j = chs.length; i < j; ++i) {
                var c = chs[i];
                if (c.renderCanvas !== renderCanvas) {
                    if (c.renderCanvas !== tileCompRC) tileCtxDirty = true;
                    // Our own overrides that flush before using the context
                    // (canvas_filters.js) keep batching in their subtree.
                    if (on && !c.renderCanvas.__hrpgBatchSafe) { flush(); B.paused++; try { c.renderCanvas(renderer); } finally { B.paused--; } }
                    else c.renderCanvas(renderer);
                    continue;
                }
                tileCtxDirty = true;
                if (!c.visible || c.worldAlpha <= 0 || !c.renderable) continue;
                if (c.children.length !== 0 || c._mask) { c.renderCanvas(renderer); continue; }
                var crc = c._renderCanvas;
                if (crc === mvSpriteRC) {
                    if (c._bitmap && c._bitmap === emptyBmCache && c._frame && !(c._frame.width > 0 && c._frame.height > 0)) continue;
                    var ctr = c.transform, cwt = ctr ? ctr.worldTransform : c.worldTransform;
                    if (cwt && (!(cwt.a || cwt.b) || !(cwt.c || cwt.d))) continue;
                    drawMV(c, renderer);
                } else {
                    var ctr2 = c.transform, cwt2 = ctr2 ? ctr2.worldTransform : c.worldTransform;
                    if (cwt2 && (!(cwt2.a || cwt2.b) || !(cwt2.c || cwt2.d))) continue;
                    if (on) drawOwn(c, renderer);
                    else crc.call(c, renderer);
                }
            }
            if (self._mask) { if (on) flush(); renderer.maskManager.popMask(renderer); }
        };
        C.renderCanvas = renderCanvas;
        swarmRC = renderCanvas;
        stats.renderCanvas = true;
        stats.mvSprite = !!mvSpriteRC;
        // MV's ShaderTilemap (and YED_Tiled's TiledTilemap built on it) has
        // its own renderCanvas: set the tile animation offsets, then the
        // Container walk. Neither step touches the context, so its children
        // (every character sprite on the map) stay in the batch with
        // off-screen culling instead of one direct draw per sprite.
        stats.tilemapBatch = 'off';
        if (typeof ShaderTilemap === 'function' && ShaderTilemap.prototype &&
            norm(ShaderTilemap.prototype.renderCanvas) === 'function(renderer){this._hackRenderer(renderer);PIXI.Container.prototype.renderCanvas.call(this,renderer);}') {
            var stmHack = 'function(renderer){varaf=this.animationFrame%4;if(af==3)af=1;renderer.plugins.tilemap.tileAnim[0]=af*this._tileWidth;renderer.plugins.tilemap.tileAnim[1]=(this.animationFrame%3)*this._tileHeight;returnrenderer;}';
            var knownHack = typeof WeakMap === 'function' ? new WeakMap() : null;
            var hackOk = function(f) {
                if (typeof f !== 'function' || !knownHack) return false;
                var k = knownHack.get(f);
                if (k === undefined) {
                    var src = norm(f);
                    k = src === stmHack || src === 'function_hackRenderer(renderer){returnrenderer;}' || src === 'function(renderer){returnrenderer;}';
                    knownHack.set(f, k);
                }
                return k;
            };
            var stockStmRC = ShaderTilemap.prototype.renderCanvas;
            var stmRC = function(renderer) {
                if (window.__hrpgNoTilemapBatch || !hackOk(this._hackRenderer) || PIXI.Container.prototype.renderCanvas !== renderCanvas || B.paused !== 0) {
                    if (B.on && B.depth !== 0) { flush(); B.paused++; try { return stockStmRC.call(this, renderer); } finally { B.paused--; } }
                    return stockStmRC.call(this, renderer);
                }
                this._hackRenderer(renderer);
                renderCanvas.call(this, renderer);
            };
            stmRC.__hrpgBatchSafe = true;
            ShaderTilemap.prototype.renderCanvas = stmRC;
            stats.tilemapBatch = 'on';
        }
    }

    var isUt7 = utSrc.indexOf('updateTransform(){this.sortableChildren&&this.sortDirty&&this.sortChildren(),this._boundsID++,this.transform.updateTransform(this.parent.transform),this.worldAlpha=this.alpha*this.parent.worldAlpha;for(') === 0 &&
                utSrc.indexOf('.visible&&') !== -1 && utSrc.indexOf('.updateTransform();}}') !== -1;
    if (utSrc === UT4 || utSrc === UT5 || isUt7) {
        var v5 = utSrc === UT5 || isUt7;
        var tsProto = (!v5 && PIXI.TransformStatic) ? PIXI.TransformStatic.prototype
                    : (v5 && PIXI.Transform ? PIXI.Transform.prototype : null);
        var tsUtSrc = tsProto && tsProto.updateTransform ? norm(tsProto.updateTransform) : '';
        // Both PIXI 4.0 and 4.5 use the same Container loop. Identify
        // the matrix layout once from the transform method itself.
        var separateSkew = !v5 && tsUtSrc.indexOf('this._nsx*') !== -1 &&
            tsUtSrc.indexOf('this._cr*') !== -1 && tsUtSrc.indexOf('this._sr*') !== -1;
        var tsStockUT = tsUtSrc && (v5 || separateSkew || tsUtSrc.indexOf('this._sx*') !== -1) &&
            tsUtSrc.indexOf('this._localID!==this._currentLocalID') !== -1 &&
            tsUtSrc.indexOf('this._parentID!==parentTransform._worldID') !== -1
            ? tsProto.updateTransform : null;
        var useNativeUT = typeof window.__hrpgPixiUpdateTransform === 'function' && !!window.__hrpgNativeRender;
        // YEP_CoreEngine wraps Sprite.updateTransform: the stock Container
        // transform, then floor of the world x/y. A leaf sprite with that
        // wrapper gets the same work inline, floor included.
        var yepUT = null, yepInner = null;
        if (typeof Sprite === 'function' && Sprite.prototype && typeof Yanfly === 'object' && Yanfly && Yanfly.Core &&
            typeof Yanfly.Core.Sprite_updateTransform === 'function' &&
            norm(Sprite.prototype.updateTransform) === 'function(){Yanfly.Core.Sprite_updateTransform.call(this);this.worldTransform.tx=Math.floor(this.worldTransform.tx);this.worldTransform.ty=Math.floor(this.worldTransform.ty);}' &&
            norm(Yanfly.Core.Sprite_updateTransform) === utSrc && !window.__hrpgNoYepTransform) {
            yepUT = Sprite.prototype.updateTransform;
            yepInner = Yanfly.Core.Sprite_updateTransform;
            stats.yepTransform = true;
        }
        // The background and the eight frame pieces of a window sit in a container
        // of their own. A window with opacity 0 (gauges, names, battle logs) and a
        // closed one show none of them, so only the container itself is kept up to
        // date. Its children catch up as soon as it can be seen: their transforms
        // compare the parent's world ID. The container's worldAlpha of 0 keeps the
        // renderer away from them until then.
        // Off, at any time: window.__hrpgNoFrameSkip = true.
        var frameSkip = typeof Window === 'function' && !!Window.prototype &&
            typeof Window.prototype._createAllParts === 'function';
        function filtered(c) {
            var f = c._filters === undefined ? c.filters : c._filters;
            return !!f && f.length !== 0;
        }
        function stockNode(c) {
            return (c.updateTransform === updateTransform ||
                yepUT !== null && c.updateTransform === yepUT && Yanfly.Core.Sprite_updateTransform === yepInner) &&
                !c._mask && !filtered(c) && !c.filterArea && !c.cacheAsBitmap;
        }
        function unseenFrame(w, c) {
            var mv = c === w._windowSpriteContainer;
            if (!mv && c !== w._container || !(w instanceof Window) || !stockNode(c)) return false;
            var back = mv ? w._windowBackSprite : w._backSprite, frame = mv ? w._windowFrameSprite : w._frameSprite;
            var ch = c.children, i, p;
            for (i = 0; i < ch.length; i++) {
                p = ch[i];
                if (p !== back && p !== frame || !stockNode(p)) return false;
            }
            // The pieces are made with the window. A list of another length is looked at again.
            for (i = 0; i < ch.length; i++) {
                p = ch[i];
                if (p.children.length === p._hrpgPieces) continue;
                for (var k = 0; k < p.children.length; k++) {
                    var q = p.children[k];
                    if (q.children.length || !(stockNode(q) || plainTiles(q))) return false;
                }
                p._hrpgPieces = p.children.length;
            }
            return true;
        }
        // MZ paints the background with a TilingSprite: only the transform, then a texture update for drawing.
        function plainTiles(q) {
            return typeof TilingSprite === 'function' && q.constructor === TilingSprite && !q._mask && !filtered(q);
        }
        // Gauges, name tags and HUD parts are placed in steps on every frame
        // (this.x = a; this.x -= b;). They end where they were, but each step
        // marks the transform as changed, and the window with all its children is
        // worked out again. The same local matrix as before keeps the old results.
        // Off, at any time: window.__hrpgNoTransformSettle = true.
        function settle(t) {
            var l = t.localTransform, sx = t.scale._x, sy = t.scale._y, px = t.pivot._x, py = t.pivot._y, a, b, c, d;
            if (!separateSkew) {
                a = t._cx * sx; b = t._sx * sx; c = t._cy * sy; d = t._sy * sy;
            } else {
                var cr = t._cr, sr = t._sr, la = cr * sx, lb = sr * sx, lc = -sr * sy, ld = cr * sy;
                a = t._cy * la + t._sy * lc; b = t._cy * lb + t._sy * ld;
                c = t._nsx * la + t._cx * lc; d = t._nsx * lb + t._cx * ld;
            }
            if (l.a === a && l.b === b && l.c === c && l.d === d &&
                l.tx === t.position._x - (px * a + py * c) && l.ty === t.position._y - (px * b + py * d)) t._currentLocalID = t._localID;
        }
        var updateTransform = function() {
            if (useNativeUT && !window.__hrpgNoNativeRender) {
                if (!emptyBmCache && typeof ImageManager === 'function' &&
                    ImageManager._imageCache && ImageManager._imageCache.get) {
                    emptyBmCache = ImageManager._imageCache.get('empty') || null;
                }
                window.__hrpgPixiUpdateTransform(this, updateTransform, separateSkew ? null : tsStockUT,
                                                 mvSpriteRC, pixiSpriteRC, emptyBmCache, v5);
                return;
            }
            if (v5 && this.sortableChildren && this.sortDirty) this.sortChildren();
            this._boundsID++;
            var pTr = this.transform;
            // Not for YEP's sprites: their world position is rounded after the children used it.
            if (pTr._localID !== pTr._currentLocalID && tsStockUT && pTr.updateTransform === tsStockUT &&
                (yepUT === null || this.updateTransform !== yepUT) && !window.__hrpgNoTransformSettle) settle(pTr);
            pTr.updateTransform(this.parent.transform);
            var pwa = this.alpha * this.parent.worldAlpha;
            if (this.worldAlpha !== pwa) this.worldAlpha = pwa;
            var chs = this.children;
            if (swarmOn && chs.length >= 4 && this.constructor === PIXI.Container) {
                if (drawing !== 0 && isSwarm(this)) { this.__hrpgLate = true; return; }
                if (this.__hrpgLate === true) this.__hrpgLate = false;
            }
            var pWid = pTr._worldID;
            var pt = pTr.worldTransform;
            var pta = pt.a, ptb = pt.b, ptc = pt.c, ptd = pt.d, pttx = pt.tx, ptty = pt.ty;
            var translated = pta === 1 && ptb === 0 && ptc === 0 && ptd === 1;
            var yepOk = yepUT !== null && Yanfly.Core.Sprite_updateTransform === yepInner;
            for (var i = 0, j = chs.length; i < j; ++i) {
                var c = chs[i];
                if (!c.visible) continue;
                var yep = false;
                if (c.updateTransform !== updateTransform) {
                    if (!yepOk || c.updateTransform !== yepUT) { c.updateTransform(); continue; }
                    if (c.children.length !== 0) {
                        // YEP floors this sprite's world x/y after its
                        // children used the unfloored values: same order.
                        updateTransform.call(c);
                        var ywp = c.transform ? c.transform.worldTransform : c.worldTransform;
                        ywp.tx = Math.floor(ywp.tx); ywp.ty = Math.floor(ywp.ty);
                        continue;
                    }
                    yep = true;
                } else if (c.children.length !== 0) {
                    if (frameSkip && drawing !== 0 && !window.__hrpgNoFrameSkip && (c.alpha === 0 || c.transform.scale && c.transform.scale._y === 0) && unseenFrame(this, c)) {
                        c._boundsID++;
                        c.worldAlpha = 0;
                        c.transform.updateTransform(pTr);
                        continue;
                    }
                    c.updateTransform();
                    continue;
                }
                if (v5 && c.sortableChildren && c.sortDirty) c.sortChildren();
                c._boundsID++;
                var cwa = c.alpha * this.worldAlpha;
                if (c.worldAlpha !== cwa) c.worldAlpha = cwa;
                // A clean TransformStatic would do nothing. Check the IDs
                // before invoking MV's bitmap dimensions (native accessors).
                var ct = c.transform;
                var stock = tsStockUT && ct.updateTransform === tsStockUT;
                if (stock && ct._parentID === pWid && ct._localID === ct._currentLocalID) {
                    if (yep) { var ywt0 = ct.worldTransform; ywt0.tx = Math.floor(ywt0.tx); ywt0.ty = Math.floor(ywt0.ty); }
                    continue;
                }
                if (c._renderCanvas === mvSpriteRC || (c._renderCanvas === pixiSpriteRC && c._frame !== undefined)) {
                    var fr = c._frame;
                    if ((!fr || !(fr.width > 1 && fr.height > 1)) && isEmptyBitmap(c._bitmap)) {
                        if (yep) { var ywt1 = ct.worldTransform; ywt1.tx = Math.floor(ywt1.tx); ywt1.ty = Math.floor(ywt1.ty); }
                        continue;
                    }
                }
                if (stock) {
                    var lt = ct.localTransform;
                    if (ct._localID !== ct._currentLocalID) {
                        var sx = ct.scale._x, sy = ct.scale._y;
                        if (!separateSkew) {
                            // Later PIXI 4 and PIXI 5 fold rotation and skew into _cx/_sx/_cy/_sy
                            // (updateSkew), so the local matrix is just those times
                            // the scale.
                            lt.a = ct._cx * sx;
                            lt.b = ct._sx * sx;
                            lt.c = ct._cy * sy;
                            lt.d = ct._sy * sy;
                        } else {
                            // Early PIXI 4 TransformStatic keeps rotation (_cr/_sr) and
                            // skew (_cy/_sy/_nsx/_cx) separate. It has no _sx, so
                            // the Pixi 5 formula above writes NaN into b and the
                            // translation and the sprite vanishes.
                            var cr = ct._cr, sr = ct._sr;
                            var la = cr * sx, lb = sr * sx, lc = -sr * sy, ld = cr * sy;
                            lt.a = ct._cy * la + ct._sy * lc;
                            lt.b = ct._cy * lb + ct._sy * ld;
                            lt.c = ct._nsx * la + ct._cx * lc;
                            lt.d = ct._nsx * lb + ct._cx * ld;
                        }
                        lt.tx = ct.position._x - (ct.pivot._x * lt.a + ct.pivot._y * lt.c);
                        lt.ty = ct.position._y - (ct.pivot._x * lt.b + ct.pivot._y * lt.d);
                        ct._currentLocalID = ct._localID;
                        ct._parentID = -1;
                    }
                    if (ct._parentID !== pWid) {
                        var wt = ct.worldTransform;
                        if (translated) {
                            wt.a = lt.a; wt.b = lt.b;
                            wt.c = lt.c; wt.d = lt.d;
                            wt.tx = lt.tx + pttx;
                            wt.ty = lt.ty + ptty;
                        } else {
                            wt.a = lt.a * pta + lt.b * ptc;
                            wt.b = lt.a * ptb + lt.b * ptd;
                            wt.c = lt.c * pta + lt.d * ptc;
                            wt.d = lt.c * ptb + lt.d * ptd;
                            wt.tx = lt.tx * pta + lt.ty * ptc + pttx;
                            wt.ty = lt.tx * ptb + lt.ty * ptd + ptty;
                        }
                        ct._parentID = pWid;
                        ct._worldID++;
                    }
                } else {
                    ct.updateTransform(pTr);
                }
                if (yep) { var ywt = ct.worldTransform; ywt.tx = Math.floor(ywt.tx); ywt.ty = Math.floor(ywt.ty); }
            }
        };
        C.updateTransform = updateTransform;
        swarmUT = updateTransform;
        swarmTS = separateSkew ? null : tsStockUT;
        stats.updateTransform = true;
        stats.frameSkip = frameSkip;
        // Closed MV windows (openness === 0) stay visible=true in WindowLayer
        // so every drawn frame runs _updateCursor/_updateArrows/_updatePauseSign/
        // _updateContents and walks all 6 internal child sprites (~0.2 ms each,
        // ~2 ms/draw for 10 idle map windows in OMORI). When a stock Window is
        // completely closed with all 5 sub-sprites already hidden, zero frame
        // scale.y, and no extra plugin children, update only the window's own
        // transform and worldAlpha.
        if (!v5 && typeof Window === 'function' && Window.prototype && !window.__hrpgNoClosedWinUT &&
            norm(Window.prototype.updateTransform) === 'function(){this._updateCursor();this._updateArrows();this._updatePauseSign();this._updateContents();PIXI.Container.prototype.updateTransform.call(this);}' &&
            norm(Window.prototype.isOpen) === 'function(){returnthis._openness>=255;}') {
            var WP = Window.prototype;
            var origWinUT = WP.updateTransform;
            var stWinCur = WP._updateCursor, stWinArr = WP._updateArrows,
                stWinPause = WP._updatePauseSign, stWinCont = WP._updateContents,
                stWinIsOpen = WP.isOpen;
            WP.updateTransform = function() {
                if (!window.__hrpgNoClosedWinUT && this._openness <= 0 && this.children.length === 6 &&
                    this._updateCursor === stWinCur && this._updateArrows === stWinArr &&
                    this._updatePauseSign === stWinPause && this._updateContents === stWinCont &&
                    this.isOpen === stWinIsOpen &&
                    this._windowSpriteContainer && this._windowSpriteContainer.scale &&
                    this._windowSpriteContainer.scale._y === 0 &&
                    this._windowCursorSprite && !this._windowCursorSprite.visible &&
                    this._windowContentsSprite && !this._windowContentsSprite.visible &&
                    this._downArrowSprite && !this._downArrowSprite.visible &&
                    this._upArrowSprite && !this._upArrowSprite.visible &&
                    this._windowPauseSignSprite && !this._windowPauseSignSprite.visible) {
                    this._boundsID++;
                    var par = this.parent;
                    if (par) {
                        var pt = par.transform, ct = this.transform;
                        if (ct && pt && (ct._parentID !== pt._worldID || ct._localID !== ct._currentLocalID)) {
                            ct.updateTransform(pt);
                        }
                        this.worldAlpha = this.alpha * par.worldAlpha;
                    }
                    return;
                }
                return origWinUT.call(this);
            };
            stats.closedWinUT = true;
        }
        // Closed MZ windows (openness === 0) stay visible=true in WindowLayer
        // and run 7 _update* methods, walk ~22 child sprites, and call
        // _updateFilterArea every frame even though every sub-part is hidden.
        // Off switch: ux0:/data/runtime_no_mz_win_ut.flag (__hrpgFlags.noMzWinUt).
        if (v5 && typeof Window === 'function' && Window.prototype &&
            !window.__hrpgNoClosedWinUT && !(window.__hrpgFlags && window.__hrpgFlags.noMzWinUt) &&
            norm(Window.prototype.updateTransform) === 'function(){this._updateClientArea();this._updateFrame();this._updateContentsBack();this._updateCursor();this._updateContents();this._updateArrows();this._updatePauseSign();PIXI.Container.prototype.updateTransform.call(this);this._updateFilterArea();}' &&
            norm(Window.prototype.isOpen) === 'function(){returnthis._openness>=255;}') {
            var MZWP = Window.prototype;
            var origMzWinUT = MZWP.updateTransform;
            var stMzCa = MZWP._updateClientArea, stMzFr = MZWP._updateFrame,
                stMzCb = MZWP._updateContentsBack, stMzCur = MZWP._updateCursor,
                stMzCt = MZWP._updateContents, stMzArr = MZWP._updateArrows,
                stMzPs = MZWP._updatePauseSign, stMzIsOpen = MZWP.isOpen;
            MZWP.updateTransform = function() {
                if (!window.__hrpgNoClosedWinUT && !(window.__hrpgFlags && window.__hrpgFlags.noMzWinUt) &&
                    this._openness <= 0 && this.children.length === 5 &&
                    this._updateClientArea === stMzCa && this._updateFrame === stMzFr &&
                    this._updateContentsBack === stMzCb && this._updateCursor === stMzCur &&
                    this._updateContents === stMzCt && this._updateArrows === stMzArr &&
                    this._updatePauseSign === stMzPs && this.isOpen === stMzIsOpen &&
                    this._container && this._container.scale && this._container.scale._y === 0 &&
                    this._clientArea && !this._clientArea.visible &&
                    this._downArrowSprite && !this._downArrowSprite.visible &&
                    this._upArrowSprite && !this._upArrowSprite.visible &&
                    this._pauseSignSprite && !this._pauseSignSprite.visible &&
                    (!this.pause || this._pauseSignSprite.alpha === 0)) {
                    this._boundsID++;
                    var par = this.parent;
                    if (par) {
                        var pt = par.transform, ct = this.transform;
                        if (ct && pt && (ct._parentID !== pt._worldID || ct._localID !== ct._currentLocalID)) {
                            ct.updateTransform(pt);
                        }
                        var mwa = this.alpha * par.worldAlpha;
                        if (this.worldAlpha !== mwa) this.worldAlpha = mwa;
                    }
                    return;
                }
                return origMzWinUT.call(this);
            };
            stats.closedWinUT = true;
        }
    }
    // ---- Off-screen character sprites ------------------------------------
    // Sprite_Character.update re-reads the character's image, frame, opacity,
    // blend and bush depth every tick. For an event well outside the screen
    // none of that is visible, so only the parts that keep game state or the
    // sprite's place right run: the base update (children, visibility,
    // animation list) and the position. As soon as the sprite is within the
    // margin of the screen (or its image changes, or it has an animation,
    // balloon or child sprites) the full stock update runs again, before it
    // can be drawn on screen.
    function installOffscreenSkip() {
        if (typeof Sprite_Character !== 'function' || typeof Graphics === 'undefined') return false;
        var SC = Sprite_Character.prototype, mz = !SC.updateAnimation;
        var want = mz ? {
            update: 'function(){Sprite.prototype.update.call(this);this.updateBitmap();this.updateFrame();this.updatePosition();this.updateOther();this.updateVisibility();}'
        } : {
            update: 'function(){Sprite_Base.prototype.update.call(this);this.updateBitmap();this.updateFrame();this.updatePosition();this.updateAnimation();this.updateBalloon();this.updateOther();}',
            updateAnimation: 'function(){this.setupAnimation();if(!this.isAnimationPlaying()){this._character.endAnimation();}if(!this.isBalloonPlaying()){this._character.endBalloon();}}',
            updateBalloon: 'function(){this.setupBalloon();if(this._balloonSprite){this._balloonSprite.x=this.x;this._balloonSprite.y=this.y-this.height;if(!this._balloonSprite.isPlaying()){this.endBalloon();}}}'
        };
        var stockUb = 'function(){if(this.isImageChanged()){this._tilesetId=$gameMap.tilesetId();this._tileId=this._character.tileId();this._characterName=this._character.characterName();this._characterIndex=this._character.characterIndex();if(this._tileId>0){this.setTileBitmap();}else{this.setCharacterBitmap();}}}';
        var grbUb = 'function(){Sprite_Character_updateBitmap.call(this);if(this.bitmap){this.bitmap.smooth=false;}}';
        var ubNorm = norm(SC.updateBitmap);
        if (ubNorm !== stockUb && ubNorm !== grbUb) { stats.offscreenRefused = 'updateBitmap'; return false; }
        var stockIic = 'function(){return(this._tilesetId!==$gameMap.tilesetId()||this._tileId!==this._character.tileId()||this._characterName!==this._character.characterName()||this._characterIndex!==this._character.characterIndex());}';
        var veDiagIic = 'function(){return(this._isDiagonal!==this._character.isDiagonal()||VictorEngine.DiagonalMovement.isImageChanged.call(this));}';
        var iicNorm = norm(SC.isImageChanged);
        var hasVeDiag = iicNorm === veDiagIic && typeof VictorEngine === 'object' && VictorEngine &&
            VictorEngine.DiagonalMovement && typeof VictorEngine.DiagonalMovement.isImageChanged === 'function' &&
            norm(VictorEngine.DiagonalMovement.isImageChanged) === stockIic;
        if (iicNorm !== stockIic && !hasVeDiag) { stats.offscreenRefused = 'isImageChanged'; return false; }
        // VE Diagonal Movement tracks _isDiagonal when setting a character
        // sheet, but never when setting a tile. Its comparison can stay true
        // forever for a tile even though MV would reassign the same bitmap.
        var veTile = hasVeDiag && !mz && ubNorm === stockUb &&
            norm(SC.setTileBitmap) === 'function(){this.bitmap=this.tilesetBitmap(this._tileId);}' &&
            norm(SC.tilesetBitmap) === 'function(tileId){vartileset=$gameMap.tileset();varsetNumber=5+Math.floor(tileId/256);returnImageManager.loadTileset(tileset.tilesetNames[setNumber]);}';
        var setTile = SC.setTileBitmap, getTile = SC.tilesetBitmap;
        var imageChanged = hasVeDiag && VictorEngine.DiagonalMovement.isImageChanged;
        // VE can ask for the same tile sheet for every tile every frame.
        // Cache the key, never the bitmap. Each hit still goes through the
        // current image cache to renew its age and respect eviction.
        var manager = veTile && typeof ImageManager !== 'undefined' && ImageManager;
        var loadTile = manager && manager.loadTileset;
        var loadBm = manager && manager.loadBitmap;
        var loadNormal = manager && manager.loadNormalBitmap;
        var makeKey = manager && manager._generateCacheKey;
        var cacheGet = manager && manager._imageCache && manager._imageCache.get;
        var stockLookup = manager &&
            norm(loadTile) === "function(filename,hue){returnthis.loadBitmap('img/tilesets/',filename,hue,false);}" &&
            norm(loadBm && loadBm.__hrpgOrig || loadBm) === "function(folder,filename,hue,smooth){if(filename){varpath=folder+encodeURIComponent(filename)+'.png';varbitmap=this.loadNormalBitmap(path,hue||0);bitmap.smooth=smooth;returnbitmap;}else{returnthis.loadEmptyBitmap();}}" &&
            norm(loadNormal && loadNormal.__hrpgOrig || loadNormal) === "function(path,hue){varkey=this._generateCacheKey(path,hue);varbitmap=this._imageCache.get(key);if(!bitmap){bitmap=Bitmap.load(path);bitmap.addLoadListener(function(){bitmap.rotateHue(hue);});this._imageCache.add(key,bitmap);}elseif(!bitmap.isReady()){bitmap.decode();}returnbitmap;}" &&
            norm(makeKey) === "function(path,hue){returnpath+':'+hue;}" &&
            norm(cacheGet) === "function(key){if(this._items[key]){varitem=this._items[key];item.touch=Date.now();returnitem.bitmap;}returnnull;}";
        var tileName = null, tileKey;
        function currentTile(s, gm, bm) {
            if (stockLookup && ImageManager === manager && manager.loadTileset === loadTile &&
                manager.loadBitmap === loadBm && manager.loadNormalBitmap === loadNormal &&
                manager._generateCacheKey === makeKey && manager._imageCache && manager._imageCache.get === cacheGet) {
                var name = gm.tileset().tilesetNames[5 + Math.floor(s._tileId / 256)];
                if (name && typeof name === 'string') {
                    if (name !== tileName) {
                        tileKey = makeKey.call(manager, 'img/tilesets/' + encodeURIComponent(name) + '.png', 0);
                        tileName = name;
                    }
                    var hit = manager._imageCache.get(tileKey);
                    if (hit === bm && hit.isReady()) {
                        hit.smooth = false;
                        return true;
                    }
                    return false; // stock update handles eviction, loading and replacements
                }
            }
            return s.tilesetBitmap(s._tileId) === bm;
        }
        want.updateFrame = 'function(){if(this._tileId>0){this.updateTileFrame();}else{this.updateCharacterFrame();}}';
        want.updateOther = 'function(){this.opacity=this._character.opacity();this.blendMode=this._character.blendMode();this._bushDepth=this._character.bushDepth();}';
        want.updatePosition = 'function(){this.x=this._character.screenX();this.y=this._character.screenY();this.z=this._character.screenZ();}';
        for (var k in want) if (norm(SC[k]) !== want[k]) { stats.offscreenRefused = k; return false; }
        var stock = SC.update;
        var skipped = stats.offscreenSkipped = { n: 0 };
        var full = stats.offscreenFull = { n: 0, empty: 0 };
        // Monomorphic per-Sprite_Character cache object so we never flip
        // this._hrpgPos between {} and null or add ad-hoc properties after
        // construction (which caused V8 Maglev eager deopts & 38ms recompiles).
        function makeScCache() {
            return {
                valid: 0, ch: null, rx: 0, ry: 0, io: false, jp: 0, jc: 0, pt: 0,
                gm: null, dx: 0, dy: 0, dm: null, st: 0, mw: 0, mh: 0,
                gw: 0, gh: 0, ts: 0, fw: 0, fh: 0, x: 0, y: 0, z: 0,
                frmBm: null, frmPat: -1, frmDir: -1, frmIdx: -1
            };
        }
        function fullUpdate(s) {
            full.n++;
            if (!s._characterName && !s._tileId) full.empty++;
            var r = stock.call(s);
            var st = s._hrpgPos;
            if (!st) st = s._hrpgPos = makeScCache();
            if (!s._tileId && s._bitmap &&
                (s._bitmap._loadingState === 'loaded' || s._bitmap._loadingState === 'none' || s._bitmap.isReady()) &&
                s._bushDepth === 0 && !s._upperBody && s._character) {
                var fch = s._character;
                st.frmBm = s._bitmap;
                st.frmPat = fch._pattern < 3 ? fch._pattern : 1;
                st.frmDir = fch._direction;
                st.frmIdx = fch._characterIndex;
            } else {
                st.frmBm = null;
            }
            return r;
        }
        // Recheck at call time: a plugin loaded later may replace a step.
        // Unrolled monomorphic checks avoid megamorphic keyed lookups per character.
        var st_ub = SC.updateBitmap, st_uf = SC.updateFrame, st_uo = SC.updateOther,
            st_up = SC.updatePosition, st_iic = SC.isImageChanged,
            st_ua = mz ? null : SC.updateAnimation, st_ubal = mz ? null : SC.updateBalloon;
        function stepsStock(s) {
            var ub = s.updateBitmap;
            return (ub === st_ub || !!(ub && ub.__hrpgSwapHold)) && s.updateFrame === st_uf &&
                s.updateOther === st_uo && s.updatePosition === st_up &&
                s.isImageChanged === st_iic &&
                (mz || (s.updateAnimation === st_ua && s.updateBalloon === st_ubal));
        }
        // Position reuse for sprites that stay off screen: screenX/Y/Z
        // depend only on the character's real position, jump state, object
        // flag and priority, the map's scroll position, size and loop type,
        // and the screen size. When all of those, the sprite's frame size
        // (it sets the margin) and the sprite's own x/y/z are as they were
        // last tick, stock would compute the same place and decide the same
        // off-screen result again, so that work is skipped.
        var posOn = false, screenZStock = false, pos = stats.offscreenPos = { hits: 0, sets: 0 };
        var CB = typeof Game_CharacterBase === 'function' ? Game_CharacterBase.prototype : null;
        var GMp = typeof Game_Map === 'function' ? Game_Map.prototype : null;
        var chFns = ['screenX', 'screenY', 'scrolledX', 'scrolledY', 'shiftY', 'jumpHeight', 'isObjectCharacter'];
        var mapFns = ['adjustX', 'adjustY', 'displayX', 'displayY', 'isLoopHorizontal', 'isLoopVertical', 'screenTileX', 'screenTileY', 'tileWidth', 'tileHeight', 'width', 'height'];
        function normLet(f) {
            return String(f).replace(/\/\/[^\n]*/g, '').replace(/\/\*[\s\S]*?\*\//g, '').replace(/\b(?:const|let)\b/g, 'var').replace(/\s+/g, '');
        }
        function matchOne(s, want) {
            if (typeof want === 'string') return s === want;
            for (var i = 0; i < want.length; i++) if (s === want[i]) return true;
            return false;
        }
        if (CB && GMp && !window.__hrpgNoPosReuse) {
            screenZStock = matchOne(normLet(CB.screenZ), 'function(){returnthis._priorityType*2+1;}');
            var posWant = {
                screenX: mz ? 'function(){vartw=$gameMap.tileWidth();returnMath.floor(this.scrolledX()*tw+tw/2);}'
                            : 'function(){vartw=$gameMap.tileWidth();returnMath.round(this.scrolledX()*tw+tw/2);}',
                screenY: mz ? 'function(){varth=$gameMap.tileHeight();returnMath.floor(this.scrolledY()*th+th-this.shiftY()-this.jumpHeight());}'
                            : 'function(){varth=$gameMap.tileHeight();returnMath.round(this.scrolledY()*th+th-this.shiftY()-this.jumpHeight());}',
                scrolledX: 'function(){return$gameMap.adjustX(this._realX);}',
                scrolledY: 'function(){return$gameMap.adjustY(this._realY);}',
                shiftY: 'function(){returnthis.isObjectCharacter()?0:6;}',
                jumpHeight: [
                    'function(){return(this._jumpPeak*this._jumpPeak-Math.pow(Math.abs(this._jumpCount-this._jumpPeak),2))/2;}',
                    'function(){return((this._jumpPeak*this._jumpPeak-Math.pow(Math.abs(this._jumpCount-this._jumpPeak),2))/2);}'
                ],
                isObjectCharacter: 'function(){returnthis._isObjectCharacter;}'
            };
            var mapWant = {
                adjustX: [
                    'function(x){if(this.isLoopHorizontal()&&x<this._displayX-(this.width()-this.screenTileX())/2){returnx-this._displayX+$dataMap.width;}else{returnx-this._displayX;}}',
                    'function(x){if(this.isLoopHorizontal()&&x<this.displayX()-(this.width()-this.screenTileX())/2){returnx-this.displayX()+$dataMap.width;}else{returnx-this.displayX();}}'
                ],
                adjustY: [
                    'function(y){if(this.isLoopVertical()&&y<this._displayY-(this.height()-this.screenTileY())/2){returny-this._displayY+$dataMap.height;}else{returny-this._displayY;}}',
                    'function(y){if(this.isLoopVertical()&&y<this.displayY()-(this.height()-this.screenTileY())/2){returny-this.displayY()+$dataMap.height;}else{returny-this.displayY();}}'
                ],
                displayX: [
                    'function(){returnthis._displayX;}',
                    'function(){returnparseFloat(Math.floor(this._displayX*this.tileWidth()))/this.tileWidth();}'
                ],
                displayY: [
                    'function(){returnthis._displayY;}',
                    'function(){returnparseFloat(Math.floor(this._displayY*this.tileHeight()))/this.tileHeight();}'
                ],
                isLoopHorizontal: 'function(){return$dataMap.scrollType===2||$dataMap.scrollType===3;}',
                isLoopVertical: 'function(){return$dataMap.scrollType===1||$dataMap.scrollType===3;}',
                screenTileX: [
                    'function(){returnGraphics.width/this.tileWidth();}',
                    'function(){returnMath.round((Graphics.width/this.tileWidth())*16)/16;}'
                ],
                screenTileY: [
                    'function(){returnGraphics.height/this.tileHeight();}',
                    'function(){returnMath.round((Graphics.height/this.tileHeight())*16)/16;}'
                ],
                tileWidth: [
                    'function(){return48;}',
                    'function(){if("tileSize"in$dataSystem){return$dataSystem.tileSize;}else{return48;}}'
                ],
                tileHeight: [
                    'function(){return48;}',
                    'function(){returnthis.tileWidth();}'
                ],
                width: 'function(){return$dataMap.width;}',
                height: 'function(){return$dataMap.height;}'
            };
            var badPos = [];
            for (var bi = 0; bi < chFns.length; bi++) if (!matchOne(normLet(CB[chFns[bi]]), posWant[chFns[bi]])) badPos.push('ch.' + chFns[bi]);
            for (bi = 0; bi < mapFns.length; bi++) if (!matchOne(normLet(GMp[mapFns[bi]]), mapWant[mapFns[bi]])) badPos.push('gm.' + mapFns[bi]);
            posOn = badPos.length === 0;
            if (!posOn) stats.offscreenPosRefused = badPos.join(',');
        }
        var c_sx = CB && CB.screenX, c_sy = CB && CB.screenY, c_sz = CB && CB.screenZ,
            c_scx = CB && CB.scrolledX, c_scy = CB && CB.scrolledY, c_shy = CB && CB.shiftY,
            c_jh = CB && CB.jumpHeight, c_ioc = CB && CB.isObjectCharacter;
        var m_ax = GMp && GMp.adjustX, m_ay = GMp && GMp.adjustY,
            m_dx = GMp && GMp.displayX, m_dy = GMp && GMp.displayY,
            m_lh = GMp && GMp.isLoopHorizontal, m_lv = GMp && GMp.isLoopVertical,
            m_stx = GMp && GMp.screenTileX, m_sty = GMp && GMp.screenTileY,
            m_tw = GMp && GMp.tileWidth, m_th = GMp && GMp.tileHeight,
            m_w = GMp && GMp.width, m_h = GMp && GMp.height,
            m_tid = GMp && GMp.tilesetId;
        var gmCacheFrame = -1, gmCacheObj = null, gmCachePosOk = false, gmCacheTidOk = false, gmCacheTileSize = undefined;
        var scProtoOk = false, geProtoOk = false, geZStock = false, sbProtoOk = false;
        var GEp = typeof Game_Event === 'function' ? Game_Event.prototype : null;
        function refreshGmCache(gm) {
            var fc = Graphics.frameCount;
            if (gmCacheFrame === fc && gmCacheObj === gm) return;
            gmCacheFrame = fc;
            gmCacheObj = gm;
            gmCachePosOk = gm.adjustX === m_ax && gm.adjustY === m_ay &&
                gm.displayX === m_dx && gm.displayY === m_dy &&
                gm.isLoopHorizontal === m_lh && gm.isLoopVertical === m_lv &&
                gm.screenTileX === m_stx && gm.screenTileY === m_sty &&
                gm.tileWidth === m_tw && gm.tileHeight === m_th &&
                gm.width === m_w && gm.height === m_h;
            gmCacheTidOk = gm.tilesetId === m_tid;
            gmCacheTileSize = typeof $dataSystem === 'object' && $dataSystem ? $dataSystem.tileSize : undefined;
            var scUb = SC.updateBitmap;
            scProtoOk = (scUb === st_ub || !!(scUb && scUb.__hrpgSwapHold)) && SC.updateFrame === st_uf &&
                SC.updateOther === st_uo && SC.updatePosition === st_up &&
                SC.isImageChanged === st_iic &&
                (mz || (SC.updateAnimation === st_ua && SC.updateBalloon === st_ubal));
            sbProtoOk = sbVisStock && stockOtherInline && SC.updateVisibility === stockScVis &&
                Sprite_Base.prototype.update === stockSbUpdate;
            geZStock = screenZStock && !!GEp && GEp.screenZ === c_sz;
            geProtoOk = !!GEp &&
                GEp.screenX === c_sx && GEp.screenY === c_sy &&
                GEp.scrolledX === c_scx && GEp.scrolledY === c_scy && GEp.shiftY === c_shy &&
                GEp.jumpHeight === c_jh && GEp.isObjectCharacter === c_ioc &&
                (!animIdStock || (GEp.animationId === c_aid && GEp.balloonId === c_bid)) &&
                (!imgGettersStock || (GEp.tileId === c_tid && GEp.characterName === c_cn && GEp.characterIndex === c_ci)) &&
                (!stockOtherInline || (GEp.opacity === c_op && GEp.blendMode === c_bm && GEp.bushDepth === c_bd && GEp.isTransparent === c_tr));
        }
        function fnsStock(ch, gm) {
            return gmCachePosOk &&
                ch.screenX === c_sx && ch.screenY === c_sy &&
                ch.scrolledX === c_scx && ch.scrolledY === c_scy && ch.shiftY === c_shy &&
                ch.jumpHeight === c_jh && ch.isObjectCharacter === c_ioc;
        }
        function posSame(s, ch, m, gm, dm, fr, zStock) {
            return m.valid === 1 && m.ch === ch && m.rx === ch._realX && m.ry === ch._realY && m.io === ch._isObjectCharacter &&
                m.jp === ch._jumpPeak && m.jc === ch._jumpCount && m.pt === ch._priorityType &&
                m.gm === gm && m.dx === gm._displayX && m.dy === gm._displayY &&
                m.dm === dm && m.st === dm.scrollType && m.mw === dm.width && m.mh === dm.height &&
                m.gw === Graphics.width && m.gh === Graphics.height && m.ts === (gmCacheTileSize || 0) &&
                m.fw === (fr ? fr.width : 0) && m.fh === (fr ? fr.height : 0) &&
                m.x === s.x && m.y === s.y && m.z === s.z && (zStock || ch.screenZ() === m.z);
        }
        var sbVisStock = !mz && typeof Sprite_Base === 'function' &&
            norm(Sprite_Base.prototype.update) === 'function(){Sprite.prototype.update.call(this);this.updateVisibility();this.updateAnimationSprites();}' &&
            norm(Sprite_Base.prototype.updateVisibility) === 'function(){this.visible=!this._hiding;}' &&
            norm(SC.updateVisibility) === 'function(){Sprite_Base.prototype.updateVisibility.call(this);if(this._character.isTransparent()){this.visible=false;}}';
        var stockSbUpdate = !mz && typeof Sprite_Base === 'function' ? Sprite_Base.prototype.update : null;
        var stockScVis = SC.updateVisibility;
        var stockOtherInline = CB &&
            normLet(CB.opacity) === 'function(){returnthis._opacity;}' &&
            normLet(CB.blendMode) === 'function(){returnthis._blendMode;}' &&
            normLet(CB.bushDepth) === 'function(){returnthis._bushDepth;}' &&
            normLet(CB.isTransparent) === 'function(){returnthis._transparent;}';
        var c_op = CB && CB.opacity, c_bm = CB && CB.blendMode, c_bd = CB && CB.bushDepth, c_tr = CB && CB.isTransparent;
        var animIdStock = !mz && CB &&
            normLet(CB.animationId) === 'function(){returnthis._animationId;}' &&
            normLet(CB.balloonId) === 'function(){returnthis._balloonId;}';
        var c_aid = CB && CB.animationId, c_bid = CB && CB.balloonId;
        var imgGettersStock = CB && GMp &&
            normLet(GMp.tilesetId) === 'function(){returnthis._tilesetId;}' &&
            normLet(CB.tileId) === 'function(){returnthis._tileId;}' &&
            normLet(CB.characterName) === 'function(){returnthis._characterName;}' &&
            normLet(CB.characterIndex) === 'function(){returnthis._characterIndex;}';
        var c_tid = CB && CB.tileId, c_cn = CB && CB.characterName, c_ci = CB && CB.characterIndex;
        var hasOliviaHorror = typeof Olivia === 'object' && Olivia && !!Olivia.HorrorEffects;
        // Olivia attaches a source to every character even when there is
        // nothing to synchronize. Only recognize the runtime-rewritten
        // Sprite.update, the matching sync function, and MV's child loop.
        var olivia = hasOliviaHorror && Olivia.HorrorEffects;
        var horrorUpdate = olivia && Sprite.prototype.update;
        var horrorSync = olivia && Sprite.prototype.synchronizeHorrorFiltersWithSource;
        var horrorBase = olivia && olivia.___Sprite_update___;
        var knownSync = !mz && olivia && hash(norm(horrorUpdate)) === 3036810928 &&
            hash(norm(horrorSync)) === 853441472 && hash(norm(horrorBase)) === 673510278;
        function spriteNoHorror(s) {
            if (!hasOliviaHorror) return true;
            var hf = s._horrorFilters;
            if (hf && (hf.noiseFilter || hf.glitchFilter || hf.tvFilter)) return false;
            var source = s._horrorFiltersSource;
            if (!source) return true;
            if (!knownSync || source !== s._character || s._picture ||
                Sprite.prototype.update !== horrorUpdate ||
                s.synchronizeHorrorFiltersWithSource !== horrorSync ||
                olivia.___Sprite_update___ !== horrorBase) return false;
            hf = source._horrorFilters;
            return !hf || (!hf.noiseFilter && !hf.glitchFilter && !hf.tvFilter);
        }
        var FL = window.__hrpgFlags || (window.__hrpgFlags = {});
        SC.update = function() {
            if (FL.skipScUpdate) return;
            var ch = this._character;
            if (FL.noOffscreen) return stock.call(this);
            var gm = $gameMap, dm = $dataMap;
            if (gm) refreshGmCache(gm);
            var fastSc = this.constructor === Sprite_Character && scProtoOk;
            if (!ch || this.children.length !== 0 || !(fastSc || stepsStock(this))) return fullUpdate(this);
            var fastGe = GEp && ch.constructor === Game_Event && geProtoOk;
            if (!mz) {
                if (this._balloonSprite || this._animationSprites.length !== 0 || ch._animationPlaying || ch._balloonPlaying ||
                    ((animIdStock && (fastGe || (ch.animationId === c_aid && ch.balloonId === c_bid)))
                        ? (ch._animationId > 0 || ch._balloonId > 0)
                        : (ch.animationId() > 0 || ch.balloonId() > 0))) return fullUpdate(this);
            }
            var bm = this._bitmap, fr0 = this._frame;
            // Fast path for empty character sprites (no tile, no character sheet), even when on-screen:
            // MV's ImageManager.loadEmptyBitmap() returns a 1x1 blank Bitmap, MZ returns 0x0.
            if (!ch._tileId && !ch._characterName && !this._tileId && !this._characterName &&
                (bm === emptyBmCache || isEmptyBitmap(bm)) &&
                this._tilesetId === gm._tilesetId && this._characterIndex === ch._characterIndex &&
                (!fr0 || (fr0.width <= 1 && fr0.height <= 1)) && !this._upperBody &&
                ((imgGettersStock && gmCacheTidOk && this._tileId === ch._tileId &&
                  this._characterName === ch._characterName &&
                  (fastGe || (ch.tileId === c_tid && ch.characterName === c_cn && ch.characterIndex === c_ci))) ||
                 !this.isImageChanged())) {
                var m0 = this._hrpgPos;
                var canPos0 = posOn && dm && !FL.noPos && (fastGe ? gmCachePosOk : fnsStock(ch, gm));
                var zStock0 = fastGe ? geZStock : (screenZStock && ch.screenZ === c_sz);
                if (mz) {
                    Sprite.prototype.update.call(this);
                } else if (sbProtoOk && spriteNoHorror(this) && (fastSc || this.updateVisibility === stockScVis) &&
                           (fastGe || ch.isTransparent === c_tr)) {
                    this.visible = !this._hiding && !ch._transparent;
                } else {
                    Sprite_Base.prototype.update.call(this);
                }
                if (canPos0 && m0 && posSame(this, ch, m0, gm, dm, fr0, zStock0)) {
                    pos.hits++;
                } else {
                    this.updatePosition();
                    if (canPos0) {
                        if (!m0) m0 = this._hrpgPos = makeScCache();
                        m0.valid = 1;
                        m0.ch = ch; m0.rx = ch._realX; m0.ry = ch._realY; m0.io = ch._isObjectCharacter;
                        m0.jp = ch._jumpPeak; m0.jc = ch._jumpCount; m0.pt = ch._priorityType;
                        m0.gm = gm; m0.dx = gm._displayX; m0.dy = gm._displayY;
                        m0.dm = dm; m0.st = dm.scrollType; m0.mw = dm.width; m0.mh = dm.height;
                        m0.gw = Graphics.width; m0.gh = Graphics.height;
                        m0.ts = gmCacheTileSize || 0;
                        m0.fw = fr0 ? fr0.width : 0; m0.fh = fr0 ? fr0.height : 0;
                        m0.x = this.x; m0.y = this.y; m0.z = this.z;
                        pos.sets++;
                    }
                }
                if (stockOtherInline && (fastGe || (ch.opacity === c_op && ch.blendMode === c_bm && ch.bushDepth === c_bd))) {
                    this.opacity = ch._opacity;
                    this.blendMode = ch._blendMode;
                    this._bushDepth = ch._bushDepth;
                } else {
                    this.updateOther();
                }
                if (mz) this.updateVisibility();
                skipped.n++;
                return;
            }
            if (imgGettersStock && gmCacheTidOk && fastGe && !hasVeDiag) {
                if (this._tilesetId !== gm._tilesetId || this._tileId !== ch._tileId ||
                    this._characterName !== ch._characterName || this._characterIndex !== ch._characterIndex)
                    return fullUpdate(this);
            } else if (this.isImageChanged()) {
                // Preserve ImageManager's lookup and cache touch. A real
                // tileset, character, bitmap or plugin change uses stock.
                if (!(veTile && fastSc && fastGe && this._tileId > 0 && !this._hrpgPendingCharBmp &&
                      this.setTileBitmap === setTile && this.tilesetBitmap === getTile &&
                      VictorEngine.DiagonalMovement.isImageChanged === imageChanged && !imageChanged.call(this) &&
                      bm && bm._loadingState === 'loaded' && currentTile(this, gm, bm)))
                    return fullUpdate(this);
            }
            var zStock = fastGe ? geZStock : (screenZStock && ch.screenZ === c_sz);
            var m = this._hrpgPos;
            var reuse = posOn && m && dm && !FL.noPos && (fastGe ? gmCachePosOk : fnsStock(ch, gm));
            if (reuse && posSame(this, ch, m, gm, dm, this._frame, zStock)) {
                if (mz) Sprite.prototype.update.call(this);
                else if (sbProtoOk && spriteNoHorror(this) && (fastSc || this.updateVisibility === stockScVis) &&
                         (fastGe || ch.isTransparent === c_tr)) {
                    this.visible = !this._hiding && !ch._transparent;
                } else Sprite_Base.prototype.update.call(this);
                if (mz) this.updateVisibility();
                skipped.n++; pos.hits++;
                return;
            }
            // Where it will be this tick; the frame is the last one set.
            var fr = this._frame;
            var w = fr ? fr.width : 0, h = fr ? fr.height : 0;
            var x, y, tw, th;
            var canInlinePos = posOn && fastGe && gmCachePosOk && dm && dm.scrollType === 0;
            if (canInlinePos) {
                tw = gmCacheTileSize !== undefined ? gmCacheTileSize : 48;
                th = tw;
                var sx0 = (ch._realX - gm._displayX) * tw + tw * 0.5;
                var jh = ch._jumpCount > 0 ? ((ch._jumpPeak * ch._jumpPeak - Math.pow(Math.abs(ch._jumpCount - ch._jumpPeak), 2)) / 2) : 0;
                var sy0 = (ch._realY - gm._displayY) * th + th - (ch._isObjectCharacter ? 0 : 6) - jh;
                x = mz ? Math.floor(sx0) : Math.round(sx0);
                y = mz ? Math.floor(sy0) : Math.round(sy0);
            } else {
                x = ch.screenX();
                y = ch.screenY();
                tw = gm.tileWidth();
                th = gm.tileHeight();
            }
            var mx = 2 * tw + w, my = 2 * th + h;
            if (x > -mx && x < Graphics.width + mx && y > -2 * th && y < Graphics.height + my) {
                if (m) m.valid = 0;
                if (canInlinePos && stockOtherInline && spriteNoHorror(this) && this._bitmap && !this._upperBody &&
                    this._bushDepth === 0 && ch._bushDepth === 0 &&
                    ((!mz && sbProtoOk && (fastSc || this.updateVisibility === stockScVis)) ||
                     (mz && (fastSc || this.updateVisibility === stockScVis))) &&
                    (fastGe || (ch.isTransparent === c_tr && ch.opacity === c_op &&
                                ch.blendMode === c_bm && ch.bushDepth === c_bd))) {
                    var tileOk = this._tileId > 0 && this._tileId === ch._tileId &&
                        (this._bitmap._loadingState === 'loaded' || this._bitmap._loadingState === 'none');
                    var curPat = ch._pattern < 3 ? ch._pattern : 1;
                    var charSameSheet = !this._tileId && !ch._tileId && !!m &&
                        this._bitmap === m.frmBm &&
                        ch._characterIndex === m.frmIdx &&
                        (!hasVeDiag || this._isDiagonal === ch.isDiagonal());
                    var charOk = charSameSheet &&
                        curPat === m.frmPat &&
                        ch._direction === m.frmDir;
                    if (!tileOk && !charOk && charSameSheet) {
                        this.updateCharacterFrame();
                        if (!this._upperBody && this._bushDepth === 0) {
                            m.frmPat = curPat;
                            m.frmDir = ch._direction;
                        } else {
                            m.frmBm = null;
                        }
                        charOk = true;
                    }
                    if (tileOk || charOk) {
                        this.visible = mz ? (!ch._transparent) : (!this._hiding && !ch._transparent);
                        this.x = x;
                        this.y = y;
                        this.z = zStock ? (ch._priorityType * 2 + 1) : ch.screenZ();
                        this.opacity = ch._opacity;
                        this.blendMode = ch._blendMode;
                        skipped.n++;
                        return;
                    }
                }
                return fullUpdate(this);
            }
            if (mz) {
                Sprite.prototype.update.call(this);
            } else if (sbProtoOk && spriteNoHorror(this) && (fastSc || this.updateVisibility === stockScVis) &&
                       (fastGe || ch.isTransparent === c_tr)) {
                this.visible = !this._hiding && !ch._transparent;
            } else {
                Sprite_Base.prototype.update.call(this);
            }
            this.x = x;
            this.y = y;
            this.z = (canInlinePos && zStock) ? (ch._priorityType * 2 + 1) : ch.screenZ();
            if (mz) this.updateVisibility();
            skipped.n++;
            if (posOn && dm && (fastGe ? gmCachePosOk : fnsStock(ch, gm))) {
                if (!m) m = this._hrpgPos = makeScCache();
                m.valid = 1;
                m.ch = ch; m.rx = ch._realX; m.ry = ch._realY; m.io = ch._isObjectCharacter;
                m.jp = ch._jumpPeak; m.jc = ch._jumpCount; m.pt = ch._priorityType;
                m.gm = gm; m.dx = gm._displayX; m.dy = gm._displayY;
                m.dm = dm; m.st = dm.scrollType; m.mw = dm.width; m.mh = dm.height;
                m.gw = Graphics.width; m.gh = Graphics.height;
                m.ts = gmCacheTileSize || 0;
                m.fw = fr ? fr.width : 0; m.fh = fr ? fr.height : 0;
                m.x = this.x; m.y = this.y; m.z = this.z;
                pos.sets++;
            }
        };
        SC.update.__hrpgGameUpdate = stock;   // the game's own, for checks that run later
        SC.update.__hrpgSupportsSkip = true;
        return true;
    }
    stats.offscreen = !window.__hrpgNoOffscreenSkip && installOffscreenSkip();

    // MV (Pixi 4) TilingSprite: skip 0x0 draws and reuse the source texture directly
    // for untinted full-frame tiling sprites instead of allocating a duplicate FBO.
    if (PIXI.extras && PIXI.extras.TilingSprite && PIXI.extras.TilingSprite.prototype &&
        typeof PIXI.extras.TilingSprite.prototype._renderCanvas === 'function') {
        var tsProto = PIXI.extras.TilingSprite.prototype;
        var origTsRC = tsProto._renderCanvas;
        // Sources over 2048 are stored as GPU tiles, which a native pattern cannot
        // sample, and Pixi's fallback copies the whole frame into a second canvas
        // first (23 MB for Felvidek's 2400x2400 parallaxes, up to 48 MB; that copy
        // ran the game out of memory). Draw the repeat with drawImage instead:
        // the same user-space maths as Pixi's pattern fill, a few sub-rects of
        // the source, no copy. Edges are rounded out to whole pixels.
        var bigTiles = window.__hrpgBigTilingStats = { draws: 0 };
        function bigRepeatSource(sprite) {
            var tex = sprite._texture;
            if (sprite._canvasPattern || sprite.tint !== 0xFFFFFF || !tex || !tex.baseTexture ||
                !tex.baseTexture.hasLoaded || sprite._width <= 0 || sprite._height <= 0) return null;
            var bt = tex.baseTexture, fr = tex._frame, src = bt.source;
            if (!fr || fr.x !== 0 || fr.y !== 0 || (bt.resolution || 1) !== 1 || !src) return null;
            if (src.width <= 2048 && src.height <= 2048) return null;
            if (fr.width !== src.width || fr.height !== src.height) return null;
            return src;
        }
        function drawBigRepeat(sprite, renderer, src) {
            var ctx = renderer.context, t = sprite.worldTransform, r = renderer.resolution;
            var fw = src.width, fh = src.height;
            var sx = sprite.tileScale.x, sy = sprite.tileScale.y;
            if (!sx || !sy) return;
            var modX = sprite.tilePosition.x / sx % fw, modY = sprite.tilePosition.y / sy % fh;
            ctx.globalAlpha = sprite.worldAlpha;
            ctx.setTransform(t.a * r, t.b * r, t.c * r, t.d * r, t.tx * r, t.ty * r);
            renderer.setBlendMode(sprite.blendMode);
            ctx.scale(sx, sy);
            var ax = sprite.anchor.x * -sprite._width, ay = sprite.anchor.y * -sprite._height;
            var W = sprite._width / sx, H = sprite._height / sy, u0, v0;
            if (sprite.uvRespectAnchor) {
                ctx.translate(modX, modY); u0 = -modX + ax; v0 = -modY + ay;
            } else {
                ctx.translate(modX + ax, modY + ay); u0 = -modX; v0 = -modY;
            }
            var x0 = Math.floor(u0), y0 = Math.floor(v0);
            var x1 = Math.ceil(u0 + W), y1 = Math.ceil(v0 + H);
            for (var ty = Math.floor(y0 / fh) * fh; ty < y1; ty += fh) {
                var iy0 = Math.max(ty, y0), iy1 = Math.min(ty + fh, y1);
                if (iy1 <= iy0) continue;
                for (var tx = Math.floor(x0 / fw) * fw; tx < x1; tx += fw) {
                    var ix0 = Math.max(tx, x0), ix1 = Math.min(tx + fw, x1);
                    if (ix1 <= ix0) continue;
                    ctx.drawImage(src, ix0 - tx, iy0 - ty, ix1 - ix0, iy1 - iy0,
                                  ix0, iy0, ix1 - ix0, iy1 - iy0);
                    bigTiles.draws++;
                }
            }
        }
        // rpg_core.js keeps its own reference to Pixi's original as
        // TilingSprite.prototype._renderCanvas_PIXI and calls that; give that
        // route only the large-source path and leave the rest stock.
        if (window.TilingSprite && TilingSprite.prototype._renderCanvas_PIXI === origTsRC) {
            TilingSprite.prototype._renderCanvas_PIXI = function(renderer) {
                var big = bigRepeatSource(this);
                if (big) { drawBigRepeat(this, renderer, big); return; }
                return origTsRC.call(this, renderer);
            };
            TilingSprite.prototype._renderCanvas_PIXI.__hrpgStockTiling = true;
        }
        tsProto._renderCanvas = function(renderer) {
            var tex = this._texture;
            var bt0 = tex && tex.baseTexture;
            if (!bt0 || !(bt0.valid !== undefined ? bt0.valid : bt0.hasLoaded) ||
                this._width <= 0 || this._height <= 0) return;
            var bt = bt0, fr = tex._frame, res = bt.resolution || 1;
            if (!fr || fr.width <= 0 || fr.height <= 0) return;
            var big = bigRepeatSource(this);
            if (big) { drawBigRepeat(this, renderer, big); return; }
            if (!this._canvasPattern && this.tint === 0xFFFFFF && fr.x === 0 && fr.y === 0) {
                var src = (bt.resource && bt.resource.source) || bt.source;
                if (src && src.width > 0 && src.height > 0 &&
                    src.width <= 2048 && src.height <= 2048 &&
                    fr.width * res === src.width && fr.height * res === src.height) {
                    var pat = renderer.context.createPattern(src, 'repeat');
                    if (pat) {
                        pat.__hrpgDirectSource = true;
                        this._canvasPattern = pat;
                    }
                }
            }
            return origTsRC.call(this, renderer);
        };
        tsPixiRC = tsProto._renderCanvas;
    }

    // ---- pixi-tilemap (canvas) tile layers ---------------------------------
    // Stock pixi-tilemap draws a RectTileLayer with one context.drawImage per
    // tile: 300-700 JS->native calls a frame for a Tiled map (YED_Tiled, used
    // by OMORI). Each layer's tiles go to the native batch in one call instead,
    // with the transform the stock CompositeRectTileLayer sets and the alpha
    // and composite the context already has, so the pixels and the context
    // state afterwards are the same. A layer with a missing texture (stock
    // fills a grey square) and dontUseTransform keep the stock code.
    stats.tileBatch = 'off';
    (function installTileBatch() {
        var T = PIXI.tilemap;
        if (!T || !T.CompositeRectTileLayer || !T.RectTileLayer) return;
        var CP = T.CompositeRectTileLayer.prototype, RP = T.RectTileLayer.prototype;
        var COMP = 'function(renderer){if(!renderer.plugins.tilemap.dontUseTransform){varwt=this.worldTransform;renderer.context.setTransform(wt.a,wt.b,wt.c,wt.d,wt.tx*renderer.resolution,wt.ty*renderer.resolution);}varlayers=this.children;for(vari=0;i<layers.length;i++)layers[i].renderCanvas(renderer);}';
        var RECT = "function(renderer){if(this.textures.length===0)return;varpoints=this.pointsBuf;renderer.context.fillStyle='#000000';for(vari=0,n=points.length;i<n;i+=9){varx1=points[i],y1=points[i+1];varx2=points[i+2],y2=points[i+3];varw=points[i+4];varh=points[i+5];x1+=points[i+6]*renderer.plugins.tilemap.tileAnim[0];y1+=points[i+7]*renderer.plugins.tilemap.tileAnim[1];vartextureId=points[i+8];if(textureId>=0&&this.textures[textureId]!==undefined){renderer.context.drawImage(this.textures[textureId].baseTexture.source,x1,y1,w,h,x2,y2,w,h);}else{renderer.context.globalAlpha=0.5;renderer.context.fillRect(x2,y2,w,h);renderer.context.globalAlpha=1;}}}";
        if (norm(CP.renderCanvas) !== COMP || norm(RP.renderCanvas) !== RECT) { stats.tileBatch = 'not stock'; return; }
        var stockComp = CP.renderCanvas, stockRect = RP.renderCanvas;
        var stockClear = RP.clear;
        var clearOk = typeof stockClear === 'function' &&
            norm(stockClear) === 'function(){this.pointsBuf.length=0;this.modificationMarker=0;this.hasAnim=false;}';
        if (clearOk) {
            RP.clear = function() {
                this.__hrpgTileGen = ((this.__hrpgTileGen | 0) + 1) | 0;
                return stockClear.call(this);
            };
        }
        var tf0 = 1, tf1 = 0, tf2 = 0, tf3 = 1, tf4 = 0, tf5 = 0, tfActive = false;
        var lastTileCtx = null, lastTileA = 0, lastTileB = 0, lastTileC = 0, lastTileD = 0, lastTileE = 0, lastTileF = 0;
        var lastTileAlpha = 1, lastTileG = 0, lastTileFillBlack = false;
        var rec = new Float64Array(512 * 16), srcs = [];
        stats.tileLayers = 0;
        stats.tiles = 0;
        stats.tileCacheHits = 0;
        stats.tileCacheMiss = 0;
        var compRC = function(renderer) {
            var ctx = renderer.context;
            if (window.__hrpgNoTileBatch || !ctx || typeof ctx.__hrpgDrawBatch !== 'function' ||
                renderer.plugins.tilemap.dontUseTransform) {
                tileCtxDirty = true;
                if (B.on) flush();
                return stockComp.call(this, renderer);
            }
            if (B.on && B.used) flush();   // queued sprites before these tiles
            var wt = this.worldTransform, res = renderer.resolution;
            var a = wt.a, b = wt.b, c = wt.c, d = wt.d, e = wt.tx * res, f = wt.ty * res;
            var sameState = !tileCtxDirty && ctx === lastTileCtx;
            if (!sameState || a !== lastTileA || b !== lastTileB || c !== lastTileC ||
                d !== lastTileD || e !== lastTileE || f !== lastTileF) {
                ctx.setTransform(a, b, c, d, e, f);
                lastTileA = a; lastTileB = b; lastTileC = c; lastTileD = d; lastTileE = e; lastTileF = f;
            }
            if (!sameState) {
                lastTileCtx = ctx;
                lastTileAlpha = ctx.globalAlpha;
                var g0 = GCO[ctx.globalCompositeOperation];
                lastTileG = g0 === undefined ? -1 : g0;
                lastTileFillBlack = false;
                tileCtxDirty = false;
            }
            var layers = this.children;
            var prevActive = tfActive, p0 = tf0, p1 = tf1, p2 = tf2, p3 = tf3, p4 = tf4, p5 = tf5;
            tf0 = a; tf1 = b; tf2 = c; tf3 = d; tf4 = e; tf5 = f; tfActive = true;
            try {
                for (var i = 0; i < layers.length; i++) layers[i].renderCanvas(renderer);
            } finally {
                tfActive = prevActive; tf0 = p0; tf1 = p1; tf2 = p2; tf3 = p3; tf4 = p4; tf5 = p5;
            }
        };
        compRC.__hrpgBatchSafe = true;
        tileCompRC = compRC;
        CP.renderCanvas = compRC;
        RP.renderCanvas = function(renderer) {
            if (!tfActive || this.textures.length === 0) { tileCtxDirty = true; return stockRect.call(this, renderer); }
            var ctx = renderer.context, points = this.pointsBuf, texs = this.textures;
            var g = lastTileG;
            if (g < 0) { tileCtxDirty = true; return stockRect.call(this, renderer); }
            var anim = renderer.plugins.tilemap.tileAnim, ax = anim[0], ay = anim[1];
            var alpha = lastTileAlpha, n = points.length;
            if (n === 0) {
                if (!lastTileFillBlack) { ctx.fillStyle = '#000000'; lastTileFillBlack = true; }
                return;
            }
            if (clearOk && typeof ctx.__hrpgDrawTileQuads === 'function' && !window.__hrpgNoTileQuads &&
                (ax | 0) === ax && (ay | 0) === ay) {
                var C = this.__hrpgTileCache, gen = this.__hrpgTileGen | 0, tl = texs.length, k;
                var hit = C !== undefined && C.gen === gen && C.pb === points && C.n === n &&
                    C.texs === texs && C.tl === tl;
                if (hit) {
                    var us0 = C.us;
                    for (k = 0; k < tl; k++) {
                        var tk = texs[k];
                        if (!tk || tk.baseTexture.source !== us0[k]) { hit = false; break; }
                    }
                }
                if (hit) {
                    if (!lastTileFillBlack) { ctx.fillStyle = '#000000'; lastTileFillBlack = true; }
                    if (C.cnt) ctx.__hrpgDrawTileQuads(C.us, C.quads, C.cnt, ax, ay, tf0, tf1, tf2, tf3, tf4, tf5, alpha, g);
                    stats.tileLayers++; stats.tiles += C.cnt; stats.tileCacheHits++;
                    return;
                }
                var nt = (n / 9) | 0;
                var quads = (C !== undefined && C.quads.length >= nt * 9) ? C.quads : new Int32Array(Math.max(9, nt * 9));
                var intOk = true, qCnt = 0;
                for (var qi = 0; qi < n; qi += 9) {
                    var tid = points[qi + 8];
                    if (!(tid >= 0 && texs[tid] !== undefined)) {
                        this.__hrpgTileCache = undefined;
                        tileCtxDirty = true;
                        return stockRect.call(this, renderer);
                    }
                    var v0 = points[qi], v1 = points[qi + 1], v2 = points[qi + 2], v3 = points[qi + 3];
                    var v4 = points[qi + 4], v5 = points[qi + 5], v6 = points[qi + 6], v7 = points[qi + 7];
                    if ((v0 | 0) !== v0 || (v1 | 0) !== v1 || (v2 | 0) !== v2 || (v3 | 0) !== v3 ||
                        (v4 | 0) !== v4 || (v5 | 0) !== v5 || (v6 | 0) !== v6 || (v7 | 0) !== v7 ||
                        (tid | 0) !== tid) {
                        intOk = false;
                        break;
                    }
                    var qo = qCnt * 9;
                    quads[qo] = v0; quads[qo + 1] = v1; quads[qo + 2] = v2; quads[qo + 3] = v3;
                    quads[qo + 4] = v4; quads[qo + 5] = v5; quads[qo + 6] = v6; quads[qo + 7] = v7;
                    quads[qo + 8] = tid;
                    qCnt++;
                }
                if (intOk) {
                    var us = new Array(tl);
                    for (k = 0; k < tl; k++) us[k] = texs[k] ? texs[k].baseTexture.source : null;
                    this.__hrpgTileCache = { gen: gen, pb: points, n: n, texs: texs, tl: tl, us: us, quads: quads, cnt: qCnt };
                    if (!lastTileFillBlack) { ctx.fillStyle = '#000000'; lastTileFillBlack = true; }
                    if (qCnt) ctx.__hrpgDrawTileQuads(us, quads, qCnt, ax, ay, tf0, tf1, tf2, tf3, tf4, tf5, alpha, g);
                    stats.tileLayers++; stats.tiles += qCnt; stats.tileCacheMiss++;
                    return;
                }
            }
            if ((n / 9 + 1) * 16 > rec.length) rec = new Float64Array(Math.ceil(n / 9 + 64) * 16);
            var cnt = 0;
            for (var i = 0; i < n; i += 9) {
                var id = points[i + 8], tx = texs[id];
                if (!(id >= 0 && tx !== undefined)) {
                    for (var z = 0; z < cnt; z++) srcs[z] = null;
                    return stockRect.call(this, renderer);
                }
                var w = points[i + 4], h = points[i + 5], o = cnt * 16;
                rec[o] = points[i] + points[i + 6] * ax; rec[o + 1] = points[i + 1] + points[i + 7] * ay;
                rec[o + 2] = w; rec[o + 3] = h;
                rec[o + 4] = points[i + 2]; rec[o + 5] = points[i + 3]; rec[o + 6] = w; rec[o + 7] = h;
                rec[o + 8] = tf0; rec[o + 9] = tf1; rec[o + 10] = tf2;
                rec[o + 11] = tf3; rec[o + 12] = tf4; rec[o + 13] = tf5;
                rec[o + 14] = alpha; rec[o + 15] = g;
                srcs[cnt++] = tx.baseTexture.source;
            }
            ctx.fillStyle = '#000000';
            if (cnt) ctx.__hrpgDrawBatch(srcs, rec, cnt);
            for (var j = 0; j < cnt; j++) srcs[j] = null;
            stats.tileLayers++;
            stats.tiles += cnt;
        };
        stats.tileBatch = 'on';
    })();

    console.log('[walk-fast] renderCanvas=' + stats.renderCanvas + ' updateTransform=' + stats.updateTransform +
        ' mvSprite=' + stats.mvSprite + ' offscreen=' + stats.offscreen + ' drawBatch=' + B.on +
        ' nativeRender=' + stats.nativeRender + ' tileBatch=' + stats.tileBatch + ' tilemapBatch=' + stats.tilemapBatch +
        ' yepTransform=' + !!stats.yepTransform + ' frameSkip=' + !!stats.frameSkip +
        (stats.offscreenRefused ? ' (not stock: ' + stats.offscreenRefused + ')' : ''));
})();

// Meshes (Spine characters, ropes, planes). Pixi's canvas renderer clips to one
// triangle and draws the whole picture, for every triangle: hundreds of screens
// of drawing per character. Here a mesh is one native call.
(function() {
    var P = window.PIXI;
    if (!P || window.__hrpgNoMeshDraw) return;
    var plugins = P.CanvasRenderer && P.CanvasRenderer.__plugins;
    var R = (plugins && plugins.mesh) || P.CanvasMeshRenderer || (P.mesh && !P.CanvasMeshRenderer && P.mesh.CanvasMeshRenderer);
    var proto = R && R.prototype;
    if (!proto || !proto._renderDrawTriangle || !proto._renderTriangles || !proto._renderTriangleMesh) return;
    var stockTriangles = proto._renderTriangles, stockStrip = proto._renderTriangleMesh;
    var stockOne = proto._renderDrawTriangle;
    var buf = new Float32Array(1024 * 12);

    function draw(self, mesh, indices) {
        var ctx = self.renderer.context;
        if (!ctx || !ctx.__hrpgDrawTriangles || self._renderDrawTriangle !== stockOne) return false;
        var g = mesh.geometry;
        var v = g && g.buffers ? g.buffers[0].data : mesh.vertices, uv = mesh.uvs;
        var tex = mesh._texture || mesh.texture;
        if (!v || !uv || !tex) return false;
        if (!tex.valid) return true;
        var base = tex.baseTexture, source;
        if (base.getDrawableSource) {
            if (mesh.tint !== undefined && mesh.tint !== 0xFFFFFF && '_cachedTint' in mesh) {
                if (mesh._cachedTint !== mesh.tint) {
                    mesh._cachedTint = mesh.tint;
                    mesh._tintedCanvas = P.canvasUtils.getTintedCanvas(mesh, mesh.tint);
                }
                source = mesh._tintedCanvas;
            } else source = base.getDrawableSource();
        } else source = base.source;
        if (!source) return true;
        var w = base.width * (base.resolution || 1), h = base.height * (base.resolution || 1);
        var t = mesh.uploadUvTransform && mesh._uvTransform && mesh._uvTransform.mapCoord;
        var a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
        if (t) { a = t.a; b = t.b; c = t.c; d = t.d; tx = t.tx; ty = t.ty; }
        var n = indices ? indices.length - indices.length % 3 : Math.max(0, (v.length >> 1) - 2) * 3;
        if (buf.length < n * 4) buf = new Float32Array(n * 4 + 4096);
        for (var i = 0, o = 0; i < n; i++, o += 4) {
            var k = (indices ? indices[i] : ((i / 3) | 0) + i % 3) * 2;
            var u0 = uv[k], v0 = uv[k + 1];
            buf[o] = v[k]; buf[o + 1] = v[k + 1];
            buf[o + 2] = (u0 * a + v0 * c + tx) * w;
            buf[o + 3] = (u0 * b + v0 * d + ty) * h;
        }
        return ctx.__hrpgDrawTriangles(source, buf, n) === true;
    }
    proto._renderTriangles = function(mesh) {
        var idx = mesh.geometry && mesh.geometry.getIndex ? mesh.geometry.getIndex() : null;
        if (!draw(this, mesh, idx ? idx.data : mesh.indices)) stockTriangles.call(this, mesh);
    };
    proto._renderTriangleMesh = function(mesh) {
        if (!draw(this, mesh, null)) stockStrip.call(this, mesh);
    };
    console.log('[mesh] native triangles on');
})();

// Pixi rounds a tint so that its tinted copies can be shared, but the rounding
// (x / step * step) has never done anything: each colour of a particle kept a
// copy for good. A picture's first 48 tints stay exact, later ones are rounded.
(function() {
    var P = window.PIXI;
    var T = P && (P.CanvasTinter || P.canvasUtils);
    if (!T || typeof T.roundColor !== 'function') return;
    ['getTintedTexture', 'getTintedCanvas'].forEach(function(name) {
        var stock = T[name];
        if (typeof stock !== 'function') return;
        T[name] = function(sprite, color) {
            var tex = sprite._texture || sprite.texture;
            if (tex && color >= 0) {
                if (tex.__hrpgTintOf !== tex.tintCache) { tex.__hrpgTintOf = tex.tintCache; tex.__hrpgTints = {}; tex.__hrpgTintN = 0; }
                if (!tex.__hrpgTints) { tex.__hrpgTints = {}; tex.__hrpgTintN = 0; }
                if (!tex.__hrpgTints[color]) {
                    if (tex.__hrpgTintN < 48) { tex.__hrpgTints[color] = 1; tex.__hrpgTintN++; }
                    else {
                        var up = function(v) { v = (v + 8) & 0x1F0; return v > 255 ? 255 : v; };
                        color = up(color >> 16 & 255) << 16 | up(color >> 8 & 255) << 8 | up(color & 255);
                    }
                }
            }
            var out = stock.call(this, sprite, color);
            if (tex) tex.__hrpgTintOf = tex.tintCache;
            return out;
        };
    });
})();

// pixi-particles (TRP_Particle and other effect plugins). A map with thirty
// fires moves 3,000 particles in script on every update, half of them out of
// sight (#70).
(function() {
    var P = window.PIXI;
    var E = P && P.particles && P.particles.Emitter;
    var proto = E && E.prototype;
    if (!proto || typeof proto.update !== 'function' || window.__hrpgNoParticleFast) return;
    var stockUpdate = proto.update;
    var MARGIN = 2;     // screen pixels; a parked emitter wakes in the update that brings it this close
    var stats = window.__hrpgParticles = { parked: 0, parks: 0, unparks: 0, flat: 0, moves: 0 };
    function noop() {}
    function norm(f) {
        return String(f).replace(/\/\/[^\n]*/g, '').replace(/\/\*[\s\S]*?\*\//g, '').replace(/\s+/g, '');
    }

    // Parking. An endless emitter that has run for a whole particle life looks
    // the same at any moment, so while everything it draws is out of sight it
    // can stand still. It runs again before it can be seen, and as soon as it
    // is moved, stopped or changed.
    function State() {
        this.age = 0; this.tick = 0; this.hits = 0; this.parked = false;
        this.stamp = null;
        this.x0 = this.y0 = Infinity; this.x1 = this.y1 = -Infinity;
        this.first = null; this.fx = this.fy = 0; this.count = 0;
        this.box = null; this.wasRenderable = true;
        this.able = false; this.due = 0; this.queued = false;
    }
    function node(list, out) {
        out.push(list);
        for (var n = list, i = 0; n && i < 8; n = n.next, i++) out.push(n.value);
    }
    function stampOf(e, out) {
        out.length = 0;
        var o = e.ownerPos, s = e.spawnPos, r = e.spawnRect, c = e.spawnCircle, a = e.acceleration;
        out.push(o.x + s.x, o.y + s.y, e._frequency, e.minLifetime, e.maxLifetime, e.maxParticles,
                 e.particlesPerWave, e.spawnChance, e.minimumSpeedMultiplier, e.minimumScaleMultiplier,
                 e.minStartRotation, e.maxStartRotation, e.minRotationSpeed, e.maxRotationSpeed,
                 e.rotationAcceleration, e.particleBlendMode, e.particleImages, e.rotation, e.maxSpeed,
                 e.spawnType, e.particlesPerWave, e.angleStart, e.particleSpacing, e.customEase, e.extraData);
        if (a) out.push(a.x, a.y);
        if (r) out.push(r.x, r.y, r.width, r.height);
        if (c) out.push(c.x, c.y, c.radius, c.minRadius);
        node(e.startAlpha, out); node(e.startSpeed, out); node(e.startScale, out); node(e.startColor, out);
        return out;
    }
    var now = [];
    function changed(e, st) {
        stampOf(e, now);
        var old = st.stamp, same = !!old && old.length === now.length;
        for (var i = 0; same && i < now.length; i++)
            if (old[i] !== now[i] && (now[i] === now[i] || old[i] === old[i])) same = false;
        if (!same) st.stamp = now.slice();
        return !same;
    }
    function restart(st) {
        st.age = 0; st.tick = 0; st.hits = 0;
        st.x0 = st.y0 = Infinity; st.x1 = st.y1 = -Infinity;
    }
    function unpark(st) {
        if (!st.parked) return;
        st.parked = false;
        stats.parked--; stats.unparks++;
        var box = st.box;
        if (box) {
            if (box.updateTransform === noop) delete box.updateTransform;
            box.renderable = st.wasRenderable;
        }
        st.box = null; st.first = null;
        restart(st);
    }
    // Adds what the particles cover now, in the container's own coordinates.
    // False when it cannot be told.
    function measure(e, st) {
        for (var p = e._activeParticlesFirst; p; p = p.next) {
            var t = p._texture, o = t && (t.orig || t._frame), pos = p.position, sc = p.scale;
            if (!o || !(pos.x - pos.x === 0) || !(pos.y - pos.y === 0)) return false;
            // Reach from the anchor at any rotation; past the picture's far
            // corner when the anchor is not in the middle.
            var an = p.anchor, mid = an && an.x === 0.5 && an.y === 0.5;
            if (an && !(an.x >= 0 && an.x <= 1 && an.y >= 0 && an.y <= 1)) return false;
            var r = Math.sqrt(o.width * o.width + o.height * o.height) * (mid ? 0.5 : 1) *
                Math.max(Math.abs(sc.x), Math.abs(sc.y));
            if (!(r - r === 0)) return false;
            if (pos.x - r < st.x0) st.x0 = pos.x - r;
            if (pos.x + r > st.x1) st.x1 = pos.x + r;
            if (pos.y - r < st.y0) st.y0 = pos.y - r;
            if (pos.y + r > st.y1) st.y1 = pos.y + r;
        }
        return st.x1 >= st.x0;
    }
    // Whether the covered box, with a margin, touches the screen.
    function inSight(box, st) {
        var par = box.parent, m = par && (par.transform ? par.transform.worldTransform : par.worldTransform);
        if (!m || typeof Graphics === 'undefined') return true;
        var s = box.scale, x = box.position.x, y = box.position.y;
        if (box.rotation || (box.skew && (box.skew.x || box.skew.y)) || (box.pivot && (box.pivot.x || box.pivot.y))) return true;
        // Particles stray a little from what the samples saw.
        var gx = (st.x1 - st.x0) * 0.04, gy = (st.y1 - st.y0) * 0.04;
        var ax = (st.x0 - gx) * s.x + x, bx = (st.x1 + gx) * s.x + x;
        var ay = (st.y0 - gy) * s.y + y, by = (st.y1 + gy) * s.y + y;
        var X0 = m.a * ax + m.c * ay, X1 = m.a * bx + m.c * ay, X2 = m.a * ax + m.c * by, X3 = m.a * bx + m.c * by;
        var Y0 = m.b * ax + m.d * ay, Y1 = m.b * bx + m.d * ay, Y2 = m.b * ax + m.d * by, Y3 = m.b * bx + m.d * by;
        return !(Math.max(X0, X1, X2, X3) + m.tx < -MARGIN || Math.min(X0, X1, X2, X3) + m.tx > Graphics.width + MARGIN ||
                 Math.max(Y0, Y1, Y2, Y3) + m.ty < -MARGIN || Math.min(Y0, Y1, Y2, Y3) + m.ty > Graphics.height + MARGIN);
    }
    // True when the emitter may stand still for this update.
    function rest(e, dt) {
        var box = e._parent, st = e.__hrpgPark;
        var able = box && e._emit && !e._autoUpdate && !(e._emitterLife > 0) && e.ownerPos && e.spawnPos &&
            e.startAlpha !== undefined && e.maxLifetime > 0 && e.maxLifetime < 30 &&
            box.children && box.children.length === e.particleCount && box.position && box.parent;
        if (!able) { if (st) { st.able = false; unpark(st); restart(st); } return false; }
        if (!st) st = e.__hrpgPark = new State();
        st.able = true;
        if (st.parked) {
            // Particles are moved along when a looping map wraps around.
            var f = st.first;
            if (st.box === box && e._activeParticlesFirst === f && f.position.x === st.fx && f.position.y === st.fy &&
                e.particleCount === st.count && !changed(e, st) && !inSight(box, st)) return true;
            unpark(st);
            changed(e, st);
            return false;
        }
        st.age += dt;
        if ((++st.tick & 7) !== 0) return false;
        if (changed(e, st)) { restart(st); return false; }
        if (st.age < e.maxLifetime * 1.25 + (e._frequency || 0) || !box.visible || !box.renderable ||
            Object.prototype.hasOwnProperty.call(box, 'updateTransform') || box._mask) return false;
        if (!measure(e, st) || inSight(box, st)) { st.hits = 0; st.x0 = st.y0 = Infinity; st.x1 = st.y1 = -Infinity; return false; }
        // Four looks, spread over half a second.
        if (++st.hits < 4) return false;
        st.parked = true; st.box = box; st.wasRenderable = box.renderable;
        st.first = e._activeParticlesFirst; st.fx = st.first.position.x; st.fy = st.first.position.y;
        st.count = e.particleCount;
        box.renderable = false;
        box.updateTransform = noop;
        stats.parked++; stats.parks++;
        return true;
    }

    // TRP_Particle's own update (its MV version), the same steps and the same
    // results: the setters each marked the transform as changed, up to six
    // calls for one particle, and a turn took four sines.
    var TRP_LEN = 1987, TRP_HASH = 669728242;
    function hash(s) {
        var h = 0x811c9dc5;
        for (var i = 0; i < s.length; i++) h = Math.imul(h ^ s.charCodeAt(i), 0x01000193) >>> 0;
        return h;
    }
    var U = P.particles.ParticleUtils;
    function flatUpdate(stock) {
        return function(delta) {
            var tr = this.transform, pos = tr.position, sc = tr.scale;
            if (tr._localID === undefined || pos._x === undefined || sc._x === undefined) return stock.call(this, delta);
            this.age += delta;
            if (this.age >= this.maxLife || this.age < 0) { this.kill(); return -1; }
            var lerp = this.age * this._oneOverLife;
            if (this.ease) lerp = this.ease.length == 4 ? this.ease(lerp, 0, 1, 1) : this.ease(lerp);
            if (this._doAlpha) this.alpha = this.alphaList.interpolate(lerp);
            var moved = false;
            if (this._doScale) {
                var scale = this.scaleList.interpolate(lerp) * this.scaleMultiplier;
                var sx = this.mirror ? scale * -1 : scale;
                if (sc._x !== sx || sc._y !== scale) { sc._x = sx; sc._y = scale; moved = true; }
            }
            if (this._doNormalMovement) {
                var v = this.velocity, vx = v.x, vy = v.y, oldVX = vx, oldVY = vy, k;
                if (this._doSpeed) {
                    var speed = this.speedList.interpolate(lerp) * this.speedMultiplier;
                    k = 1 / Math.sqrt(vx * vx + vy * vy);
                    vx *= k; vy *= k;
                    vx *= speed; vy *= speed;
                }
                var acc = this._doAcceleration, a = this.acceleration;
                if (acc) {
                    if (this._doSpeed) {
                        var av = this.aVelocity;
                        av.x += a.x * delta; av.y += a.y * delta;
                        vx += av.x; vy += av.y;
                    } else { vx += a.x * delta; vy += a.y * delta; }
                }
                v.x = vx; v.y = vy;
                if (this._doFluctuation) {
                    this._flucSpeed = this.flucSense * (-1 + 2 * Math.random()) * this.fluc +
                        (1 - this.flucSense) * (this._flucSpeed || 0);
                    this.rotatePoint(this._flucSpeed, v);
                    vx = v.x; vy = v.y;
                }
                var px = pos._x, py = pos._y;
                if (acc) { px += (oldVX + vx) / 2 * delta; py += (oldVY + vy) / 2 * delta; }
                else { px += vx * delta; py += vy * delta; }
                if (px !== pos._x || py !== pos._y) { pos._x = px; pos._y = py; moved = true; }
            }
            if (moved) tr._localID++;
            if (this._doColor) this.tint = this.colorList.interpolate(lerp);
            var rot = tr._rotation;
            if (this.rotationAcceleration !== 0) {
                var turn = this.rotationSpeed + this.rotationAcceleration * delta;
                rot += (this.rotationSpeed + turn) / 2 * delta;
                this.rotationSpeed = turn;
            } else if (this.rotationSpeed !== 0) rot += this.rotationSpeed * delta;
            else if (this._doAcceleration && !this.noRotation) rot = Math.atan2(this.velocity.y, this.velocity.x);
            else return lerp;
            if (tr.skew._x === 0 && tr.skew._y === 0) {
                var co = Math.cos(rot), si = Math.sin(rot);
                tr._rotation = rot;
                tr._cx = co; tr._sx = si; tr._cy = -si; tr._sy = co;
                tr._localID++;
            } else this.rotation = rot;
            return lerp;
        };
    }
    var utilsStock = U && norm(U.normalize) === 'function(i){vare=1/t.length(i);i.x*=e,i.y*=e}' &&
        norm(U.scaleBy) === 'function(t,i){t.x*=i,t.y*=i}' &&
        norm(U.length) === 'function(t){returnMath.sqrt(t.x*t.x+t.y*t.y)}';
    // Pixi 4's position and scale: setters that only mark the transform.
    var O = P.ObservablePoint && P.ObservablePoint.prototype;
    var TS = P.TransformStatic && P.TransformStatic.prototype;
    var transformStock = !!O && !!TS && norm(TS.onChange) === 'functiononChange(){this._localID++;}' &&
        norm(TS.updateSkew) === 'functionupdateSkew(){this._cx=Math.cos(this._rotation+this.skew._y);this._sx=Math.sin(this._rotation+this.skew._y);this._cy=-Math.sin(this._rotation-this.skew._x);this._sy=Math.cos(this._rotation-this.skew._x);this._localID++;}';
    var seen = typeof WeakMap === 'function' ? new WeakMap() : null;
    function flatten(ctor) {
        if (!seen || !ctor || !ctor.prototype || seen.has(ctor)) return;
        seen.set(ctor, true);
        var p = ctor.prototype;
        if (!Object.prototype.hasOwnProperty.call(p, 'update') || !utilsStock || !transformStock) return;
        var src = norm(p.update);
        if (src.length !== TRP_LEN || hash(src) !== TRP_HASH) { stats.refused = src.length + ':' + hash(src); return; }
        stats.stockUpdate = p.update;
        p.update = flatUpdate(p.update);
        stats.flat++;
        console.log('[particles] flat update on');
    }

    proto.update = function(delta) {
        if (seen && !seen.has(this.particleConstructor)) flatten(this.particleConstructor);
        if (window.__hrpgNoParticlePark) return stockUpdate.call(this, delta);
        var still = rest(this, delta), st = this.__hrpgPark;
        if (still) { st.due = 0; return; }
        if (!st) return stockUpdate.call(this, delta);
        if (canWait && st.able && delta > 0 && st.due + delta <= LONGEST) {
            st.due += delta;
            if (!st.queued) { st.queued = true; waiting.push(this); }
            return;
        }
        delta += st.due;
        st.due = 0;
        return stockUpdate.call(this, delta);
    };
    // A slow scene updates several times for each frame it draws. Endless
    // emitters move once per drawn frame, by the time that passed: the library
    // spawns and moves by time, so nothing is lost but unseen in-between steps.
    var LONGEST = 0.2, waiting = [];
    var CR = P.CanvasRenderer && P.CanvasRenderer.prototype;
    var canWait = !!CR && typeof CR.render === 'function' && !window.__hrpgNoParticleWait;
    if (canWait) {
        var stockRender = CR.render;
        CR.render = function() {
            if (waiting.length) {
                var list = waiting;
                waiting = [];
                for (var i = 0; i < list.length; i++) {
                    var st = list[i].__hrpgPark, due = st.due;
                    st.queued = false; st.due = 0;
                    if (due > 0) { stats.moves++; stockUpdate.call(list[i], due); }
                }
            }
            return stockRender.apply(this, arguments);
        };
    }
    // What is destroyed or emptied while parked gives its container back.
    ['cleanup', 'destroy'].forEach(function(name) {
        var stock = proto[name];
        if (typeof stock !== 'function') return;
        proto[name] = function() {
            if (this.__hrpgPark) { unpark(this.__hrpgPark); this.__hrpgPark.due = 0; }
            return stock.apply(this, arguments);
        };
    });
    console.log('[particles] parking on');
})();

// Every tinted pattern has a canvas of its own.
//
// Pixi 5 tints the picture of a pattern on one canvas it uses for all of them,
// because createPattern() copies in a browser. Here a pattern points at its
// canvas, so all patterns showed the colour tinted last: the grey of a dark
// map was filled in white (#130). Without the shared canvas Pixi makes a new
// one, which costs no copy; patterns are kept per colour by Pixi.
// Off: window.__hrpgFlags.sharedPatternCanvas = true
// (ux0:/data/runtime_shared_pattern_canvas.flag).
(function() {
    var U = typeof PIXI !== 'undefined' && PIXI.canvasUtils, stock = U && U.getTintedPattern;
    if (typeof stock !== 'function') return;
    var FL = window.__hrpgFlags || (window.__hrpgFlags = {});
    U.getTintedPattern = function() {
        if (!FL.sharedPatternCanvas) U.canvas = null;
        return stock.apply(this, arguments);
    };
})();

// A shared picture does not keep every texture ever made from it.
//
// Each Pixi texture listens to its base texture's "update" for as long as the
// base lives, unless somebody calls destroy(), which games rarely do. Made on a
// picture that stays (window skin, scroll bar, icons), it was never freed, nor
// were the sprite, window and scene hanging on it: Karryn's Prison kept 1.4 MB
// more with every battle. From the second such listener on, the base keeps one
// listener of its own here, which knows the textures by weak reference and tells
// them in the same order. Off: window.__hrpgFlags.noWeakTextures = true
// (ux0:/data/runtime_no_weak_textures.flag).
(function() {
    if (typeof PIXI === 'undefined' || !PIXI.Texture || !PIXI.BaseTexture || typeof WeakRef !== 'function') return;
    var T = PIXI.Texture.prototype, B = PIXI.BaseTexture.prototype, told = T.onBaseTextureUpdated;
    if (typeof told !== 'function' || typeof B.on !== 'function' || typeof B.off !== 'function') return;
    var FL = window.__hrpgFlags || (window.__hrpgFlags = {});
    var stats = window.__hrpgWeakTextures = { shared: 0, dropped: 0 };

    function strong(texture) { return { deref: function() { return texture; } }; }
    function hold(texture) { return texture.__hrpgHeard ? strong(texture) : new WeakRef(texture); }
    function tell(base) {   // `this` is the record below
        for (var list = this.list, i = 0, n = list.length; i < n; i++) {
            var texture = list[i].deref();
            if (texture) told.call(texture, base);
        }
    }
    // The emitter's own entry for a listener: { fn, context, once }.
    function entryOf(base, fn, context) {
        var l = base._events && base._events.update;
        if (!l) return null;
        if (l.fn) return l.fn === fn && (!context || l.context === context) ? l : null;
        for (var i = 0; i < l.length; i++)
            if (l[i].fn === fn && (!context || l[i].context === context)) return l[i];
        return null;
    }
    function recordOf(base) {
        var r = base.__hrpgTextures;
        return r && entryOf(base, tell, r) ? r : null;
    }
    function add(r, texture) {
        if (r.list.length >= r.limit) {
            var live = r.list.filter(function(ref) { return ref.deref(); });
            stats.dropped += r.list.length - live.length;
            r.list = live;
            r.limit = Math.max(16, live.length * 2);
        }
        r.list.push(hold(texture));
    }

    var on = B.on, off = B.off;
    B.on = function(event, fn, context) {
        if (event !== 'update' || fn !== told || !context || FL.noWeakTextures) return on.apply(this, arguments);
        var r = recordOf(this);
        if (!r) {
            var first = entryOf(this, told, null);
            if (!first || first.once || !(first.context instanceof PIXI.Texture)) return on.apply(this, arguments);
            r = this.__hrpgTextures = { list: [hold(first.context)], limit: 16 };
            first.fn = tell;
            first.context = r;
            stats.shared++;
        }
        add(r, context);
        return this;
    };
    B.addListener = B.on;
    B.off = function(event, fn, context) {
        var r = event === 'update' && fn === told ? recordOf(this) : null;
        if (!r) return off.apply(this, arguments);
        r.list = context ? r.list.filter(function(ref) { var t = ref.deref(); return t && t !== context; }) : [];
        if (!r.list.length) { this.__hrpgTextures = null; off.call(this, 'update', tell, r); }
        return off.apply(this, arguments);
    };
    B.removeListener = B.off;

    // Somebody listens to a texture and may keep no other hold on it.
    ['on', 'once', 'addListener'].forEach(function(name) {
        var original = T[name];
        if (typeof original !== 'function') return;
        T[name] = function(event, fn, context) {
            if (event === 'update' && (!context || context === this) && !this.__hrpgHeard) {
                this.__hrpgHeard = true;
                var self = this, r = this.baseTexture && recordOf(this.baseTexture);
                if (r) r.list = r.list.map(function(ref) { return ref.deref() === self ? strong(self) : ref; });
            }
            return original.apply(this, arguments);
        };
    });
})();

// Pixi's texture cache does not keep canvases nobody can ask for.
//
// Texture.from(canvas) and PIXI.Text file the result under an id made up on the
// spot ("pixiid_12"), which only the canvas itself knows. Pixi keeps the entry,
// and with it the canvas and its graphics memory, until destroy() or forever.
// Here such an entry lives as long as its canvas does; entries by file name
// stay as they are. Off: window.__hrpgFlags.noWeakTextures = true, as above.
(function() {
    if (typeof PIXI === 'undefined' || !PIXI.utils || typeof WeakRef !== 'function' ||
        typeof FinalizationRegistry !== 'function') return;
    var FL = window.__hrpgFlags || (window.__hrpgFlags = {});
    var held = new WeakMap();   // canvas -> what the cache has for it
    var gone = new FinalizationRegistry(function(e) {
        var d = Object.getOwnPropertyDescriptor(e.cache, e.id);
        if (d && d.get === e.get) delete e.cache[e.id];
    });
    // On its own, and without `arguments`: closures made where the item is a
    // parameter would keep it alive.
    function putWeak(cache, id, ref) {
        var get = function() { return ref.deref(); };
        Object.defineProperty(cache, id, { configurable: true, enumerable: true, get: get, set: function(v) {
            Object.defineProperty(cache, id, { configurable: true, enumerable: true, writable: true, value: v });
        } });
        return get;
    }
    function weaken(type, cache, sourceOf) {
        var add = type && type.addToCache;
        if (typeof add !== 'function' || !cache) return;
        type.addToCache = function(item, id) {
            var result = add.call(this, item, id);
            if (FL.noWeakTextures || typeof id !== 'string' || !/^(pixiid|canvas)_\d+$/.test(id) || cache[id] !== item) return result;
            var source = sourceOf(item);
            if (!source || source._pixiId !== id || typeof source.getContext !== 'function') return result;
            var list = held.get(source);
            if (!list) held.set(source, list = []);
            if (list.indexOf(item) < 0) list.push(item);
            gone.register(item, { cache: cache, id: id, get: putWeak(cache, id, new WeakRef(item)) });
            return result;
        };
    }
    function baseSource(base) { return base && (base.resource && base.resource.source || base.source); }
    weaken(PIXI.BaseTexture, PIXI.utils.BaseTextureCache, baseSource);
    weaken(PIXI.Texture, PIXI.utils.TextureCache, function(t) { return baseSource(t.baseTexture); });
})();
