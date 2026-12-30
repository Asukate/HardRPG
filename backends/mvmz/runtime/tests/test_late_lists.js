// Lists of a new scene are drawn once, and always before anything looks at them.
'use strict';
const assert = require('node:assert/strict'), fs = require('node:fs'), path = require('node:path'), vm = require('node:vm');
const src = fs.readFileSync(path.join(__dirname, '../src/mv_window_release.js'), 'utf8');
const a = src.indexOf('    var kListSrc = {'), b = src.indexOf('    function apply() {', a);
assert(a > 0 && b > a);
const face = { ready: true, isReady() { return this.ready; }, l: [], addLoadListener(f) { this.l.push(f); } };
const ctx = vm.createContext({ console: { log() {} }, WeakRef, face });
vm.runInContext(`var window = this, log = [];
function normSrc(fn) { return typeof fn === 'function' ? Function.prototype.toString.call(fn).replace(/\\s+/g, '') : ''; }
function Window(n) { this.n = n; this.parent = {}; this.transform = {}; this._windowContentsSprite = { bitmap: { clear() {} } }; }
Object.defineProperty(Window.prototype, 'contents', { get: function() { return this._windowContentsSprite.bitmap; },
    set: function(v) { this._windowContentsSprite.bitmap = v; }, configurable: true });
function Window_Selectable() { Window.apply(this, arguments); }
Window_Selectable.prototype = Object.create(Window.prototype);
Window_Selectable.prototype.constructor = Window_Selectable;
Window_Selectable.prototype.drawAllItems = function() { ImageManager.loadBitmap('f'); log.push(this.n + ':' + this.value); };
Window_Selectable.prototype.refresh = function() {
    if (this.contents) {
        this.contents.clear();
        this.drawAllItems();
    }
};
var ImageManager = { loadBitmap: function() { return face; } };
var SceneManager = { _scene: {}, changeScene: function() {}, updateScene: function() { return 5; }, onSceneStart: function() { log.push('started'); }, snap: function() { log.push('snap'); } };
${src.slice(a, b)}
installLateLists();`, ctx);
const run = (c) => { ctx.log.length = 0; vm.runInContext(c, ctx); return ctx.log.join(' '); };
const load0 = ctx.ImageManager.loadBitmap;
assert.equal(run("var w = new Window_Selectable('w'); w.value = 1; w.refresh()"), 'w:1');              // no scene being made
assert.equal(run('late.begin(); w.value = 2; w.refresh(); w.value = 3; w.refresh(); SceneManager.onSceneStart()'), 'w:3 started');
assert.equal(run('late.begin(); w.value = 4; w.refresh(); w.contents; w.value = 5; w.refresh(); SceneManager.onSceneStart()'), 'w:4 w:5 started');
assert.equal(run('late.begin(); w.value = 6; w.refresh(); w.contents = { clear() {} }; SceneManager.onSceneStart()'), 'w:6 started');
assert.equal(run('late.begin(); w.refresh(); SceneManager.snap(); SceneManager.onSceneStart()'), 'w:6 snap started');
assert.equal(run('late.begin(); w.refresh(); late.drop(w); SceneManager.onSceneStart()'), 'started');
assert.equal(run('window.__hrpgNoLateLists = true; late.begin(); w.refresh(); SceneManager.onSceneStart(); window.__hrpgNoLateLists = false'), 'w:6 started');
face.ready = false;                                                                                      // a picture still loading: as before
assert.equal(run('late.begin(); w.refresh(); w.refresh(); SceneManager.onSceneStart()'), 'w:6 w:6 started');
face.ready = true;
assert.equal(run('late.begin(); w.refresh(); face.ready = false; SceneManager.onSceneStart()'), 'w:6 started');
face.ready = true;
assert.equal(face.l.length, 1);
assert.equal(run('face.l[0]()'), 'w:6');                                                                 // drawn again once it is there
assert.equal(run("function O(n) { Window.call(this, n); } O.prototype = Object.create(Window_Selectable.prototype); O.prototype.constructor = O; late.begin(); var o = new O('o'); o.value = 1; o.refresh(); o.refresh(); SceneManager.onSceneStart()"), 'o:1 started'); // a kind of window not seen before
// A scene that waits for its pictures draws once in the second frame of the wait, and once when it starts.
assert.equal(run('late.begin(); w.value = 7; w.refresh(); SceneManager.updateScene()'), '');
assert.equal(run('face.ready = false; if (SceneManager.updateScene() !== 5) throw 0'), 'w:7');
face.ready = true;
assert.equal(run('face.l[1](); SceneManager.updateScene(); w.refresh(); SceneManager.updateScene(); SceneManager.onSceneStart()'), 'w:7 started');
assert.equal(run('w.value = 8; w.refresh(); SceneManager.updateScene()'), 'w:8');
assert.equal(run('window.__hrpgNoWaitLists = true; late.begin(); w.refresh(); SceneManager.updateScene(); SceneManager.updateScene(); SceneManager.onSceneStart()'), 'w:8 started');
assert.equal(ctx.ImageManager.loadBitmap, load0);
console.log('late lists: drawn once, in time');
