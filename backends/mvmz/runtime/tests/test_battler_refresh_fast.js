'use strict';

const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const logicFastSrc = fs.readFileSync(
    path.join(__dirname, '..', 'src', 'mv_logic_fast.js'), 'utf8');

function makeEnv(opts) {
    opts = opts || {};
    const logs = [];
    const counters = {
        allTraits: 0,
        traitObjects: 0,
        states: 0,
        getPassiveStateData: 0,
        jeStringify: 0,
        jeParse: 0,
    };

    const ctx = {
        console: { log: (s) => logs.push(String(s)), warn: () => {}, error: () => {} },
        window: null,
        Imported: { YEP_EquipBattleSkills: false },
        DataManager: { isBattleTest: () => !!opts.battleTest, isSkill: () => false },
        Scene_Boot: { prototype: { start: function() {} } },
        Scene_Map: { prototype: { start: function() {} } },
        Game_Interpreter: { prototype: {} },
        Game_Map: { prototype: {} },
        Game_Event: { prototype: {} },
        Game_CommonEvent: { prototype: {} },
        Game_CharacterBase: { prototype: {} },
        Game_Character: { prototype: {} },
        Game_Switches: { prototype: {} },
        Game_Variables: { prototype: {} },
        Game_SelfSwitches: { prototype: {} },
        Game_Party: { prototype: {} },
        Game_Player: { prototype: {} },
        Game_Follower: { prototype: {} },
        Sprite_Character: { prototype: {} },
        Spriteset_Map: { prototype: {} },
        Graphics: {},
        SceneManager: {},
        Sprite: { prototype: {} },
        Sprite_Base: { prototype: {} },
        Window_Base: { prototype: {} },
        Bitmap: { prototype: {} },
        Spriteset_Base: { prototype: {} },
        Scene_Base: { prototype: {} },
        $dataStates: [
            null,
            { id: 1, priority: 50, traits: [{ code: 41, dataId: 2, value: 1 }, { code: 22, dataId: 0, value: 0.1 }, { code: 51, dataId: 10, value: 1 }], plusParams: [10, 0], rateParams: [1.5, 1], flatParams: [3, 0], maxParams: [500, 0], minParams: [5, 0] },
            { id: 2, priority: 80, traits: [{ code: 41, dataId: 7, value: 1 }], plusParams: [20, 0], rateParams: [2.0, 1], flatParams: [4, 0], maxParams: [800, 0], minParams: [9, 0] },
            { id: 3, priority: 40, traits: [{ code: 41, dataId: 9, value: 1 }], plusParams: [100, 0], rateParams: [3.0, 1], flatParams: [50, 0], maxParams: [900, 0], minParams: [12, 0] },
            { id: 4, priority: 50, traits: [{ code: 41, dataId: 44, value: 1 }], plusParams: [0, 0], rateParams: [1.0, 1], flatParams: [0, 0], maxParams: [0, 0], minParams: [0, 0] },
            { id: 5, priority: 95, traits: [{ code: 41, dataId: 55, value: 1 }], plusParams: [0, 0], rateParams: [1.0, 1], flatParams: [0, 0], maxParams: [0, 0], minParams: [0, 0] },
            { id: 6, priority: 80, traits: [{ code: 41, dataId: 66, value: 1 }], plusParams: [0, 0], rateParams: [1.0, 1], flatParams: [0, 0], maxParams: [0, 0], minParams: [0, 0] },
        ],
        $dataActors: [
            null,
            { id: 1, traits: [{ code: 41, dataId: 1, value: 1 }], passiveStates: [2] },
        ],
        $dataClasses: [
            null,
            { id: 1, traits: [{ code: 41, dataId: 3, value: 1 }], equipSlots: [1, 2], passiveStates: [] },
        ],
        $dataWeapons: [
            null,
            { id: 1, traits: [{ code: 41, dataId: 5, value: 1 }], passiveStates: [2, 3] },
        ],
        $dataArmors: [null],
        $dataSkills: [
            null,
            { id: 1 },
            { id: 2, passiveStates: [2] },
        ],
        $dataEnemies: [
            null,
            { id: 1, traits: [{ code: 41, dataId: 6, value: 1 }], passiveStates: [2] },
        ],
        Yanfly: {
            APS: {},
            Equip: {},
            Util: {
                onlyUnique: function(value, index, self) {
                    return self.indexOf(value) === index;
                }
            }
        },
        Game_Item: function(cls, id) {
            this._dataClass = cls || '';
            this._itemId = id || 0;
        },
        JsonEx: {
            stringify: function(object) { counters.jeStringify++; return JSON.stringify(object); },
            parse: function(json) { counters.jeParse++; return JSON.parse(json); },
            makeDeepCopy: function(object) { return this.parse(this.stringify(object)); },
        },
    };
    ctx.Game_Item.prototype.object = function() {
        if (this._dataClass === 'weapon') return ctx.$dataWeapons[this._itemId] || null;
        if (this._dataClass === 'armor') return ctx.$dataArmors[this._itemId] || null;
        return null;
    };
    ctx.window = ctx;
    vm.createContext(ctx);

    // Define MV classes + YEP_AutoPassiveStates + YEP_EquipCore + YEP_BaseParamControl inside vm
    vm.runInContext(`
        Array.prototype.contains = function(el) { return this.indexOf(el) >= 0; };

        function Game_BattlerBase() {}
        Game_BattlerBase.prototype.states = function() {
            return this._states.map(function(id) { return $dataStates[id]; });
        };
        Game_BattlerBase.prototype.traitObjects = function() {
            return this.states();
        };
        Game_BattlerBase.prototype.allTraits = function() {
            return this.traitObjects().reduce(function(r, obj) { return r.concat(obj.traits); }, []);
        };
        Game_BattlerBase.prototype.traits = function(code) {
            return this.allTraits().filter(function(trait) { return trait.code === code; });
        };
        Game_BattlerBase.prototype.traitsWithId = function(code, id) {
            return this.allTraits().filter(function(trait) { return trait.code === code && trait.dataId === id; });
        };
        Game_BattlerBase.prototype.traitsPi = function(code, id) {
            return this.traitsWithId(code, id).reduce(function(r, trait) { return r * trait.value; }, 1);
        };
        Game_BattlerBase.prototype.traitsSum = function(code, id) {
            return this.traitsWithId(code, id).reduce(function(r, trait) { return r + trait.value; }, 0);
        };
        Game_BattlerBase.prototype.traitsSumAll = function(code) {
            return this.traits(code).reduce(function(r, trait) { return r + trait.value; }, 0);
        };
        Game_BattlerBase.prototype.traitsSet = function(code) {
            return this.traits(code).reduce(function(r, trait) { return r.concat(trait.dataId); }, []);
        };
        Game_BattlerBase.prototype.paramPlus = function(paramId) { return 7; };
        Game_BattlerBase.prototype.paramRate = function(paramId) { return 1.0; };
        Game_BattlerBase.prototype.customParamMax = function(paramId) { return 100; };
        Game_BattlerBase.prototype.customParamMin = function(paramId) { return 1; };

        // YEP_AutoPassiveStates exact sources
        Yanfly.APS.Game_BattlerBase_states = Game_BattlerBase.prototype.states;
        Game_BattlerBase.prototype.states = function() {
            var array = Yanfly.APS.Game_BattlerBase_states.call(this);
            array = array.concat(this.passiveStates());
            this.sortPassiveStates(array);
            return array;
        };
        Game_BattlerBase.prototype.sortPassiveStates = function(array) {
            array.sort(function(a, b) {
                var p1 = a.priority, p2 = b.priority;
                if (p1 !== p2) return p2 - p1;
                return a - b;
            });
        };
        Game_BattlerBase.prototype.passiveStates = function() {
            var array = [];
            var raw = this.passiveStatesRaw();
            for (var i = 0; i < raw.length; ++i) {
                var state = $dataStates[raw[i]];
                if (state && array.contains(state)) continue;
                array.push(state);
            }
            return array;
        };
        Game_BattlerBase.prototype.passiveStatesRaw = function() {
            var array = [];
            return array.filter(Yanfly.Util.onlyUnique);
        };
        Game_BattlerBase.prototype.getPassiveStateData = function(obj) {
            if (!obj) return [];
            if (!obj.passiveStates) return [];
            var array = [];
            for (var i = 0; i < obj.passiveStates.length; ++i) {
                var stateId = obj.passiveStates[i];
                if (!this.meetPassiveStateCondition(stateId)) continue;
                array.push(stateId);
            }
            var added = this.addEquipBattleTestSkillPassives(obj);
            if (added.length > 0) {
                for (var i = 0; i < added.length; ++i) {
                    var stateId = added[i];
                    if (!this.meetPassiveStateCondition(stateId)) continue;
                    array.push(stateId);
                }
            }
            return array;
        };
        Game_BattlerBase.prototype.addEquipBattleTestSkillPassives = function(obj) {
            if (!Imported.YEP_EquipBattleSkills) return [];
            if (!DataManager.isBattleTest()) return [];
            if (!DataManager.isSkill(obj)) return [];
            return obj.equipStates;
        };
        Game_BattlerBase.prototype.meetPassiveStateCondition = function(stateId) {
            return stateId !== 3; // state 3 fails condition
        };

        function Game_Battler() {}
        Game_Battler.prototype = Object.create(Game_BattlerBase.prototype);
        Game_Battler.prototype.constructor = Game_Battler;

        // YEP_BaseParamControl exact sources
        Game_Battler.prototype.paramPlus = function(paramId) {
            var value = Game_BattlerBase.prototype.paramPlus.call(this, paramId);
            var length = this.states().length;
            for (var i = 0; i < length; ++i) {
                var obj = this.states()[i];
                if (obj && obj.plusParams) value += obj.plusParams[paramId];
            }
            return value;
        };
        Game_Battler.prototype.paramRate = function(paramId) {
            var rate = Game_BattlerBase.prototype.paramRate.call(this, paramId);
            var length = this.states().length;
            for (var i = 0; i < length; ++i) {
                var obj = this.states()[i];
                if (obj && obj.rateParams) rate *= obj.rateParams[paramId];
            }
            return rate;
        };
        Game_Battler.prototype.paramFlat = function(paramId) {
            var value = 0;
            var length = this.states().length;
            for (var i = 0; i < length; ++i) {
                var obj = this.states()[i];
                if (obj && obj.flatParams) value += obj.flatParams[paramId];
            }
            return value;
        };
        Game_Battler.prototype.customParamMax = function(paramId) {
            var value = Game_BattlerBase.prototype.customParamMax.call(this, paramId);
            var length = this.states().length;
            for (var i = 0; i < length; ++i) {
                var obj = this.states()[i];
                if (obj && obj.maxParams && obj.maxParams[paramId]) {
                    value = Math.max(value, obj.maxParams[paramId]);
                }
            }
            return value;
        };
        Game_Battler.prototype.customParamMin = function(paramId) {
            var value = Game_BattlerBase.prototype.customParamMin.call(this, paramId);
            var length = this.states().length;
            for (var i = 0; i < length; ++i) {
                var obj = this.states()[i];
                if (obj && obj.minParams && obj.minParams[paramId]) {
                    value = Math.max(value, obj.minParams[paramId]);
                }
            }
            return value;
        };

        function Game_Actor() {
            this._actorId = 1;
            this._classId = 1;
            this._states = [1];
            this._equips = [new Game_Item('weapon', 1)];
            this._skills = [1, 2];
            this._passiveStatesRaw = undefined;
        }
        Game_Actor.prototype = Object.create(Game_Battler.prototype);
        Game_Actor.prototype.constructor = Game_Actor;
        Game_Actor.prototype.actor = function() { return $dataActors[this._actorId]; };
        Game_Actor.prototype.currentClass = function() { return $dataClasses[this._classId]; };
        Game_Actor.prototype.equips = function() {
            return this._equips.map(function(item) { return item.object(); });
        };
        Yanfly.Equip.Game_Actor_equips = Game_Actor.prototype.equips;
        Game_Actor.prototype.equips = function() {
            for (var i = 0; i < this.currentClass().equipSlots.length; ++i) {
                if (this._equips[i] === undefined || this._equips[i] === null) {
                    this._equips[i] = new Game_Item();
                }
            }
            return Yanfly.Equip.Game_Actor_equips.call(this);
        };
        Game_Actor.prototype.traitObjects = function() {
            var objects = Game_Battler.prototype.traitObjects.call(this);
            objects = objects.concat([this.actor(), this.currentClass()]);
            var equips = this.equips();
            for (var i = 0; i < equips.length; i++) {
                var item = equips[i];
                if (item) {
                    objects.push(item);
                }
            }
            return objects;
        };
        Game_Actor.prototype.passiveStatesRaw = function() {
            if (this._passiveStatesRaw !== undefined) return this._passiveStatesRaw;
            var array = Game_BattlerBase.prototype.passiveStatesRaw.call(this);
            array = array.concat(this.getPassiveStateData(this.actor()));
            array = array.concat(this.getPassiveStateData(this.currentClass()));
            for (var i = 0; i < this.equips().length; ++i) {
                var equip = this.equips()[i];
                array = array.concat(this.getPassiveStateData(equip));
            }
            for (var i = 0; i < this._skills.length; ++i) {
                var skill = $dataSkills[this._skills[i]];
                array = array.concat(this.getPassiveStateData(skill));
            }
            this._passiveStatesRaw = array.filter(Yanfly.Util.onlyUnique)
            return this._passiveStatesRaw;
        };

        function Game_Enemy() {
            this._enemyId = 1;
            this._states = [1];
            this._passiveStatesRaw = undefined;
        }
        Game_Enemy.prototype = Object.create(Game_Battler.prototype);
        Game_Enemy.prototype.constructor = Game_Enemy;
        Game_Enemy.prototype.enemy = function() { return $dataEnemies[this._enemyId]; };
        Game_Enemy.prototype.skills = function() { return [$dataSkills[1], $dataSkills[2]]; };
        Game_Enemy.prototype.traitObjects = function() {
            return Game_Battler.prototype.traitObjects.call(this).concat(this.enemy());
        };
        Game_Enemy.prototype.passiveStatesRaw = function() {
            if (this._passiveStatesRaw !== undefined) return this._passiveStatesRaw;
            var array = Game_BattlerBase.prototype.passiveStatesRaw.call(this);
            array = array.concat(this.getPassiveStateData(this.enemy()));
            for (var i = 0; i < this.skills().length; ++i) {
                var skill = this.skills()[i];
                array = array.concat(this.getPassiveStateData(skill));
            }
            this._passiveStatesRaw = array.filter(Yanfly.Util.onlyUnique)
            return this._passiveStatesRaw;
        };
    `, ctx);

    vm.runInContext(logicFastSrc + '\n__hrpgApplyLogicFast();\n', ctx);
    return { ctx, logs, counters };
}

