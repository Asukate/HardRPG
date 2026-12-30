// Enemy parameters and the questions asked with them on every battle frame
// (Karryn's Prison): the short ways must answer like the game's own functions,
// in every order of changes, and work out much less.
// Run with node tests/test_battle_params.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict, fs = require('fs'), path = require('path'), vm = require('vm');
const file = fs.readFileSync(path.resolve(__dirname, '../src/mv_logic_fast.js'), 'utf8');
const a0 = file.indexOf('function __hrpgSrcHash('), a1 = file.indexOf('function __hrpgApplyMapLightFast('), b0 = file.indexOf('function __hrpgApplyBattleFast('), b1 = file.indexOf('\nfunction ', b0 + 10);
assert(a0 >= 0 && a1 > a0 && b0 > 0 && b1 > b0);
const fast = file.slice(a0, a1) + file.slice(b0, b1);

// Stand-ins for the game's functions carry the mark ('#hash') of the original.
const game = `
Number.prototype.clamp = function(min, max) { return Math.min(Math.max(this, min), max); };
var DEBUG_MODE = true, VAR_AP_PER_CLVL = 2, VAR_OP_PER_CLVL = 3, VAR_AP_PER_EJC = 1.5, VAR_OP_PER_EJC = 1.25;
var PARAM_CHARM_ID = 7, ACTOR_KARRYN_ID = 1, EQUIP_SLOT_TITLE_ID = 1;
var ENEMYTYPE_GUARD_TAG = 1, ENEMYTYPE_BOSS_TAG = 'boss', ENEMYTYPE_GOBLIN_TAG = 3, ENEMYTYPE_VISITOR_TAG = 4;
var POSE_A = 'a', POSE_B = 'b', POSE_C = 'c', work = 0;
var usual = '(base + plus) * paramRate * buffRate + flat';
var Yanfly = { Param: { BPCFormula: [usual, usual, usual, usual, 'base + plus + v[1]', usual, usual, usual] } };
function Game_Switches() { this._data = []; } Game_Switches.prototype.setValue = function(i, v) { this._data[i] = v; };
function Game_Variables() { this._data = []; } Game_Variables.prototype.setValue = function(i, v) { this._data[i] = v; };
var $gameSwitches = new Game_Switches(), $gameVariables = new Game_Variables();
$gameVariables._data[1] = 4;
function Game_BattlerBase() {}
var P = Game_BattlerBase.prototype;
P.isActor = function() { return false; };
P.isEnemy = function() { return false; };
P.paramBase = function(id) { return this.base[id]; };
P.paramPlus = function(id) { return this.plus; };
P.paramRate = function(id) { work++; return this.rate; };
P.paramBuffRate = function(id) { return this.buff; };
P.paramFlat = function(id) { return this.flat; };
P.paramMax = function(id) { return this.most; };
P.paramMin = function(id) { '#2003375074'; return 1; };
P.param = function(paramId) {
    '#4089988068';
    this._baseParamCache = this._baseParamCache || [];
    if (this._baseParamCache[paramId] && (this.isActor() && paramId != PARAM_CHARM_ID)) return this._baseParamCache[paramId];
    var base = this.paramBase(paramId), plus = this.paramPlus(paramId), paramRate = this.paramRate(paramId), buffRate = this.paramBuffRate(paramId), flat = this.paramFlat(paramId);
    var minValue = this.paramMin(paramId), maxValue = Math.max(minValue, this.paramMax(paramId)), v = $gameVariables._data;
    this._baseParamCache[paramId] = Math.round(eval(Yanfly.Param.BPCFormula[paramId]).clamp(minValue, maxValue));
    return this._baseParamCache[paramId];
};
P.refresh = function() { this.flat = -this.flat; };
P.currentPercentOfOrgasm = function(oneMax) {
    '#4080930475';
    var value = Math.floor(this.pleasure * 100 / this.orgasmPoint());
    return value >= 100 && oneMax ? 100 : value;
};
Object.defineProperties(P, {
    def: { get: function() { return this.param(3); }, configurable: true },
    end: { get: function() { return this.def; }, configurable: true },
    tp: { get: function() { return this._tp; }, configurable: true },
    pleasure: { get: function() { return this.tp; }, configurable: true }
});
function Game_Battler() {} Game_Battler.prototype = Object.create(P);
function Game_Actor() { this.poseName = 'a'; this._stsLearnSkills = []; this.title = null; this.base = [9, 8, 7, 6, 5, 4, 3, 2]; this.plus = 1; this.rate = 1; this.buff = 1; this.flat = 0; this.most = 999; }
var A = Game_Actor.prototype = Object.create(Game_Battler.prototype);
A.isActor = function() { return true; };
A.equips = function() { work++; return [null, this.title]; };
A.isUsingThisTitle = function(id) { '#1942938308'; var e = this.equips(); return !!e[1] && id == e[1].id; };
A.hasEdict = function(id) { '#1368504754'; return this.isStsLearnedSkill(id); };
A.isStsLearnedSkill = function(id) { '#2370614114'; return this._stsLearnSkills[id]; };
A.isInAPose = function() { work++; return this.poseName == POSE_A; };
A.isInBPose = function() { let pose = this.poseName; return ( pose == POSE_B || pose == POSE_C ); };
A.isInEitherPose = function() { return this.isInAPose() || $gameParty.isInGloryBattle || !this.isInBPose(); };
A.isInOddPose = function() { return this.poseName == POSE_A && this.flat > 0; };
var $gameParty = { isInGloryBattle: false }, actors = [new Game_Actor(), new Game_Actor()], now = 0;
var $gameActors = { actor: function(id) { work++; return actors[now]; } };
var Karryn = {};
Karryn.hasEdict = function(id) { '#2723029174'; return $gameActors.actor(ACTOR_KARRYN_ID).hasEdict(id); };
Karryn.isInBPose = function() { return $gameActors.actor(ACTOR_KARRYN_ID).isInBPose(); };
Karryn.isInEitherPose = function() { return $gameActors.actor(ACTOR_KARRYN_ID).isInEitherPose(); };
Karryn.isInOddPose = function() { return $gameActors.actor(ACTOR_KARRYN_ID).isInOddPose(); };
function Game_Enemy() {}
var E = Game_Enemy.prototype = Object.create(Game_Battler.prototype);
E.isEnemy = function() { return true; };
E.enemy = function() { return this.data; };
E.enemyType = function() { return this._enemyType; };
E.enemyLvl = function() { '#2630175327'; return this.level; };
E.hasEjaculationStock = function() { return this.stock; };
E.prisonGuardEdictArousalPoint = function() { return Karryn.hasEdict(2) ? 0.5 : 1; };
E.inmateEdictArousalPoint = function() { return Karryn.hasEdict(3) ? 1.5 : this.odd; };
E.prisonGuardEdictOrgasmPoint = function() { return actors[now].isUsingThisTitle(5) ? 0.7 : 1; };
E.inmateEdictOrgasmPoint = function() { return this.odd; };
E.limit = function(base, per, level, guard, inmate, each) {
    var value = base + this.end * per + this.enemyLvl() * level;
    if (this.isPrisonGuard) value *= this[guard](); else if (this.isInmate) value *= this[inmate]();
    for (var i = 0; i < this._ejaculationCount; i++) value *= each;
    return Math.round(value);
};
E.arousalPoint = function() { '#578028127'; return this.limit(this._arousalBasePoint, this.data.dataArousalPoint, VAR_AP_PER_CLVL, 'prisonGuardEdictArousalPoint', 'inmateEdictArousalPoint', VAR_AP_PER_EJC); };
E.orgasmPoint = function() { '#2252359203'; return this.limit(this._orgasmBasePoint, this.data.dataOrgasmPoint, VAR_OP_PER_CLVL, 'prisonGuardEdictOrgasmPoint', 'inmateEdictOrgasmPoint', VAR_OP_PER_EJC); };
E.isAroused = function() { '#4277905333'; if (!DEBUG_MODE) return false; return this.pleasure >= this.arousalPoint() && this.hasEjaculationStock(); };
[['isPrisonGuard', function () { return this.isGuardType; }], ['isGuardType', function () { return this.enemyType() == ENEMYTYPE_GUARD_TAG || this.isBoss; }],
 ['isBoss', function () { return this.enemyType() == ENEMYTYPE_BOSS_TAG; }], ['isVisitorType', function () { return this.enemyType() === ENEMYTYPE_VISITOR_TAG; }],
 ['isInmate', function () { return (!this.isPrisonGuard && !this.isVisitorType && this.enemyType() !== 0); }],
 ['isRareGoblin', function () { return this.enemyType() == ENEMYTYPE_GOBLIN_TAG && this.level > 5; }], ['isUnique', function () { return this._tagUnique; }]
].forEach(function(d) { Object.defineProperty(E, d[0], { get: d[1], configurable: true }); });
var enemies = [0, 1, 2, 3, 4, 5].map(function(i) {
    return Object.assign(new Game_Enemy(), { base: [5, 6, 7, 8 + i, 9, 1, 2, 3], plus: i, rate: 1 + i / 7, buff: 1, flat: i - 2, most: 400, level: i * 2, stock: true, odd: 1, _tp: 0, _ejaculationCount: 0,
        _enemyType: [1, 2, 3, 4, 0, 'boss'][i], _tagUnique: i === 5, _arousalBasePoint: 10, _orgasmBasePoint: 20, data: { dataArousalPoint: 2, dataOrgasmPoint: 3 } });
});
var kinds = ['isPrisonGuard', 'isGuardType', 'isBoss', 'isVisitorType', 'isInmate', 'isRareGoblin', 'isUnique'], out = [];
function look() {
    return [enemies.map(function(e) {
        return [e.isAroused(), e.currentPercentOfOrgasm(), e.currentPercentOfOrgasm(true), e.param(2), e.param(4), e.param(7), e.arousalPoint(), e.orgasmPoint(), kinds.map(function(k) { return e[k]; })];
    }), Karryn.hasEdict(2), Karryn.hasEdict(3), actors.map(function(a) { return [a.isUsingThisTitle(5), a.isUsingThisTitle(6), a.param(3)]; }),
    Karryn.isInBPose(), Karryn.isInEitherPose(), Karryn.isInOddPose()];
}
function Spriteset_Battle() {}
Spriteset_Battle.prototype.update = function() { out.push(look()); if (mid) mid(); out.push(look()); };
var mid = null, set = new Spriteset_Battle();
`;
function make(before, on) {
    const logs = [], c = vm.createContext({ console: { log: t => logs.push(t) } });
    vm.runInContext('var window = this;' + game + (before || ''), c);
    if (on) vm.runInContext(fast + `
        var realHash = __hrpgSrcHash;
        __hrpgSrcHash = function(t) { var m = /'#(\\d+)'/.exec(t); return m ? +m[1] : realHash(t); };
        __hrpgApplyBattleFast();`, c);
    c.logs = logs;
    return c;
}
let seed = 9;
const rnd = n => (seed = (seed * 1103515245 + 12345) & 0x7fffffff, (seed >> 8) % n);
const e = 'enemies[# % 6]';
// Between two passes anything may change; inside one only what drops the
// remembered values, or a pose.
const between = [e + '._tp = #', e + '._tp = 0', e + '._tp = 0', e + '.plus = #', e + '.rate = # / 40', e + '.rate = -1', e + '.buff = 1 + (# % 8 - 4) / 4', e + '.flat = # - 100', e + '.most = #',
    e + '._ejaculationCount = # % 4', e + '.stock = !(# % 3)', e + '.level = # % 9', e + '.odd = (# % 5 - 1) / 2', e + '._enemyType = [0, 1, 2, 3, 4, "boss", undefined][# % 7]', e + '._arousalBasePoint = # - 60',
    e + '._orgasmBasePoint = # - 90', e + '.data = { dataArousalPoint: # % 5 - 1, dataOrgasmPoint: # % 4 - 1 }', e + '._tp = NaN', e + '._tp = 3', 'actors[# % 2]._stsLearnSkills[2 + # % 2] = !(# % 2)', 'now = # % 2',
    'actors[# % 2].title = # % 3 ? { id: 5 + # % 2 } : null', 'actors[# % 2].poseName = "abc"[# % 3]', '$gameParty.isInGloryBattle = !(# % 2)', 'DEBUG_MODE = !!(# % 4)', '$gameVariables.setValue(1, #)',
    'Yanfly.Param.BPCFormula[3] = # % 3 ? usual : "base * 2"', 'window.__hrpgNoParamDirect = # % 2'];
