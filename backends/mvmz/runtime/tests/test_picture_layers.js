// Empty Sprite_Pictures (MV has 100 of them) under picture plugins: the update
// is skipped only when no plugin in the chain would do anything, in every
// combination of plugins and every order of events. The skipped and the plain
// run must leave the same sprites, screen and variables.
// Run with node tests/test_picture_layers.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict, fs = require('fs'), path = require('path'), vm = require('vm');
const read = f => fs.readFileSync(path.resolve(__dirname, '../src', f), 'utf8');
const file = read('mv_logic_fast.js');
const cut = (a, b) => { const i = file.indexOf(a), j = file.indexOf(b, i + 1); assert(i >= 0 && j > i, a); return file.slice(i, j); };
const parts = cut('function __hrpgSrcHash(', '\n}\n') + '\n}\n' + cut('function __hrpgPictureLayers(', '\n}\n') + '\n}\n' + cut('function __hrpgVisuMzEmptyPictureSkip(', '\n}\n') + '\n}\n' +
    'function install() {' + cut('    function srcLet(f) {', '    function sameFn(') + cut('    var stockPic = {', '    var stockSpriteUpdate') +
    cut('    var picUpdNorm = ', '    // P1b. MPP_MapLight') + '}';

const game = `
var Graphics = { frameCount: 0 }, vars = [], TouchInput = { p: false, x: 0, y: 0, pressedDistance: 0, isPressed: function() { return this.p; } }, runs = 0;
var $gameVariables = { value: function(i) { return vars[i] || 0; }, setValue: function(i, v) { vars[i] = v; } }, $gameSwitches = { value: function() { return true; } };
function Game_Party() { this._inBattle = false; } Game_Party.prototype.inBattle = function() { return this._inBattle; };
function Game_Screen() { this._pictures = []; this._picturePidArray = []; this._pictureSidArray = []; }
Game_Screen.prototype.picture = function(pictureId) { var realPictureId = this.realPictureId(pictureId); return this._pictures[realPictureId]; };
Game_Screen.prototype.realPictureId = function(pictureId) { if ($gameParty.inBattle()) { return pictureId + this.maxPictures(); } else { return pictureId; } };
Game_Screen.prototype.maxPictures = function() { return 100; };
var $gameParty = new Game_Party(), $gameScreen = new Game_Screen();
function Sprite() { this.children = []; this.visible = true; }
Sprite.prototype.update = function() { runs++; this.children.forEach(function(child) { if (child.update) { child.update(); } }); };
Object.defineProperty(Sprite.prototype, 'bitmap', { get: function() { return this._bitmap; }, set: function(v) { this._bitmap = v; } });
function Sprite_Picture() { this.initialize.apply(this, arguments); }
Sprite_Picture.prototype = Object.create(Sprite.prototype); Sprite_Picture.prototype.constructor = Sprite_Picture;
Sprite_Picture.prototype.initialize = function(id) { Sprite.call(this); this._pictureId = id; this._pictureName = ''; this._bitmap = null; this.x = this.y = 0; this.opacity = 255; this.anchor = { x: 0, y: 0 }; this.scale = { x: 1, y: 1 }; this.update(); };
Sprite_Picture.prototype.picture = function() { return $gameScreen.picture(this._pictureId); };
Sprite_Picture.prototype.update = function() { Sprite.prototype.update.call(this); this.updateBitmap(); if (this.visible) { this.updateOrigin(); this.updatePosition(); this.updateScale(); this.updateTone(); this.updateOther(); } };
Sprite_Picture.prototype.updateBitmap = function() { var picture = this.picture(); if (picture) { var pictureName = picture.name(); if (this._pictureName !== pictureName) { this._pictureName = pictureName; this.loadBitmap(); } this.visible = true; } else { this._pictureName = ''; this.bitmap = null; this.visible = false; } };
Sprite_Picture.prototype.loadBitmap = function() { this.bitmap = { n: this._pictureName, isVideo: function() { return this.n === 'film'; } }; };
Sprite_Picture.prototype.updateOrigin = Sprite_Picture.prototype.updateScale = Sprite_Picture.prototype.updateTone = Sprite_Picture.prototype.updateOther = function() {};
Sprite_Picture.prototype.updatePosition = function() { this.x = (this.picture() || this).px; };
function Spriteset_Base() { this.createPictures(); }
Spriteset_Base.prototype.createPictures = function() { this._pictureContainer = new Sprite(); for (var i = 1; i <= 12; i++) this._pictureContainer.children.push(new Sprite_Picture(i)); };
function Scene_Battle() {} Scene_Battle.prototype.commandSkill = function() {}; function Sprite_Character() {} function BattleManager() {} BattleManager.endTurn = function() {};
function Tilemap() {} Tilemap.prototype._compareChildOrder = function(a, b) { return a.z - b.z; }; Tilemap.prototype._sortChildren = function() {};
var PluginManager = { loadScript: function(n) { files[n](); }, setup: function(list) { list.forEach(function(n) { this.loadScript(n); }, this); } };
var P = Sprite_Picture.prototype, S = Game_Screen.prototype;
function wrap(o, k, make) { o[k] = make(o[k]); }
// Stand-ins that do what the plugins do to a picture; the mark is the original's hash.
function touch(hash, moves, older) { return function() {
    P.isTouchable = function() { '#3959667549'; return this.bitmap && this.visible; };
    P.isIncludePointer = function() { '#3216989220'; return this.isTouchable() && TouchInput.x > 100; };
    P.updateStroke = older ? function() { '#726692315'; var n = $gameScreen.getPictureSid(this._pictureId); if (n > 0 && TouchInput.isPressed()) $gameVariables.setValue(n, $gameVariables.value(n) + TouchInput.pressedDistance); }
        : function() { '#3145920623'; var n = $gameScreen.getPictureSid(this._pictureId); if (n > 0 && TouchInput.isPressed() && this.isIncludePointer()) $gameVariables.setValue(n, $gameVariables.value(n) + TouchInput.pressedDistance); };
    P.updatePointer = function() { '#448340332'; if ($gameScreen.getPicturePid(this._pictureId) > 0) { this.opacity = TouchInput.isPressed() ? 255 : 0; this.x = TouchInput.x; this.y = TouchInput.y; this.anchor.x = 0.5; } };
    P.updateMouseMove = function() { '#3667761734'; if (this.isIncludePointer()) { if (!this._wasOnMouse) { this._onMouse = true; this._wasOnMouse = true; } } else if (this._wasOnMouse) { this._outMouse = true; this._wasOnMouse = false; } };
    S.getPictureSid = function(id) { '#3812536025'; return this._pictureSidArray[this.realPictureId(id)]; };
    S.getPicturePid = function(id) { '#193706970'; return this._picturePidArray[this.realPictureId(id)]; };
    wrap(P, 'update', function(o) { return hash === 1 ? function() { '#3639624878'; o.apply(this, arguments); this.updateMouseMove(); this.updateStroke(); this.updatePointer(); }
        : function() { '#2367493140'; o.apply(this, arguments); this.updateMouseMove(); this.updateStroke(); this.updatePointer(); }; });
}; }
var files = {
    touchOld: touch(1, 0, true), touchNew: touch(2, 0, false),
    book: function() { wrap(P, 'update', function(o) { return function() { '#119313129'; o.call(this); if (this.visible) this.z = (this.picture() || this).px; }; }); },
    frame: function() { wrap(P, 'update', function(o) { return function() { '#2297893853'; o.apply(this, arguments); if (this._frameWindow) { this._frameWindow.x = this.x; if (!this.visible) this._frameWindow = null; } }; }); },
    anim: function() {
        wrap(P, 'update', function(o) { return function() { '#1930661722'; o.apply(this, arguments); var p = this.picture(); if (p && p.multi) { this._bitmaps = [1]; this._prevSprite = { bitmap: 1 }; } }; });
        wrap(P, 'updateBitmap', function(o) { return function() { '#4116774732'; o.apply(this, arguments); if (!this.picture()) { this._bitmaps = null; if (this._prevSprite) this._prevSprite.bitmap = null; } }; }); },
    film: function() { wrap(P, 'updateBitmap', function(o) { return function() { '#1133553318'; if (!this.picture() && this.bitmap && this.bitmap.isVideo()) this.stopped = (this.stopped || 0) + 1; o.apply(this, arguments); if (this.bitmap && this.bitmap.isVideo()) this.shown = (this.shown || 0) + 1; }; }); },
    drag: function() { wrap(P, 'update', function(o) { return function() { '#3814407643'; o.apply(this, arguments); if (this.visible) this._isDragging = TouchInput.p; else if (this._isDragging) { this._isDragging = false; this.dropped = (this.dropped || 0) + 1; } }; }); },
    face: function() { wrap(P, 'initialize', function(o) { return function(id) { this._face = false; o.call(this, id); }; }); wrap(P, 'updateBitmap', function(o) { return function() { '#3812846143'; if (this._face === true) this.faces = (this.faces || 0) + 1; else o.call(this); }; }); },
    saba: function() { wrap(P, 'updateBitmap', function(o) { return function() { '#1708117522'; o.call(this); var p = this.picture(); if (p && p.multi) this.drawn = (this.drawn || 0) + 1; }; }); },
    unknown: function() { wrap(P, 'update', function(o) { return function() { o.call(this); this.count = (this.count || 0) + 1; }; }); },
    allSprites: function() { wrap(Sprite.prototype, 'update', function(o) { return function() { o.call(this); this.count = (this.count || 0) + 1; }; }); },
    otherTouch: function() { P.updatePointer = function() { this.opacity--; }; }
};
`;
function make(plugins, on, before) {
    const logs = [], c = vm.createContext({ console: { log: t => logs.push(t) } });
    vm.runInContext('var window = this;' + game, c);
    vm.runInContext(read('rpg_update_helpers.js'), c);
    vm.runInContext(`PluginManager.setup(${JSON.stringify(plugins)});` + (before || ''), c);
    if (on) vm.runInContext(parts + `var realHash = __hrpgSrcHash;
        __hrpgSrcHash = function(t) { var m = /'#(\\d+)'/.exec(t); return m ? +m[1] : realHash(t); };
        install();`, c);
    vm.runInContext(`var set = new Spriteset_Base(), box = set._pictureContainer, pics = box.children;
        function see() { return JSON.stringify([pics.map(function(p) { var o = {}; Object.keys(p).sort().forEach(function(k) { o[k] = p[k]; }); return o; }), vars, $gameScreen]); }`, c);
    c.logs = logs;
    return c;
}
let seed = 21;
const rnd = n => (seed = (seed * 1103515245 + 12345) & 0x7fffffff, (seed >> 8) % n);
const id = '(1 + # % 12 + 100 * (# % 2))', sp = 'pics[# % 12]';
const events = [`$gameScreen._pictures[${id}] = { name: function() { return "abc"[this.k % 3]; }, k: #, px: #, multi: # % 2 }`, `$gameScreen._pictures[${id}] = { name: function() { return "film"; }, px: # }`,
    `$gameScreen._pictures[${id}] = null`, `$gameScreen._pictures[${id}] = undefined`, '$gameScreen._pictures = []', '$gameParty._inBattle = !$gameParty._inBattle',
    'TouchInput.p = !TouchInput.p', 'TouchInput.x = #; TouchInput.y = #; TouchInput.pressedDistance = #', `$gameScreen._picturePidArray[${id}] = # % 3`, `$gameScreen._pictureSidArray[${id}] = # % 4`,
    '$gameScreen._picturePidArray = []; $gameScreen._pictureSidArray = []', sp + '._frameWindow = { x: 1 }', sp + '._face = !(# % 3)', 'pics.forEach(function(p) { if (p._face) p._face = false; })', sp + '.children.push(new Sprite())', sp + '.children = []'];
