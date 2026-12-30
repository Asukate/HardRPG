// Tests closed MZ Window.prototype.updateTransform skip & worldAlpha guard on V8 and QuickJS.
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

int main(int argc, char **argv) {
    assert(argc >= 2);
    const std::string walkFastSrc = readFile(argv[1]);

    JSRuntime *rt = JS_NewRuntime();
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);

    const std::string setup = R"JS(
var window = globalThis;
window.__hrpgFlags = {};
var console = { log: function() {}, warn: function() {} };
function MakeTransform() {
    return {
        _localID: 1, _currentLocalID: 1, _parentID: 0, _worldID: 1,
        _cx: 1, _sx: 0, _cy: 0, _sy: 1,
        scale: { _x: 1, _y: 1 }, position: { _x: 0, _y: 0 }, pivot: { _x: 0, _y: 0 },
        localTransform: { a: 1, b: 0, c: 0, d: 1, tx: 0, ty: 0 },
        worldTransform: { a: 1, b: 0, c: 0, d: 1, tx: 0, ty: 0 },
        updateTransform: function(p) { this._parentID = p._worldID; this._worldID++; }
    };
}
var PIXI = {
    VERSION: '5.3.12',
    Transform: function() {},
    Container: function() {
        this.children = [];
        this.visible = true;
        this.alpha = 1;
        this.worldAlpha = 1;
        this._boundsID = 0;
        this.transform = MakeTransform();
    },
    Sprite: function() {}
};
PIXI.Transform.prototype.updateTransform = function(parentTransform) {
    if (this._localID !== this._currentLocalID) { this._currentLocalID = this._localID; }
    if (this._parentID !== parentTransform._worldID) { this._parentID = parentTransform._worldID; this._worldID++; }
};
PIXI.Container.prototype.updateTransform = function() {
    this.sortableChildren && this.sortDirty && this.sortChildren(),
    this._boundsID++,
    this.transform.updateTransform(this.parent.transform),
    this.worldAlpha = this.alpha * this.parent.worldAlpha;
    for (var t = 0, e = this.children.length; t < e; ++t) {
        var r = this.children[t];
        r.visible && r.updateTransform()
    }
};
PIXI.Container.prototype._renderCanvas = function() {};
PIXI.Container.prototype.renderCanvas = function(t) {
    if (this.visible && !(this.worldAlpha <= 0) && this.renderable) {
        this._mask && t.maskManager.pushMask(this._mask), this._renderCanvas(t);
        for (var e = 0, r = this.children.length; e < r; ++e) this.children[e].renderCanvas(t);
        this._mask && t.maskManager.popMask(this._mask);
    }
};
PIXI.Sprite.prototype = Object.create(PIXI.Container.prototype);
PIXI.Sprite.prototype._renderCanvas = function() {};

var fullCalls = 0, childUtCalls = 0;
function Window() {
    PIXI.Container.call(this);
    this._openness = 0;
    this.pause = false;
    this._container = { visible: true, scale: { _y: 0 }, updateTransform: function() { childUtCalls++; } };
    this._clientArea = { visible: false, updateTransform: function() { childUtCalls++; } };
    this._downArrowSprite = { visible: false, updateTransform: function() { childUtCalls++; } };
    this._upArrowSprite = { visible: false, updateTransform: function() { childUtCalls++; } };
    this._pauseSignSprite = { visible: false, alpha: 0, updateTransform: function() { childUtCalls++; } };
    this.children = [this._container, this._clientArea, this._downArrowSprite, this._upArrowSprite, this._pauseSignSprite];
}
Window.prototype = Object.create(PIXI.Container.prototype);
Window.prototype.isOpen = function() { return this._openness >= 255; };
Window.prototype._updateClientArea = function() { fullCalls++; };
Window.prototype._updateFrame = function() {};
Window.prototype._updateContentsBack = function() {};
Window.prototype._updateCursor = function() {};
Window.prototype._updateContents = function() {};
Window.prototype._updateArrows = function() {};
Window.prototype._updatePauseSign = function() {};
Window.prototype._updateFilterArea = function() {};
Window.prototype.updateTransform = function() {
    this._updateClientArea();
    this._updateFrame();
    this._updateContentsBack();
    this._updateCursor();
    this._updateContents();
    this._updateArrows();
    this._updatePauseSign();
    PIXI.Container.prototype.updateTransform.call(this);
    this._updateFilterArea();
};
)JS";

    evalOrDie(ctx, setup, "<setup>");
    evalOrDie(ctx, walkFastSrc, "pixi_walk_fast.js");

    const std::string checks = R"JS(
(function() {
    var root = new PIXI.Container();
    root.alpha = 0.5;
    root.worldAlpha = 0.5;
    var win = new Window();
    win.parent = root;
    win.alpha = 0.8;

    // 1. Closed MZ window skips _update* and children, updates own transform + worldAlpha.
    win.updateTransform();
    if (fullCalls !== 0 || childUtCalls !== 0) throw new Error('closed window ran full updateTransform');
    if (Math.abs(win.worldAlpha - 0.4) > 1e-9) throw new Error('worldAlpha wrong: ' + win.worldAlpha);
    if (win._boundsID !== 1) throw new Error('boundsID did not increment');

    // 2. Open window runs full stock updateTransform.
    win._openness = 255;
    win._container.scale._y = 1;
    win._clientArea.visible = true;
    win.updateTransform();
    if (fullCalls !== 1 || childUtCalls !== 2) throw new Error('open window failed: full=' + fullCalls + ' child=' + childUtCalls);

    // 3. Extra child forces full stock updateTransform even when closed.
    win._openness = 0;
    win._container.scale._y = 0;
    win._clientArea.visible = false;
    win.children.push({ visible: true, updateTransform: function() { childUtCalls++; } });
    win.updateTransform();
    if (fullCalls !== 2) throw new Error('extra child should force full updateTransform');
    win.children.pop();

    // 4. Off switch disables skip.
    window.__hrpgFlags.noMzWinUt = true;
    win.updateTransform();
    if (fullCalls !== 3) throw new Error('off switch did not disable closed MZ window skip');
})();
)JS";

    evalOrDie(ctx, checks, "<checks>");
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    puts("ok");
    return 0;
}
