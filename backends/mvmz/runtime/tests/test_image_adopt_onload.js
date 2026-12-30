// mv_image_adopt.js on MV <= 1.4, where Bitmap._onLoad copies each image.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const source = fs.readFileSync(path.join(__dirname, '../src/mv_image_adopt.js'), 'utf8');

const canvas = (width, height) => {
    const c = {width, height, draws: 0};
    const context = {canvas: c, drawImage() { c.draws++; }};
    c.getContext = () => context;
    return c;
};
function load(kind, before) {
    const env = {console: {log() {}}, revoked: [], Decrypter: {hasEncryptedImages: true}};
    env.window = env;
    env.URL = {revokeObjectURL: (u) => env.revoked.push(u)};
    vm.createContext(env);
    vm.runInContext(`
        function Scene_Boot() {} Scene_Boot.prototype.start = function() {};
        function Bitmap() {}
        Bitmap.prototype.resize = function(w, h) {
            this._canvas.width = w; this._canvas.height = h;
            this._baseTexture.width = w; this._baseTexture.height = h;
        };
        Bitmap.prototype._setDirty = function() { this.dirty = true; };
        Bitmap.prototype._callLoadListeners = function() { this.called = (this.called || 0) + 1; };
        Bitmap.prototype._onLoad = function() {
            ${kind === 'encrypted' ? `if(Decrypter.hasEncryptedImages) {
                window.URL.revokeObjectURL(this._image.src);
            }` : ''}
            this._isLoading = false;
            this.resize(this._image.width, this._image.height);
            this._context.drawImage(this._image, 0, 0);
            ${kind === 'custom' ? 'this.custom = true;' : ''}
            this._setDirty();
            this._callLoadListeners();
        };`, env);
    if (before) vm.runInContext(before, env);
    vm.runInContext(source, env);
    return env;
}
function bitmap(env, w, h) {
    const b = vm.runInContext('new Bitmap()', env);
    b._canvas = canvas(1, 1);
    b._context = b._canvas.getContext('2d');
    b._baseTexture = {source: b._canvas, width: 1, height: 1};
    b._isLoading = true;
    b._image = {width: w, height: h, src: 'blob:1', __canvas: canvas(w, h)};
    return b;
}
const shared = (b) => b._canvas === b._image.__canvas;

