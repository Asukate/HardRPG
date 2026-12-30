// Battle windows that MV fills several times in one go: the skill list of a
// press, the party status at the end of a turn. The last filling must be the
// same, in every order of events, and it must happen only once.
// Also the order in which animation sheets are looked up.
// Run with node tests/test_battle_once.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict, fs = require('fs'), path = require('path'), vm = require('vm');
const read = f => fs.readFileSync(path.resolve(__dirname, '../src', f), 'utf8');
const file = read('mv_logic_fast.js');
const a0 = file.indexOf('function __hrpgSrcHash('), a1 = file.indexOf('function __hrpgApplyMapLightFast('), b0 = file.indexOf('function __hrpgApplyBattleFast('), b1 = file.indexOf('\n}\n', b0) + 3;
assert(a0 >= 0 && a1 > a0 && b0 > 0 && b1 > b0);
const fast = file.slice(a0, a1) + file.slice(b0, b1);

const stock = `
Number.prototype.clamp = function(min, max) { return Math.min(Math.max(this, min), max); };
function Window_Selectable() {}
Window_Selectable.prototype.resetScroll = function() {
    this.setTopRow(0);
};
Window_Selectable.prototype.maxTopRow = function() { return Math.max(0, this._data.length - 4); };
Window_Selectable.prototype.itemHeight = function() { return 36; };
Window_Selectable.prototype.updateCursor = function() { this.cursor = this._index * 36 - this._scrollY; };
Window_Selectable.prototype.setTopRow = function(row) {
    var scrollY = row.clamp(0, this.maxTopRow()) * this.itemHeight();
    if (this._scrollY !== scrollY) {
        this._scrollY = scrollY;
        this.refresh();
        this.updateCursor();
    }
};
function Window_SkillList() { this._actor = null; this._stypeId = 0; this._data = []; this._scrollY = 0; this._index = 3; this.count = 0; this.updateCursor(); }
Window_SkillList.prototype = Object.create(Window_Selectable.prototype);
Window_SkillList.prototype.setActor = function(actor) {
    if (this._actor !== actor) {
        this._actor = actor;
        this.refresh();
        this.resetScroll();
    }
};
Window_SkillList.prototype.setStypeId = function(stypeId) {
    if (this._stypeId !== stypeId) {
        this._stypeId = stypeId;
        this.refresh();
        this.resetScroll();
    }
};
Window_SkillList.prototype.makeItemList = function() { var t = this._stypeId; this._data = this._actor ? this._actor.skills.filter(function(s) { return s % 3 === t; }) : []; };
Window_SkillList.prototype.refresh = function() { this.count++; this.makeItemList(); this.drawAllItems(); };
Window_SkillList.prototype.drawAllItems = function() { this.picture = this._data.join() + '@' + this._scrollY; };
Window_SkillList.prototype.show = function() { this.visible = true; };
Window_SkillList.prototype.activate = function() { this.active = true; };
function Scene_Battle() { this._skillWindow = new Window_SkillList(); this._actorCommandWindow = { ext: 0, currentExt: function() { return this.ext; } }; }
Scene_Battle.prototype.commandSkill = function() {
    this._skillWindow.setActor(BattleManager.actor());
    this._skillWindow.setStypeId(this._actorCommandWindow.currentExt());
    this._skillWindow.refresh();
    this._skillWindow.show();
    this._skillWindow.activate();
};
var log = [];
var $gameParty = { m: [], members: function() { return this.m; } }, $gameTroop = { m: [], members: function() { return this.m; } };
function BattleManager() {}
BattleManager.actor = function() { return this.who; };
BattleManager._statusWindow = { count: 0, refresh: function() { this.count++; this.picture = $gameParty.m.map(function(b) { return b.hp; }).join(); } };
BattleManager._logWindow = {
    displayAutoAffectedStatus: function(b) { log.push('auto ' + b.id); },
    displayRegeneration: function(b) { log.push('regen ' + b.id); }
};
BattleManager.isForcedTurn = function() { return this._turnForced; };
BattleManager.allBattleMembers = function() {
    return $gameParty.members().concat($gameTroop.members());
};
BattleManager.refreshStatus = function() {
    this._statusWindow.refresh();
};
BattleManager.endTurn = function() {
    this._phase = 'turnEnd';
    this._preemptive = false;
    this._surprise = false;
    this.allBattleMembers().forEach(function(battler) {
        battler.onTurnEnd();
        this.refreshStatus();
        this._logWindow.displayAutoAffectedStatus(battler);
        this._logWindow.displayRegeneration(battler);
    }, this);
    if (this.isForcedTurn()) {
        this._turnForced = false;
    }
};
`;
const plugins = {
    none: '',
    yep: `var Yanfly = { BEC: { Scene_Battle_commandSkill: Scene_Battle.prototype.commandSkill } };
Scene_Battle.prototype.commandSkill = function() { log.push('help'); Yanfly.BEC.Scene_Battle_commandSkill.call(this); };
var end0 = BattleManager.endTurn;
BattleManager.endTurn = function() { if (this.wait) return; end0.call(this); log.push('after'); };`,
    // A turn end that asks once more or not at all on some turns.
    odd: `var end0 = BattleManager.endTurn, n = 0;
BattleManager.endTurn = function() { n++; if (n % 5 === 3) { this.refreshStatus(); return; } end0.call(this); if (n % 4 === 0) { $gameParty.m[0].hp = 1; this.refreshStatus(); } };`,
    // Both originals hidden in a closure, nothing for the speedup to look at.
    hidden: `(function() { var skill = Scene_Battle.prototype.commandSkill, end = BattleManager.endTurn;
Scene_Battle.prototype.commandSkill = function() { skill.call(this); log.push('text'); };
BattleManager.endTurn = function() { end.call(this); log.push('side effects'); }; })();`,
    randomDraw: `Window_SkillList.prototype.drawItem = function() { return Math.random(); };
BattleManager._statusWindow.drawItem = function() { return Math.random(); };`
};
function world(on, plugin) {
    const logs = [], ctx = { console: { log: t => logs.push(t) } };
    ctx.window = ctx;
    vm.createContext(ctx);
    // As rpg_update_helpers.js does before the plugins load.
    vm.runInContext(stock + `(function() {
var home = window.__hrpgStock = { commandSkill: Scene_Battle.prototype.commandSkill }, f = home.commandSkill;
Scene_Battle.prototype.commandSkill = function() { return home.commandSkill.apply(this, arguments); };
Scene_Battle.prototype.commandSkill.toString = function() { return Function.prototype.toString.call(f); };
window.__hrpgLayers = { 'BattleManager.endTurn': [{ f: BattleManager.endTurn }] }; })();` + plugin, ctx);
    if (on) vm.runInContext(fast + '__hrpgApplyBattleFast();', ctx);
    vm.runInContext('var scene = new Scene_Battle();', ctx);
    ctx.logs = logs;
    return ctx;
}
let seed = 11;
const rnd = n => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return (seed >> 8) % n; };
for (const name of Object.keys(plugins)) {
    const a = world(false, plugins[name]), b = world(true, plugins[name]);
    assert(/skill list filled once, status drawn once/.test(b.logs.join()), name + ': ' + b.logs.join());
    const actors = [0, 1, 2].map(k => ({ skills: Array.from({ length: 9 + k * 9 }, (_, i) => i + k) }));
    for (const c of [a, b]) {
        const mk = (id) => ({ id, hp: 100, onTurnEnd() { this.hp -= this.id; } });
        c.$gameParty.m = [1, 2, 3].map(mk);
        c.$gameTroop.m = [4, 5].map(mk);
    }
    for (let i = 0; i < 600; i++) {
        const op = rnd(6), v = rnd(3), t = rnd(3), y = rnd(4) * 36;
        for (const c of [a, b]) {
            const w = c.scene._skillWindow;
            if (op === 0) c.BattleManager.who = actors[v];
            if (op === 1) c.scene._actorCommandWindow.ext = t;
            if (op === 2) { w._scrollY = y; w.updateCursor(); }
            if (op === 3) { c.pre = w.count; c.scene.commandSkill(); c.post = w.count; }
            if (op === 4) { c.BattleManager.wait = v === 0; c.BattleManager.endTurn(); }
            if (op === 5) { if (c.$gameParty.m.length > 2) c.$gameParty.m.pop(); else c.$gameParty.m.push({ id: 7, hp: 50, onTurnEnd() { this.hp--; } }); }
        }
        const see = c => JSON.stringify([c.scene._skillWindow.picture, c.scene._skillWindow._data, c.scene._skillWindow.cursor, c.scene._skillWindow._scrollY,
            c.scene._skillWindow.visible, c.scene._skillWindow._stypeId, c.BattleManager._statusWindow.picture, c.$gameParty.m.map(x => x.hp), c.log, c.BattleManager._phase]);
        assert.equal(see(b), see(a), name + ' step ' + i);
        if (op === 3 && name !== 'randomDraw') assert.equal(b.post - b.pre, 1, 'one filling per press');
        if (op === 3 && name === 'randomDraw') assert.equal(b.post - b.pre, a.post - a.pre, 'random drawing keeps every filling');
        assert(!Object.prototype.hasOwnProperty.call(b.scene._skillWindow, 'refresh'));
    }
    const na = a.BattleManager._statusWindow.count, nb = b.BattleManager._statusWindow.count;
    if (name === 'randomDraw') assert.equal(nb, na);
    else assert(nb < na / (name === 'odd' ? 1 : 3), name + ' status drawings ' + na + ' -> ' + nb);
}

