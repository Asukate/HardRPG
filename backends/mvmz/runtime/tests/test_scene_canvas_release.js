// A scene that destroys its own display objects while it ends gives their
// canvases back at once (src/mv_window_release.js).
// Run with node tests/test_scene_canvas_release.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs'), path = require('path');

// ---- a finished scene ----
const all = fs.readFileSync(path.resolve(__dirname, '../src/mv_window_release.js'), 'utf8');
const from = all.indexOf('    // While a scene is released: bitmaps');
const to = all.indexOf('    function normSrc(fn) {');
assert(from > 0 && to > from);
const freed = [];
function Bitmap() {}
const G = { $gameTemp: { cache: {} }, SceneManager: {} };
const api = new Function('window', 'Bitmap', 'SceneManager', 'stats', all.slice(from, to) +
    `; return { note: noteLeavingScene, once(s) { held = heldByGlobals(); releaseSceneTree(s, 0); releaseDestroyed(s); held = null; } };`)(
    G, Bitmap, G.SceneManager, { released: 0 });
const bmp = (name, more) => Object.assign(new Bitmap(), { name, _canvas: { width: 300, getContext() {},
    __hrpgRelease() { this.width = 1; freed.push(name); return true; } } }, more);
function makeScene() {
    const win = { _isWindow: true, transform: {}, children: [], _windowBackSprite: { bitmap: bmp('back') },
                  _windowFrameSprite: { bitmap: bmp('frame') }, _windowContentsSprite: { bitmap: bmp('text') } };
    const kept = { _isWindow: true, transform: {}, children: [], _windowContentsSprite: { bitmap: bmp('kept') } };
    const map = { transform: {}, children: [], _lowerBitmap: bmp('lower'), _upperBitmap: bmp('upper'),
                  _bitmap: bmp('picture') };
    win._windowBackSprite.bitmap.__hrpgWindowPart = win._windowFrameSprite.bitmap.__hrpgWindowPart = win;
    win._windowContentsSprite.bitmap.__hrpgWindowContents = win;
    const layer = { transform: {}, children: [win, kept] }, sprites = { transform: {}, children: [map] };
    return { children: [sprites, layer], transform: {}, _spriteset: sprites, _windowLayer: layer, win, kept, map, layer, sprites };
}
function destroy(o) { o.transform = null; o.children.splice(0).forEach(destroy); }

let s = makeScene();
api.note(s);
s.layer.children.splice(1, 1);                 // a window the next scene keeps
destroy(s.sprites); destroy(s.layer); s.children = [];
s._spriteset = s._windowLayer = s.win = s.map = s.kept = null;
api.once(s);
assert.deepEqual(freed.sort(), ['back', 'frame', 'lower', 'text', 'upper'],
                 'destroyed objects give back what they made; a kept window and a picture stay');

freed.length = 0;
s = makeScene(); s.children = [];              // stock MV: only taken off the stage
s.win._windowBackSprite.bitmap.__hrpgShared = true;
api.note(s); api.once(s);
assert.deepEqual(freed.sort(), ['frame', 'kept', 'lower', 'text', 'upper'], 'each freed once');
freed.length = 0;
s = makeScene();
api.note(s); s.win.transform = null;           // destroyed, but still on the stage
api.once(s);
assert.deepEqual(freed.sort(), ['back', 'frame', 'kept', 'lower', 'text', 'upper'], 'not freed twice');
freed.length = 0;
api.note(makeScene()); { const o = makeScene(); o.children = []; o._spriteset = o._windowLayer = o.win = o.map = o.kept = o.layer = o.sprites = null; api.once(o); }
assert.deepEqual(freed, [], "another scene's notes are not used");


// Still in use elsewhere: stays, for destroyed and for ordinary scenes.
function end(s) {
    destroy(s.sprites); destroy(s.layer); s.children = [];
    s._spriteset = s._windowLayer = s.win = s.map = s.kept = s.layer = s.sprites = null;
}
for (const destroys of [true, false]) {
    freed.length = 0;
    s = makeScene();
    const { win, map } = s;
    G.SceneManager._backgroundBitmap = map._lowerBitmap;             // the next scene's background
    G.$gameTemp.cache.one = win._windowContentsSprite.bitmap;        // a list in $gameTemp
    G.pluginCanvas = map._upperBitmap._canvas;                       // a global of its own
    G.other = bmp('other', { _canvas: win._windowFrameSprite.bitmap._canvas });   // two bitmaps, one canvas
    api.note(s);
    if (destroys) end(s);
    api.once(s);
    assert.deepEqual(freed.sort(), destroys ? ['back'] : ['back', 'kept'], 'held bitmaps stay');
    G.SceneManager = Object.assign(G.SceneManager, { _backgroundBitmap: null });
    G.$gameTemp.cache = {}; delete G.pluginCanvas; delete G.other;
}
freed.length = 0;
s = makeScene();
s.win._windowContentsSprite.bitmap.__hrpgWindowContents = null;      // given by a plugin
api.note(s); end(s); api.once(s);
assert.deepEqual(freed.sort(), ['back', 'frame', 'lower', 'upper'], 'a bitmap the window did not make stays');
console.log('scene canvas release checks passed');