// 1. Verify all 4 optimizations activate
const { ctx, logs, counters } = makeEnv();
assert(logs.some(l => l.includes('traitsPi/Sum on') && l.includes('set=true')), 'traitsSet fast path did not activate: ' + logs.join('\n'));
assert(logs.some(l => l.includes('YEP_AutoPassiveStates passiveStatesRaw on (actor=true enemy=true)')), 'YEP_APS passiveStatesRaw fast path did not activate');
assert(logs.some(l => l.includes('YEP_BaseParamControl state loops on (5)')), 'YEP_BPC state loops fast path did not activate');
assert(logs.some(l => l.includes('fast empty-object JsonEx.makeDeepCopy on')), 'JsonEx.makeDeepCopy fast path did not activate');

// 2. Verify passiveStatesRaw exact result & zero getPassiveStateData calls
const actor = vm.runInContext('new Game_Actor()', ctx);
const enemy = vm.runInContext('new Game_Enemy()', ctx);
let psdCalls = 0;
const origGetPsd = ctx.Game_BattlerBase.prototype.getPassiveStateData;
ctx.Game_BattlerBase.prototype.getPassiveStateData = function() { psdCalls++; return origGetPsd.apply(this, arguments); };
// Note: replacing prototype triggers safe fallback; first test without replacing prototype by checking result & spying via a non-overridden method
ctx.Game_BattlerBase.prototype.getPassiveStateData = origGetPsd;
let meetCalls = [];
actor.meetPassiveStateCondition = function(id) { meetCalls.push(id); return id !== 3; };
assert.deepStrictEqual(Array.from(actor.passiveStatesRaw()), [2]);
assert.deepStrictEqual(meetCalls, [2, 2, 3, 2], 'should check actor/weapon/skill passive states in exact order');
assert.strictEqual(actor._equips.length, 2, 'YEP_EquipCore slot padding must still run');
assert.deepStrictEqual(Array.from(enemy.passiveStatesRaw()), [2]);

