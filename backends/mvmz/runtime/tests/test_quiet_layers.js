// Character sprites under wrapping plugins: which functions a chain ends in
// (rpg_update_helpers.js notes them while the plugins load), and that a sprite
// is only left alone when the plugins' own work would change nothing on it.
// Run with node tests/test_quiet_layers.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict, fs = require('fs'), path = require('path'), vm = require('vm');
const read = f => fs.readFileSync(path.resolve(__dirname, '../src', f), 'utf8');

// ---- the notes and the stand-in -------------------------------------------
{
    const ctx = { console };
    ctx.window = ctx;
    vm.createContext(ctx);
    vm.runInContext(`
function Tilemap() {} Tilemap.prototype._compareChildOrder = function(a, b) { return a.z - b.z; }; Tilemap.prototype._sortChildren = function() {};
function Sprite_Character() {} Sprite_Character.prototype.update = function() { return ['stock']; };
function Scene_Battle() {} Scene_Battle.prototype.commandSkill = function() { return 'skill ' + this.n + ' ' + arguments.length; };
var stockSkill = Scene_Battle.prototype.commandSkill, stockUpdate = Sprite_Character.prototype.update;
function BattleManager() {} BattleManager.endTurn = function() {};
var files = {
    'A.js': function() { var o = Sprite_Character.prototype.update; Sprite_Character.prototype.update = function() { return o.call(this).concat('a'); }; },
    'B.js': function() {},
    'C.js': function() { var o = Sprite_Character.prototype.update; Sprite_Character.prototype.update = function() { return o.call(this).concat('c'); };
        var s = Scene_Battle.prototype.commandSkill; Scene_Battle.prototype.commandSkill = function() { return 'C ' + s.call(this, 1); }; }
};
var PluginManager = { loadScript: function(n) { files[n](); }, setup: function(list) { list.forEach(function(n) { this.loadScript(n); }, this); } };`, ctx);
    vm.runInContext(read('rpg_update_helpers.js'), ctx);
    vm.runInContext("PluginManager.setup(['A.js', 'B.js', 'C.js'])", ctx);
    const l = ctx.__hrpgLayers['Sprite_Character.update'];
    assert.deepEqual(Array.from(l, x => x.plugin), ['', 'A.js', 'C.js']);
    assert.equal(l[0].f, ctx.stockUpdate);
    assert.equal(l[2].f, ctx.Sprite_Character.prototype.update);
    assert.deepEqual(Array.from(new ctx.Sprite_Character().update()), ['stock', 'a', 'c']);
    assert.equal(ctx.__hrpgLayers['BattleManager.endTurn'].length, 1);
    const scene = new ctx.Scene_Battle();
    scene.n = 7;
    assert.equal(scene.commandSkill(), 'C skill 7 1');
    const first = ctx.__hrpgLayers['Scene_Battle.commandSkill'][0].f;
    assert.equal(String(first), vm.runInContext('String(stockSkill)', ctx), 'the stand-in shows MV\'s source');
    ctx.__hrpgStock.commandSkill = function () { return 'fast ' + this.n; };
    assert.equal(scene.commandSkill(), 'C fast 7');
}

