// Tests generalized Proxy-verified empty Sprite_Picture skip (both VisuMZ+TextPicture
// and non-VisuMZ plugin chains) on V8 and QuickJS.
#undef NDEBUG
#include "quickjs.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

static std::string readFile(const std::string &p) {
    std::ifstream f(p, std::ios::binary);
    assert(f.good());
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void evalOrDie(JSContext *ctx, const std::string &src, const char *name) {
    JSValue v = JS_Eval(ctx, src.c_str(), src.size(), name, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(ctx);
        const char *msg = JS_ToCString(ctx, exc);
        fprintf(stderr, "JS exception in %s: %s\n", name, msg ? msg : "?");
        if (msg) JS_FreeCString(ctx, msg);
        JS_FreeValue(ctx, exc);
        assert(false);
    }
    JS_FreeValue(ctx, v);
}

static void runVisuMzTextPictureCase(const std::string &logicFastSrc) {
    JSRuntime *rt = JS_NewRuntime();
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);

    const std::string setup = R"JS(
var window = globalThis;
window.__hrpgFlags = {};
var console = { log: function() {} };
var PIXI = { Container: function() { this.children = []; } };
function Scene_Base() {}
function Scene_Boot() {}
Scene_Boot.prototype.start = function() {};
function Scene_Map() {}
function Scene_Battle() {}
function Scene_MenuBase() {}
function DataManager() {}
var SceneManager = { _scene: {} };
function Graphics() {}
function ImageManager() {}
function AudioManager() {}
function Bitmap() {}
function Game_Temp() {}
function Game_System() {}
function Game_Switches() {}
function Game_Variables() {}
function Game_SelfSwitches() {}
function Game_Screen() {}
function Game_Map() {}
function Game_Event() {}
function Game_Vehicle() {}
function Game_CharacterBase() {}
function Game_Character() {}
function Game_Player() {}
function Game_Followers() {}
function Game_Interpreter() {}
function Game_BattlerBase() {}
function Game_Battler() {}
function Game_Actor() {}
function Game_Enemy() {}
function Game_Party() {}
function Game_Troop() {}
function Game_Action() {}
function Sprite() {}
Sprite.prototype.update = function() { for (const child of this.children) { if (child.update) { child.update(); } } };
function Sprite_Clickable() {}
Sprite_Clickable.prototype = Object.create(Sprite.prototype);
Sprite_Clickable.prototype.update = function() { Sprite.prototype.update.call(this); this.processTouch(); };
Sprite_Clickable.prototype.processTouch = function() {
    if (this.isClickEnabled()) {} else { this._pressed = false; this._hovered = false; }
};
Sprite_Clickable.prototype.isClickEnabled = function() { return this.worldVisible; };
function Sprite_Character() {}
function Sprite_Balloon() {}
function Sprite_Animation() {}
function Spriteset_Base() {}
function Spriteset_Map() {}
function Window() {}
function Window_Base() {}
function Window_Selectable() {}
function Window_Message() {}
function WindowLayer() {}

var pluginChainCalls = 0;
function Sprite_Picture(id) {
    this._pictureId = id;
    this._pictureName = '';
    this._bitmap = null;
    this.bitmap = null;
    this.visible = false;
    this._pressed = false;
    this._hovered = false;
    this._picData = null;
    this._isAnimatedPicture = false;
    this._pictureTextSprite = { update: function() {} };
    this.children = [this._pictureTextSprite];
}
Sprite_Picture.prototype = Object.create(Sprite_Clickable.prototype);
Sprite_Picture.prototype.picture = function() { return activePic; };
Sprite_Picture.prototype.update = function() {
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
Sprite_Picture.prototype.updateBitmap = function() {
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
Sprite_Picture.prototype.updateOrigin = function() {};
Sprite_Picture.prototype.updatePosition = function() {};
Sprite_Picture.prototype.updateScale = function() {};
Sprite_Picture.prototype.updateTone = function() {};
Sprite_Picture.prototype.updateOther = function() {};
Sprite_Picture.prototype.loadBitmap = function() {};

// Simulate official TextPicture.js wrapping updateBitmap BEFORE VisuMZ_1_MessageCore.
const _tp_ub = Sprite_Picture.prototype.updateBitmap;
Sprite_Picture.prototype.updateBitmap = function() {
    _tp_ub.apply(this, arguments);
    if (this.visible && this._pictureName === "") {
        const picture = this.picture();
        const text = picture ? picture.mzkp_text : "";
        if (text) this.createPictureText();
    }
};
// Simulate VisuMZ_1_MessageCore + MOG_PictureEffects + PictureSpriteSheet wrapping update.
var VisuMZ = { MessageCore: {
    Sprite_Picture_update: Sprite_Picture.prototype.update,
    Sprite_Picture_updateBitmap: Sprite_Picture.prototype.updateBitmap
}};
Sprite_Picture.prototype.updatePictureText = function() { if (!this.visible) return; };
Sprite_Picture.prototype.update = function() {
    pluginChainCalls++;
    VisuMZ.MessageCore.Sprite_Picture_update.call(this);
    this.updatePictureText();
};
const _mog_u = Sprite_Picture.prototype.update;
Sprite_Picture.prototype.update = function() {
    _mog_u.call(this);
    const pic = this.picture();
    if (pic) {} else if (this._picData) { this._picData = null; }
};
const _pss_u = Sprite_Picture.prototype.update;
Sprite_Picture.prototype.update = function() {
    _pss_u.apply(this, arguments);
    if (this.visible && this.picture().isUsingSpriteSheet()) {}
};
var activePic = null;
)JS";

    evalOrDie(ctx, setup, "<setup-visumz>");
    evalOrDie(ctx, logicFastSrc, "mv_logic_fast.js");

    const std::string checks = R"JS(
(function() {
    __hrpgApplyLogicFast();
    pluginChainCalls = 0;
    var sp = new Sprite_Picture(1);
    // 1. Empty picture skips the entire plugin chain.
    sp.update();
    sp.update();
    if (pluginChainCalls !== 0) throw new Error('expected skip on empty picture, got ' + pluginChainCalls);
    // 2. Active picture runs the full plugin chain.
    activePic = { name: function() { return 'hero'; }, isUsingSpriteSheet: function() { return false; } };
    sp.update();
    if (pluginChainCalls !== 1 || !sp.visible) throw new Error('active picture did not run chain');
    // 3. Clearing picture runs chain once to hide, then skips again.
    activePic = null;
    sp.update();
    if (pluginChainCalls !== 2 || sp.visible) throw new Error('clear picture did not hide');
    sp.update();
    if (pluginChainCalls !== 2) throw new Error('did not resume skipping after clear');
    // 4. Off switch disables skip.
    window.__hrpgFlags.noEmptyPicSkip = true;
    sp.update();
    if (pluginChainCalls !== 3) throw new Error('off switch did not disable skip');
})();
)JS";
    evalOrDie(ctx, checks, "<checks-visumz>");
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void runGeneralChainCase(const std::string &logicFastSrc) {
    JSRuntime *rt = JS_NewRuntime();
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);

    const std::string setup = R"JS(
var window = globalThis;
window.__hrpgFlags = {};
var console = { log: function() {} };
var PIXI = { Container: function() { this.children = []; } };
function Scene_Base() {}
function Scene_Boot() {}
Scene_Boot.prototype.start = function() {};
function Scene_Map() {}
function Scene_Battle() {}
function Scene_MenuBase() {}
function DataManager() {}
var SceneManager = { _scene: {} };
function Graphics() {}
function ImageManager() {}
function AudioManager() {}
function Bitmap() {}
function Game_Temp() {}
function Game_System() {}
function Game_Switches() {}
function Game_Variables() {}
function Game_SelfSwitches() {}
function Game_Screen() {}
function Game_Map() {}
function Game_Event() {}
function Game_Vehicle() {}
function Game_CharacterBase() {}
function Game_Character() {}
function Game_Player() {}
function Game_Followers() {}
function Game_Interpreter() {}
function Game_BattlerBase() {}
function Game_Battler() {}
function Game_Actor() {}
function Game_Enemy() {}
function Game_Party() {}
function Game_Troop() {}
function Game_Action() {}
function Sprite() {}
Sprite.prototype.update = function() { for (var i = 0; i < this.children.length; i++) if (this.children[i].update) this.children[i].update(); };
function Sprite_Clickable() {}
Sprite_Clickable.prototype = Object.create(Sprite.prototype);
Sprite_Clickable.prototype.update = function() { Sprite.prototype.update.call(this); this.processTouch(); };
Sprite_Clickable.prototype.processTouch = function() {
    if (this.isClickEnabled()) {} else { this._pressed = false; this._hovered = false; }
};
Sprite_Clickable.prototype.isClickEnabled = function() { return this.worldVisible; };
function Sprite_Character() {}
function Sprite_Balloon() {}
function Sprite_Animation() {}
function Spriteset_Base() {}
function Spriteset_Map() {}
function Window() {}
function Window_Base() {}
function Window_Selectable() {}
function Window_Message() {}
function WindowLayer() {}

var chainCalls = 0, activePic = null;
function Sprite_Picture(id) {
    this._pictureId = id;
    this._pictureName = '';
    this._bitmap = null;
    this.bitmap = null;
    this.visible = false;
    this._pressed = false;
    this._hovered = false;
    this._picData = null;
    this.children = [];
}
Sprite_Picture.prototype = Object.create(Sprite_Clickable.prototype);
Sprite_Picture.prototype.picture = function() { return activePic; };
Sprite_Picture.prototype.update = function() {
    Sprite_Clickable.prototype.update.call(this);
    this.updateBitmap();
    if (this.visible) {}
};
Sprite_Picture.prototype.updateBitmap = function() {
    var p = this.picture();
    if (p) { this._pictureName = p.name(); this.visible = true; }
    else { this._pictureName = ''; this._bitmap = null; this.bitmap = null; this.visible = false; }
};
// Non-VisuMZ custom plugin wrapper
var _origUpd = Sprite_Picture.prototype.update;
Sprite_Picture.prototype.update = function() {
    chainCalls++;
    _origUpd.call(this);
    if (this.visible && this._picData) {}
};
)JS";
    evalOrDie(ctx, setup, "<setup-gen>");
    evalOrDie(ctx, logicFastSrc, "mv_logic_fast.js");
    const std::string checks = R"JS(
(function() {
    __hrpgApplyLogicFast();
    chainCalls = 0;
    var sp = new Sprite_Picture(5);
    sp.update();
    if (chainCalls !== 0) throw new Error('general empty picture skip failed: ' + chainCalls);
    activePic = { name: function() { return 'pic'; } };
    sp.update();
    if (chainCalls !== 1 || !sp.visible) throw new Error('active general picture failed');
})();
)JS";
    evalOrDie(ctx, checks, "<checks-gen>");
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

int main(int argc, char **argv) {
    assert(argc >= 2);
    const std::string src = readFile(argv[1]);
    runVisuMzTextPictureCase(src);
    runGeneralChainCase(src);
    puts("ok");
    return 0;
}