const inside = [e + '.refresh()', '$gameVariables.setValue(1, #)', 'actors[# % 2].poseName = "abc"[# % 3]', '$gameSwitches.setValue(1, true)'];
const fill = t => t.replace(/#/g, () => rnd(200));
function both(before, label) {
    const a = make(before, false), b = make(before, true);
    for (let i = 0; i < 4000; i++) {
        const change = [between, between, between].slice(0, rnd(4)).map(l => fill(l[rnd(l.length)])).join(';');
        const mid = rnd(3) ? 'null' : 'function() {' + fill(inside[rnd(inside.length)]) + '}';
        for (const c of [a, b]) vm.runInContext(change + '; mid = ' + mid + '; out = []; set.update(); mid = null; out.push(look());', c);
        assert.equal(JSON.stringify(b.out), JSON.stringify(a.out), label + ' ' + i + ': ' + change + ' / ' + mid);
    }
    // One quiet frame: how much is worked out?
    for (const c of [a, b]) vm.runInContext('work = 0; mid = null; set.update();', c);
    assert(!/not installed/.test(b.logs.join()), b.logs.join());
    return { logs: b.logs.join(), old: a.work, now: b.work };
}
let r = both('', 'all on');
assert(/enemy parameters while drawing, enemy kinds by type, enemy limits without their parameters/.test(r.logs), r.logs);
assert(r.now < r.old / 2, r.now + ' of ' + r.old);
r = both('window.__hrpgNoEnemyKinds = window.__hrpgNoEnemyLimits = window.__hrpgNoActorAnswers = true;', 'switched off');
assert(/enemy parameters while drawing/.test(r.logs) && !/enemy kinds|enemy limits/.test(r.logs), r.logs);
r = both('window.__hrpgNoBattleFast = true;', 'nothing');
assert(!r.logs && r.now === r.old);
// Changed by a mod: a kind that depends on more, a pose question with a side
// effect, a limit of its own.
r = both(`Object.defineProperty(E, 'isBoss', { get: function () { return this._tagUnique; }, configurable: true });
    A.isInBPose = function() { return this.poseName == POSE_B && Karryn.hasEdict(2); };`, 'mod');
assert(/enemy kinds by type/.test(r.logs), r.logs);
r = both("E.arousalPoint = function() { return 1; };", 'own limit');
assert(!/enemy limits/.test(r.logs), r.logs);

// Which questions are shortened: the ones that read nothing else, no others.
{
    const c = make('', true);
    const short = vm.runInContext(`[kinds.filter(function(k) { return /answers/.test(String(Object.getOwnPropertyDescriptor(E, k).get)); }).join(),
        Object.keys(Karryn).filter(function(k) { return /stamp/.test(String(Karryn[k])); }).join()].join(' ')`, c);
    // isInAPose counts its calls here, so what asks it is not pure either.
    assert.equal(short, 'isPrisonGuard,isGuardType,isBoss,isVisitorType,isInmate isInBPose');
}
console.log('battle parameters: all checks passed');
