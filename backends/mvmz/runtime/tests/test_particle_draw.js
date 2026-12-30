// Particles in a plain container are placed and queued in one loop: the draws
// that reach the canvas must be the very ones of the ordinary walk, in order.
// Run with node tests/test_particle_draw.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs'), path = require('path'), vm = require('vm');
const src = fs.readFileSync(path.resolve(__dirname, '../src/pixi_walk_fast.js'), 'utf8');
const xf = fs.readFileSync(path.resolve(__dirname, 'test_pixi_transform_v4.js'), 'utf8');
// Stock Pixi 5 walks and Transform, as the transform test has them.
const tEnd = 'this._worldID++;\n        }\n    };\n';
const from = xf.slice(xf.indexOf('const rc5 = function'));
const stock = from.slice(0, from.indexOf(tEnd) + tEnd.length);

let seed = 5;
const rnd = n => (seed = (seed * 1103515245 + 12345) & 0x7fffffff, (seed >> 8) % n);

function build(off) {
    const ctx = { console: { log() {} }, assert, draws: [], paints: [], calls: 0 };
    ctx.window = ctx;
    if (off) ctx.__hrpgNoSwarm = true;
    vm.createContext(ctx);
    vm.runInContext(`${stock}
        function Container() { this.children = []; this.visible = true; this.renderable = true; this.alpha = 1; this.worldAlpha = 1;
            this._boundsID = 0; this.sortableChildren = false; this.transform = new TransformV5(); }
        Container.prototype.renderCanvas = rc5; Container.prototype.updateTransform = ut5;
        Container.prototype._renderCanvas = function(t) {};
        Container.prototype.calculateBounds = function() { this.bounds = this.children.map(c => [c.transform.worldTransform.tx, c.transform.worldTransform.ty, c.worldAlpha]); };
        Container.prototype.add = function(c) { this.children.push(c); c.parent = this; return c; };
        function Sprite() { Container.call(this); this.anchor = { _x: 0.5, _y: 0.5 }; this.tint = 0xFFFFFF; this.blendMode = 0; this._texture = null; this.pluginName = 'sprite'; }
        Sprite.prototype = Object.create(Container.prototype); Sprite.prototype.constructor = Sprite;
        Sprite.prototype._renderCanvas = function(t) { t.plugins.sprite.render(this); };
        function Particle() { Sprite.call(this); this.blendMode = 1; }
        Particle.prototype = Object.create(Sprite.prototype); Particle.prototype.constructor = Particle;
        function Late() { Particle.call(this); }           // a plugin's own particle that moves itself
        Late.prototype = Object.create(Particle.prototype); Late.prototype.constructor = Late;
        Late.prototype.updateTransform = function() { this.transform.position._x += 1; this.transform._localID++; Particle.prototype.updateTransform.call(this); };
        function CanvasRenderer(real) { this.context = real; this.resolution = 1; this.roundPixels = false; this._activeBlendMode = 0;
            this.blendModes = ['source-over', 'lighter', 'multiply', 'screen'];
            this.plugins = { sprite: { __hrpgCanvasSprite: true, render(s) { draws.push('plugin'); } } }; }
        CanvasRenderer.prototype.render = function(root) { root.updateTransform(); if (this.between) this.between(root); root.renderCanvas(this); };
        PIXI = { SCALE_MODES: { NEAREST: 0, LINEAR: 1 }, Container, Sprite, Transform: TransformV5, CanvasRenderer, particles: { Particle } };
        Late_ = Late;`, ctx);
    vm.runInContext(src, ctx);
    assert.equal(ctx.__hrpgWalkFast.drawBatch.on, true);
    ctx.real = { canvas: { width: 960, height: 544 }, globalCompositeOperation: 'source-over', globalAlpha: 1, setTransform() {},
        __hrpgDrawBatch(srcs, rec, n) {
            const s = [];
            for (let i = 0; i < n; i++) {
                const r = Array.from(rec.subarray(i * 16, i * 16 + 16)), back = Math.floor(r[15] / 536870912);
                assert(back <= i);
                s[i] = back ? s[i - back] : srcs[i];
                assert(s[i], 'every draw has its picture');
                r[15] %= 536870912;   // blend, tint and the smooth mark stay
                ctx.draws.push([s[i].id].concat(r.slice(0, 12).map(Math.fround), r.slice(12, 16).map(v => Math.fround(v))).join(' '));
            }
        } };
    ctx.gl = new ctx.PIXI.CanvasRenderer(ctx.real);
    return ctx;
}
const textures = [0, 1, 2].map(i => ({ valid: true, rotate: 0, _frame: { x: i, y: 0, width: i === 2 ? 20 : 32 + i, height: i === 2 ? 21 : 32 }, orig: { width: 32 + i, height: 32 },
    trim: i === 2 ? { x: 2, y: 3, width: 20, height: 21 } : null, baseTexture: { resolution: 1, scaleMode: i ? 1 : 0, source: { id: 'p' + i, width: 64, height: 64 } } }));
