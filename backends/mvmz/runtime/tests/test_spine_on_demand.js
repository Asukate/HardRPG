// PictureSpine.js with a long list loads skeletons when they are shown and keeps the newest.
// Run with node tests/test_spine_on_demand.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const source = fs.readFileSync(path.resolve(__dirname, '../src/rpg_update_helpers.js'), 'utf8');
const part = source.slice(source.indexOf('/* PictureSpine.js loads'), source.indexOf('/* Event loops that only wait'));

function game(count, extra) {
    const data = {}, loads = [], params = {};
    class Game_Spine {
        static spineData() { return data; }
        static fullName(name) { return name in data ? name : ''; }
        static loadSkeleton(name) {
            if (!data[name] || 'animations' in data[name]) return;
            loads.push(name); data[name] = Game_Spine.slow ? null : {animations: []};
        }
    }
    const env = {PluginManager: {setParameters(n, p) { params[n] = p; }}, Game_Spine};
    vm.runInNewContext(part, env);
    const given = Object.assign({'json file': JSON.stringify([...Array(count).keys()].map(i => 's' + i + '.json'))}, extra);
    env.PluginManager.setParameters('PictureSpine', given);
    for (let i = 0; i < count; i++) data['s' + i] = {};
    env.__hrpgLimitSkeletons();
    return {data, loads, given, params: params.PictureSpine, Spine: Game_Spine,
        kept: () => Object.keys(data).filter(k => data[k] && 'animations' in data[k])};
}
const auto = {'disable auto loading': 'false'};
let g = game(24, auto);
assert.equal(g.params['disable auto loading'], 'false', 'a short list still loads at the title');
g = game(230, {});
assert.ok(!('disable auto loading' in g.params), 'an old plugin version without the option is left alone');

g = game(230, auto);
assert.equal(g.params['disable auto loading'], 'true');
assert.equal(g.given['disable auto loading'], 'false', 'the game list itself is not changed');
for (let i = 0; i < 100; i++) g.Spine.loadSkeleton('s' + i);
assert.equal(g.loads.length, 100);
assert.deepEqual(g.kept(), [...Array(24).keys()].map(i => 's' + (76 + i)));
g.Spine.loadSkeleton('s99');
assert.equal(g.loads.length, 100, 'a kept one is not loaded again');
g.Spine.loadSkeleton('s0');
assert.equal(g.loads.length, 101, 'a dropped one is');
g.Spine.slow = true; g.Spine.loadSkeleton('s1'); g.Spine.slow = false;
for (let i = 100; i < 160; i++) g.Spine.loadSkeleton('s' + i);
assert.equal(g.data.s1, null, 'one that is still loading is never marked as not loaded');
assert.equal(g.kept().length, 23);
console.log('skeletons on demand: ok');