const fill = t => t.replace(/#/g, () => rnd(200));
function both(plugins, before) {
    const a = make(plugins, false, before), b = make(plugins, true, before);
    for (let i = 0; i < 2500; i++) {
        const change = Array.from({ length: rnd(3) }, () => fill(events[rnd(events.length)])).join(';');
        for (const c of [a, b]) vm.runInContext(change + '; box.update();', c);
        assert.equal(vm.runInContext('see()', b), vm.runInContext('see()', a), plugins + ' ' + i + ': ' + change);
    }
    const quiet = '$gameScreen = new Game_Screen(); pics.forEach(function(p) { p._face = p._face && false; p.children = []; }); box.update(); box.update(); runs = 0; box.update(); runs';
    return { old: vm.runInContext(quiet, a), now: vm.runInContext(quiet, b), logs: b.logs.join() };
}
for (const list of [['touchOld'], ['touchNew'], ['touchOld', 'book'], ['book', 'touchOld'], ['frame', 'touchNew'], ['touchOld', 'book', 'frame'], ['frame', 'anim', 'touchNew'],
    ['anim', 'frame', 'touchNew'], ['film', 'saba', 'frame', 'touchNew'], ['touchOld', 'frame', 'film', 'book'], ['touchOld', 'frame', 'film', 'book', 'face'], ['touchNew', 'book', 'frame', 'anim', 'drag'], ['frame'], ['saba', 'book']]) {
    const r = both(list);
    assert(/empty picture skip on/.test(r.logs), list + ': ' + r.logs);
    assert(r.old >= 12 && r.now === 0, list + ' ' + r.old + ' -> ' + r.now);
}
// Any layer nobody knows, or another version of a function the touch plugin
// uses, keeps the plugins running.
for (const list of [['unknown', 'touchOld'], ['frame', 'unknown'], ['allSprites', 'frame'], ['touchNew', 'otherTouch']]) {
    const r = both(list);
    assert(!/empty picture skip on/.test(r.logs) && r.now === r.old, list + ': ' + r.logs);
}
const r = both(['touchOld', 'frame'], 'window.__hrpgNoPicLayers = true;');
assert(!/skip on/.test(r.logs) && r.now === r.old);
console.log('picture layers: all checks passed');
