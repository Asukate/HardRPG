// Pixi's canvas renderer must blend like its WebGL renderer, which games use
// on a PC: modes 4-16 are the normal blend, 0-3 and 17+ keep their own (#126).
// Run with node tests/test_webgl_blend_modes.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs'), path = require('path'), vm = require('vm');
const src = n => fs.readFileSync(path.resolve(__dirname, '../src', n), 'utf8');

function Container() {}
Container.prototype.renderCanvas = function() {};
Container.prototype.updateTransform = function() {};
function CanvasRenderer() {
    this.blendModes = ['source-over', 'lighter', 'multiply', 'screen', 'overlay', 'darken',
        'lighten', 'color-dodge', 'color-burn', 'hard-light', 'soft-light', 'difference',
        'exclusion', 'hue', 'saturation', 'color', 'luminosity'];
    this.blendModes[20] = 'source-in';
}
let seen;
CanvasRenderer.prototype.render = function(a, b) { seen = [this, a, b, this.blendModes.slice()]; return 7; };
const ctx = { console, PIXI: { Container, CanvasRenderer } };
ctx.window = ctx;
vm.createContext(ctx);
vm.runInContext(src('pixi_walk_fast.js'), ctx);

const r = new CanvasRenderer(), keys = Object.keys(r.blendModes).length;
assert.equal(r.render('stage', 'texture'), 7);
assert.deepEqual([seen[0] === r, seen[1], seen[2]], [true, 'stage', 'texture']);
assert.deepEqual(seen[3].slice(0, 4), ['source-over', 'lighter', 'multiply', 'screen']);
for (let i = 4; i <= 16; i++) assert.equal(seen[3][i], 'source-over', 'mode ' + i);
assert.equal(seen[3][20], 'source-in');
assert.equal(Object.keys(r.blendModes).length, keys, 'no visible mark on the table');
// A plugin that sets its own mode afterwards keeps it.
r.blendModes[10] = 'xor';
r.render();
assert.equal(r.blendModes[10], 'xor');

// The Pixi 7 canvas renderer has its own table.
const s7 = src('pixi7_canvas.js');
const a = s7.indexOf('var BLEND_TO_GCO = ['), b = s7.indexOf('function hexColor');
assert.ok(a > 0 && b > a);
const t7 = vm.runInNewContext(s7.slice(a, b) + '; BLEND_TO_GCO');
assert.deepEqual(Array.from(t7), ['source-over', 'lighter', 'multiply', 'screen'].concat(Array(13).fill('source-over')));
console.log('webgl blend modes: ok');