// RetryBattle's save at the start of a battle: the same data comes back, and
// a packed one from an older run is still read.
{
    const plugin = `var packed = 0, DataManager = { data: { a: [1, 'x'], hp: 3 }, makeSaveContents: function() { return this.data; }, extractSaveContents: function(c) { this.data = c; } };
var JsonEx = JSON, LZString = { compressToBase64: function(t) { packed++; return 'N4' + t; }, decompressFromBase64: function(t) { return t.slice(2); } };
DataManager.saveGameForRetry = function() {
    var json = JsonEx.stringify(this.makeSaveContents());
    if (json.length >= 200000) {
        console.warn('Save data too big!');
    }
    this._retryData = LZString.compressToBase64(json);
};
DataManager.hasRetryData = function() {
    return !!this._retryData;
};
DataManager.loadGameForRetry = function() {
    if (this._retryData) {
        var json = LZString.decompressFromBase64(this._retryData);
        this.extractSaveContents(JsonEx.parse(json));
    }
};`;
    const c = world(true, plugin), D = c.DataManager, was = JSON.stringify(D.data);
    assert(/retry save not packed/.test(c.logs.join()), c.logs.join());
    D.loadGameForRetry();
    assert.equal(JSON.stringify(D.data), was, 'nothing saved yet');
    D.saveGameForRetry();
    assert.equal(c.packed, 0);
    assert(D.hasRetryData());
    D.data = null;
    D.loadGameForRetry();
    assert.equal(JSON.stringify(D.data), was);
    D._retryData = 'N4{"old":1}';
    D.loadGameForRetry();
    assert.equal(JSON.stringify(D.data), '{"old":1}');
}

