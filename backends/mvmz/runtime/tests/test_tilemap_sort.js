// The tilemap's quick sort gives the order of MV's own, ties included: a
// particle container has no spriteId, and two of them at one height must not
// change places from frame to frame.
// Run with node tests/test_tilemap_sort.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict, fs = require('fs'), path = require('path'), vm = require('vm');
const t = fs.readFileSync(path.resolve(__dirname, '../src/mv_logic_fast.js'), 'utf8');
const a = t.indexOf('var stockSort = "function(){this.children.sort('), b = t.indexOf('var stockUpdLayerPos', a);
assert(a > 0 && b > a);
const cmps = {
    stock: function(a, b) { if (a.z !== b.z) { return a.z - b.z; } else if (a.y !== b.y) { return a.y - b.y; } else { return a.spriteId - b.spriteId; } },
    fog: function(a, b) { if ((a.z || 0) !== (b.z || 0)) { return (a.z || 0) - (b.z || 0); } else if ((a.y || 0) !== (b.y || 0)) { return (a.y || 0) - (b.y || 0); } else { return a.spriteId - b.spriteId; } },
    gfd: function(a, b) { if (a.z !== b.z) { return a.z - b.z; } else if (a.y !== b.y) { return a.y - b.y; } else if (a.x !== b.x) { return a.x - b.x; } else { return a.spriteId - b.spriteId; } }
};
let seed = 9;
const rnd = n => (seed = (seed * 1103515245 + 12345) & 0x7fffffff, (seed >> 8) % n);
for (const name of Object.keys(cmps)) {
    function Tilemap() {}
    Tilemap.prototype._compareChildOrder = cmps[name];
    Tilemap.prototype._sortChildren = function() { this.children.sort(this._compareChildOrder.bind(this)); };
    const old = Tilemap.prototype._sortChildren;
    const ctx = { Tilemap, console: { log() {} }, FLp: {}, srcLet: f => String(f).replace(/\s+/g, ''), yedSortStats: {}, PIXI: { DisplayObject: function() {} } };
    ctx.window = ctx;
    vm.createContext(ctx);
    vm.runInContext('(function(){' + t.slice(a, b) + '})()', ctx);
    assert.notEqual(Tilemap.prototype._sortChildren, old, name + ': the quick sort is on');
    for (let round = 0; round < 300; round++) {
        const list = [];
        for (let i = 0, n = 2 + rnd(30); i < n; i++) {
            const box = rnd(3) === 0;   // containers lie on a layer of their own
            list.push({ n: i, z: box ? 6 : rnd(4), y: rnd(4) * 48, x: rnd(3) * 48, spriteId: box ? undefined : i });
        }
        const map = new Tilemap(), stock = new Tilemap();
        map.children = list.slice(); stock.children = list.slice();
        for (let frame = 0; frame < 6; frame++) {
            map._sortChildren(); old.call(stock);
            assert.deepEqual(map.children.map(c => c.n), stock.children.map(c => c.n), name + ' round ' + round + ' frame ' + frame);
            if (frame % 2) list[rnd(list.length)].y = rnd(4) * 48;
        }
    }
}
console.log('tilemap sort ok');
