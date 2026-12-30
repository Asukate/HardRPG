// Exercise the runtime cache with scene collectors that dispose generated bitmaps.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const source = fs.readFileSync(require('node:path').join(__dirname,'../src/mv_logic_fast.js'), 'utf8');
const begin = source.indexOf('var wbSkinCache =');
const end = source.indexOf('var origBackRef =', begin);
assert(begin >= 0 && end > begin);
let allocations = 0;
class Bitmap {
    constructor(w, h) {
        allocations++;
        this._canvas = {width:w, height:h};
        this._baseTexture = {hasLoaded:true, source:this._canvas};
    }
    blt() {}
    adjustTone() {}
}
const PIXI = {Rectangle:class {}, Texture:class {constructor(base) {this.baseTexture = base;}}};
const lookup = vm.runInNewContext(source.slice(begin, end) + '\ngetGpuWinBackEntry;', {Bitmap, PIXI});
const skin = {isReady:()=>true};
const get = () => lookup(skin, 0, 0, 0);
const first = get();
assert.equal(first, get());
assert.equal(allocations, 2);
first.bg._baseTexture.hasLoaded = false;
first.bg._canvas.width = 1;
const second = get();
assert.notEqual(second, first);
assert.equal(second.bg._canvas.width, 96);
assert.equal(second, get());
second.pat._baseTexture.hasLoaded = false;
const third = get();
assert.notEqual(third, second);
assert.equal(third.patTex.baseTexture, third.pat._baseTexture);
assert.equal(third, get());
assert.equal(allocations, 6);
assert.notEqual(lookup(skin, 10, -5, 1), third);
assert.equal(third, get());
// liply_GC frees every bitmap it does not find in the scene, also mid-scene.
Bitmap.prototype.free = function() {
    this._baseTexture.destroy();
    this._baseTexture.hasLoaded = false;
    this._canvas.width = 0;
};
for (const tile of [third.bg, third.pat]) {
    tile.free();
    assert.equal(tile._canvas.width, 96);
    assert.equal(tile._baseTexture.hasLoaded, true);
}
assert.equal(third, get());
console.log('window cache survives plugin disposal of the gradient or pattern');