textures.forEach(t => { t.frame = t._frame; });

const sides = [build(true), build(false)];
let compared = 0, swarmed = 0;
for (let round = 0; round < 1000; round++) {
    const at = seed, out = [];
    for (const o of sides) {
        seed = at;
        o.draws.length = 0;
        o.gl.roundPixels = rnd(4) === 0;
        const { Container, Sprite } = o.PIXI, Particle = o.PIXI.particles.Particle;
        const root = new Container(); root.parent = { transform: new Container().transform, worldAlpha: 1 };
        const box = root.add(new Container()), t0 = box.transform;
        const place = (t, far) => {
            t.position._x = rnd(far) - far / 6 + rnd(10) / 7; t.position._y = rnd(far) - far / 6;
            t.scale._x = (rnd(30) - 3) / 10; t.scale._y = (rnd(30) - 3) / 10;
            if (rnd(2)) { const v = rnd(628) / 100; t._cx = Math.cos(v); t._sx = Math.sin(v); t._cy = -Math.sin(v); t._sy = Math.cos(v); }
            if (rnd(5) === 0) t.pivot._x = rnd(9);
            t._localID++;
        };
        if (rnd(2)) place(t0, 100);
        box.alpha = rnd(6) ? 1 : rnd(3) / 2;
        const n = 2 + rnd(30);
        for (let i = 0; i < n; i++) {
            const odd = rnd(12);
            const p = box.add(i && odd === 0 ? new Sprite() : i && odd === 1 ? new o.Late_() : new Particle());
            place(p.transform, 1400);
            p._texture = p.texture = textures[rnd(3)];
            p.alpha = rnd(11) / 10; p.tint = rnd(3) ? rnd(0x1000000) : 0xFFFFFF;
            if (odd === 2) p.blendMode = rnd(4);
            if (odd === 3) p.visible = false;
            if (odd === 4) p.renderable = false;
            if (odd === 5) { const c = p.add(new Particle()); c._texture = textures[0]; place(c.transform, 90); }
        }
        root.add(new Sprite())._texture = textures[1];
        // A filter that asks for the bounds between placing and drawing gets the true ones.
        o.gl.between = rnd(3) === 0 ? () => { box.calculateBounds(); } : null;
        const before = o.__hrpgWalkFast.drawBatch.swarmed;
        o.gl.render(root);
        for (const c of box.children) { c.transform.position._x += 3; c.transform._localID++; }
        o.gl.render(root);
        root.updateTransform();   // not drawing: everything is placed
        out.push({ draws: o.draws.slice(), bounds: box.bounds, end: [o.real.globalAlpha, o.real.globalCompositeOperation],
            placed: box.children.map(c => Object.values(c.transform.worldTransform).concat(c.worldAlpha)) });
        if (o === sides[1]) swarmed += o.__hrpgWalkFast.drawBatch.swarmed - before;
        else assert.equal(o.__hrpgWalkFast.drawBatch.swarmed, 0, 'the off switch');
    }
    // Draws wholly outside may be left out by either side.
    const seen = l => l.filter(d => {
        const v = d.split(' ').slice(1).map(Number), X = [], Y = [];
        for (const x of [v[4], v[4] + v[6]]) for (const y of [v[5], v[5] + v[7]]) { X.push(v[8] * x + v[10] * y + v[12]); Y.push(v[9] * x + v[11] * y + v[13]); }
        return Math.max(...X) >= 0 && Math.min(...X) <= 960 && Math.max(...Y) >= 0 && Math.min(...Y) <= 544;
    });
    assert.deepEqual(seen(out[1].draws), seen(out[0].draws), 'round ' + round);
    assert.equal(JSON.stringify(out[1].bounds), JSON.stringify(out[0].bounds), 'bounds, round ' + round);
    assert.equal(JSON.stringify(out[1].placed), JSON.stringify(out[0].placed), 'placed, round ' + round);
    assert.equal(JSON.stringify(out[1].end), JSON.stringify(out[0].end));
    compared += seen(out[0].draws).length;
    for (const d of out[1].draws) assert.equal(+d.split(' ').pop() >= 268435456, d[1] !== '0', 'smooth pictures are marked');
}
assert(swarmed > 3000 && compared > 3000, swarmed + ' ' + compared);
console.log('particle draw ok (' + compared + ' draws compared, ' + swarmed + ' in one loop)');