// 3. Verify traitsSet exact ordered result for actor & enemy under YEP_APS:
//    State 2 (passive, prio 80 -> dataId 7) MUST come BEFORE State 1 (active, prio 50 -> dataId 2)!
assert.deepStrictEqual(Array.from(actor.traitsSet(41)), [7, 2, 1, 3, 5]);
assert.deepStrictEqual(Array.from(enemy.traitsSet(41)), [7, 2, 6]);

// 3b. Verify exact ordering with 2+ states of differing AND equal priorities
//     compared directly against stock reference (this.traits(code).reduce(concat)):
function stockTraitsSet(battler, code) {
    return battler.traits(code).reduce((r, t) => r.concat(t.dataId), []);
}
// Active: [1 (p50, d2), 4 (p50, d44), 5 (p95, d55)], Passive: [2 (p80, d7), 6 (p80, d66)]
// Expected state order: 5 (p95: 55), 2 (p80: 7), 6 (p80: 66), 1 (p50: 2), 4 (p50: 44)
actor._states = [1, 4, 5];
actor._passiveStatesRaw = [2, 6];
assert.deepStrictEqual(Array.from(actor.traitsSet(41)), [55, 7, 66, 2, 44, 1, 3, 5]);
assert.deepStrictEqual(Array.from(actor.traitsSet(41)), Array.from(stockTraitsSet(actor, 41)));

