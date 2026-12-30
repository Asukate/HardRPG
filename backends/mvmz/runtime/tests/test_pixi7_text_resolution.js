// A Pixi 7 text drawn at resolution 2 takes four times the memory, and the
// canvas renderer draws the scene at 1 anyway.
// Run with node tests/test_pixi7_text_resolution.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs'), path = require('path'), vm = require('vm');
class Text {
    constructor() { this._resolution = 1; this.dirty = false; }
    get resolution() { return this._resolution; }
    set resolution(v) {
        if (this._resolution === v) return;
        this._resolution = v; this.dirty = true;
    }
}
class Container {}
const ctx = { console, PIXI: { Text, Container, Transform: class {}, Matrix: class {}, Renderer: function () {} } };
ctx.window = ctx.globalThis = ctx;
vm.createContext(ctx);
vm.runInContext(fs.readFileSync(path.resolve(__dirname, '../src/pixi7_canvas.js'), 'utf8'), ctx);
const t = new Text();
t.resolution = 2;
assert.equal(t.resolution, 1);
assert.equal(t.dirty, false, 'nothing to draw again');
t.resolution = 0.5;
assert.equal(t.resolution, 0.5);
assert.equal(t.dirty, true);
console.log('pixi 7 text resolution: ok');
