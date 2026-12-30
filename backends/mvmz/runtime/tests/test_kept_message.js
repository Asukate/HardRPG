// The map's message windows over a menu visit: the same ones come back, and
// only when they are closed, idle and from the same game.
// Run with node tests/test_kept_message.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs');
const vm = require('vm');
const source = fs.readFileSync(require('path').resolve(__dirname, '../src/mv_window_release.js'), 'utf8');
const start = source.indexOf('    var keptMessage = null;');
const end = source.indexOf('    function apply() {', start);
assert(start >= 0 && end > start);

const released = [];
const ctx = vm.createContext({ console: { log() {} }, releaseSceneTree: w => released.push(w) });
vm.runInContext('var window = this;' + source.slice(start, end), ctx);
vm.runInContext(`
function Box() { this.children = []; this.parent = null; }
Box.prototype.addChild = function(c) { if (c.parent) c.parent.removeChild(c); this.children.push(c); c.parent = this; return c; };
Box.prototype.removeChild = function(c) { this.children = this.children.filter(x => x !== c); c.parent = null; return c; };
var born = 0;
function Window_Message() {
    Box.call(this); this._isWindow = true; this.transform = {}; this._openness = 0; this.active = true;
    this.visible = true; this._textState = null; this._animationCount = 0; this.id = ++born;
}
Window_Message.prototype = Object.create(Box.prototype);
Window_Message.prototype.destroy = function() { this._destroyed = true; };
function Scene_Base() { Box.call(this); this._windowLayer = this.addChild(new Box()); }
Scene_Base.prototype = Object.create(Box.prototype);
Scene_Base.prototype.addWindow = function(w) { this._windowLayer.addChild(w); };
function kind(base) { var F = function() { Scene_Base.call(this); }; F.prototype = Object.create(base.prototype); return F; }
var Scene_Map = kind(Scene_Base), Scene_Battle = kind(Scene_Base), Scene_MenuBase = kind(Scene_Base);
var Scene_Menu = kind(Scene_MenuBase), Scene_Options = kind(Scene_MenuBase), Scene_Title = kind(Scene_Base);
Scene_Map.prototype.createMessageWindow = function() {
    this._messageWindow = new Window_Message(); this.addWindow(this._messageWindow);
    this._sub = new Window_Message(); this.addWindow(this._sub);
    this.addChild(this._log = new Window_Message());          // on the scene itself
    if (extra) this[extra] = {};
};
Scene_Map.prototype.terminate = function() {};
var extra = null, $gameSystem = {}, busy = false, $gameMessage = { isBusy: () => busy }, SceneManager = {};
installKeptMessage();
function leave(map, Next) { SceneManager._nextScene = new Next(); map.terminate(); keptMessage.sceneChanged(SceneManager._nextScene); }
function map() { var m = new Scene_Map(); m.createMessageWindow(); return m; }
`, ctx);
const run = code => vm.runInContext(code, ctx);

run('var a = map(); a._sub._animationCount = 9; a._sub.visible = false; leave(a, Scene_Menu); var b = map();');
assert.equal(run('b._messageWindow === a._messageWindow && b._sub === a._sub && b._log === a._log'), true, 'the same windows');
assert.equal(run('b._windowLayer.children.length + "/" + b.children.length'), '2/2', 'each in its own place');
assert.equal(run('b._sub._animationCount + "/" + b._sub.visible'), '0/true', 'as new ones start');
run('leave(b, Scene_Battle); var c = map();');
assert.equal(run('c._messageWindow === a._messageWindow'), true, 'over a battle');