// Reverse active order with equal-priority passive state:
// Active: [4 (p50, d44), 6 (p80, d66), 1 (p50, d2)], Passive: [2 (p80, d7)]
// Expected: 6 (p80: 66), 2 (p80: 7), 4 (p50: 44), 1 (p50: 2)
actor._states = [4, 6, 1];
actor._passiveStatesRaw = [2];
assert.deepStrictEqual(Array.from(actor.traitsSet(41)), [66, 7, 44, 2, 1, 3, 5]);
assert.deepStrictEqual(Array.from(actor.traitsSet(41)), Array.from(stockTraitsSet(actor, 41)));

// Enemy with equal & differing priorities
enemy._states = [4, 1];
enemy._passiveStatesRaw = [2, 5];
assert.deepStrictEqual(Array.from(enemy.traitsSet(41)), [55, 7, 44, 2, 6]);
assert.deepStrictEqual(Array.from(enemy.traitsSet(41)), Array.from(stockTraitsSet(enemy, 41)));

// Single-matching-state fast path (code 51 only on state 1): zero states() calls
actor._states = [1];
actor._passiveStatesRaw = [2];
const origSort = ctx.Game_BattlerBase.prototype.sortPassiveStates;
let sortCalls = 0;
ctx.Game_BattlerBase.prototype.sortPassiveStates = function(arr) { sortCalls++; return origSort.call(this, arr); };
assert.deepStrictEqual(Array.from(actor.traitsSet(51)), [10]);
assert.strictEqual(sortCalls, 0, 'single-matching-state traitsSet must not invoke states()/sortPassiveStates');
assert.deepStrictEqual(Array.from(actor.traitsSet(41)), [7, 2, 1, 3, 5]);
assert.strictEqual(sortCalls, 1, 'multi-matching-state traitsSet must use states() to match priority sort');
ctx.Game_BattlerBase.prototype.sortPassiveStates = origSort;

