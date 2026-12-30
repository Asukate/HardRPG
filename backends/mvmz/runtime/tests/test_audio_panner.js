// PannerNode / AudioListener in polyfills.js: every method and property a
// browser has, and the distance volume of the Web Audio specification reaching
// the native mixer (issue 116). node tests/test_audio_panner.js
'use strict';
const assert = require('assert').strict, fs = require('fs'), path = require('path'), vm = require('vm');
const source = fs.readFileSync(path.resolve(__dirname, '../src/polyfills.js'), 'utf8');
const from = source.indexOf('// PannerNode and AudioListener.');
const to = source.indexOf('// HardRPG pad mapper.', from);
assert(from >= 0 && to > from, 'block not found');

// Stand-in for the native context: same node shape and volume walk.
function node(extra) {
    return Object.assign({ connect(n) { this.__out = n; }, disconnect() { this.__out = null; } }, extra);
}
const nativeParam = v => ({ value: v, setValueAtTime(x) { this.value = x; return this; }, linearRampToValueAtTime(x) { this.value = x; return this; } });
function Native() {
    return {
        currentTime: 0, destination: node(),
        createGain: () => node({ gain: nativeParam(1) }),
        createPanner: () => node({}),
        createBufferSource: () => node({
            start() { this.playing = true; this.volume = this.chain(); }, stop() { this.playing = false; },
            chain() { let v = 1; for (let n = this; n; n = n.__out) if (n.gain) v *= n.gain.value; return v; },
            __refreshVolume() { if (!this.playing) return -1; this.updates = (this.updates || 0) + 1; return this.volume = this.chain(); }
        })
    };
}
const G = { AudioContext: Native, webkitAudioContext: Native };
vm.runInNewContext('var globalThis = this.G;' + source.slice(from, to), { G, setTimeout, TypeError, RangeError, WeakRef });
const ctx = new G.AudioContext();
assert.equal(G.webkitAudioContext, G.AudioContext);
const near = (a, b) => assert(Math.abs(a - b) < 1e-9, a + ' != ' + b);

function play() {
    const s = ctx.createBufferSource(), g = ctx.createGain(), p = ctx.createPanner();
    s.connect(g); g.connect(p); p.connect(ctx.destination);
    return { s, g, p };
}
// Whole surface.
const p0 = ctx.createPanner();
for (const m of ['setPosition', 'setOrientation', 'setVelocity']) assert.equal(typeof p0[m], 'function', m);
for (const k of ['positionX', 'positionY', 'positionZ', 'orientationX', 'orientationY', 'orientationZ']) assert.equal(typeof p0[k].setValueAtTime, 'function', k);
for (const m of ['setPosition', 'setOrientation', 'setVelocity']) assert.equal(typeof ctx.listener[m], 'function', m);
for (const k of ['positionX', 'forwardZ', 'upY']) assert.equal(typeof ctx.listener[k].value, 'number', k);
p0.setOrientation(0, 0, 0);
assert.equal(p0.orientationX.value, 0);

// Stock MV pan keeps full volume at any pan.
const a = play();
for (const x of [-1, -0.5, 0, 0.3, 1]) { a.p.setPosition(x, 0, 1 - Math.abs(x)); a.s.start(); near(a.s.volume, 1); }

// MBS_SoundEmittance: linear model, moves while it plays.
const b = play();
b.g.gain.setValueAtTime(0.5, 0);
b.p.distanceModel = 'linear'; b.p.panningModel = 'HRTF'; b.p.setOrientation(0, 0, 0);
b.p.setPosition(0, 0, 0);
b.s.start(); near(b.s.volume, 0.5);
b.p.maxDistance = 9;
b.p.setPosition(3, 0, 4); near(b.s.volume, 0.5 * (1 - 4 / 8));
b.p.setPosition(30, 0, 40); near(b.s.volume, 0);
const before = a.s.updates || 0;
b.p.setPosition(0, 0, 5); near(b.s.volume, 0.25);
assert.equal(a.s.updates || 0, before, 'other sounds are left alone');
b.g.gain.setValueAtTime(1, 0); near(b.s.volume, 0.5);
ctx.listener.setPosition(0, 0, 5); near(b.s.volume, 1);
ctx.listener.setPosition(0, 0, 0); near(b.s.volume, 0.5);

// Other models.
b.p.distanceModel = 'inverse'; near(b.s.volume, 1 / 5);
b.p.distanceModel = 'exponential'; near(b.s.volume, 1 / 5);
b.p.distanceModel = 'nonsense'; assert.equal(b.p.distanceModel, 'exponential');
assert.throws(() => { b.p.maxDistance = -1; }, RangeError);
b.s.stop();
b.p.setPosition(1, 0, 0);
console.log('audio panner checks passed');
