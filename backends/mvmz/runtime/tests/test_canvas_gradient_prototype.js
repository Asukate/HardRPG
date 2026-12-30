// Check the CanvasGradient prototype patch in src/polyfills.js: a gradient object
// returned by the native context must inherit CanvasGradient.prototype so a plugin
// that extends the prototype reaches the gradient (Community_Lighting ->
// addTransparentColorStops, Harem in Another World, issue 72).
// Run with: node tests/test_canvas_gradient_prototype.js  (from backends/mvmz/runtime)
'use strict';
const assert = require('assert').strict;
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const source = fs.readFileSync(path.resolve(__dirname, '../src/polyfills.js'), 'utf8');
const marker = '// ---- CanvasGradient prototype on create*Gradient results';
const from = source.indexOf(marker);
assert(from >= 0, 'gradient patch block not found in polyfills.js');
const block = source.slice(from);

// Native context stand-in: returns a plain object with an own addColorStop, like
// jsbridge.cpp's createRadialGradient does.
function makeNativeGradient() {
    const grad = { __ctx: true };
    grad.addColorStop = function (offset, color) { this.stops = this.stops || []; this.stops.push([offset, color]); };
    return grad;
}
const proto = {
    createLinearGradient: function () { return makeNativeGradient(); },
    createRadialGradient: function () { return makeNativeGradient(); },
};
function CanvasGradient() {}
const ctx = Object.create(proto);
const canvas = { width: 1, height: 1, getContext: () => ctx };
const sandbox = { document: { createElement: () => canvas }, CanvasGradient: CanvasGradient };
sandbox.globalThis = sandbox;
vm.runInNewContext(block, sandbox);

// a plugin extends the prototype before asking the context for a gradient
CanvasGradient.prototype.addTransparentColorStops = function (brightness, c1, c2) {
    this.addColorStop(0, c1);
    this.addColorStop(1, c2);
    return 'transparent-stops';
};

const grad = ctx.createRadialGradient(0, 0, 0, 0, 0, 100);
assert.equal(Object.getPrototypeOf(grad), CanvasGradient.prototype, 'gradient inherits CanvasGradient.prototype');
assert.equal(typeof grad.addTransparentColorStops, 'function', 'prototype extension visible on the gradient');
assert.equal(grad.addTransparentColorStops(0, '#fff', '#000'), 'transparent-stops');
assert.deepEqual(grad.stops, [[0, '#fff'], [1, '#000']], 'own addColorStop still reaches the native object');
assert.equal(typeof CanvasGradient.prototype.addColorStop, 'function', 'addColorStop exposed on the prototype');

// wrapping twice (a second polyfills run) must not double-wrap
const wrapped = proto.createRadialGradient;
vm.runInNewContext(block, sandbox);
assert.equal(proto.createRadialGradient, wrapped, 'second run keeps the same wrapper');

console.log('canvas-gradient-prototype: ok');
