// Images MV keeps for later stay below a limit (__hrpgCapImageCache in
// src/polyfills.js), also in MV 1.3 and 1.4, whose CacheMap keeps them all.
// Run with node tests/test_image_cache_cap.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs'), path = require('path'), vm = require('vm');
const all = fs.readFileSync(path.resolve(__dirname, '../src/polyfills.js'), 'utf8');
const at = all.indexOf('globalThis.__hrpgCapImageCache = ');
const code = at < 0 ? 'globalThis.__hrpgCapImageCache = function() {};' : all.slice(at);

// MV 1.3's cache, and its loadNormalBitmap.
const stock = `
function CacheEntry(cache, key, item) { this.cache = cache; this.key = key; this.item = item; this.cached = false; }
CacheEntry.prototype.free = function(byTTL) { this.freedByTTL = byTTL || false; if (this.cached) { this.cached = false; delete this.cache._inner[this.key]; } };
CacheEntry.prototype.allocate = function() { if (!this.cached) { this.cache._inner[this.key] = this; this.cached = true; } return this; };
function CacheMap(manager) { this.manager = manager; this._inner = {}; }
CacheMap.prototype.getItem = function(key) { var entry = this._inner[key]; return entry ? entry.item : null; };
CacheMap.prototype.setItem = function(key, item) { return new CacheEntry(this, key, item).allocate(); };
var reads = [], ready = true;
var ImageManager = { cache: null, loadNormalBitmap: function(path) {
    var bitmap = this.cache.getItem(path);
    if (!bitmap) {
        reads.push(path);
        bitmap = { width: 1000, height: 1000, ok: ready, isReady: function() { return this.ok; } };
        this.cache.setItem(path, bitmap);
    }
    return bitmap;
} };
ImageManager.cache = new CacheMap(ImageManager);`;
const w = {};
w.window = w;
vm.createContext(w);
vm.runInContext(stock + code, w);
w.__hrpgCapImageCache(3e6);
const load = n => w.ImageManager.loadNormalBitmap(n), kept = () => Object.keys(w.ImageManager.cache._inner).sort().join('');
['a', 'b', 'c'].forEach(load);
assert.equal(kept(), 'abc');
load('a');                       // asked for again: b is now the oldest
load('d');
assert.equal(kept(), 'acd');
load('b');                       // read again
assert.deepEqual(Array.from(w.reads), ['a', 'b', 'c', 'd', 'b']);
assert.equal(kept(), 'abd');
// Reserved images and images still loading are never let go.
w.ImageManager.cache._inner.a.isReserved = true;
w.ready = false;
load('e'); load('f');
w.ready = true;
load('g'); load('h');
assert.equal(kept(), 'aefh');

// MV 1.5 and later: ImageCache, whose limit a plugin raises.
const m = { ImageCache: function() {} };
m.window = m;
m.ImageCache.limit = 1e7;
m.ImageCache.prototype._truncateCache = function() { return m.ImageCache.limit; };
vm.createContext(m);
vm.runInContext(code, m);
m.__hrpgCapImageCache(3e6);
m.ImageCache.limit = 2e8;
assert.equal(new m.ImageCache()._truncateCache(), 3e6);

// A picture counts with the memory it takes (canvas.__hrpgStoredPixels), unless
// the bitmap also has a full-size canvas of its own.
const pic = stored => ({ __hrpgStoredPixels: () => stored });
w.ready = true;
w.ImageManager.cache._inner = {};
w.reads.length = 0;
w.ImageManager.loadNormalBitmap = function(p, image, own) {
    let b = this.cache.getItem(p);
    if (!b) {
        w.reads.push(p);
        b = { width: 1000, height: 1000, isReady: () => true, _image: { __canvas: image } };
        if (own) b._canvas = own === true ? {} : image;
        this.cache.setItem(p, b);
    }
    return b;
};
for (let i = 0; i < 20; i++) w.ImageManager.loadNormalBitmap('l' + i, pic(1e5));
for (let i = 0; i < 20; i++) w.ImageManager.loadNormalBitmap('l' + i, pic(1e5), 'same');
assert.equal(w.reads.length, 20);                      // 2 of 3 million used
w.ImageManager.loadNormalBitmap('x', pic(0));          // 0: its size
w.ImageManager.loadNormalBitmap('y', pic(1e5), true);  // its size too
assert.equal(Object.keys(w.ImageManager.cache._inner).length, 12);

// The same in MV 1.5 and 1.6, whose own _truncateCache is recognised.
const source = `
function ImageCache() { this._items = {}; }
ImageCache.limit = 10 * 1000 * 1000;
ImageCache.prototype._truncateCache = function(){
    var items = this._items;
    var sizeLeft = ImageCache.limit;

    Object.keys(items).map(function(key){
        return items[key];
    }).sort(function(a, b){
        return b.touch - a.touch;
    }).forEach(function(item){
        if(sizeLeft > 0 || this._mustBeHeld(item)){
            var bitmap = item.bitmap;
            sizeLeft -= bitmap.width * bitmap.height;
        }else{
            delete items[item.key];
        }
    }.bind(this));
};
ImageCache.prototype._mustBeHeld = function(item) { return !!item.held; };`;
for (const [text, small, kept15] of [[source, true, 30], [source, false, 3],
                                      [source.replace('var sizeLeft', 'var other = 0, sizeLeft'), true, 3]]) {
    const n = {};
    n.window = n;
    vm.createContext(n);
    vm.runInContext(text + code, n);
    n.__hrpgCapImageCache(3e6);
    const cache = new n.ImageCache();
    let touched = 0;
    for (let i = 0; i < 30; i++) {
        const bitmap = { width: 1000, height: 1000, _image: { __canvas: pic(small ? 9e4 : 0) } };
        // Reading it would make the canvas.
        Object.defineProperty(Object.setPrototypeOf(bitmap, { get _canvas() { touched++; return {}; } }), 'x', {});
        cache._items['k' + i] = { bitmap, touch: i, key: 'k' + i };
    }
    cache._truncateCache();
    const keys = Object.keys(cache._items);
    assert.equal(keys.length, kept15);
    assert(keys.includes('k29') && touched === 0);     // the last used stay
}
console.log('image cache cap: ok');
