// Tests zero-alloc stock MV/MZ hot methods in mv_logic_fast.js on V8 and QuickJS.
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

static void runCase(const std::string &logicFastSrc, bool offSwitch) {
    JSRuntime *rt = JS_NewRuntime();
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);

    const std::string setup = std::string(R"JS(
var window = globalThis;
window.__hrpgFlags = { noZeroAllocHot: )JS") + (offSwitch ? "true" : "false") + R"JS( };
var console = { log: function() {} };
var PIXI = { Container: function() { this.children = []; } };
function Point(x, y) { this.x = x || 0; this.y = y || 0; }
function Rectangle(x, y, w, h) { this.x = x; this.y = y; this.width = w; this.height = h; }
Rectangle.prototype.contains = function(x, y) {
    if (this.width <= 0 || this.height <= 0) return false;
    return x >= this.x && x < this.x + this.width && y >= this.y && y < this.y + this.height;
};
function Scene_Base() {}
function Scene_Boot() {}
Scene_Boot.prototype.start = function() {};
function Scene_Map() {}
function Scene_Battle() {}
function Scene_MenuBase() {}
function DataManager() {}
function SceneManager() {}
function Graphics() {}
function ImageManager() {}
function Bitmap() {}
function Game_Temp() {}
function Game_System() {}
function Game_Switches() {}
function Game_Variables() {}
function Game_SelfSwitches() {}
function Game_Event() {}
function Game_Vehicle() {}
function Game_CharacterBase() {}
function Game_Character() {}
function Game_Player() {}
function Game_Interpreter() {}
function Game_BattlerBase() {}
function Game_Battler() {}
function Game_Actor() {}
function Game_Enemy() {}
function Game_Party() {}
function Game_Troop() {}
function Game_Action() {}
function Sprite() {}
function Sprite_Character() {}
function Sprite_Balloon() {}
function Sprite_Animation() {}
function Spriteset_Base() {}
function Spriteset_Map() {}
function Window_Base() {}
function Window_Selectable() {}
function Window_Message() {}
function WindowLayer() {}
var TouchInput = { x: 0, y: 0, wheelY: 0 };

String.prototype.format = function() {
    return this.replace(/%([0-9]+)/g, (s, n) => arguments[Number(n) - 1]);
};
function AudioManager() {}
AudioManager.checkErrors = function() {
    const buffers = [this._bgmBuffer, this._bgsBuffer, this._meBuffer];
    buffers.push(...this._seBuffers);
    buffers.push(...this._staticBuffers);
    for (const buffer of buffers) {
        if (buffer && buffer.isError()) {
            this.throwLoadError(buffer);
        }
    }
};
function Game_Screen() {}
Game_Screen.prototype.updatePictures = function() {
    for (const picture of this._pictures) {
        if (picture) {
            picture.update();
        }
    }
};
function Game_Map() {}
Game_Map.prototype.updateEvents = function() {
    for (const event of this.events()) {
        event.update();
    }
    for (const commonEvent of this._commonEvents) {
        commonEvent.update();
    }
};
Game_Map.prototype.updateVehicles = function() {
    for (const vehicle of this._vehicles) {
        vehicle.update();
    }
};
function Game_Followers() {}
Game_Followers.prototype.update = function() {
    if (this.areGathering()) {
        if (!this.areMoving()) {
            this.updateMove();
        }
        if (this.areGathered()) {
            this._gathering = false;
        }
    }
    for (const follower of this._data) {
        follower.update();
    }
};
function Sprite_Clickable() {}
Sprite_Clickable.prototype.isBeingTouched = function() {
    const touchPos = new Point(TouchInput.x, TouchInput.y);
    const localPos = this.worldTransform.applyInverse(touchPos);
    return this.hitTest(localPos.x, localPos.y);
};
Sprite_Clickable.prototype.hitTest = function(x, y) {
    const rect = new Rectangle(
        -this.anchor.x * this.width,
        -this.anchor.y * this.height,
        this.width,
        this.height
    );
    return rect.contains(x, y);
};
function Window() {}
Object.defineProperty(Window.prototype, "innerRect", {
    get: function() {
        return new Rectangle(
            this._padding,
            this._padding,
            this.innerWidth,
            this.innerHeight
        );
    },
    configurable: true
});
Window.prototype._updateFilterArea = function() {
    const pos = this._clientArea.worldTransform.apply(new Point(0, 0));
    const filterArea = this._clientArea.filterArea;
    filterArea.x = pos.x + this.origin.x;
    filterArea.y = pos.y + this.origin.y;
    filterArea.width = this.innerWidth;
    filterArea.height = this.innerHeight;
};
function Window_Scrollable() {}
Window_Scrollable.prototype.isTouchedInsideFrame = function() {
    const touchPos = new Point(TouchInput.x, TouchInput.y);
    const localPos = this.worldTransform.applyInverse(touchPos);
    return this.innerRect.contains(localPos.x, localPos.y);
};
function Sprite_Picture() {}
Sprite_Picture.prototype.updateTone = function() {
    const picture = this.picture();
    if (picture.tone()) {
        this.setColorTone(picture.tone());
    } else {
        this.setColorTone([0, 0, 0, 0]);
    }
};
var origFmt = String.prototype.format;
var origCheckErr = AudioManager.checkErrors;
var origFilterArea = Window.prototype._updateFilterArea;
)JS";

    evalOrDie(ctx, setup, "<setup>");
    evalOrDie(ctx, logicFastSrc, "mv_logic_fast.js");

    const std::string checks = std::string(R"JS(
(function() {
    __hrpgApplyLogicFast();
    var expectOff = )JS") + (offSwitch ? "true" : "false") + R"JS(;
    if (expectOff) {
        if (String.prototype.format !== origFmt || AudioManager.checkErrors !== origCheckErr ||
            Window.prototype._updateFilterArea !== origFilterArea) {
            throw new Error('off switch failed to keep stock methods');
        }
    } else {
        if (String.prototype.format === origFmt || AudioManager.checkErrors === origCheckErr ||
            Window.prototype._updateFilterArea === origFilterArea) {
            throw new Error('zero-alloc methods did not install');
        }
    }

    function eq(a, b, msg) {
        if (a !== b) throw new Error(msg + ': got ' + JSON.stringify(a) + ', want ' + JSON.stringify(b));
    }

    // 1. String.format edge cases
    eq('plain'.format('x'), 'plain', 'plain');
    eq('%1-%2-%1'.format('A', 42), 'A-42-A', 'basic');
    eq('%01 %0 %3 %a %%1 %'.format('X', 'Y'), 'X undefined undefined %a %X %', 'edge');
    eq('Map%1-Event%2'.format(2, 15), 'Map2-Event15', 'map');
    eq('%10-%2'.format(1,2,3,4,5,6,7,8,9,'TEN'), 'TEN-2', 'ten');

    // 2. AudioManager.checkErrors
    var errs = [];
    AudioManager.throwLoadError = function(b) { errs.push(b.id); };
    AudioManager._bgmBuffer = { id: 'bgm', isError: function() { return false; } };
    AudioManager._bgsBuffer = { id: 'bgs', isError: function() { return true; } };
    AudioManager._meBuffer = null;
    AudioManager._seBuffers = [null, { id: 'se1', isError: function() { return true; } }];
    AudioManager._staticBuffers = [{ id: 'st0', isError: function() { return true; } }];
    AudioManager.checkErrors();
    eq(errs.join(','), 'bgs,se1,st0', 'audio errs');

    // 3. Game_Screen.updatePictures
    var picLog = [];
    var gs = new Game_Screen();
    gs._pictures = [null, { update: function() { picLog.push(1); } }, null, { update: function() { picLog.push(3); } }];
    gs.updatePictures();
    eq(picLog.join(','), '1,3', 'pics');

    // 4. Sprite_Clickable.isBeingTouched & hitTest
    var sc = new Sprite_Clickable();
    sc.anchor = { x: 0.5, y: 0.5 };
    sc.width = 100;
    sc.height = 40;
    sc.worldTransform = {
        applyInverse: function(p, out) {
            out = out || new Point();
            out.x = (p.x - 200) / 2;
            out.y = (p.y - 100) / 2;
            return out;
        }
    };
    TouchInput.x = 200; TouchInput.y = 100;
    eq(sc.isBeingTouched(), true, 'touch center');
    TouchInput.x = 100; TouchInput.y = 60; // local (-50, -20) -> inclusive lower edge
    eq(sc.isBeingTouched(), true, 'touch lo edge');
    TouchInput.x = 300; TouchInput.y = 100; // local (+50, 0) -> exclusive right edge
    eq(sc.isBeingTouched(), false, 'touch hi edge');

    // 5. Window._updateFilterArea
    var w = new Window();
    w._clientArea = {
        worldTransform: { tx: 30, ty: 40, apply: function(p) { return { x: p.x + 30, y: p.y + 40 }; } },
        filterArea: { x: 0, y: 0, width: 0, height: 0 }
    };
    w.origin = { x: 5, y: 7 };
    w.innerWidth = 300;
    w.innerHeight = 120;
    w._updateFilterArea();
    eq([w._clientArea.filterArea.x, w._clientArea.filterArea.y, w._clientArea.filterArea.width, w._clientArea.filterArea.height].join(','),
       '35,47,300,120', 'filterArea');

    // 6. Window_Scrollable.isTouchedInsideFrame
    var ws = new Window_Scrollable();
    ws._padding = 12; ws.innerWidth = 100; ws.innerHeight = 50;
    Object.defineProperty(ws, 'innerRect', Object.getOwnPropertyDescriptor(Window.prototype, 'innerRect'));
    ws.worldTransform = { applyInverse: function(p, out) { out = out || new Point(); out.x = p.x; out.y = p.y; return out; } };
    TouchInput.x = 12; TouchInput.y = 12; eq(ws.isTouchedInsideFrame(), true, 'ws in');
    TouchInput.x = 11; TouchInput.y = 12; eq(ws.isTouchedInsideFrame(), false, 'ws out');

    // 7. Sprite_Picture.updateTone
    var sp = new Sprite_Picture();
    var tones = [];
    var curTone = null;
    sp.picture = function() { return { tone: function() { return curTone; } }; };
    sp.setColorTone = function(t) { tones.push(t.join(',')); };
    sp.updateTone();
    curTone = [10, 20, 30, 40];
    sp.updateTone();
    eq(tones.join('|'), '0,0,0,0|10,20,30,40', 'tone');
})();
)JS";

    evalOrDie(ctx, checks, "<checks>");
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

int main(int argc, char **argv) {
    assert(argc >= 2);
    const std::string src = readFile(argv[1]);
    runCase(src, false);
    runCase(src, true);
    puts("ok");
    return 0;
}