for (const kind of ['plain', 'encrypted']) {
    const env = load(kind);
    const b = bitmap(env, 768, 768), own = b._canvas, base = b._baseTexture;
    b._onLoad();
    assert(shared(b), kind);
    assert.equal(b._context, b._canvas.getContext('2d'));
    assert.equal(b._baseTexture, base);            // sprites keep their base texture
    assert.equal(base.source, b._canvas);
    assert.deepEqual([base.width, base.height], [768, 768]);
    assert.equal(own.draws, 0);
    assert.deepEqual([b._isLoading, b.dirty, b.called], [false, true, 1]);
    assert.equal(env.revoked.length, kind === 'encrypted' ? 1 : 0);
    assert.equal(env.__hrpgImageAdopt.adopted, 1);

    const small = bitmap(env, 144, 192);           // small pictures: stock copy
    small._onLoad();
    assert(!shared(small));
    assert.equal(small._canvas.draws, 1);
    assert.equal(small.called, 1);

    const noNative = bitmap(env, 768, 768);        // image without a native canvas
    noNative._image.__canvas = null;
    noNative._onLoad();
    assert.equal(noNative._canvas.draws, 1);
}
{   // An _onLoad that is not the stock one is left alone.
    const env = load('custom');
    const b = bitmap(env, 768, 768);
    b._onLoad();
    assert(b.custom && !shared(b));
}
{   // A plugin replacing resize() later still sees every load.
    const env = load('plain');
    vm.runInContext(`var r = Bitmap.prototype.resize;
        Bitmap.prototype.resize = function(w, h) { this.seen = [w, h]; r.call(this, w, h); };`, env);
    const b = bitmap(env, 768, 768);
    b._onLoad();
    assert(b.seen && !shared(b));
}
{   // Our own later resize() wrapper (mv_window_release.js) is not a plugin's.
    const env = load('plain');
    vm.runInContext(`var r = Bitmap.prototype.resize;
        Bitmap.prototype.resize = function(w, h) { return r.call(this, w, h); };
        Bitmap.prototype.resize.__hrpgOrig = r;`, env);
    const b = bitmap(env, 768, 768);
    b._onLoad();
    assert(shared(b));
}
{   // Pixi 2 repeating pictures: no power-of-two copy, whole picture covered.
    const pixi = (webgl) => {
        const env = load('plain', `var asked = [], webgl = ${webgl};
            var Graphics = {isWebGL: function() { return webgl; }};
            var PIXI = {VERSION: 'v2.2.9', blendModesCanvas: ['source-over'],
                TilingSprite: function() {}};
            PIXI.TilingSprite.prototype.generateTilingTexture = function(pot) {
                asked.push(pot); this.tilingTexture = this.texture; this.refreshTexture = false;
            };
            PIXI.TilingSprite.prototype._renderCanvas = function() { this.stock = true; };`);
        const s = vm.runInContext('new PIXI.TilingSprite()', env);
        const source = {width: 100, height: 80};
        Object.assign(s, {visible: true, alpha: 1, worldAlpha: 1, blendMode: 0, children: [],
            _width: 150, _height: 60, tilePosition: {x: -30, y: 10}, tileScale: {x: 1, y: 1},
            anchor: {x: 0, y: 0}, worldTransform: {a: 1, b: 0, c: 0, d: 1, tx: 0, ty: 0},
            texture: {frame: {width: 100, height: 80}, baseTexture: {source, width: 100, height: 80}}});
        const quads = [];
        const at = {x: 0, y: 0};
        const context = {setTransform() {}, scale() {}, translate(x, y) { at.x = x; at.y = y; },
            drawImage(src, a, b, w, h, x, y, dw, dh) {
                assert.equal(src, source);
                assert.deepEqual([w, h], [dw, dh]);
                assert(a >= 0 && b >= 0 && a + w <= 100 && b + h <= 80);
                quads.push([a, b, w, h, x + at.x, y + at.y]);
            }};
        return {env, s, quads, session: {context, resolution: 1, currentBlendMode: 0}};
    };
    const p = pixi(false);
    p.s.generateTilingTexture(true);
    assert.equal(vm.runInContext('asked.join()', p.env), 'false');
    p.s._renderCanvas(p.session);
    assert(!p.s.stock);
    let area = 0;
    for (let y = 0; y < 60; y++) for (let x = 0; x < 150; x++) {
        const hit = p.quads.filter((q) => x >= q[4] && x < q[4] + q[2] && y >= q[5] && y < q[5] + q[3]);
        assert.equal(hit.length, 1);
        const [a, b, , , qx, qy] = hit[0];
        assert.deepEqual([a + x - qx, b + y - qy], [(x + 30) % 100, (y + 70) % 80]);
        area++;
    }
    assert.equal(area, p.quads.reduce((n, q) => n + q[2] * q[3], 0));
    p.s.texture.frame = {width: 0, height: 0};      // nothing loaded yet
    p.s.tilingTexture = null; p.quads.length = 0;
    p.s._renderCanvas(p.session);
    assert.equal(p.quads.length, 0);
    p.s.texture.frame = {width: 2, height: 2};      // tiny repeats keep the pattern
    p.s.texture.baseTexture = {source: {}, width: 2, height: 2};
    p.s._renderCanvas(p.session);
    assert(p.s.stock);
    const gl = pixi(true);
    gl.s.generateTilingTexture(true);
    assert.equal(vm.runInContext('asked.join()', gl.env), 'true');
}
{   // MV 1.5+ / Pixi 4 & Pixi 5/7: adopt decoded image canvas when _renewCanvas
    // replaces a 1x1 placeholder created before load completed.
    for (const pixiMode of ['pixi4', 'pixi7']) {
        const env = {console: {log() {}}};
        env.window = env;
        vm.createContext(env);
        vm.runInContext(`
            function Scene_Boot() {} Scene_Boot.prototype.start = function() {};
            var SceneManager = { run: function() {} };
            var created = 0, released = 0;
            function makeCvs(w, h) {
                created++;
                var c = { width: w, height: h, draws: 0, __hrpgRelease: function() { released++; } };
                var ctx = { canvas: c, globalAlpha: 1, drawImage: function() { c.draws++; } };
                c.getContext = function() { return ctx; };
                return c;
            }
            function Bitmap() { this._url = ''; this._image = null; this.__canvas = null; this.__context = null; this.__baseTexture = null; }
            Bitmap.prototype._createCanvas = function(w, h) {
                if (!this.__canvas) this.__canvas = makeCvs(1, 1);
                this.__context = this.__canvas.getContext('2d');
                if (this._image && this._image.width > 0) {
                    this.__canvas.width = this._image.width;
                    this.__canvas.height = this._image.height;
                    this.__context.drawImage(this._image, 0, 0);
                } else {
                    this.__canvas.width = Math.max(w || 0, 1);
                    this.__canvas.height = Math.max(h || 0, 1);
                }
                if (this.__baseTexture && this.__baseTexture.resource) this.__baseTexture.resource.update();
                this._setDirty();
            };
            Bitmap.prototype._createBaseTexture = function(src) {
                if (${JSON.stringify(pixiMode)} === 'pixi7') {
                    var res = { source: src, updates: 0, update: function() { this.updates++; bt.width = this.source.width; bt.height = this.source.height; } };
                    var bt = { resource: res, width: src.width, height: src.height };
                    this.__baseTexture = bt;
                } else {
                    this.__baseTexture = { source: src, width: src.width, height: src.height, updates: 0, update: function() { this.updates++; } };
                }
            };
            Bitmap.prototype._setDirty = function() { this.dirty = true; };
            Bitmap.prototype._renewCanvas = function() {
                var img = this._image;
                if (img && this.__canvas && (this.__canvas.width < img.width || this.__canvas.height < img.height))
                    this._createCanvas();
            };
        `, env);
        vm.runInContext(source, env);
        vm.runInContext('SceneManager.run()', env);

        // Touch before load -> 1x1 placeholder + BaseTexture
        const res = vm.runInContext(`
            var b = new Bitmap();
            b._url = 'img/battlebacks1/Floor1.png';
            b._image = { width: 0, height: 0, __canvas: null };
            b._createCanvas();
            b._createBaseTexture(b.__canvas);
            var ph = b.__canvas;
            var decoded = makeCvs(1440, 810);
            b._image.width = 1440; b._image.height = 810; b._image.__canvas = decoded;
            b._renewCanvas();
            ({
                adopted: b.__canvas === decoded,
                draws: ph.draws + decoded.draws,
                released: released,
                btW: b.__baseTexture.width,
                btH: b.__baseTexture.height,
                btSrc: b.__baseTexture.resource ? b.__baseTexture.resource.source === decoded : b.__baseTexture.source === decoded,
                updates: b.__baseTexture.resource ? b.__baseTexture.resource.updates : b.__baseTexture.updates,
                renewAdopted: window.__hrpgImageAdopt.renewAdopted
            });
        `, env);
        assert.equal(res.adopted, true, pixiMode);
        assert.equal(res.draws, 0, pixiMode);
        assert.equal(res.released, 1, pixiMode);
        assert.deepEqual([res.btW, res.btH], [1440, 810], pixiMode);
        assert.equal(res.btSrc, true, pixiMode);
        assert.equal(res.updates, 1, pixiMode);
        assert.equal(res.renewAdopted, 1, pixiMode);

        // Off-switch disables placeholder adoption
        const offRes = vm.runInContext(`
            window.__hrpgFlags = { noRenewAdopt: true };
            var b2 = new Bitmap();
            b2._url = 'img/battlebacks2/Prison1.png';
            b2._image = { width: 0, height: 0, __canvas: null };
            b2._createCanvas();
            b2._createBaseTexture(b2.__canvas);
            var ph2 = b2.__canvas;
            var dec2 = makeCvs(1440, 810);
            b2._image.width = 1440; b2._image.height = 810; b2._image.__canvas = dec2;
            b2._renewCanvas();
            ({ adopted: b2.__canvas === dec2, draws: ph2.draws, w: ph2.width, h: ph2.height });
        `, env);
        assert.equal(offRes.adopted, false, pixiMode);
        assert.equal(offRes.draws, 1, pixiMode);
        assert.deepEqual([offRes.w, offRes.h], [1440, 810], pixiMode);

        // Two Bitmaps sharing one Image, incomplete Image, and resize() after adoption
        const edgeRes = vm.runInContext(`(function(){
            window.__hrpgFlags = {};
            var document = globalThis.document = { createElement: function() { return makeCvs(1, 1); } };
            Bitmap.prototype.resize = function(w, h) {
                this.__canvas.width = Math.max(w || 0, 1);
                this.__canvas.height = Math.max(h || 0, 1);
                if (this.__baseTexture) { this.__baseTexture.width = w; this.__baseTexture.height = h; }
            };
            // Re-run applyOnce on fresh env? Instead test resize detachment via separate env below.
            var sharedCvs = makeCvs(1000, 600);
            var sharedImg = { width: 1000, height: 600, complete: true, __canvas: sharedCvs };
            var ba = new Bitmap(); ba._url = 'img/enemies/Slime.png'; ba._image = sharedImg; ba._createCanvas();
            var bb = new Bitmap(); bb._url = 'img/enemies/Slime.png'; bb._image = sharedImg; bb._createCanvas();
            var incCvs = makeCvs(1000, 600);
            var incImg = { width: 1000, height: 600, complete: false, __canvas: incCvs };
            var bc = new Bitmap(); bc._url = 'img/pictures/Inc.png'; bc._image = incImg; bc._createCanvas();
            return {
                aAdopted: ba.__canvas === sharedCvs,
                bSeparate: bb.__canvas !== sharedCvs && bb.__canvas !== ba.__canvas,
                incNotAdopted: bc.__canvas !== incCvs
            };
        })()`, env);
        assert.equal(edgeRes.aAdopted, true, pixiMode);
        assert.equal(edgeRes.bSeparate, true, pixiMode);
        assert.equal(edgeRes.incNotAdopted, true, pixiMode);
    }
    // resize() after adoption detaches into a fresh canvas without mutating _image.__canvas
    {
        const env = { console: { log() {} } };
        env.window = env;
        vm.createContext(env);
        vm.runInContext(`
            function Scene_Boot() {} Scene_Boot.prototype.start = function() {};
            var SceneManager = { run: function() {} };
            function makeCvs(w, h) {
                var c = { width: w, height: h };
                var ctx = { canvas: c, globalAlpha: 1, drawImage: function() {} };
                c.getContext = function() { return ctx; };
                return c;
            }
            var document = { createElement: function() { return makeCvs(1, 1); } };
            function Bitmap() { this._url = ''; this._image = null; this.__canvas = null; this.__context = null; this.__baseTexture = null; this._paintOpacity = 255; }
            Bitmap.prototype._createCanvas = function() {};
            Bitmap.prototype._createBaseTexture = function(src) { this.__baseTexture = { source: src, width: src.width, height: src.height }; };
            Bitmap.prototype._setDirty = function() {};
            Bitmap.prototype.resize = function(w, h) {
                this.__canvas.width = Math.max(w || 0, 1);
                this.__canvas.height = Math.max(h || 0, 1);
                if (this.__baseTexture) { this.__baseTexture.width = w; this.__baseTexture.height = h; }
            };
        `, env);
        vm.runInContext(source, env);
        vm.runInContext('SceneManager.run()', env);
        const r = vm.runInContext(`(function(){
            var imgCvs = makeCvs(1440, 810);
            var img = { width: 1440, height: 810, complete: true, __canvas: imgCvs };
            var b = new Bitmap(); b._url = 'img/battlebacks1/F.png'; b._image = img;
            b._createCanvas();
            var adopted = b.__canvas === imgCvs;
            b.resize(64, 64);
            return {
                adopted: adopted,
                imgIntact: imgCvs.width === 1440 && imgCvs.height === 810,
                detached: b.__canvas !== imgCvs && b.__canvas.width === 64 && b.__baseTexture.source === b.__canvas
            };
        })()`, env);
        assert.equal(r.adopted, true);
        assert.equal(r.imgIntact, true);
        assert.equal(r.detached, true);
    }
}
console.log('ok');
