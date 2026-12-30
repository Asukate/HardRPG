// Event loops without a Wait yield once a frame when they only wait for something.
// Run with node tests/test_waiting_loops.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const source = fs.readFileSync(path.resolve(__dirname, '../src/rpg_update_helpers.js'), 'utf8');
const start = source.indexOf('/* Event loops that only wait');
const part = source.slice(start, source.indexOf('// Keep the last four maps in memory'));
const env = {Graphics: {frameCount: 0}, Game_Interpreter: function () {}, console};
env.Game_Interpreter.prototype.command413 = function () {
    do { this._index--; } while (this._list[this._index].indent !== this._indent);
    return true;
};
vm.runInNewContext(part, env);

const c = (indent, code, ...parameters) => ({indent, code, parameters});
// Passes of the loop in one frame, up to a cap (the stock guard allows about 100,000 commands).
function passes(body, frames) {
    const list = [c(0, 112), ...body, c(1, 0), c(0, 413), c(0, 0)];
    const it = new env.Game_Interpreter(), out = [];
    it._list = list; it._indent = 0;
    for (let f = 0; f < (frames || 1); f++) {
        env.Graphics.frameCount++;
        let n = 0;
        do { it._index = list.length - 2; n++; } while (it.command413() && n < 1000);
        assert.equal(it._index, 0, 'the loop goes on from its start');
        out.push(n);
    }
    return frames ? out : out[0];
}
const branch = (condition, ...inside) => [c(1, 111, ...condition), ...inside, c(2, 0), c(1, 412)];
const ok = [11, 'ok'], brk = c(2, 113);

assert.equal(passes(branch(ok, brk)), 1, 'button');
assert.equal(passes([...branch(ok, brk), c(1, 121, 1, 1, 0)]), 1000, 'changes a switch');
assert.equal(passes([c(1, 230, 1), ...branch(ok, brk)]), 1000, 'has its own Wait');

// In Stars and Time (#75): a script check whose branch does something, then breaks.
const stars = [...branch([0, 157, 0], brk), ...branch(ok, brk),
    ...branch([12, 'RG19.OpenPS5Activity() == true'], c(2, 355, 'SceneManager.goto(Scene_Title)'), brk)];
assert.deepEqual(passes(stars, 3), [16, 16, 16], 'script check: 16 passes in every frame');
assert.equal(passes(branch(ok, c(2, 121, 1, 1, 0), brk)), 1, 'does something, then breaks');

// Left alone: the body can change what the loop is waiting for.
assert.equal(passes(branch(ok, c(2, 121, 1, 1, 0))), 1000, 'does something and stays');
assert.equal(passes(branch(ok, c(2, 121, 1, 1, 0), c(2, 111, ...ok), c(3, 113), c(3, 0), c(2, 412))), 1000,
    'the break is only conditional');
assert.equal(passes(branch(ok, c(2, 121, 1, 1, 0), c(2, 119, 'x'), brk)), 1000, 'jumps to a label first');
assert.equal(passes(branch(ok, c(2, 112), c(3, 121, 1, 1, 0), c(3, 113), c(3, 0), c(2, 413))), 1000,
    'the break leaves an inner loop');
for (const script of ['this._n++ > 50', '(a = 1)', 'Math.random() < 0.1', 'Date.now() > t', 'list.shift()', 'x += 1'])
    assert.equal(passes(branch([12, script], brk)), 1000, script);
for (const script of ['a == 1', 'a === b', 'a >= 3 && b <= 2', '$gameVariables.value(3) != 0', '$gameMap.isEventRunning()'])
    assert.equal(passes(branch([12, script], brk)), 16, script);
console.log('waiting loops: ok');