// ---- when the layers are quiet --------------------------------------------
const t = read('mv_logic_fast.js'), a = t.indexOf('        function layersQuiet('), b = t.indexOf('        function quietSetup()', a);
assert(a > 0 && b > a);
const ctx = { $gamePlayer: { d: false, isDashing() { return this.d; } }, $gameMap: { useUltraMode7: false } };
vm.createContext(ctx);
vm.runInContext(t.slice(a, b), ctx);
let seed = 5;
const rnd = n => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return (seed >> 8) % n; };
const often = (v, w) => rnd(12) ? v : w;
// What the plugins do to a sprite, written from their behaviour.
function plugins(s, c, e) {
    if (e.popup) s._imageChange = false;
    if (e.extend) { s.scale.x = c._scaleX / 100; s.scale.y = c._scaleY / 100; if (c._originX != null) s.anchor.x = c._originX; if (c._originY != null) s.anchor.y = c._originY; }
    if (e.dash) {
        if ((c._memberIndex ? ctx.$gamePlayer.isDashing() : c.isDashing()) && (c.isMoving() || s.T_lastMoving)) { s.bounce = 1; s.scale.y = 0.92; }
        else if (!e.extend || true) s.scale.y = e.motion || e.extend ? s.scale.y : 1;
        s.T_lastMoving = c.isMoving();
    }
    if (e.turn) {
        if (c._anchorCenter) { if (s._originalAnchorY === undefined) s._originalAnchorY = s.anchor.y; s.anchor.y = 0.5; }
        else if (s._originalAnchorY !== undefined) { s.anchor.y = s._originalAnchorY; delete s._originalAnchorY; }
    }
    if (e.charEx) { s.scale.x = c.screenScaleX(); s.scale.y = c.screenScaleY(); }
    if (e.motion) {
        for (const k of ['_swingData', '_floatData', '_breathData', '_shakeData', '_ghostData', '_collapseData']) if (c[k][0] > 0) c[k][1] += 0.1;
        const step = (v, w) => v === w ? v : v + (w - v) / 2;
        c._zoomData[0] = step(c._zoomData[0], c._zoomData[2]); c._zoomData[1] = step(c._zoomData[1], c._zoomData[3]);
        c._rotationData[0] = step(c._rotationData[0], c._rotationData[1]);
        s.shift = c._shakeData[1] + c._floatData[1];
        s.scale.x = c.motionZX(); s.scale.y = c.motionZY();
        s._isPrevMoving = c.isMoving();
    }
    if (e.shadow) { if (c._shadow && !s._shadowSprite) s._shadowSprite = {}; else if (!c._shadow && s._shadowSprite) s._shadowSprite = null; }
    if (e.light && (c._requestAnimeLight || s._animeLight !== c._animeLight)) { c._requestAnimeLight = false; s._animeLight = c._animeLight; s.lit = !!c._animeLight; }
}
const sets = [['light'], ['shadow'], ['popup'], ['turn'], ['dash'], ['charEx'], ['extend'], ['motion'], ['light', 'charEx', 'popup'],
    ['extend', 'light', 'shadow', 'motion', 'turn', 'dash', 'xpAnim']];
for (const names of sets) {
    const e = {};
    names.forEach(n => { e[n] = true; });
    let quiet = 0;
    for (let i = 0; i < 6000; i++) {
        const mode = () => [often(0, 1), often(0, 0.5), 0, 0, 0, 0, false], z = often(1, 2), moving = !rnd(3), dashing = !rnd(3);
        ctx.$gamePlayer.d = !rnd(3);
        const c = { _requestAnimeLight: !!often(0, 1), _animeLight: often(undefined, 'x'), _shadow: !!often(0, 1), _anchorCenter: !!often(0, 1), _memberIndex: rnd(2),
            isMoving: () => moving, isDashing: () => dashing, _scaleX: often(100, 50), _scaleY: often(100, 50), _originX: often(null, 0.2), _originY: often(undefined, 0.2),
            _zoomData: [often(1, 1.5), often(1, 1.5), z, often(1, z)], _rotationData: [0, often(0, 1)], _swingData: mode(), _floatData: mode(), _breathData: mode(),
            _shakeData: mode(), _ghostData: mode(), _collapseData: mode(),
            motionZX() { return this._zoomData[0] + this._breathData[1] + this._collapseData[1]; }, motionZY() { return this._zoomData[1] + this._breathData[2] + this._collapseData[2]; },
            sc: often(1, 2), screenScaleX() { return this.sc; }, screenScaleY() { return 1; } };
        const s = { scale: { x: often(1, 1.5), y: often(1, 0.92) }, anchor: { x: 0.5, y: 1 }, _animeLight: often(undefined, 'x'), _shadowSprite: often(null, {}),
            _originalAnchorY: often(undefined, 1), T_lastMoving: !rnd(3), _isPrevMoving: !rnd(3), _imageChange: !!often(0, 1), bounce: 0, shift: 0, lit: false };
        const copy = o => Object.assign({}, o, { scale: o.scale && Object.assign({}, o.scale), anchor: o.anchor && Object.assign({}, o.anchor) });
        const s2 = copy(s), c0 = JSON.stringify(c), left = vm.runInContext('layersQuiet', ctx)(s, c, e);
        assert.equal(JSON.stringify(c), c0, 'the question changes nothing on the character');
        if (!left) continue;
        quiet++;
        plugins(s2, c, e);
        assert.equal(JSON.stringify(c), c0, names + ' character ' + i);
        assert.deepEqual(copy(s), copy(s2), names + ' sprite ' + i);
    }
    assert(quiet > 200, names + ' quiet ' + quiet);
}
console.log('quiet plugin layers ok');
