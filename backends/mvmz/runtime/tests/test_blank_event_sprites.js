// Events without a graphic get no sprite only when nothing can show on it
// (#71: TMNamePop's label on such an event was missing).
// node tests/test_blank_event_sprites.js <MV js folder> from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict, fs = require('fs'), path = require('path'), vm = require('vm');
const source = fs.readFileSync(path.resolve(__dirname, '../src/mv_logic_fast.js'), 'utf8');
const from = source.indexOf('var CHAR_SPRITE_STEPS = ');
const to = source.indexOf('function applyUniversalRuntimeFast(', from);
assert(from >= 0 && to > from, 'helper not found');
const srcLet = f => f ? String(f).replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '').replace(/\b(?:const|let)\b/g, 'var').replace(/\s+/g, '') : '';
const ctx = { console };
vm.runInNewContext(source.slice(from, to), ctx);
const sprites = fs.readFileSync(path.join(process.argv[2], 'rpg_sprites.js'), 'utf8');
function stock() {
    const steps = {};
    for (const k of ctx.CHAR_SPRITE_STEPS) {
        const at = sprites.indexOf('Sprite_Character.prototype.' + k + ' = ');
        if (at < 0) continue;
        const f = sprites.indexOf('function', at);
        steps[k] = vm.runInNewContext('(' + sprites.slice(f, sprites.indexOf('\n};', f) + 2) + ')');
    }
    return steps;
}
const check = steps => ctx.blankCharSpriteShowsNothing(steps, srcLet);
assert.equal(check(stock()), '', 'stock MV');

// TMNamePop: private inner function, adds a label as a child.
let s = stock(), inner = s.update;
s.update = function() { inner.call(this); this.updateNamePop(); };
assert.equal(check(s), 'update');

// Known layer with a public inner function: readable down to stock.
s = stock();
ctx.Yanfly = { EML: { Sprite_Character_update: s.update } };
s.update = function() { Yanfly.EML.Sprite_Character_update.call(this); this.updateMiniLabel(); this.updateMiniLabelZoom(); };
assert.equal(check(s), '');
// The same layer over an unknown plugin.
ctx.Yanfly.EML.Sprite_Character_update = function() { inner.call(this); this.updateNamePop(); };
assert.equal(check(s), 'update');
// A layer that calls itself must end.
ctx.Yanfly.EML.Sprite_Character_update = s.update;
assert.equal(check(s), 'update');
console.log('blank event sprite checks passed');
