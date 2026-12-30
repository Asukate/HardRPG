// The battle preload only asks for animation sheets. It must not draw from a
// loaded sheet: that decodes the whole sheet again on the game thread.
// Run with node tests/test_battle_sheet_preload.js
'use strict';
const fs = require('fs'), path = require('path'), assert = require('assert');
const all = fs.readFileSync(path.resolve(__dirname, '../src/mv_window_release.js'), 'utf8');
const from = all.indexOf('    // Only files that exist: a missing one'), to = all.indexOf('    function preloadBattleAnimations()');
assert(from > 0 && to > from);
const touched = [], asked = [];
// Any way to the sheet's pixels counts; asking for a canvas does too.
const sheet = new Proxy({}, { get(o, k) {
    if (k === 'addLoadListener') return f => f(sheet);
    touched.push(String(k));
    return { width: 960, height: 960 };
} });
const document = { createElement() { touched.push('createElement'); return { getContext: () => ({ drawImage() {} }) }; } };
const win = { __hrpgFileExists: p => p === 'img/animations/Slash.png' };
const loadSheet = new Function('window', 'document', 'ImageManager', '$dataAnimations',
    all.slice(from, to) + '; return loadSheet;')(win, document,
    { loadAnimation(name, hue) { asked.push(name + ':' + hue); return sheet; } }, []);
assert.equal(loadSheet(['Slash', 40]), true);
assert.equal(loadSheet(['Missing', 0]), false);
assert.deepEqual(asked, ['Slash:40']);
assert.deepEqual(touched, [], 'the sheet is left alone');
console.log('battle sheet preload checks passed');
