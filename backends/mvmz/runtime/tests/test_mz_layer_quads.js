// A MZ tile layer too big to keep as a picture goes to the canvas in one call:
// the same tiles, in the same order, as one drawImage each.
// Run with node tests/test_mz_layer_quads.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict, fs = require('fs'), path = require('path'), vm = require('vm');
const code = fs.readFileSync(path.resolve(__dirname, '../src/mz/mz_canvas_tiles.js'), 'utf8');
let seed = 9;
const rnd = n => (seed = (seed * 1103515245 + 12345) & 0x7fffffff, (seed >> 8) % n);

function Layer() { this._elements = []; this._images = []; this._bitmaps = []; this.visible = true; this.worldAlpha = 1; }
Layer.prototype.clear = function() { this._elements.length = 0; };
Layer.prototype.addRect = function(set, sx, sy, dx, dy, w, h) { this._elements.push([set, sx, sy, dx, dy, w, h]); };
Layer.prototype.setBitmaps = function(b) { this._bitmaps = b; this._images = b.map(x => x.image); };
Layer.prototype.isReady = () => true;
Layer.prototype.destroy = function() {};
Layer.prototype._renderCanvas = function(r) {   // what the adapter's does
    const wt = this.worldTransform;
    for (const e of this._elements) {
        if (e[0] >= 0 && !this._images[e[0]]) continue;
        log.push([e[0] < 0 ? 'shadow' : this._images[e[0]].id].concat(e[0] < 0 ? [] : [e[1], e[2]],
            e.slice(3), [wt.a, wt.b, wt.c, wt.d, wt.tx, wt.ty, this.worldAlpha]).join());
    }
    calls++;
};
let log = [], calls = 0, quads = 0;
const g = { __vitaGpuCanvas: true, __hrpgFlags: {}, Tilemap: { Layer }, document: { createElement: () => {
    const c = { id: 'shadow', width: 0, height: 0 };
    c.getContext = () => ({ fillRect(x, y, w, h) { assert.equal(this.fillStyle, 'rgba(0,0,0,0.5)'); assert.deepEqual([x, y, w, h], [0, 0, c.width, c.height]); } });
    return c;
} } };
vm.runInNewContext(code, g);
const ctx = { globalCompositeOperation: 'source-over', save() {}, restore() {},
    __hrpgDrawTileQuads(srcs, q, n, ax, ay, a, b, c, d, tx, ty, alpha, gco) {
        quads++;
        assert.equal(gco, 0);
        for (let i = 0; i < n; i++) {
            const r = Array.from(q.subarray(i * 9, i * 9 + 9)), src = srcs[r[8]];
            if (!src) continue;
            if (src.id === 'shadow') assert(r[0] === 0 && r[1] === 0 && r[4] <= src.width && r[5] <= src.height);
            log.push([src.id].concat(src.id === 'shadow' ? [] : r.slice(0, 2), r.slice(2, 6), [a, b, c, d, tx, ty, alpha]).join());
        }
    } };
const renderer = { context: ctx }, layer = new Layer();
for (let round = 0; round < 400; round++) {
    if (rnd(3) === 0 || !round) layer.setBitmaps([0, 1, 2, 3].slice(0, 1 + rnd(4)).map(i => ({ image: rnd(9) ? { id: 'img' + i } : null })));
    if (rnd(3) || !round) {
        layer.clear();
        layer.addRect(0, 0, 0, 0, 0, 48, 48);
        layer.addRect(0, 48, 0, 1296, 720, 48, 48);
        for (let i = rnd(90); i > 0; i--)
            layer.addRect(rnd(6) - 1, rnd(16) * 24, rnd(16) * 24, rnd(54) * 24, rnd(30) * 24, rnd(2) ? 24 : 48, rnd(2) ? 24 : 48);
        if (rnd(20) === 0) layer.addRect(0, 0, 0, 0.5, 0, 24, 24);   // not whole: tile by tile
    }
    layer.worldAlpha = rnd(5) ? 1 : 0.5;
    layer.worldTransform = { a: rnd(4) ? 1 : 1.5, b: rnd(9) ? 0 : 0.1, c: 0, d: 1, tx: rnd(80) - 40, ty: rnd(80) / 4 };
    log = []; g.__hrpgFlags.noLayerQuads = true; const before = quads; layer._renderCanvas(renderer); const want = log;
    assert.equal(quads, before, 'the off switch');
    log = []; g.__hrpgFlags.noLayerQuads = false; layer._renderCanvas(renderer);
    assert.deepEqual(log, want, 'round ' + round);
}
assert(quads > 300 && calls > 400 && calls < 450, quads + ' ' + calls);
console.log('MZ layer quads ok (' + quads + ' layers in one call)');
