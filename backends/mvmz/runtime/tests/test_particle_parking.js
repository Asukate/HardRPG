// An endless particle emitter stands still while everything it draws is off
// the screen, and runs again before it can be seen or when it is changed. One
// that is in sight moves once per drawn frame, by the time that passed (#70).
// Run with node tests/test_particle_parking.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs'), path = require('path'), vm = require('vm');
const src = fs.readFileSync(path.resolve(__dirname, '../src/pixi_walk_fast.js'), 'utf8');

function Container() {}
Container.prototype.renderCanvas = function() {};
Container.prototype.updateTransform = function() {};
function Emitter() {}
Emitter.prototype.update = function(dt) { this.updates = (this.updates || 0) + 1; this.time = (this.time || 0) + dt; };
Emitter.prototype.cleanup = function() { this.cleaned = true; };
function load(PIXI) {
    const ctx = { console: { log() {} }, Graphics: { width: 800, height: 600 }, PIXI };
    ctx.window = ctx;
    vm.createContext(ctx);
    vm.runInContext(src, ctx);
}
load({ Container, particles: { Emitter, ParticleUtils: {} } });

const DT = 1 / 60;
// Twenty 32x32 particles spread 40 pixels around x, y.
function make(x, y, opts) {
    const e = new Emitter();
    const world = { a: 1, b: 0, c: 0, d: 1, tx: 0, ty: 0 };
    const node = v => ({ value: v, next: { value: v, next: null } });
    const rgb = { r: 1, g: 1, b: 1 };
    Object.assign(e, { _emit: true, _autoUpdate: false, _emitterLife: -1, _frequency: 0.05,
        minLifetime: 1, maxLifetime: 1, maxParticles: 500, particlesPerWave: 1, spawnChance: 1,
        ownerPos: { x, y }, spawnPos: { x: 0, y: 0 }, acceleration: { x: 0, y: 0 },
        startAlpha: node(1), startSpeed: node(5), startScale: node(1), startColor: node(rgb),
        particleImages: [], particleConstructor: function() {} }, opts);
    const list = [];
    for (let i = 0; i < 20; i++) list.push({ position: { x: x - 40 + 4 * i, y: y - 40 + 4 * i }, scale: { x: 1, y: 1 },
        anchor: { x: 0.5, y: 0.5 }, _texture: { orig: { width: 32, height: 32 } }, next: null });
    list.forEach((p, i) => { p.next = list[i + 1] || null; });
    e._activeParticlesFirst = list[0];
    e.particleCount = list.length;
    e._parent = { children: list, visible: true, renderable: true, position: { x: 0, y: 0 }, scale: { x: 1, y: 1 },
        rotation: 0, parent: { transform: { worldTransform: world } } };
    e.world = world;
    return e;
}
function run(e, n) { const before = e.updates || 0; for (let i = 0; i < n; i++) e.update(DT); return (e.updates || 0) - before; }
const parked = e => !e._parent.renderable && run(e, 1) === 0;

// On screen, or with only an edge of it on screen: never parked.
for (const x of [400, 0, -40, -60, 860]) assert.equal(run(make(x, 300), 600), 600, 'in sight at ' + x);
// Off each side: parked after a full life, not before.
for (const [x, y] of [[-80, 300], [900, 300], [400, -80], [400, 700]]) {
    const e = make(x, y);
    assert.equal(run(e, 75), 75, 'runs in first');
    run(e, 60);
    assert.ok(parked(e), 'parked at ' + x + ',' + y);
}
function rested(opts) { const e = make(-200, 300, opts); run(e, 200); assert.ok(parked(e)); return e; }
// Awake in the same update that brings it to the screen, by its own container or the camera.
let e = rested(); e._parent.position.x = 150; assert.equal(run(e, 1), 1);
assert.ok(e._parent.renderable && !Object.prototype.hasOwnProperty.call(e._parent, 'updateTransform'));
e = rested(); e.world.tx = 150; assert.equal(run(e, 1), 1); assert.ok(e._parent.renderable);
// Moved but still out of sight: stays parked.
e = rested(); e._parent.position.x = -50; assert.equal(run(e, 60), 0);
// Changed, stopped, emptied: awake.
for (const change of [e => { e._frequency = 0.1; }, e => { e.ownerPos.x += 1; }, e => { e._emit = false; },
    e => { e.startScale.next.value = 9; }, e => { e.startSpeed = { value: 1, next: null }; },
    e => { e._activeParticlesFirst.position.x += 5; }]) {
    e = rested(); change(e); assert.equal(run(e, 1), 1, String(change)); assert.ok(e._parent.renderable);
}
e = rested(); e.cleanup(); assert.ok(e.cleaned && e._parent.renderable);
// Not endless, updating itself, or impossible to measure: never parked.
for (const o of [{ _emitterLife: 5 }, { _autoUpdate: true }, { maxLifetime: 60 }]) assert.equal(run(make(-500, 300, o), 400), 400);
e = make(-500, 300); e._activeParticlesFirst.position.x = NaN; assert.equal(run(e, 400), 400);
e = make(-500, 300); e._parent.rotation = 1; assert.equal(run(e, 400), 400);
// An emitter that keeps moving never looks the same twice.
e = make(-500, 300); for (let i = 0; i < 300; i++) { e.ownerPos.x -= 1; assert.equal(run(e, 1), 1); }

// With a renderer: one move per drawn frame, by all the time that passed.
Emitter.prototype.update = function(dt) { this.updates = (this.updates || 0) + 1; this.time = (this.time || 0) + dt; };
let draws = 0;
function CanvasRenderer() {}
CanvasRenderer.prototype.render = function() { draws++; return 'drawn'; };
load({ Container, CanvasRenderer, particles: { Emitter, ParticleUtils: {} } });
const screen = new CanvasRenderer(), near = (a, b) => assert.ok(Math.abs(a - b) < 1e-9, a + ' ' + b);
e = make(400, 300);
for (let f = 0; f < 50; f++) {
    for (let i = 0; i < 4; i++) e.update(DT);
    assert.equal(e.updates || 0, f);
    assert.equal(screen.render('stage'), 'drawn');
    assert.equal(e.updates, f + 1);
}
near(e.time, 200 * DT);
screen.render('stage'); assert.equal(e.updates, 50);
// Nothing drawn for long: moves anyway, no time lost.
e = make(400, 300); run(e, 60); assert.ok(e.updates >= 4 && e.updates < 10); screen.render(); near(e.time, 60 * DT);
// Stopped between two frames: moves at once, with the time it was owed.
e = make(400, 300); run(e, 3); e._emit = false; assert.equal(run(e, 1), 1); near(e.time, 4 * DT);
screen.render(); near(e.time, 4 * DT);
// Not endless: every update, as before.
e = make(400, 300, { _emitterLife: 5 }); assert.equal(run(e, 10), 10);
// Emptied while owed time: not moved again. Parked and back in sight: drawn moved.
e = make(400, 300); run(e, 2); e.cleanup(); const u = e.updates || 0; screen.render(); assert.equal(e.updates || 0, u);
e = make(-200, 300);
for (let i = 0; i < 200; i++) { e.update(DT); screen.render(); }
assert.ok(!e._parent.renderable); e._parent.position.x = 150; const v = e.updates;
e.update(DT); screen.render(); assert.ok(e._parent.renderable); assert.equal(e.updates, v + 1);
console.log('particle parking OK');