const fresh = (setup, Next, why) => {
    run(`var x = map(); ${setup}; leave(x, ${Next}); busy = false; var y = map();`);
    assert.equal(run('x._messageWindow !== y._messageWindow'), true, why);
};
fresh('', 'Scene_Options', 'the options can change how windows look');
fresh('', 'Scene_Title', 'not into another kind of scene');
fresh('x._sub._openness = 255', 'Scene_Menu', 'an open window');
fresh('x._messageWindow._textState = {}', 'Scene_Menu', 'a text half shown');
fresh('busy = true', 'Scene_Menu', 'a message waiting');
fresh('x._sub.transform = null', 'Scene_Menu', 'a destroyed window');
run('var x = map(); leave(x, Scene_Menu); $gameSystem = {}; var y = map();');
assert.equal(run('x._messageWindow !== y._messageWindow && x._messageWindow._destroyed'), true, 'another game loaded');
run('extra = "_other"');
fresh('', 'Scene_Menu', 'something that is no window was made too');
run('extra = null; __hrpgNoKeptMessage = true');
fresh('', 'Scene_Menu', 'switched off');
assert(released.length > 0);
// A battle with MV's own createMessageWindow borrows them, unless building
// them asks about battles.
const battleRun = (createSrc, extra) => {
    const c = vm.createContext({ console: { log() {} }, releaseSceneTree() {} });
    vm.runInContext('var window = this;' + source.slice(start, end), c);
    vm.runInContext(`
    function Box() { this.children = []; this.parent = null; }
    Box.prototype.addChild = function(c) { if (c.parent) c.parent.removeChild(c); this.children.push(c); c.parent = this; return c; };
    Box.prototype.removeChild = function(c) { this.children = this.children.filter(x => x !== c); c.parent = null; return c; };
    var SceneManager = {}, $gameSystem = {}, $gameMessage = { isBusy: () => false };
    function Window_Message() { Box.call(this); this._isWindow = true; this.transform = {}; this._openness = 0; this.active = true;
        this.visible = true; this._textState = null; this._animationCount = 0; }
    Window_Message.prototype = Object.create(Box.prototype);
    Window_Message.prototype.subWindows = function() { return []; };
    Window_Message.prototype.destroy = function() { this._destroyed = true; };
    ${extra}
    function scene() { var F = function() { Box.call(this); this._windowLayer = this.addChild(new Box()); }; F.prototype = Object.create(Box.prototype);
        F.prototype.addWindow = function(w) { this._windowLayer.addChild(w); }; F.prototype.terminate = function() {}; return F; }
    var Scene_Map = scene(), Scene_Battle = scene();
    var stock = function() {
        this._messageWindow = new Window_Message();
        this.addWindow(this._messageWindow);
        this._messageWindow.subWindows().forEach(function(window) {
            this.addWindow(window);
        }, this);
    };
    Scene_Map.prototype.createMessageWindow = stock;
    Scene_Battle.prototype.createMessageWindow = ${createSrc};
    installKeptMessage();
    function go(from, To) { SceneManager._nextScene = new To(); from.terminate(); keptMessage.sceneChanged(SceneManager._nextScene);
        SceneManager._nextScene.createMessageWindow(); return SceneManager._nextScene; }
    var m = new Scene_Map(); m.createMessageWindow(); var w = m._messageWindow; var b = go(m, Scene_Battle), n = go(b, Scene_Map), count = n._windowLayer.children.length;
    var b2 = go(n, Scene_Battle);`, c);
    return vm.runInContext('[b._messageWindow === w, n._messageWindow === w, count, b2._messageWindow === b._messageWindow].join()', c);
};
assert.equal(battleRun('stock', ''), 'true,true,1,true', 'to the battle and back');
assert.equal(battleRun('function() { stock.call(this); }', ''), 'false,true,1,true', 'a battle with windows of its own');
assert.equal(battleRun('stock', 'Window_Message.prototype.windowWidth = function() { return $gameParty.inBattle() ? 1 : 2; };'),
    'false,true,1,true', 'built another way in a battle');
assert.equal(battleRun('stock', 'Window_Message.prototype.initWindowId = function() {};'), 'false,false,1,false', 'windows a scene counts');
console.log('Kept message window checks passed');