// Animation sheets: the encrypted name first, nothing looked up twice.
{
    const w = read('mv_window_release.js'), i = w.indexOf('    var sheetFound = {};'), j = w.indexOf('    var laterSheets = [];', i);
    assert(i > 0 && j > i);
    const make = (files, encrypted) => {
        const asked = [], ctx = { asked, Decrypter: { hasEncryptedImages: encrypted, extToEncryptExt: p => p.replace('.png', '.rpgmvp') } };
        ctx.window = { __hrpgFileExists: p => { asked.push(p); return files.includes(p); } };
        vm.createContext(ctx);
        vm.runInContext(w.slice(i, j), ctx);
        return ctx;
    };
    let c = make(['img/animations/Hit1.rpgmvp'], true);
    assert.equal(c.animationSheetExists('Hit1'), true);
    assert.deepEqual(c.asked, ['img/animations/Hit1.rpgmvp']);
    assert.equal(c.animationSheetExists('None'), false);
    const n = c.asked.length;
    assert.equal(c.animationSheetExists('None'), false);
    assert.equal(c.animationSheetExists('Hit1'), true);
    assert.equal(c.asked.length, n, 'nothing asked twice');
    c = make(['img/animations/Plain.png', 'img/animations/Mz.png_'], true);
    assert.equal(c.animationSheetExists('Plain'), true);
    assert.equal(c.animationSheetExists('Mz'), true);
    c = make(['img/animations/Plain.png'], false);
    assert.equal(c.animationSheetExists('Plain'), true);
    assert.deepEqual(c.asked, ['img/animations/Plain.png']);
}
console.log('battle windows filled once ok');
