// A menu or battle starts without waiting for the pictures only the map before
// it asked for (installOwnPictures in src/mv_window_release.js).
// Run with node tests/test_own_pictures.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict, fs = require('fs'), path = require('path'), vm = require('vm');
const all = fs.readFileSync(path.resolve(__dirname, '../src/mv_window_release.js'), 'utf8');
const from = all.indexOf('    function installOwnPictures() {'), to = all.indexOf('\n    }\n', from) + 7;
assert(from > 0 && to > from);
const mvManager = `
function ImageCache() { this._items = {}; }
ImageCache.prototype.isReady = function(){
    var items = this._items;
    return !Object.keys(items).some(function(key){
        return !items[key].bitmap.isRequestOnly() && !items[key].bitmap.isReady();
    });
};
var ImageManager = { _imageCache: new ImageCache() };
ImageManager.loadBitmap = function(folder, name) { return this.loadNormalBitmap(folder + name + '.png', 0); };
ImageManager.loadNormalBitmap = function(path, hue) {
    var items = this._imageCache._items, key = path + ':' + hue;
    if (!items[key]) items[key] = { bitmap: new Bitmap(), key: key };
    return items[key].bitmap;
};
ImageManager.isReady = function() {
    return this._imageCache.isReady();
};`;
const mzManager = `
var ImageManager = { _cache: {}, _system: {} };
ImageManager.loadBitmap = function(folder, name) { return this.loadBitmapFromUrl(folder + name + '.png'); };
ImageManager.loadBitmapFromUrl = function(url) {
    var cache = url.includes("/system/") ? this._system : this._cache;
    if (!cache[url]) cache[url] = new Bitmap();
    return cache[url];
};
ImageManager.isReady = function() {
    for (const cache of [this._cache, this._system]) {
        for (const url in cache) {
            const bitmap = cache[url];
            if (bitmap.isError()) {
                this.throwLoadError(bitmap);
            }
            if (!bitmap.isReady()) {
                return false;
            }
        }
    }
    return true;
};
ImageManager.throwLoadError = function() { throw new Error('LoadError'); };`;
function world(mz, change) {
    const w = { console: { log() {} } };
    w.window = w;
    vm.createContext(w);
    vm.runInContext(`
function Bitmap() { this.ready = this.error = this.weak = false; }
Bitmap.prototype.isReady = function() { return this.ready; };
Bitmap.prototype.isError = function() { return this.error; };
Bitmap.prototype.isRequestOnly = function() { return this.weak; };
function Scene_Map() {} function Scene_MenuBase() {} function Scene_Title() {} function Scene_Battle() {}
function Scene_Menu() {} Scene_Menu.prototype = Object.create(Scene_MenuBase.prototype);
Scene_Menu.prototype.constructor = Scene_Menu;
var SceneManager = { _scene: new Scene_Map(), goto: function(c) { this._next = c && new c(); } };
function enter() { SceneManager._scene = SceneManager._next; started(false); }
function started(v) { ${mz ? 'SceneManager._scene._started = v' : 'SceneManager._sceneStarted = v'}; }
started(true);
${mz ? mzManager : mvManager}
${change || ''}
var stock = ImageManager.isReady;
${all.slice(from, to)}
installOwnPictures();`, w);
    w.run = code => vm.runInContext(code, w);
    return w;
}
for (const mz of [false, true]) {
    for (const scene of ['Scene_Menu', 'Scene_Battle']) {
        const w = world(mz);
        w.run(`var hero = ImageManager.loadBitmap('img/characters/', 'Hero'), tiles = ImageManager.loadBitmap('img/tilesets/', 'T'),
               face = ImageManager.loadBitmap('img/faces/', 'F'); SceneManager.goto(${scene})`);
        assert.equal(w.run('ImageManager.isReady()'), false);        // still the map
        w.run(`enter(); ImageManager.loadBitmap('img/characters/', 'Hero')`);
        assert.equal(w.run('ImageManager.isReady()'), false);
        w.run('face.ready = true');
        assert.equal(w.run('ImageManager.isReady()'), false);        // the hero is shown here too
        w.run('hero.ready = true');
        assert.equal(w.run('ImageManager.isReady()'), true);         // the tiles are not
        assert.equal(w.run('window.__hrpgOwnPictures.passed'), 1);
        w.run('started(true)');
        assert.equal(w.run('ImageManager.isReady()'), false);        // later questions get the full answer
    }
    // Any other scene waits for everything.
    for (const scene of ['Scene_Title', 'Scene_Map', 'null']) {
        const w = world(mz);
        w.run(`var tiles = ImageManager.loadBitmap('img/tilesets/', 'T'); SceneManager.goto(Scene_Menu); SceneManager.goto(${scene});
               if (SceneManager._next) enter();`);
        assert.equal(w.run('ImageManager.isReady()'), false);
        w.run('tiles.ready = true');
        assert.equal(w.run('ImageManager.isReady()'), true);
    }
    // A picture of the new scene, asked for later, counts.
    const w = world(mz);
    w.run(`ImageManager.loadBitmap('img/parallaxes/', 'P'); SceneManager.goto(Scene_Menu); enter();
           var late = ImageManager.loadBitmap('img/pictures/', 'L')`);
    assert.equal(w.run('ImageManager.isReady()'), false);
    if (mz) assert.throws(() => w.run('late.error = true; ImageManager.isReady()'), /LoadError/);
    else assert.equal(w.run('late.weak = true; ImageManager.isReady()'), true);
    // Another game's own test, or the switch: left alone.
    assert.equal(world(mz, 'ImageManager.isReady = function() { return 1; };').run('ImageManager.isReady === stock'), true);
    assert.equal(world(mz, 'window.__hrpgNoOwnPictures = true;').run('ImageManager.isReady === stock'), true);
}
console.log('own pictures: all checks passed');
