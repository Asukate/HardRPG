// A game that rewrites ToneFilter.adjustTone gets its own tint on the canvas
// route too (issue 103); every other game keeps the stock add and subtract.
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm'), assert = require('assert');
const source = fs.readFileSync(path.join(__dirname, '../src/mv_logic_fast.js'), 'utf8');
const from = source.indexOf("        var toneKey = null, toneLook = null;");
const to = source.indexOf("        fastToneRC.__hrpgBatchSafe = true;", from);
assert(from > 0 && to > from, 'section found');

function draw(adjustTone, tone, gray) {
    const ops = [];
    const context = { save() {}, restore() {}, setTransform() {}, createPattern: c => ({ of: c.colour }),
        fillRect() { ops.push([this.globalCompositeOperation, this.globalAlpha, this.fillStyle.of || this.fillStyle]); } };
    const tileContext = { fillRect() {} };
    const box = { window: {}, Math, Object, Graphics: { width: 640, height: 480 },
        Utils: { rgbToCssColor: (r, g, b) => `rgb(${r},${g},${b})` },
        document: { createElement: () => ({ getContext: () => tileContext, get colour() { return 'tile ' + tileContext.fillStyle; } }) },
        plain: [], ToneFilter: function() {} };
    box.ToneFilter.prototype.adjustTone = adjustTone;
    vm.runInNewContext("var fastToneRC = function() { plain.push([this._red, this._green, this._blue, this._gray].join()); };\n" +
        source.slice(from, to) + "\nthis.run = fastToneRC;", box);
    const sprite = { visible: true, _red: tone[0], _green: tone[1], _blue: tone[2], _gray: gray || 0,
        worldTransform: { a: 1, b: 0, c: 0, d: 1, tx: 0, ty: 0 } };
    box.run.call(sprite, { context, resolution: 1 });
    assert.deepStrictEqual([sprite._red, sprite._green, sprite._blue], tone, 'the sprite keeps its tone');
    return { ops, plain: box.plain.join(' ') };
}
const load = (R, G, B, r, g, b) => [R, 0, 0, r, 0, 0, G, 0, g, 0, 0, 0, B, b, 0, 0, 0, 0, 1, 0];
const stock = function(r, g, b) { this._loadMatrix(load(1, 1, 1, r / 255, g / 255, b / 255), true); };
const rm2k = function(r, g, b) {
    const s = v => v < 0 ? 1 + v / 255 : 1 - v / 255, o = v => v < 0 ? 0 : v / 255;
    this._loadMatrix(load(s(r), s(g), s(b), o(r), o(g), o(b)), true);
};

for (const tone of [[-15, -15, -15], [68, -34, -34], [255, 255, 255]]) {
    const d = draw(stock, tone, 20);
    assert.strictEqual(d.plain, tone.concat(20).join(), 'stock filter keeps the stock drawing');
    assert.strictEqual(d.ops.length, 0);
}
let d = draw(rm2k, [-150, -150, -150], 40);
assert.strictEqual(d.plain, '0,0,0,40', 'only the grey part is left to the stock drawing');
assert.strictEqual(d.ops.length, 1);
assert.strictEqual(d.ops[0][0], 'source-over');
assert(Math.abs(d.ops[0][1] - 150 / 255) < 1e-9);
assert.strictEqual(d.ops[0][2], '#000000');
d = draw(rm2k, [-95, -100, -100]);
assert.deepStrictEqual(d.ops, [['multiply', 1, 'tile rgb(160,155,155)']]);
d = draw(rm2k, [51, 51, 51]);
assert.deepStrictEqual(d.ops.map(o => o[0]), ['source-over', 'lighter']);
assert.strictEqual(d.ops[1][2], 'rgb(51,51,51)');
// Anything that is not a scale and an offset stays as it was.
d = draw(function() { const m = load(1, 1, 1, 0, 0, 0); m[1] = 0.5; this._loadMatrix(m); }, [-9, -9, -9]);
assert.strictEqual(d.plain, '-9,-9,-9,0'); assert.strictEqual(d.ops.length, 0);
d = draw(function() { throw new Error('needs WebGL'); }, [-9, -9, -9]);
assert.strictEqual(d.plain, '-9,-9,-9,0'); assert.strictEqual(d.ops.length, 0);

// A grey screen is tinted whole on the GPU, also while it shakes or zooms.
{
    const a = source.indexOf("        var fastToneRC = function(renderer) {");
    assert(a > 0 && a < from, 'grey section found');
    const grey = (t) => {
        const blits = [], fills = [];
        const context = { canvas: {}, save() {}, restore() {}, setTransform() {},
            fillRect() { fills.push(this.globalCompositeOperation); }, __hrpgTintBlit() { blits.push([].slice.call(arguments, 1)); } };
        const box = { window: {}, Math, Graphics: { width: 1280, height: 720, canUseSaturationBlend: () => true, canUseDifferenceBlend: () => true },
            Utils: { rgbToCssColor: () => '' } };
        vm.runInNewContext(source.slice(a, source.indexOf("        // A game may tint its own way", a)) + "\nthis.run = fastToneRC;", box);
        box.run.call({ visible: true, _red: -34, _green: 0, _blue: 10, _gray: 200,
            worldTransform: Object.assign({ a: 1, b: 0, c: 0, d: 1, tx: 0, ty: 0 }, t) }, { context, resolution: 1 });
        return { blits, fills };
    };
    for (const t of [{}, { tx: 7 }, { tx: -12, ty: 3 }, { a: 1.5, d: 1.5, tx: -200, ty: -90 }]) {
        const g = grey(t);
        assert.deepStrictEqual(g.blits, [[0, 0, 1280, 720, 0, 0, 0, 0, -34, 0, 10, 200]]);
        assert.strictEqual(g.fills.length, 0, 'nothing goes to the CPU');
    }
    assert.strictEqual(grey({ b: 0.1 }).blits.length, 0, 'a turned screen keeps the stock drawing');
}
console.log('game tone filter: ok');
