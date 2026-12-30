// MoviePicture: a film picture that is erased between "loaded" and its first frame, or
// while it still loads, neither stops the game nor holds back the next film.
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm'), assert = require('assert');
const text = fs.readFileSync(path.join(__dirname, '../src/mv_logic_fast.js'), 'utf8');
const from = text.indexOf('function __hrpgFixMoviePicture()'), to = text.indexOf('// Apply once every plugin has loaded');
assert(from > 0 && to > from);
const G = {};
vm.runInNewContext(`
function Sprite_Picture() { this.bitmap = null; this._loadingState = null; }
Object.defineProperty(Sprite_Picture.prototype, 'bitmap', { get() { return this._bitmap; }, set(b) { this._bitmap = b; } });
Sprite_Picture.prototype.isVideoPicture = function() { return this.bitmap && this.bitmap.isVideo(); };
Sprite_Picture.prototype.isLoading = function() { return this._loadingState === 'loading'; };
Sprite_Picture.prototype.isPrepared = function() { return this._loadingState === 'prepared'; };
Sprite_Picture.prototype.clearVideo = function() { if (!this.isVideoPicture()) return; this.bitmap = null; };
Sprite_Picture.prototype.startVideo = function() { this._bitmap.play(); this._loadingState = null; };
function update(list) {
    const ready = list.filter(p => p.isPrepared());
    if (!list.some(p => p.isLoading())) ready.forEach(p => p.startVideo());
}
${text.slice(from, to)}
__hrpgFixMoviePicture(); __hrpgFixMoviePicture();
globalThis.Sprite_Picture = Sprite_Picture; globalThis.update = update;`, G);
const film = () => ({ plays: 0, isVideo() { return true; }, play() { this.plays++; } });
const sprite = state => { const p = new G.Sprite_Picture(); p.bitmap = film(); p._loadingState = state; return p; };
{ const p = sprite('prepared'), f = p.bitmap; G.update([p]); assert.strictEqual(f.plays, 1); assert.strictEqual(p._loadingState, null); }
{ const p = sprite('prepared'); p.bitmap = null; G.update([p]); assert(!p.isPrepared()); }
{ const p = sprite('prepared'), f = p.bitmap; p.clearVideo(); G.update([p]); assert.strictEqual(f.plays, 0); }
{ const gone = sprite('loading'), next = sprite('prepared'), f = next.bitmap; gone.clearVideo(); G.update([gone, next]); assert.strictEqual(f.plays, 1); }
console.log('ok');