// Verify custom allTraits override falls back cleanly
actor.allTraits = function() { return [{ code: 41, dataId: 99, value: 1 }]; };
assert.deepStrictEqual(Array.from(actor.traitsSet(41)), [99]);
delete actor.allTraits;

// 4. Verify YEP_BaseParamControl state loops produce exact results & avoid per-iteration states()
assert.strictEqual(actor.paramPlus(0), 7 + 10 + 20);
assert.strictEqual(actor.paramRate(0), 1.0 * 1.5 * 2.0);
assert.strictEqual(actor.paramFlat(0), 3 + 4);
assert.strictEqual(actor.customParamMax(0), 800);
assert.strictEqual(actor.customParamMin(0), 9);

// Verify overridden states() is called only ONCE per method (not N+1 times)
let customStateCalls = 0;
actor.states = function() { customStateCalls++; return [ctx.$dataStates[1], ctx.$dataStates[2]]; };
assert.strictEqual(actor.paramPlus(0), 7 + 10 + 20);
assert.strictEqual(actor.paramRate(0), 1.0 * 1.5 * 2.0);
assert.strictEqual(actor.paramFlat(0), 3 + 4);
assert.strictEqual(actor.customParamMax(0), 800);
assert.strictEqual(actor.customParamMin(0), 9);
assert.strictEqual(customStateCalls, 5, 'overridden states() must be called once per param method, got ' + customStateCalls);
delete actor.states;

