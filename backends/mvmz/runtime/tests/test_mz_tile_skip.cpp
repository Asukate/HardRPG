// Tests MZ Tilemap animation repaint skip + Tilemap.Layer.addRect pooling on V8 and QuickJS.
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
    assert(argc >= 3);
    const std::string logicFastSrc = readFile(argv[1]);
    const std::string canvasTilesSrc = readFile(argv[2]);

    JSRuntime *rt = JS_NewRuntime();
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);

    const std::string harness = R"JS(
var window = globalThis;
window.__vitaGpuCanvas = true;
window.__hrpgFlags = {};
Number.prototype.mod = function(n) { return ((this % n) + n) % n; };
var console = { log: function() {} };
var PIXI = { Container: function() { this.children = []; } };
PIXI.Container.prototype.updateTransform = function() {};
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
function Sprite_Character() {}
function Sprite_Picture() {}
function Sprite_Balloon() {}
function Sprite_Animation() {}
function Spriteset_Base() {}
function Spriteset_Map() {}
function Window() {}
function Window_Base() {}
function Window_Selectable() {}
function Window_Message() {}
function WindowLayer() {}

function Tilemap() {
    this.origin = { x: 0, y: 0 };
    this.width = 192;
    this.height = 144;
    this._margin = 20;
    this.tileWidth = 48;
    this.tileHeight = 48;
    this.horizontalWrap = false;
    this.verticalWrap = false;
    this._mapWidth = 8;
    this._mapHeight = 8;
    this._mapData = new Array(8 * 8 * 5).fill(0);
    this.flags = [];
    this.animationFrame = 0;
    this._lastAnimationFrame = -1;
    this._lastStartX = -999;
    this._lastStartY = -999;
    this._needsRepaint = true;
    this._lowerLayer = new Tilemap.CombinedLayer();
    this._upperLayer = new Tilemap.CombinedLayer();
}
Tilemap.TILE_ID_A1 = 2048;
Tilemap.TILE_ID_A2 = 2816;
Tilemap.isShadowingTile = function() { return false; };
Tilemap.prototype._sortChildren = function() {};
Tilemap.prototype._isTableTile = function() { return false; };
Tilemap.prototype._isOverpassPosition = function() { return false; };
Tilemap.prototype._addSpotTile = function(id, dx, dy) {
    if (id > 0) this._lowerLayer.addRect(1, id & 255, 0, dx, dy, 48, 48);
};
Tilemap.prototype._addTile = function(layer, id, dx, dy) {
    if (id > 0) layer.addRect(1, id & 255, 0, dx, dy, 48, 48);
};
Tilemap.prototype._addAutotile = function() {};
Tilemap.prototype._addNormalTile = function() {};
Tilemap.prototype._addTableEdge = function() {};
Tilemap.prototype._addShadow = function() {};
Tilemap.prototype.updateTransform = function() {
    const ox = Math.ceil(this.origin.x);
    const oy = Math.ceil(this.origin.y);
    const startX = Math.floor((ox - this._margin) / this.tileWidth);
    const startY = Math.floor((oy - this._margin) / this.tileHeight);
    this._lowerLayer.x = startX * this.tileWidth - ox;
    this._lowerLayer.y = startY * this.tileHeight - oy;
    this._upperLayer.x = startX * this.tileWidth - ox;
    this._upperLayer.y = startY * this.tileHeight - oy;
    if (
        this._needsRepaint ||
        this._lastAnimationFrame !== this.animationFrame ||
        this._lastStartX !== startX ||
        this._lastStartY !== startY
    ) {
        this._lastAnimationFrame = this.animationFrame;
        this._lastStartX = startX;
        this._lastStartY = startY;
        this._addAllSpots(startX, startY);
        this._needsRepaint = false;
    }
    this._sortChildren();
    PIXI.Container.prototype.updateTransform.call(this);
};
Tilemap.prototype._addAllSpots = function(startX, startY) {
    this._lowerLayer.clear();
    this._upperLayer.clear();
    const widthWithMatgin = this.width + this._margin * 2;
    const heightWithMatgin = this.height + this._margin * 2;
    const tileCols = Math.ceil(widthWithMatgin / this.tileWidth) + 1;
    const tileRows = Math.ceil(heightWithMatgin / this.tileHeight) + 1;
    for (let y = 0; y < tileRows; y++) {
        for (let x = 0; x < tileCols; x++) {
            this._addSpot(startX, startY, x, y);
        }
    }
};
Tilemap.prototype._addSpot = function(startX, startY, x, y) {
    const mx = startX + x;
    const my = startY + y;
    const dx = x * this.tileWidth;
    const dy = y * this.tileHeight;
    const tileId0 = this._readMapData(mx, my, 0);
    const tileId1 = this._readMapData(mx, my, 1);
    const tileId2 = this._readMapData(mx, my, 2);
    const tileId3 = this._readMapData(mx, my, 3);
    const shadowBits = this._readMapData(mx, my, 4);
    const upperTileId1 = this._readMapData(mx, my - 1, 1);
    this._addSpotTile(tileId0, dx, dy);
    this._addSpotTile(tileId1, dx, dy);
    this._addShadow(this._lowerLayer, shadowBits, dx, dy);
    if (this._isTableTile(upperTileId1) && !this._isTableTile(tileId1)) {
        if (!Tilemap.isShadowingTile(tileId0)) {
            this._addTableEdge(this._lowerLayer, upperTileId1, dx, dy);
        }
    }
    if (this._isOverpassPosition(mx, my)) {
        this._addTile(this._upperLayer, tileId2, dx, dy);
        this._addTile(this._upperLayer, tileId3, dx, dy);
    } else {
        this._addSpotTile(tileId2, dx, dy);
        this._addSpotTile(tileId3, dx, dy);
    }
};
Tilemap.prototype._readMapData = function(x, y, z) {
    if (this._mapData) {
        const width = this._mapWidth;
        const height = this._mapHeight;
        if (this.horizontalWrap) {
            x = x.mod(width);
        }
        if (this.verticalWrap) {
            y = y.mod(height);
        }
        if (x >= 0 && x < width && y >= 0 && y < height) {
            return this._mapData[(z * height + y) * width + x] || 0;
        } else {
            return 0;
        }
    } else {
        return 0;
    }
};
Tilemap.Layer = function() { this._elements = []; this._images = []; this._bitmaps = []; };
Tilemap.Layer.MAX_SIZE = 16000;
Tilemap.Layer.prototype.clear = function() { this._elements.length = 0; };
Tilemap.Layer.prototype.size = function() { return this._elements.length; };
Tilemap.Layer.prototype.addRect = function(setNumber, sx, sy, dx, dy, w, h) {
    this._elements.push([setNumber, sx, sy, dx, dy, w, h]);
};
Tilemap.Layer.prototype.setBitmaps = function(b) { this._images = b; };
Tilemap.Layer.prototype.destroy = function() {};
Tilemap.Layer.prototype._renderCanvas = function() {};
Tilemap.CombinedLayer = function() { this.children = [new Tilemap.Layer(), new Tilemap.Layer()]; };
Tilemap.CombinedLayer.prototype.clear = function() { for (var i = 0; i < this.children.length; i++) this.children[i].clear(); };
Tilemap.CombinedLayer.prototype.addRect = function(setNumber, sx, sy, dx, dy, w, h) {
    for (const child of this.children) {
        if (child.size() < Tilemap.Layer.MAX_SIZE) {
            child.addRect(setNumber, sx, sy, dx, dy, w, h);
            break;
        }
    }
};
)JS";

    evalOrDie(ctx, harness, "<harness>");
    evalOrDie(ctx, canvasTilesSrc, "mz_canvas_tiles.js");
    evalOrDie(ctx, logicFastSrc, "mv_logic_fast.js");

    const std::string checks = R"JS(
