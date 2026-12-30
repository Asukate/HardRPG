// When the native light pass refuses a mask (small screens), its lights are
// drawn with gradients instead of leaving the map black (issue 118).
// node tests/test_radial_light_fallback.js
'use strict';
const assert = require('assert').strict, fs = require('fs'), path = require('path'), vm = require('vm');
const source = fs.readFileSync(path.resolve(__dirname, '../src/mv_plugin_rewrites.js'), 'utf8');
const from = source.indexOf('    var lightBuf = new Float32Array'), to = source.indexOf('    // Pre-parsed per-map static TerraxLighting', from);
assert(from >= 0 && to > from, 'block not found');
const window = { __hrpgHexToRgb: h => ({ r: parseInt(h.slice(1, 3), 16), g: parseInt(h.slice(3, 5), 16), b: parseInt(h.slice(5, 7), 16) }) };
vm.runInNewContext(source.slice(from, to), { window, Float32Array, Math, Number });

function mask(accept) {
    const log = [], stack = [];
    const ctx = {
        globalCompositeOperation: 'lighter', globalAlpha: 1, fillStyle: '',
        save() { stack.push(this.globalCompositeOperation); }, restore() { this.globalCompositeOperation = stack.pop(); },
        createRadialGradient: (...a) => ({ at: a, stops: [], addColorStop(t, c) { this.stops.push([+t.toFixed(3), c]); } }),
        fillRect(...a) { log.push({ op: this.globalCompositeOperation, style: this.fillStyle, rect: a }); },
        __hrpgDrawRadialLights: (r, g, b, buf, n) => { log.push('native ' + n); return accept; }
    };
    return { log, width: 544, height: 416, _context: ctx, _setDirty() { this.dirty = true; } };
}
function lights(m) {
    window.__hrpgLightBatchBegin(m);
    assert(window.__hrpgLightBatchTint(m, 0, 0, '#330000'));
    assert(window.__hrpgLightBatchPush(m, 100, 80, 20, 60, '#ff8000', '#000000', false, 0, 0, 0, 0));
    assert(window.__hrpgLightBatchPush(m, 300, 80, 0, 50, '#ffffff', '#000000', false, 0.25, 0, 0, 0));
    window.__hrpgLightBatchFlush(m);
}
const native = mask(true);
lights(native);
assert.deepEqual(native.log, ['native 2']);

const small = mask(false);
lights(small);
const [, back, a, b] = small.log;
assert.equal(small.log.length, 4);
assert.equal(back.op, 'source-over');
assert.equal(back.style, 'rgb(51,0,0)');
assert.equal(a.op, 'lighter');
assert.deepEqual(a.style.at, [100, 80, 20, 100, 80, 60]);
assert.deepEqual(a.style.stops, [[0, 'rgb(255,128,0)'], [1, '#000000']]);
assert.deepEqual(a.rect, [40, 20, 120, 120]);
assert.deepEqual(b.style.stops, [[0, '#FFFFFF'], [0.25, 'rgb(255,255,255)'], [1, '#000000']]);
assert.equal(small._context.globalCompositeOperation, 'lighter', 'later lights keep adding');
assert(small.dirty);
console.log('radial light fallback checks passed');
