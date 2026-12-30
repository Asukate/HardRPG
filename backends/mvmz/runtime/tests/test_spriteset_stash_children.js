// Exercise the Spriteset_Map menu-stash child ownership check.
// Run with node tests/test_spriteset_stash_children.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs');
const vm = require('vm');
const source = fs.readFileSync(require('path').resolve(__dirname, '../src/mv_window_release.js'), 'utf8');
const start = source.indexOf('        function spritesetChildIsOwned(sp, extra) {');
const end = source.indexOf('        var stashedMap = null;', start);
assert(start >= 0 && end > start);
const owned = vm.runInNewContext('(' + source.slice(start, end) + ')');

function Character() {}
const miniLabel = {name: 'Window_EventMiniLabel'};
const balloon = {name: 'Sprite_Balloon'};
const animation = {name: 'Sprite_Animation'};
const sceneFade = {name: 'Sprite_Transition'};
const darkCover = {name: 'Spriteset_DarkCover'};
const backLink = {name: 'BackLinkTarget'};
const otherAnimation = {name: 'Sprite_Animation_2'};

const c = new Character();
c._miniLabel = miniLabel;
c._balloonSprite = balloon;
c._animationSprites = [otherAnimation, animation];
c.parent = backLink;
c.children = [backLink];
c._bitmap = backLink;
c._character = backLink;
const sp = {_characterSprites: [c]};

assert.equal(owned(sp, miniLabel), true, 'YEP_EventMiniLabel window stays with its sprite');
assert.equal(owned(sp, balloon), true, 'balloon sprite stays with its sprite');
assert.equal(owned(sp, animation), true, 'animation sprite stays in _animationSprites');
assert.equal(owned(sp, otherAnimation), true, 'any array element counts as owned');
assert.equal(owned(sp, backLink), false, 'parent/children/_bitmap/_character back-links are ignored');
assert.equal(owned(sp, darkCover), false, 'scene-owned extra is stripped');
assert.equal(owned(sp, sceneFade), false, 'unreferenced scene sprite is stripped');
assert.equal(owned({_characterSprites: []}, miniLabel), false, 'no character sprites means not owned');
assert.equal(owned({}, miniLabel), false, 'missing character list means not owned');
assert.equal(owned({_characterSprites: [c]}, c), false, 'a character sprite is never owned by itself');
console.log('Spriteset_Map menu-stash child ownership checks passed');
