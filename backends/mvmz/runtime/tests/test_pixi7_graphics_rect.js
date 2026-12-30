// Pixi 7 rectangles (MV's screen fades and dimmers) are filled without a path:
// the Vita has to wait for a filled path, every frame.
// Run with node tests/test_pixi7_graphics_rect.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs'), path = require('path'), vm = require('vm');
class Container {}
class Graphics extends Container {}
const ctx = { console: { log() {} }, PIXI: { Container, Graphics, Transform: class {}, Matrix: class {}, Renderer: function () {} } };
ctx.window = ctx.globalThis = ctx;
vm.createContext(ctx);
vm.runInContext(fs.readFileSync(path.resolve(__dirname, '../src/pixi7_canvas.js'), 'utf8'), ctx);
const calls = [], g2d = {};
for (const k of ['save', 'restore', 'setTransform', 'beginPath', 'rect', 'moveTo', 'arc', 'fill', 'stroke', 'fillRect'])
    g2d[k] = (...a) => calls.push([k, ...a]);
const draw = (shape, line) => {
    const g = new Graphics();
    Object.assign(g, { worldTransform: { a: 1, b: 0, c: 0, d: 1, tx: 0, ty: 0 }, worldAlpha: 0.5, blendMode: 0,
        geometry: { graphicsData: [{ shape, fillStyle: { visible: true, alpha: 1, color: 0x102030 }, lineStyle: line }] } });
    calls.length = 0;
    g._renderCanvas({ context: g2d, resolution: 1 });
    return calls.map(c => c[0]).filter(n => !/save|restore|setTransform/.test(n));
};
const rect = { type: 1, x: -10, y: -20, width: 300, height: 200 }, line = { visible: true, width: 2, alpha: 1, color: 0 };
assert.deepEqual(draw(rect), ['fillRect']);
assert.deepEqual(calls.find(c => c[0] === 'fillRect'), ['fillRect', -10, -20, 300, 200]);
assert.equal(g2d.fillStyle, '#102030');
assert.equal(g2d.globalAlpha, 0.5);
assert.deepEqual(draw(rect, line), ['beginPath', 'rect', 'fillRect', 'stroke']);
assert.deepEqual(draw({ type: 2, x: 0, y: 0, radius: 5 }), ['beginPath', 'moveTo', 'arc', 'fill']);
console.log('pixi 7 rectangles: ok');
