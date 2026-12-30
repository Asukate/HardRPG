// Pictures a new scene asks for are named to the backend while it is built
// (installRestoreAhead in src/mv_window_release.js), and not afterwards.
// Run with node tests/test_restore_ahead.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict, fs = require('fs'), path = require('path'), vm = require('vm');
const all = fs.readFileSync(path.resolve(__dirname, '../src/mv_window_release.js'), 'utf8');
const from = all.indexOf('    function installRestoreAhead() {'), to = all.indexOf('\n    }\n', from) + 7;
assert(from > 0 && to > from);
function world(mz) {
    const w = { calls: [] };
    w.window = w;
    vm.createContext(w);
    vm.runInContext(`
window.__hrpgRestoreAhead = function(c) { calls.push(arguments.length ? c : 'end'); };
var pics = {}, SceneManager = { _scene: null, starts: 0, onSceneStart: function() { this.starts++; return 7; } };
var $dataMap = null, $dataTilesets = [null, { tilesetNames: ['t', '', 'new'] }];
var DataManager = { loaded: 0, onLoad: function(o) { this.loaded++; return o; } };
var ImageManager = { loadBitmap: function(folder, name) { return name ? pics[name] : null; } };
${all.slice(from, to)}
installRestoreAhead();`, w);
    if (!mz) w.SceneManager._sceneStarted = false;
    return w;
}
for (const mz of [false, true]) {
    const w = world(mz), S = w.SceneManager, I = w.ImageManager;
    const started = v => { if (mz) S._scene._started = v; else S._sceneStarted = v; };
    w.pics.a = { __canvas: 'A', _image: 'no' };      // MV 1.6
    w.pics.b = { _image: 'B' };                      // only drawn from its image so far
    w.pics.c = { _canvas: 'C', _image: null };       // MZ, MV 1.3
    w.pics.d = Object.create({ get _canvas() { throw new Error('made a canvas'); } });
    w.pics.d._image = 'D';
    assert.equal(I.loadBitmap('x', 'a'), w.pics.a);  // no scene yet
    assert.deepEqual([...w.calls], []);
    S._scene = {};
    started(false);
    for (const n of ['a', 'a', 'b', 'c', 'd']) assert.equal(I.loadBitmap('x', n), w.pics[n]);
    assert.equal(I.loadBitmap('x', ''), null);
    assert.deepEqual([...w.calls], ['A', 'B', 'C', 'D']);
    assert.equal(S.onSceneStart(), 7);
    started(true);
    I.loadBitmap('x', 'a');
    S.onSceneStart();
    assert.deepEqual([...w.calls], ['A', 'B', 'C', 'D', 'end']);
    assert.equal(S.starts, 2);
    started(false);                                  // the next scene asks again
    I.loadBitmap('x', 'a');
    assert.equal(w.calls[5], 'A');
    // The tileset of a map whose file has just come, where it was seen before.
    started(true);
    w.pics.t = { __canvas: 'T' };
    I.loadBitmap('img/tilesets/', 't');
    S.onSceneStart();
    started(false);
    w.calls.length = 0;
    vm.runInContext('DataManager.onLoad({ tilesetId: 1 }); $dataMap = { tilesetId: 1 }; DataManager.onLoad([])', w);
    assert.deepEqual([...w.calls], []);
    assert.equal(vm.runInContext('DataManager.onLoad($dataMap) === $dataMap && DataManager.loaded', w), 3);
    assert.deepEqual([...w.calls], ['T']);
    I.loadBitmap('img/tilesets/', 't');              // the map asks: named once
    assert.deepEqual([...w.calls], ['T']);
}
console.log('restore ahead: all checks passed');