// 5. Verify JsonEx.makeDeepCopy fast path
const emptyIn = vm.runInContext('({})', ctx);
const emptyOut = ctx.JsonEx.makeDeepCopy(emptyIn);
assert.strictEqual(Object.keys(emptyOut).length, 0);
assert.strictEqual(Object.getPrototypeOf(emptyOut), Object.getPrototypeOf(emptyIn));
assert.notStrictEqual(emptyOut, emptyIn, 'makeDeepCopy must return a fresh object');
assert.strictEqual(counters.jeStringify, 0, 'empty plain object should skip stringify');
assert.strictEqual(counters.jeParse, 0, 'empty plain object should skip parse');

const nonEmptyOut = ctx.JsonEx.makeDeepCopy(vm.runInContext('({ a: 1 })', ctx));
assert.strictEqual(nonEmptyOut.a, 1);
assert.strictEqual(counters.jeStringify, 1, 'non-empty object must use stringify');
assert.strictEqual(counters.jeParse, 1, 'non-empty object must use parse');

const arrOut = ctx.JsonEx.makeDeepCopy(vm.runInContext('([])', ctx));
assert(Array.isArray(arrOut) && arrOut.length === 0);
assert.strictEqual(counters.jeStringify, 2, 'empty array must not take plain-object fast path');

// 9. Fractions: sums and products must follow states()' priority order to the last digit.
{
    const saved = ctx.$dataStates;
    const rates = [0.1, 0.7, 1.1, 1.3, 0.9, 1.7];
    ctx.$dataStates = [null].concat(rates.map((r, i) => ({
        id: i + 1, priority: [10, 90, 50, 70, 30, 60][i], traits: [],
        plusParams: [r, 0], rateParams: [r, 1], flatParams: [r / 3, 0], maxParams: [r, 0], minParams: [r, 0] })));
    const stock = (b, key, start, op) => vm.runInContext('(function(b){return b.states()})', ctx)(b)
        .reduce((v, s) => op(v, s[key][0]), start);
    let differs = 0;
    for (const [own, passive] of [[[1, 2, 3], [4, 5, 6]], [[6, 1], [3, 2]], [[1], [2]], [[], [5, 4, 1]], [[3, 5, 1], []]]) {
        actor._states = own;
        actor._passiveStatesRaw = passive;
        const seq = own.concat(passive).map(i => ctx.$dataStates[i]);
        for (const [fn, key, start, op] of [['paramPlus', 'plusParams', 7, (a, x) => a + x],
            ['paramRate', 'rateParams', 1, (a, x) => a * x], ['paramFlat', 'flatParams', 0, (a, x) => a + x]]) {
            const want = stock(actor, key, start, op);
            assert.strictEqual(actor[fn](0), want, fn + ' order ' + own + ' / ' + passive);
            if (seq.reduce((v, s) => op(v, s[key][0]), start) !== want) differs++;
        }
    }
    assert(differs > 0, 'the sample must contain sums that depend on the order');
    ctx.$dataStates = saved;
}

console.log('test_battler_refresh_fast: all assertions passed');
