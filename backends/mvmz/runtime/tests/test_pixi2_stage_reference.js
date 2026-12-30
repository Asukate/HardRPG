// Opening the menu on MV 1.0-1.2 detaches the map's sprites; Pixi 2 leaves
// DisplayObject (ToneSprite) without removeStageReference.
// Run with node tests/test_pixi2_stage_reference.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs');
const vm = require('vm');
const source = fs.readFileSync(require('path').resolve(__dirname, '../src/mv_window_release.js'), 'utf8');
const start = source.indexOf('            var doProto = ');
const end = source.indexOf('            var csSrc = normSrc(', start);
assert(start >= 0 && end > start);
function apply(DisplayObject) {
    vm.runInNewContext(source.slice(start, end), DisplayObject ? {PIXI: {DisplayObject}} : {});
}

function Pixi2() { this.stage = null; }
Pixi2.prototype.setStageReference = function(stage) { this.stage = stage; };
apply(Pixi2);
const stage = {dirty: false};
const tone = new Pixi2();
tone.setStageReference(stage);
tone.removeStageReference();
assert.equal(tone.stage, null, 'the sprite lets go of its stage');
assert.equal(stage.dirty, false);
tone._interactive = true;
tone.setStageReference(stage);
tone.removeStageReference();
assert.equal(stage.dirty, true, 'an interactive sprite marks the stage, as setStageReference does');
tone.removeStageReference();

const own = function() {};
function Fixed() {}
Fixed.prototype.setStageReference = function() {};
Fixed.prototype.removeStageReference = own;
apply(Fixed);
assert.equal(Fixed.prototype.removeStageReference, own, 'a library that has it keeps its own');

function Pixi4() {}
apply(Pixi4);
assert.equal('removeStageReference' in Pixi4.prototype, false, 'newer Pixi is left alone');
apply(null);
console.log('Pixi 2 stage reference checks passed');
