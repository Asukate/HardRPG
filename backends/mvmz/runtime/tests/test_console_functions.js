// The console functions the native console lacks (src/polyfills.js). Live2D's
// framework calls console.assert on New Game (The Black Guards of Odom).
// Run with node tests/test_console_functions.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs'), path = require('path');
const all = fs.readFileSync(path.resolve(__dirname, '../src/polyfills.js'), 'utf8');
const from = all.indexOf('    if (G.console) {'), to = all.indexOf('// --- console.error: mirror Error stacks');
assert(from >= 0 && to > from);
const errors = [];
const G = { console: { log() {}, warn() {}, error(t) { errors.push(t); } } };
new Function('G', all.slice(from, to))(G);
G.console.assert(true, 'fine');
G.console.assert(1 < 2);
assert.deepEqual(errors, []);
G.console.assert(false, 'not', 7);
G.console.assert(null);
assert.deepEqual(errors, ['Assertion failed: not 7', 'Assertion failed:']);
for (const k of ['info', 'debug', 'trace', 'dir', 'table', 'group', 'groupCollapsed', 'groupEnd', 'time', 'timeEnd',
    'clear', 'count', 'countReset', 'timeLog']) G.console[k]('x');
console.log('console functions: ok');
