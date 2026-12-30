// WindowLayer fast path when a game deleted _canvasClearWindowRect (#75).
// In Stars and Time's HIME_HMSChoiceDisplayMode deletes it and makes
// _maskWindow skip the message and choice windows. On PC (WebGL) those two
// windows then clear nothing under them; other windows clear their own rect.
// Run with node tests/test_window_layer_deleted_clear.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs');
const vm = require('vm');
const source = fs.readFileSync(require('path').resolve(__dirname, '../src/mv_logic_fast.js'), 'utf8');
const from = source.indexOf('        var wlZeroShift = ');
const to = source.indexOf('        var fastWlRender = function(renderer) {', from);
assert(from >= 0 && to > from, 'helper not found');
const ctx = {};
vm.runInNewContext(source.slice(from, to) + '\nthis.clear = wlClearLikeWebGL;', ctx);

// rpg_core.js 1.6.2 WindowLayer._maskWindow (its y uses this.x, as shipped).
function stockMask(window, shift) {
    const rect = this._windowRect;
    rect.x = this.x + shift.x + window.x;
    rect.y = this.x + shift.y + window.y + window.height / 2 * (1 - window._openness / 255);
    rect.width = window.width;
    rect.height = window.height * window._openness / 255;
}
function Window_Message() {}
function Window_ChoiceList() {}
function hime(window, shift) {
    if (window instanceof Window_ChoiceList || window instanceof Window_Message) return;
    stockMask.call(this, window, shift);
}
function win(Kind, x, y, w, h, openness) {
    const o = new Kind();
    Object.assign(o, { x, y, width: w, height: h, _openness: openness });
    return o;
}
function run(maskWindow, windows) {
    const layer = { x: 0, y: 0, _windowRect: { x: 0, y: 0, width: 0, height: 0 }, _maskWindow: maskWindow };
    if (!maskWindow) delete layer._maskWindow;
    const cleared = [];
    const context = { clearRect(x, y, w, h) { cleared.push([x, y, w, h]); } };
    for (const w of windows) ctx.clear(layer, context, w);
    return cleared;
}
function Plain() {}
const gold = win(Plain, 10, 20, 100, 50, 255);
const msg = win(Window_Message, 0, 400, 816, 180, 255);
const choice = win(Window_ChoiceList, 20, 480, 300, 80, 255);

// Stock _maskWindow: same rect as the stock canvas clear.
assert.deepEqual(run(stockMask, [gold, msg]), [[10, 20, 100, 50], [0, 400, 816, 180]]);
// Half-open window: the opening band, as stock.
assert.deepEqual(run(stockMask, [win(Plain, 0, 100, 200, 100, 127.5)]), [[0, 125, 200, 50]]);
// HIME: message and choice windows clear nothing of their own; first frame.
assert.deepEqual(run(hime, [msg, choice]), []);
// HIME after another window: WebGL keeps that window's rect for them.
assert.deepEqual(run(hime, [gold, msg, choice]), [[10, 20, 100, 50], [10, 20, 100, 50], [10, 20, 100, 50]]);
// No _maskWindow at all: stock canvas rect.
assert.deepEqual(run(null, [msg]), [[0, 400, 816, 180]]);
console.log('WindowLayer deleted-clear checks passed');
