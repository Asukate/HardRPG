// Empty Sprite_Pictures behind VisuMZ MessageCore wrappers are skipped only when
// the wrappers do nothing else for an empty picture. Run: node test_visumz_picture_skip.js
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm'), assert = require('assert');
const text = fs.readFileSync(path.join(__dirname, '../src/mv_logic_fast.js'), 'utf8');
const start = text.indexOf('function __hrpgVisuMzEmptyPictureSkip');
const body = text.slice(start, text.indexOf('\n}\n', start) + 3);
const stock = text.slice(text.indexOf('var stockPic = {'), text.indexOf('};', text.indexOf('var stockPic = {')) + 2);

function game(extra) {
    const c = vm.createContext({ console: { log() {} }, count: 0 });
    vm.runInContext(`var window = this, SceneManager = { _scene: {} }, pics = {}, stockRuns = 0;
    function Sprite() {} Sprite.prototype.update = function() {};
    function Sprite_Clickable() {} Sprite_Clickable.prototype = Object.create(Sprite.prototype);
    Sprite_Clickable.prototype.update = function() {
        Sprite.prototype.update.call(this);
        this.processTouch();
    };
    Sprite_Clickable.prototype.processTouch = function() { stockRuns++; };
    function Sprite_Picture(id) { this._id = id; this._pictureName = ''; this.bitmap = null; this.visible = true; this.children = []; }
    Sprite_Picture.prototype = Object.create(Sprite_Clickable.prototype);
    var P = Sprite_Picture.prototype;
    P.picture = function() { return pics[this._id]; };
    P.loadBitmap = function() { this.bitmap = {}; };
    P.updateOrigin = P.updatePosition = P.updateScale = P.updateTone = P.updateOther = function() {};
    P.update = function() {
        Sprite_Clickable.prototype.update.call(this);
        this.updateBitmap();
        if (this.visible) {
            this.updateOrigin();
            this.updatePosition();
            this.updateScale();
            this.updateTone();
            this.updateOther();
        }
    };
    P.updateBitmap = function() {
        const picture = this.picture();
        if (picture) {
            const pictureName = picture.name();
            if (this._pictureName !== pictureName) {
                this._pictureName = pictureName;
                this.loadBitmap();
            }
            this.visible = true;
        } else {
            this._pictureName = "";
            this.bitmap = null;
            this.visible = false;
        }
    };
    var VisuMZ = { MessageCore: { Sprite_Picture_update: P.update, Sprite_Picture_updateBitmap: P.updateBitmap } };
    P.update = function() { VisuMZ.MessageCore.Sprite_Picture_update.call(this); this.updatePictureText(); };
    P.updateBitmap = function() { VisuMZ.MessageCore.Sprite_Picture_updateBitmap.call(this); this.createPictureText(); };
    P.createPictureText = function() { if (!this._pictureTextSprite) { this._pictureTextSprite = new Sprite(); this.children.push(this._pictureTextSprite); } };
    P.updatePictureText = function() { if (!this.visible) return; this.textRuns = (this.textRuns || 0) + 1; };
    ${extra || ''}
    ${stock} ${body}
    function src(f) { return String(f).replace(/\\s+/g, '').replace(/\\b(let|const)(?=[a-zA-Z_$])/g, 'var'); }
    var on = __hrpgVisuMzEmptyPictureSkip(src, stockPic);
    var sp = new Sprite_Picture(1); sp.update();
    function runs(n) { var a = stockRuns; for (var i = 0; i < n; i++) sp.update(); return stockRuns - a; }`, c);
    return e => vm.runInContext(e, c);
}

let g = game();
assert.strictEqual(g('on'), true);
assert.strictEqual(g('runs(10)'), 0, 'empty picture is skipped');
g("pics[1] = { name: () => 'a' }");
assert.strictEqual(g('runs(3)'), 3, 'shown picture runs the plugin code');
assert.strictEqual(g('sp.visible && sp.textRuns'), 3);
g('delete pics[1]');
assert.strictEqual(g('runs(5)'), 1, 'erasing runs once, then skips');
assert.strictEqual(g('sp.visible === false && sp.bitmap === null'), true);
g('sp._hovered = true');
assert.strictEqual(g('runs(2)'), 2, 'a touch in progress is not skipped');
g('sp._hovered = false; sp.children.push(new Sprite())');
assert.strictEqual(g('runs(2)'), 2, 'an extra child is not skipped');

// Another plugin on top of update: not installed.
g = game('var u0 = P.update; P.update = function() { u0.call(this); this.myEffect = 1; };');
assert.strictEqual(g('on'), false);
assert.strictEqual(g('runs(4)'), 4);
// Another plugin on top of updateBitmap, also when it arrives late: runs normally.
g = game('var b0 = P.updateBitmap; P.updateBitmap = function() { b0.call(this); this._timer = (this._timer || 0) + 1; };');
assert.strictEqual(g('runs(4)'), 4);
g = game();
g('var b1 = P.updateBitmap; P.updateBitmap = function() { b1.call(this); this._timer = (this._timer || 0) + 1; }');
assert.strictEqual(g('runs(4)'), 4);
assert.strictEqual(g('sp._timer'), 4);
// AnimatedPictures, MOG_PictureEffects and PictureSpriteSheet on top: nothing to do for an empty picture.
g = game(`var u1 = P.update; P.update = function() { u1.call(this); if (this.visible && this._isAnimatedPicture) this.frames = (this.frames || 0) + 1; };
    var u2 = P.update; P.update = function() { u2.call(this); var p = this.picture(); if (p) this._picData = 1; else if (this._picData) { this._picData = null; this.cleared = true; } };
    P.hasPictureChoiceBinding = function() { return true; };`);
assert.strictEqual(g('on'), true);
assert.strictEqual(g('runs(10)'), 0);
g("pics[1] = { name: () => 'a' }; sp._isAnimatedPicture = true");
assert.strictEqual(g('runs(3)'), 3);
assert.strictEqual(g('sp.frames'), 3);
g('delete pics[1]');
assert.strictEqual(g('runs(2)'), 2, 'an animated picture keeps running until its plugin clears it');
assert.strictEqual(g('sp.cleared && sp._picData === null'), true);
g('sp._isAnimatedPicture = false');
assert.strictEqual(g('runs(5)'), 0);
g('SceneManager._scene._choiceListWindow = { active: true }');
assert.strictEqual(g('runs(2)'), 2, 'picture choices may touch empty pictures');
g('SceneManager._scene._choiceListWindow.active = false');
assert.strictEqual(g('runs(2)'), 0);
console.log('visumz picture skip: OK');
