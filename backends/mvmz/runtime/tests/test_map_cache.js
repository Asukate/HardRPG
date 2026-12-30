// A kept map is only handed back while nothing has changed it (plugins write
// into $dataMap; the stock engine gives them a fresh copy on every visit).
// Run with node tests/test_map_cache.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const source = fs.readFileSync(path.resolve(__dirname, '../src/rpg_update_helpers.js'), 'utf8');
const part = source.slice(source.indexOf('// Keep the last four maps in memory'));

let reads = [], listReads = 0;
const page = () => ({conditions: {switch1Id: 1}, image: {characterName: 'a'}, trigger: 0,
                     get list() { listReads++; return [{code: 0}]; }});
const file = id => ({note: 'map' + id, width: 2, height: 1, data: [1, 2, 3, 4], encounterList: [],
                     events: [null, {id: 1, note: 'CUSTOM:3', x: 1, y: 1, pages: [page()]}]});
const env = {console: {log() {}}, DataManager: {
    loadMapData(id) { reads.push(id); env.window.$dataMap = file(id); this.onLoad(env.window.$dataMap); },
    onLoad(map) { map.meta = {}; map.events.forEach(e => { if (e) e.meta = {a: true}; }); }
}};
env.window = env;
vm.runInNewContext(part, env);
assert.equal(env.__hrpgInstallMapCache(4), true);
assert.equal(env.__hrpgInstallMapCache(4), false);
const visit = id => { const n = reads.length; env.DataManager.loadMapData(id); return reads.length > n; };

assert.equal(visit(1), true);
const first = env.$dataMap;
assert.equal(visit(2), true);
assert.equal(visit(1), false, 'an unchanged map is kept');
assert.equal(env.$dataMap, first);
assert.equal(listReads, 0, 'command lists stay deferred');

const changes = {
    'event note as a number': m => { m.events[1].note = 8; },
    'same text, other type': m => { m.events[1].x = '1'; },
    'new event': m => { m.events.push({id: 2, note: '', pages: []}); },
    'removed event': m => { m.events[1] = null; },
    'tile': m => { m.data[2] = 9; },
    'map note': m => { m.note = ''; },
    'page image': m => { m.events[1].pages[0].image.characterName = 'b'; },
    'page trigger': m => { m.events[1].pages[0].trigger = 4; },
    'new page': m => { m.events[1].pages.push(page()); },
    'event meta': m => { m.events[1].meta.b = 1; },
};
for (const [name, change] of Object.entries(changes)) {
    change(env.$dataMap);
    assert.equal(visit(1), true, name + ': loaded again');
    assert.equal(env.$dataMap.events[1].note, 'CUSTOM:3');
    assert.equal(visit(1), false, name + ': the new copy is kept');
}
// Fields that plugins add to the map or an event are dropped, as in a new copy.
const added = [m => { m.regionSounds = {1: 'a'}; }, m => { m.events[1].nActorID = 4; },
               m => { m.saved = true; m.events[1].extra = {}; }];
for (const add of added) {
    const before = env.$dataMap, keys = JSON.stringify([Object.keys(before), Object.keys(before.events[1])]);
    add(before);
    assert.equal(visit(1), false, 'added fields: no new read');
    assert.equal(JSON.stringify([Object.keys(env.$dataMap), Object.keys(env.$dataMap.events[1])]), keys);
    assert.equal(env.$dataMap.data, before.data);
}
env.$dataMap.regionSounds = {}; env.$dataMap.data[2] = 9;
assert.equal(visit(1), true, 'added field and a tile: loaded again');
delete env.$dataMap.width; env.$dataMap.other = 1;
assert.equal(visit(1), true, 'one field for another: loaded again');
env.__hrpgFlags = {noMapClean: true}; env.$dataMap.regionSounds = {};
assert.equal(visit(1), true, 'switched off: loaded again');
env.__hrpgFlags = undefined;
assert.equal(listReads, 0, 'command lists stay deferred');
for (const id of [3, 4, 5]) visit(id);
assert.equal(visit(1), false);
visit(6);
assert.equal(visit(2), true, 'only four maps are kept');
// Pages as the editor writes them are read field by field: each one counts.
const stock = () => ({
    conditions: {actorId: 1, actorValid: false, itemId: 1, itemValid: false, selfSwitchCh: 'A', selfSwitchValid: false,
                 switch1Id: 1, switch1Valid: false, switch2Id: 1, switch2Valid: false, variableId: 1, variableValid: false,
                 variableValue: 0},
    directionFix: false, image: {tileId: 0, characterName: 'd', direction: 2, pattern: 1, characterIndex: 0},
    get list() { listReads++; return []; }, moveFrequency: 3,
    moveRoute: {list: [{code: 0}], repeat: true, skippable: false, wait: false}, moveSpeed: 3, moveType: 0,
    priorityType: 0, stepAnime: false, through: false, trigger: 0, walkAnime: true});
env.DataManager.onLoad = (base => function (map) {
    map.events[1].pages = [stock(), stock()];
    return base.apply(this, arguments);
})(env.DataManager.onLoad);
visit(30);
assert.equal(visit(30), false);
let fields = 0;
const each = (get, skip) => {
    for (const key of Object.keys(get(stock()))) {
        if (skip.includes(key)) continue;
        for (const change of [o => { o[key] = o[key] === 7 ? 8 : 7; }, o => { delete o[key]; }, o => { o[key] = String(o[key]) + '0'; }]) {
            change(get(env.$dataMap.events[1].pages[1]));
            assert.equal(visit(30), true, key + ': loaded again');
            assert.equal(visit(30), false);
            fields++;
        }
    }
    get(env.$dataMap.events[1].pages[0]).extra = 1;
    assert.equal(visit(30), true, 'new key: loaded again');
};
each(p => p, ['list']);
each(p => p.conditions, []);
each(p => p.image, []);
each(p => p.moveRoute, ['list']);
assert.equal(fields, 3 * (12 + 13 + 5 + 3));
assert.equal(listReads, 0);
console.log('map cache checks passed');