(function() {
    __hrpgApplyLogicFast();
    if (typeof window.__hrpgMzAnimSkipStats !== 'function') throw new Error('MZ tile skip did not install');
    var tm = new Tilemap();
    // Put plain non-A1 tile (A2=2816) at (1,1)
    tm._mapData[1 * 8 + 1] = 2816;
    tm.updateTransform();
    var st = window.__hrpgMzAnimSkipStats();
    if (st.paints !== 1 || st.skips !== 0) throw new Error('initial paint failed: ' + JSON.stringify(st));
    var layer0 = tm._lowerLayer.children[0];
    var firstElemRef = layer0._elements[0];
    if (!firstElemRef || firstElemRef[0] !== 1 || firstElemRef[1] !== 0) throw new Error('bad elem0');
    var gen0 = layer0._vitaLayerGen;

    // 1. Animation ticks without A1 tiles must skip repaint and preserve layer gen.
    tm.animationFrame = 1; tm.updateTransform();
    tm.animationFrame = 2; tm.updateTransform();
    st = window.__hrpgMzAnimSkipStats();
    if (st.paints !== 1 || st.skips !== 2) throw new Error('expected 2 skips: ' + JSON.stringify(st));
    if (layer0._vitaLayerGen !== gen0) throw new Error('layer gen changed on skipped animation');

    // 2. In-place _mapData mutation must trigger repaint and reuse pooled element array.
    tm._mapData[1 * 8 + 1] = 2820;
    tm.animationFrame = 3; tm.updateTransform();
    st = window.__hrpgMzAnimSkipStats();
    if (st.paints !== 2 || st.skips !== 2) throw new Error('expected repaint on mapData edit: ' + JSON.stringify(st));
    if (layer0._elements[0] !== firstElemRef) throw new Error('expected pooled element reuse');
    if (layer0._elements[0][1] !== (2820 & 255)) throw new Error('pooled element value wrong');

    // 3. Adding an A1 animated tile (2048) must repaint on every animationFrame change.
    tm._mapData[1 * 8 + 2] = 2048;
    tm.animationFrame = 4; tm.updateTransform();
    tm.animationFrame = 5; tm.updateTransform();
    st = window.__hrpgMzAnimSkipStats();
    if (st.paints !== 4 || st.skips !== 2) throw new Error('expected repaint with A1 tile: ' + JSON.stringify(st));

    // 4. Removing the A1 tile resumes skipping.
    tm._mapData[1 * 8 + 2] = 0;
    tm.animationFrame = 6; tm.updateTransform(); // detects mapData change -> paints
    tm.animationFrame = 7; tm.updateTransform(); // clean -> skips
    st = window.__hrpgMzAnimSkipStats();
    if (st.paints !== 5 || st.skips !== 3) throw new Error('expected resume skip: ' + JSON.stringify(st));

    // 5. Scrolling (startX change) always repaints.
    tm.origin.x = 48;
    tm.updateTransform();
    st = window.__hrpgMzAnimSkipStats();
    if (st.paints !== 6) throw new Error('expected repaint on scroll: ' + JSON.stringify(st));

    // 6. Off switch restores stock behavior (no skip).
    window.__hrpgFlags.noMzTileSkip = true;
    var genBefore = layer0._vitaLayerGen;
    tm.animationFrame = 8; tm.updateTransform();
    if (layer0._vitaLayerGen === genBefore) throw new Error('off switch did not disable skip');
})();
)JS";

    evalOrDie(ctx, checks, "<checks>");
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    puts("ok");
    return 0;
}
