/*
** essentials-natives.cpp
**
** Native versions of Pokemon Essentials (RPG Maker XP) methods that run many times a frame:
**  - Game_Map#terrain_tag, #bush?, #deepBush? (every character sprite and reflection, every frame)
**  - Game_Character#bush_depth
**  - Game_Map#in_range? and Spriteset_Map#in_range? (which events and sprites update)
**  - ReflectedSprite#update (one per event: is the event above still water?)
**  - The SpriteResizer Sprite#x, #y, #ox, #oy, #zoom_x, #zoom_y readers and writers, which
**    Essentials puts on every sprite
**
** launcher/essentials_natives.rb decides when to use them: only where the game's method is one of
** the known texts (the variants in g_natives), and only while what they lean on is the default.
** A native does exactly what its text does, calling the same methods. When a value is not the
** plain kind the fast path handles (a Float where an Integer is usual, a resize factor other than
** 100, a reflection that has to be drawn), it runs the game's own Ruby method instead.
*/

#include "binding-util.h"
#ifdef __vita__
extern "C" volatile int vitaEssentialsMemory;
extern "C" uint32_t vitaPixelBlockBytes(void); /* SDL shim, lock-free */
extern "C" VALUE rb_gvar_get(ID);
#endif
#ifdef __vita__
extern "C" unsigned long long ruby_vm_global_constant_state; /* Ruby 3.1 vm.c */
#endif

uint64_t g_essSpriteScrollSkips = 0;

/* scope::name, kept until any constant anywhere changes: Ruby 3.1 bumps
 * ruby_vm_global_constant_state on every constant set or removal, autoload, include and extend,
 * just as its own constant caches rely on. A full rb_const_get costs ~0.5 us on the Vita. Only
 * immediates, classes and modules that are really defined are kept (a class stays referenced by
 * its constant until a change bumps the state; an undefined name still reaches const_missing). */
struct ConstCache {
    unsigned long long serial;
    VALUE scope, val;
};
inline VALUE cachedConst(ConstCache &c, VALUE scope, ID name) {
#ifdef __vita__
    if (c.serial == ruby_vm_global_constant_state && c.scope == scope)
        return c.val;
    VALUE v = rb_const_get(scope, name);
    if ((SPECIAL_CONST_P(v) || RB_TYPE_P(v, T_CLASS) || RB_TYPE_P(v, T_MODULE)) &&
        rb_const_defined(scope, name)) {
        c.scope = scope;
        c.val = v;
        c.serial = ruby_vm_global_constant_state;
    }
    return v;
#else
    (void)c;
    return rb_const_get(scope, name);
#endif
}

#include "table.h"
#include "sprite.h"
#include "bitmap.h"
#include "viewport.h"
#include "batched_tilemap.h"
#include "binding-types.h"
#include "graphics.h"
#include "etc.h"
#include "sharedstate.h"
#include "filesystem.h"
#include <SDL_rwops.h>

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include <utility>
#include <ruby/encoding.h>
#include <png.h>
#include <algorithm>
#include <unordered_map>

DECL_TYPE(Table);
DECL_TYPE(Sprite);
DECL_TYPE(Tone);

namespace {

typedef VALUE (*NativeFn)(int, VALUE *, VALUE);

ID iv_map_id, iv_terrain_tags, iv_passages, id_data, id_bridge, id_aref;
ID id_Bridge, id_Shadow, id_TallGrass, id_StillWater, id_TILEHEIGHT;
ID iv_tile_id, iv_always_on_top, iv_jump_count, iv_direction, iv_x, iv_y;
ID id_map, id_bush, id_deepBush, id_moving, id_terrain_tag, id_display_x, id_tilemap;
ID id_real_x, id_real_y, id_width, id_height, id_x, id_visible, id_disposed, id_dispose;
ID id_src_rect, id_to_i, id_viewport, id_plus, id_display_y, id_y, id_xeq_plain;
ID iv_animations, iv_loopAnimations, id_MAPVIEWMODE, iv_character, iv_character_name, iv_character_hue;
ID iv_oldbushdepth, iv_charbitmapAnimated, iv_charbitmap, iv_bushbitmap, iv_cw, iv_ch, iv_spriteoffset;
ID id_tile_id, id_character_name, id_character_hue, id_bush_depth, id_sc_changed, id_update, id_bitmap;
ID id_bitmap_set, id_visible_set, id_transparent, id_pattern, id_direction, id_set, id_oy_set, id_oy;
ID id_bob_height, id_name, id_tone, id_pbDayNightTint, id_x_set, id_y_set, id_z_set, id_screen_x;
ID iv_bob_height, iv_data_raw;
ID id_screen_y, id_screen_z, id_zoom_x_set, id_zoom_y_set, id_opacity_set, id_opacity, id_blend_type_set;
ID id_blend_type, id_animation_id;
VALUE g_regularTone = Qnil;
ID iv_map, iv_event, iv_rsprite, iv_sprite;
ID iv_resizedX, iv_resizedY, iv_resizedOx, iv_resizedOy, iv_resizedZoomX, iv_resizedZoomY;
ID id_xeq, id_yeq, id_oxeq, id_oyeq, id_zoomxeq, id_zoomyeq;
VALUE g_graphics = Qnil;

/* PBTerrain and map constants, read on first use (PBTerrain is defined after Game_Map). */
struct Tags {
    bool ready = false;
    long bridge = -1, shadow = -1, tallGrass = -1, stillWater = -1, tileHeight = 32;
} g_tags;

long constOr(VALUE mod, ID id, long fallback) {
    if (!rb_const_defined_at(mod, id))
        return fallback;
    VALUE v = rb_const_get_at(mod, id);
    return FIXNUM_P(v) ? FIX2LONG(v) : fallback;
}

bool loadTags() {
    if (g_tags.ready)
        return true;
    if (!rb_const_defined(rb_cObject, rb_intern("PBTerrain")) ||
        !rb_const_defined(rb_cObject, rb_intern("Game_Map")))
        return false;
    VALUE t = rb_const_get(rb_cObject, rb_intern("PBTerrain"));
    g_tags.bridge = constOr(t, id_Bridge, -1);
    g_tags.shadow = constOr(t, id_Shadow, -1);
    g_tags.tallGrass = constOr(t, id_TallGrass, -1);
    g_tags.stillWater = constOr(t, id_StillWater, -1);
    VALUE gm = rb_const_get(rb_cObject, rb_intern("Game_Map"));
    if (!rb_const_defined(gm, id_TILEHEIGHT))
        return false;
    VALUE th = rb_const_get(gm, id_TILEHEIGHT);
    if (!FIXNUM_P(th) || FIX2LONG(th) <= 0)
        return false;
    g_tags.tileHeight = FIX2LONG(th);
    g_tags.ready = true;
    return true;
}

inline VALUE call0(VALUE o, ID m) { return rb_funcallv(o, m, 0, nullptr); }

/* table[i] / table[x, y, z] as Table#[] does it: nil outside, else the signed short.
 * Not a Table (some script replaced it): ask Ruby. */
inline VALUE tableAt(VALUE table, VALUE x, VALUE y, VALUE z, int argc) {
    if (rb_typeddata_is_kind_of(table, &TableType) && FIXNUM_P(x) && (argc < 2 || FIXNUM_P(y)) &&
        (argc < 3 || FIXNUM_P(z))) {
        Table *t = static_cast<Table *>(RTYPEDDATA_DATA(table));
        long ix = FIX2LONG(x), iy = argc > 1 ? FIX2LONG(y) : 0, iz = argc > 2 ? FIX2LONG(z) : 0;
        if (!t || ix < 0 || ix >= t->xSize() || iy < 0 || iy >= t->ySize() || iz < 0 || iz >= t->zSize())
            return Qnil;
        return INT2FIX(t->get((int)ix, (int)iy, (int)iz));
    }
    VALUE args[3] = {x, y, z};
    return rb_funcallv(table, id_aref, argc, args);
}

inline VALUE tagOf(VALUE tags, VALUE tile) { return tableAt(tags, tile, Qnil, Qnil, 1); }

/* `x == C` for a tag read from a Table (Integer or nil); C missing (-1) never matches. */
inline bool tagIs(VALUE tag, long c) { return c >= 0 && FIXNUM_P(tag) && FIX2LONG(tag) == c; }

/* $PokemonMap && $PokemonMap.bridge: the count (truthy false without $PokemonMap). */
inline long bridgeCount(bool &truthy) {
    VALUE pm = rb_gv_get("$PokemonMap");
    truthy = RTEST(pm);
    if (!truthy)
        return 0;
    VALUE b = call0(pm, id_bridge);
    if (FIXNUM_P(b))
        return FIX2LONG(b);
    return RTEST(rb_funcall(b, rb_intern(">"), 1, INT2FIX(0))) ? 1
           : RTEST(rb_funcall(b, rb_intern("=="), 1, INT2FIX(0))) ? 0 : -1;
}

bool mapIdZero(VALUE self) {
    VALUE id = rb_ivar_get(self, iv_map_id);
    return FIXNUM_P(id) && FIX2LONG(id) == 0;
}

/* ------------------------------------------------------------------ */
/* The natives. Each returns Qundef when only the Ruby method can answer exactly. */

enum { V_URANIUM = 0, V_CLASSIC = 1 };

/* Game_Map#terrain_tag(x, y, countBridge=false) */
VALUE terrainTag(int argc, VALUE *argv, VALUE self, int variant) {
    if (argc < 2 || argc > 3)
        return Qundef;
    if (mapIdZero(self))
        return INT2FIX(0);
    if (!loadTags())
        return Qundef;
    VALUE x = argv[0], y = argv[1];
    bool countBridge = argc > 2 && RTEST(argv[2]);
    VALUE data = call0(self, id_data);
    VALUE tags = rb_ivar_get(self, iv_terrain_tags);
    for (int i = 2; i >= 0; --i) {
        VALUE tile = tableAt(data, x, y, INT2FIX(i), 3);
        if (NIL_P(tile))
            return INT2FIX(0);
        VALUE tag = tagOf(tags, tile);
        if (tagIs(tag, g_tags.bridge) && !countBridge) {
            bool pm;
            long b = bridgeCount(pm);
            if (pm && b == 0)
                continue;
        }
        if (variant == V_URANIUM && tagIs(tag, g_tags.shadow))
            continue;
        if (FIXNUM_P(tag) && FIX2LONG(tag) > 0)
            return tag;
        if (RTEST(tag) && !FIXNUM_P(tag))
            return Qundef;
    }
    return INT2FIX(0);
}

/* Game_Map#bush?(x, y) and #deepBush?(x, y) */
extern int g_slot_map_data;
extern int g_active[];
extern VALUE g_activeClass[];
VALUE bushCheck(VALUE self, VALUE x, VALUE y, bool deep) {
    if (mapIdZero(self))
        return Qfalse;
    if (!loadTags())
        return Qundef;
    VALUE data = Qundef;
    if (g_slot_map_data >= 0 && g_active[g_slot_map_data] && !SPECIAL_CONST_P(self) &&
        RBASIC_CLASS(self) == g_activeClass[g_slot_map_data]) {
        VALUE mp = rb_ivar_get(self, iv_map);
        if (!SPECIAL_CONST_P(mp)) {
            VALUE d = rb_ivar_get(mp, iv_data_raw);
            if (rb_typeddata_is_kind_of(d, &TableType))
                data = d;
        }
    }
    if (data == Qundef)
        data = call0(self, id_data);
    VALUE tags = rb_ivar_get(self, iv_terrain_tags);
    VALUE passages = rb_ivar_get(self, iv_passages);
    for (int i = 2; i >= 0; --i) {
        VALUE tile = tableAt(data, x, y, INT2FIX(i), 3);
        if (NIL_P(tile))
            return Qfalse;
        VALUE tag = tagOf(tags, tile);
        if (tagIs(tag, g_tags.bridge)) {
            bool pm;
            long b = bridgeCount(pm);
            if (pm && b > 0)
                return Qfalse;
        }
        VALUE pass = tagOf(passages, tile);
        if (!FIXNUM_P(pass))
            return Qundef; /* nil & 0x40 raises in Ruby: let Ruby raise it */
        if ((FIX2LONG(pass) & 0x40) == 0x40 && (!deep || tagIs(tag, g_tags.tallGrass)))
            return Qtrue;
    }
    return Qfalse;
}

VALUE nTerrainU(int argc, VALUE *argv, VALUE self) { return terrainTag(argc, argv, self, V_URANIUM); }
VALUE nTerrainC(int argc, VALUE *argv, VALUE self) { return terrainTag(argc, argv, self, V_CLASSIC); }
VALUE nBush(int argc, VALUE *argv, VALUE self) {
    return argc == 2 ? bushCheck(self, argv[0], argv[1], false) : Qundef;
}
VALUE nDeepBush(int argc, VALUE *argv, VALUE self) {
    return argc == 2 ? bushCheck(self, argv[0], argv[1], true) : Qundef;
}

/* Game_Character#bush_depth. Uranium:
 *   return 0 if @tile_id>0 or @always_on_top
 *   if @jump_count <= 0
 *     xbehind/ybehind from @direction
 *     return 32 if map.deepBush?(@x,@y) and map.deepBush?(xbehind,ybehind)
 *     return 12 if map.bush?(@x,@y) and !moving?
 *   end
 *   return 0
 * Classic: return 0 if @tile_id > 0 or @always_on_top;
 *   (@jump_count <= 0 and map.bush?(@x, @y)) ? 12 : 0 */
VALUE bushDepth(VALUE self, int variant) {
    VALUE tile = rb_ivar_get(self, iv_tile_id), jump = rb_ivar_get(self, iv_jump_count);
    if (!FIXNUM_P(tile) || !FIXNUM_P(jump))
        return Qundef;
    if (FIX2LONG(tile) > 0 || RTEST(rb_ivar_get(self, iv_always_on_top)))
        return INT2FIX(0);
    if (FIX2LONG(jump) > 0)
        return INT2FIX(0);
    VALUE x = rb_ivar_get(self, iv_x), y = rb_ivar_get(self, iv_y);
    VALUE map = call0(self, id_map);
    VALUE xy[2] = {x, y};
    if (variant == V_URANIUM) {
        VALUE dir = rb_ivar_get(self, iv_direction);
        if (!FIXNUM_P(dir) || !FIXNUM_P(x) || !FIXNUM_P(y))
            return Qundef;
        long d = FIX2LONG(dir), bx = FIX2LONG(x), by = FIX2LONG(y);
        bx = d == 4 ? bx + 1 : d == 6 ? bx - 1 : bx;
        by = d == 8 ? by + 1 : d == 2 ? by - 1 : by;
        if (RTEST(rb_funcallv(map, id_deepBush, 2, xy))) {
            VALUE behind[2] = {LONG2FIX(bx), LONG2FIX(by)};
            if (RTEST(rb_funcallv(map, id_deepBush, 2, behind)))
                return INT2FIX(32);
        }
        if (RTEST(rb_funcallv(map, id_bush, 2, xy)) && !RTEST(call0(self, id_moving)))
            return INT2FIX(12);
        return INT2FIX(0);
    }
    return RTEST(rb_funcallv(map, id_bush, 2, xy)) ? INT2FIX(12) : INT2FIX(0);
}

VALUE nBushDepthU(int argc, VALUE *, VALUE self) { return argc == 0 ? bushDepth(self, V_URANIUM) : Qundef; }
VALUE nBushDepthC(int argc, VALUE *, VALUE self) { return argc == 0 ? bushDepth(self, V_CLASSIC) : Qundef; }

/* in_range?(object): `$PokemonSystem.tilemap==2` answers true; otherwise the object's
 * real_x/real_y must be strictly inside the display area grown by `border` (in real units).
 * Spriteset_Map reads @map.display_x, Game_Map its own display_x. Essentials keeps display and
 * real positions as Floats or Integers: done in doubles, which hold both exactly, adding in the
 * text's order (Uranium: display_x + Graphics.width*4 + border; classic: display_x plus
 * (Graphics.width*4+border)). */
inline bool numOf(VALUE v, double &d) {
    if (FIXNUM_P(v)) { d = (double)FIX2LONG(v); return true; }
    if (RB_FLOAT_TYPE_P(v)) { d = RFLOAT_VALUE(v); return true; }
    return false;
}

VALUE inRange(VALUE self, VALUE obj, VALUE map, long border, bool grouped) {
    VALUE ps = rb_gv_get("$PokemonSystem");
    VALUE tm = call0(ps, id_tilemap);
    if (FIXNUM_P(tm) && FIX2LONG(tm) == 2)
        return Qtrue;
    if (!FIXNUM_P(tm))
        return Qundef;
    double dx, dy, rx, ry;
    VALUE gw = call0(g_graphics, id_width), gh = call0(g_graphics, id_height);
    if (!numOf(call0(map, id_display_x), dx) || !numOf(call0(map, id_display_y), dy) ||
        !FIXNUM_P(gw) || !FIXNUM_P(gh) || !numOf(call0(obj, id_real_x), rx) ||
        !numOf(call0(obj, id_real_y), ry))
        return Qundef;
    double w4 = (double)(FIX2LONG(gw) * 4), h4 = (double)(FIX2LONG(gh) * 4), b = (double)border;
    double x0 = dx - b, y0 = dy - b;
    double x1 = grouped ? dx + (w4 + b) : (dx + w4) + b;
    double y1 = grouped ? dy + (h4 + b) : (dy + h4) + b;
    if (rx <= x0 || rx >= x1 || ry <= y0 || ry >= y1)
        return Qfalse;
    return Qtrue;
}

VALUE nSpritesetInRangeU(int argc, VALUE *argv, VALUE self) {
    return argc == 1 ? inRange(self, argv[0], rb_ivar_get(self, iv_map), 192 * 4, false) : Qundef;
}
VALUE nSpritesetInRangeC(int argc, VALUE *argv, VALUE self) {
    return argc == 1 ? inRange(self, argv[0], rb_ivar_get(self, iv_map), 512, true) : Qundef;
}
VALUE nMapInRangeU(int argc, VALUE *argv, VALUE self) {
    return argc == 1 ? inRange(self, argv[0], self, 192 * 4, false) : Qundef;
}
VALUE nMapInRangeC(int argc, VALUE *argv, VALUE self) {
    return argc == 1 ? inRange(self, argv[0], self, 256, true) : Qundef;
}

/* ReflectedSprite#update. The clipping loop marks the reflection shown only when the tile right
 * below the event (currentY+1) is still water; any other tile breaks out at once. So unless that
 * one tile is still water (and the reflection is visible) the method just drops its sprite:
 *   if @sprite; @sprite.dispose; @sprite=nil; end
 * which is all done here. A reflection that is drawn runs the Ruby method. The classic text has
 * `shouldShow=true` commented out: its reflections are never drawn. */
VALUE reflectedUpdate(VALUE self, int variant) {
    if (RTEST(call0(self, id_disposed)))
        return Qnil;
    if (variant == V_URANIUM) {
        if (!loadTags() || g_tags.stillWater < 0)
            return Qundef;
        VALUE ev = rb_ivar_get(self, iv_event), rs = rb_ivar_get(self, iv_rsprite);
        VALUE ry = call0(ev, id_real_y);
        if (!FIXNUM_P(ry))
            ry = call0(ry, id_to_i);
        if (!FIXNUM_P(ry))
            return Qundef;
        VALUE h = call0(call0(rs, id_src_rect), id_height);
        if (!FIXNUM_P(h))
            return Qundef;
        long th = g_tags.tileHeight;
        if (FIX2LONG(h) + th > 0) {
            long v = FIX2LONG(ry), q = 4 * th;
            long cur = v / q - ((v % q != 0) && ((v < 0) != (q < 0))); /* Integer#/ floors */
            VALUE args[2] = {call0(ev, id_x), LONG2FIX(cur + 1)};
            VALUE tag = rb_funcallv(call0(ev, id_map), id_terrain_tag, 2, args);
            if (tagIs(tag, g_tags.stillWater) && RTEST(call0(self, id_visible)))
                return Qundef; /* shown: the Ruby method lays it out */
            if (!FIXNUM_P(tag) && g_tags.stillWater >= 0 &&
                RTEST(rb_funcall(tag, rb_intern("=="), 1, LONG2FIX(g_tags.stillWater))))
                return Qundef;
        }
    }
    VALUE spr = rb_ivar_get(self, iv_sprite);
    if (RTEST(spr)) {
        call0(spr, id_dispose);
        rb_ivar_set(self, iv_sprite, Qnil);
    }
    return Qnil;
}

VALUE nReflectedU(int argc, VALUE *, VALUE self) { return argc == 0 ? reflectedUpdate(self, V_URANIUM) : Qundef; }
VALUE nReflectedC(int argc, VALUE *, VALUE self) { return argc == 0 ? reflectedUpdate(self, V_CLASSIC) : Qundef; }

/* SpriteResizer. With $ResizeFactorMul == 100 every writer is the plain branch:
 *   x=: viewport ? _xeq(val) : _xeq(val + $ResizeOffsetX); @resizedX = val
 *   zoom_x=: _zoomxeq(val); @resizedZoomX = val
 *   ox=: (classic: only while $ResizeFactor == 1.0) @resizedOx = val; _oxeq(val)
 * Anything else runs the Ruby method. Readers return their ivar. */
bool factorIs100() {
    VALUE f = rb_gv_get("$ResizeFactorMul");
    return FIXNUM_P(f) && FIX2LONG(f) == 100;
}

/* True when, for this object's class, #viewport and the resizer's _xeq/_yeq aliases are still the
 * engine's own Sprite methods (C, owned by Sprite): then x=/y= can read the viewport ivar and set
 * the engine Sprite directly instead of dispatching two Ruby calls (Uranium walking: ~10% of the
 * script time was Sprite#viewport alone). Judged once per class. */
ID iv_viewport_hidden, id_instance_method, id_owner, id_source_location;
VALUE g_spriteClass = Qnil;
struct PlainClass { VALUE klass; bool plain; };
PlainClass g_plain[16];
int g_plainCount = 0;

bool engineSpriteMethod(VALUE klass, ID mid) {
    if (!RTEST(rb_funcall(klass, rb_intern("method_defined?"), 1, ID2SYM(mid))))
        return false;
    VALUE um = rb_funcall(klass, id_instance_method, 1, ID2SYM(mid));
    return rb_funcall(um, id_owner, 0) == g_spriteClass && NIL_P(rb_funcall(um, id_source_location, 0));
}

bool plainSprite(VALUE self) {
    VALUE k = rb_obj_class(self);
    for (int i = 0; i < g_plainCount; ++i)
        if (g_plain[i].klass == k)
            return g_plain[i].plain;
    if (NIL_P(g_spriteClass))
        g_spriteClass = rb_path2class("Sprite");
    bool plain = rb_typeddata_is_kind_of(self, &SpriteType) && engineSpriteMethod(k, id_viewport) &&
                 engineSpriteMethod(k, id_xeq) && engineSpriteMethod(k, id_yeq);
    if (g_plainCount < 16)
        g_plain[g_plainCount++] = {k, plain};
    return plain;
}

/* The engine's Sprite#x= / #y= for a plain Integer on a live sprite; false = take the slow path. */
bool setEngineXY(VALUE self, VALUE v, bool y) {
    if (!FIXNUM_P(v))
        return false;
    long n = FIX2LONG(v);
    if (n < INT_MIN || n > INT_MAX)
        return false;
    Sprite *s = static_cast<Sprite *>(RTYPEDDATA_DATA(self));
    if (!s || s->isDisposed())
        return false;
    GFX_LOCK;
    if (y)
        s->setY((int)n);
    else
        s->setX((int)n);
    GFX_UNLOCK;
    return true;
}

VALUE posWrite(VALUE self, VALUE val, ID setter, const char *offsetVar, ID ivar) {
    if (!factorIs100())
        return Qundef;
    VALUE v = val;
    if ((setter == id_xeq || setter == id_yeq) && plainSprite(self)) {
        if (NIL_P(rb_attr_get(self, iv_viewport_hidden))) {
            VALUE off = rb_gv_get(offsetVar);
            v = (FIXNUM_P(val) && FIXNUM_P(off)) ? LONG2NUM(FIX2LONG(val) + FIX2LONG(off))
                                                 : rb_funcall(val, id_plus, 1, off);
        }
        if (!setEngineXY(self, v, setter == id_yeq))
            rb_funcallv(self, setter, 1, &v);
        rb_ivar_set(self, ivar, val);
        return val;
    }
    if (NIL_P(call0(self, id_viewport))) {
        VALUE off = rb_gv_get(offsetVar);
        v = (FIXNUM_P(val) && FIXNUM_P(off)) ? LONG2NUM(FIX2LONG(val) + FIX2LONG(off))
                                             : rb_funcall(val, id_plus, 1, off);
    }
    rb_funcallv(self, setter, 1, &v);
    rb_ivar_set(self, ivar, val);
    return val;
}

VALUE nXSet(int argc, VALUE *argv, VALUE self) {
    return argc == 1 ? posWrite(self, argv[0], id_xeq, "$ResizeOffsetX", iv_resizedX) : Qundef;
}
VALUE nYSet(int argc, VALUE *argv, VALUE self) {
    return argc == 1 ? posWrite(self, argv[0], id_yeq, "$ResizeOffsetY", iv_resizedY) : Qundef;
}

VALUE zoomWrite(VALUE self, VALUE val, ID setter, ID ivar) {
    if (!factorIs100())
        return Qundef;
    rb_funcallv(self, setter, 1, &val);
    rb_ivar_set(self, ivar, val);
    return val;
}

VALUE nZoomXSet(int argc, VALUE *argv, VALUE self) {
    return argc == 1 ? zoomWrite(self, argv[0], id_zoomxeq, iv_resizedZoomX) : Qundef;
}
VALUE nZoomYSet(int argc, VALUE *argv, VALUE self) {
    return argc == 1 ? zoomWrite(self, argv[0], id_zoomyeq, iv_resizedZoomY) : Qundef;
}

VALUE originWrite(VALUE self, VALUE val, ID setter, ID ivar, bool classic) {
    if (classic) {
        VALUE f = rb_gv_get("$ResizeFactor");
        bool one = RB_FLOAT_TYPE_P(f) ? RFLOAT_VALUE(f) == 1.0 : (FIXNUM_P(f) && FIX2LONG(f) == 1);
        if (!one)
            return Qundef;
    }
    rb_ivar_set(self, ivar, val);
    rb_funcallv(self, setter, 1, &val);
    return val;
}

VALUE nOxSetU(int argc, VALUE *argv, VALUE self) {
    return argc == 1 ? originWrite(self, argv[0], id_oxeq, iv_resizedOx, false) : Qundef;
}
VALUE nOySetU(int argc, VALUE *argv, VALUE self) {
    return argc == 1 ? originWrite(self, argv[0], id_oyeq, iv_resizedOy, false) : Qundef;
}
VALUE nOxSetC(int argc, VALUE *argv, VALUE self) {
    return argc == 1 ? originWrite(self, argv[0], id_oxeq, iv_resizedOx, true) : Qundef;
}
VALUE nOySetC(int argc, VALUE *argv, VALUE self) {
    return argc == 1 ? originWrite(self, argv[0], id_oyeq, iv_resizedOy, true) : Qundef;
}

VALUE nX(int argc, VALUE *, VALUE self) { return argc == 0 ? rb_ivar_get(self, iv_resizedX) : Qundef; }
VALUE nY(int argc, VALUE *, VALUE self) { return argc == 0 ? rb_ivar_get(self, iv_resizedY) : Qundef; }
VALUE nOx(int argc, VALUE *, VALUE self) { return argc == 0 ? rb_ivar_get(self, iv_resizedOx) : Qundef; }
VALUE nOy(int argc, VALUE *, VALUE self) { return argc == 0 ? rb_ivar_get(self, iv_resizedOy) : Qundef; }
VALUE nZoomX(int argc, VALUE *, VALUE self) { return argc == 0 ? rb_ivar_get(self, iv_resizedZoomX) : Qundef; }
VALUE nZoomY(int argc, VALUE *, VALUE self) { return argc == 0 ? rb_ivar_get(self, iv_resizedZoomY) : Qundef; }

/* RPG::Sprite#x= / #y= (Essentials' RPG::Sprite): move the battle animations along, then super.
 *   sx = x - self.x            (y=: sy = y - self.y; unused, but it is evaluated)
 *   for a in @animations; a.x=x if a; end     (y=: a.x=x too, x being self.x: the text's own slip)
 *   for a in @loopAnimations; a.x=x if a; end
 *   super */
inline bool isNum(VALUE v) { return FIXNUM_P(v) || RB_FLOAT_TYPE_P(v); }

VALUE rpgSpritePos(VALUE self, int argc, VALUE *argv, bool isY) {
    if (argc != 1)
        return Qundef;
    VALUE v = argv[0];
    if (!isNum(v) || !isNum(call0(self, isY ? id_y : id_x)))
        return Qundef; /* `v - self.x` would be another class's `-` */
    VALUE lists[2] = {rb_ivar_get(self, iv_animations), rb_ivar_get(self, iv_loopAnimations)};
    if (!RB_TYPE_P(lists[0], T_ARRAY) || !RB_TYPE_P(lists[1], T_ARRAY))
        return Qundef;
    for (VALUE list : lists) {
        for (long i = 0; i < RARRAY_LEN(list); ++i) {
            VALUE a = RARRAY_AREF(list, i);
            if (!RTEST(a))
                continue;
            VALUE nx = isY ? call0(self, id_x) : v;
            rb_funcallv(a, id_xeq_plain, 1, &nx);
        }
    }
    return rb_call_super(1, &v);
}

VALUE nRpgSpriteX(int argc, VALUE *argv, VALUE self) { return rpgSpritePos(self, argc, argv, false); }
VALUE nRpgSpriteY(int argc, VALUE *argv, VALUE self) { return rpgSpritePos(self, argc, argv, true); }

/* One-liners every frame leans on: Game_Character#map `(@map) ? @map : $game_map`,
 * Game_Map#data `@map.data`, PokemonSystem#tilemap `MAPVIEWMODE`. */
VALUE nCharMap(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE m = rb_ivar_get(self, iv_map);
    return RTEST(m) ? m : rb_gv_get("$game_map");
}
VALUE nMapData(int argc, VALUE *, VALUE self) {
    return argc == 0 ? call0(rb_ivar_get(self, iv_map), id_data) : Qundef;
}
VALUE nTilemap(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    static ConstCache cc;
    return cachedConst(cc, rb_obj_class(self), id_MAPVIEWMODE);
}

/* Integer arithmetic as Ruby does it, Ruby's own operator for anything else. */
VALUE binop(VALUE a, char op, VALUE b) {
    if (FIXNUM_P(a) && FIXNUM_P(b)) {
        long x = FIX2LONG(a), y = FIX2LONG(b);
        switch (op) {
        case '+': return LONG2NUM(x + y);
        case '-': return LONG2NUM(x - y);
        case '*':
            if (x > -32768 && x < 32768 && y > -32768 && y < 32768)
                return LONG2NUM(x * y);
            break;
        case '/':
            if (y != 0)
                return LONG2NUM(x / y - ((x % y != 0) && ((x < 0) != (y < 0))));
            break;
        }
    }
    char name[2] = {op, 0};
    return rb_funcall(a, rb_intern(name), 1, b);
}

inline bool neq(VALUE a, VALUE b) {
    if (FIXNUM_P(a) && FIXNUM_P(b))
        return a != b;
    if (RB_TYPE_P(a, T_STRING) && RB_TYPE_P(b, T_STRING))
        return !RTEST(rb_str_equal(a, b));
    return RTEST(rb_funcall(a, rb_intern("!="), 1, b));
}

inline void set1(VALUE o, ID setter, VALUE v) { rb_funcallv(o, setter, 1, &v); }

VALUE scUpdateU(int argc, VALUE *argv, VALUE self);

/* ------------------------------------------------------------------ */
/* Day/night tint and weather (Pokemon Uranium 1.3 texts). */

inline VALUE aref1(VALUE a, VALUE i) {
    if (RB_TYPE_P(a, T_ARRAY) && FIXNUM_P(i))
        return rb_ary_entry(a, FIX2LONG(i));
    return rb_funcall(a, id_aref, 1, i);
}

/* a <op> b for '<', '>', '>=', '==' as Ruby compares them. */
inline bool cmp(VALUE a, const char *op, VALUE b) {
    if (FIXNUM_P(a) && FIXNUM_P(b)) {
        long x = FIX2LONG(a), y = FIX2LONG(b);
        switch (op[0]) {
        case '<': return x < y;
        case '>': return op[1] == '=' ? x >= y : x > y;
        case '=': return x == y;
        }
    }
    return RTEST(rb_funcall(a, rb_intern(op), 1, b));
}

inline VALUE neg(VALUE a) {
    return FIXNUM_P(a) ? LONG2NUM(-FIX2LONG(a)) : rb_funcall(a, rb_intern("-@"), 0);
}

/* pbLoadMetadata: the loaded table, or the Ruby text when it still has to load it. */
VALUE nLoadMeta(int argc, VALUE *, VALUE) {
    if (argc != 0)
        return Qundef;
    VALUE pt = rb_gv_get("$PokemonTemp");
    if (!RTEST(pt))
        return Qundef;
    VALUE m = call0(pt, rb_intern("pokemonMetadata"));
    return RTEST(m) ? m : Qundef;
}

/* pbGetMetadata(mapid, type): `meta=pbLoadMetadata; return meta[mapid][type] if meta[mapid]; nil` */
VALUE nGetMeta(int argc, VALUE *argv, VALUE self) {
    if (argc != 2)
        return Qundef;
    VALUE meta = rb_funcall(self, rb_intern("pbLoadMetadata"), 0);
    if (RTEST(aref1(meta, argv[0])))
        return aref1(aref1(meta, argv[0]), argv[1]);
    return Qnil;
}

/* PBDayNight.getTone: the cached tone while it is fresh; Ruby recomputes it every 30 s. */
VALUE nGetToneU(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE ct = rb_ivar_get(self, rb_intern("@cachedTone"));
    if (!RTEST(ct))
        return Qundef;
    if (!RTEST(rb_const_get(self, rb_intern("ENABLESHADING"))))
        return ct;
    VALUE last = rb_ivar_get(self, rb_intern("@dayNightToneLastUpdate"));
    if (!RTEST(last))
        return Qundef;
    VALUE fc = call0(g_graphics, rb_intern("frame_count"));
    VALUE fr = call0(g_graphics, rb_intern("frame_rate"));
    if (!FIXNUM_P(fc) || !FIXNUM_P(last) || !FIXNUM_P(fr))
        return Qundef;
    if (FIX2LONG(fc) - FIX2LONG(last) >= FIX2LONG(fr) * 30)
        return Qundef;
    return ct;
}

inline VALUE fdiv175(VALUE a) {
    return RB_FLOAT_TYPE_P(a) ? DBL2NUM(RFLOAT_VALUE(a) / 1.75) : rb_funcall(a, rb_intern("/"), 1, DBL2NUM(1.75));
}

/* pbDayNightTint(object), Uranium text (LESSDARKMAPS dims the tone by 1.75). */
VALUE nTintU(int argc, VALUE *argv, VALUE self) {
    if (argc != 1)
        return Qundef;
    VALUE obj = argv[0];
    if (!RTEST(rb_obj_is_kind_of(rb_gv_get("$scene"), rb_const_get(rb_cObject, rb_intern("Scene_Map")))))
        return Qnil;
    bool outdoor = false;
    VALUE gm = Qnil;
    if (RTEST(rb_const_get(rb_cObject, rb_intern("ENABLESHADING")))) {
        gm = rb_gv_get("$game_map");
        if (RTEST(gm)) {
            VALUE a[2] = {call0(gm, rb_intern("map_id")), rb_const_get(rb_cObject, rb_intern("MetadataOutdoor"))};
            outdoor = RTEST(rb_funcallv(self, rb_intern("pbGetMetadata"), 2, a));
        }
    }
    VALUE v[4];
    if (outdoor) {
        VALUE tone = call0(rb_const_get(rb_cObject, rb_intern("PBDayNight")), rb_intern("getTone"));
        VALUE less = rb_funcall(rb_const_get(rb_cObject, rb_intern("LESSDARKMAPS")), rb_intern("include?"), 1,
                                call0(gm, rb_intern("map_id")));
        VALUE t = call0(obj, id_tone);
        v[0] = call0(tone, rb_intern("red"));
        v[1] = call0(tone, rb_intern("green"));
        v[2] = call0(tone, rb_intern("blue"));
        v[3] = call0(tone, rb_intern("gray"));
        if (RTEST(less))
            for (VALUE &x : v)
                x = fdiv175(x);
        return rb_funcallv(t, id_set, 4, v);
    }
    VALUE t = call0(obj, id_tone);
    v[0] = v[1] = v[2] = v[3] = INT2FIX(0);
    return rb_funcallv(t, id_set, 4, v);
}

/* RPG::Weather#update, Uranium text. */
/* Essentials' CustomTilemap (the XP tilemap made of sprites) runs addTile for every priority tile
 * on screen each time the map scrolls: about a third of the script time while walking in Uranium.
 * Same steps, same calls, in C. Uranium 1.3 and Insurgence 1.2.7 (equal texts up to the order of
 * the two priority tests, which only read a Table). */
ID iv_ct_visible, iv_ct_tone, iv_ct_color, iv_ct_viewport, iv_ct_priorities, iv_ct_diffsizes;
ID iv_ct_tileset, iv_ct_tileSrcWidth, iv_ct_tileSrcHeight, iv_ct_tile_id, iv_ct_tile_set;
ID id_getRegularTile, id_getAutotile, id_tone_set, id_color_set, id_neq;
ID id_CustomTilemapSprite;


/* Are this tile sprite's visible= and z= the engine's (not a game's override)? Per class. */
bool ctEngineSetters(VALUE sprite) {
    static VALUE klass = Qnil;
    static bool plain = false;
    VALUE k = rb_obj_class(sprite);
    if (k != klass) {
        if (NIL_P(g_spriteClass))
            g_spriteClass = rb_path2class("Sprite");
        plain = engineSpriteMethod(k, id_visible_set) && engineSpriteMethod(k, id_z_set);
        if (NIL_P(klass))
            rb_gc_register_address(&klass);
        klass = k;
    }
    return plain;
}

VALUE ctAddTile(int argc, VALUE *argv, VALUE self) {
    if (argc != 5)
        return Qundef;
    VALUE tiles = argv[0], count = argv[1], xpos = argv[2], ypos = argv[3], id = argv[4];
    if (!RB_TYPE_P(tiles, T_ARRAY) || !FIXNUM_P(count) || FIX2LONG(count) < 0 || !FIXNUM_P(id) ||
        !FIXNUM_P(ypos))
        return Qundef;
    const long c = FIX2LONG(count);
    const bool regular = FIX2LONG(id) >= 384;
    const VALUE kind = INT2FIX(regular ? 0 : 1);
    VALUE sprite;
    const bool reused = c < RARRAY_LEN(tiles);
    if (!reused) {
        VALUE vp = rb_attr_get(self, iv_ct_viewport);
        sprite = rb_class_new_instance(1, &vp, rb_const_get(rb_cObject, id_CustomTilemapSprite));
        rb_ary_push(tiles, sprite);
        rb_ary_push(tiles, kind);
    } else {
        sprite = rb_ary_entry(tiles, c);
        rb_ary_store(tiles, c + 1, kind);
    }
    /* visible= and z= rarely change while the map scrolls: skip the call when the engine's own
     * setter would store what the sprite already has. */
    Sprite *eng = nullptr;
    if (reused && ctEngineSetters(sprite) && rb_typeddata_is_kind_of(sprite, &SpriteType)) {
        eng = static_cast<Sprite *>(RTYPEDDATA_DATA(sprite));
        if (eng && eng->isDisposed())
            eng = nullptr;
    }
    const VALUE vis = rb_attr_get(self, iv_ct_visible);
    if (!eng || eng->getVisible() != (bool)RTEST(vis))
        set1(sprite, id_visible_set, vis);
    set1(sprite, id_x_set, xpos);
    set1(sprite, id_y_set, ypos);
    /* A sprite already in @tiles keeps the tilemap's tone and color: CustomTilemap#update sets
     * them on every sprite in @tiles whenever they change. When it also shows this same regular
     * tile of this same tileset, its bitmap and src_rect are already right (the map scrolled:
     * only the position moves). Autotiles animate and always take the game's path. */
    const VALUE ts = rb_attr_get(self, iv_ct_tileset);
    const bool same = reused && regular && !RTEST(rb_attr_get(self, iv_ct_diffsizes)) &&
                      rb_attr_get(sprite, iv_ct_tile_id) == id && rb_attr_get(sprite, iv_ct_tile_set) == ts;
    if (!reused) {
        set1(sprite, id_tone_set, rb_attr_get(self, iv_ct_tone));
        set1(sprite, id_color_set, rb_attr_get(self, iv_ct_color));
    }
    if (!same) {
        VALUE a[2] = {sprite, id};
        rb_funcallv(self, regular ? id_getRegularTile : id_getAutotile, 2, a);
        rb_ivar_set(sprite, iv_ct_tile_id, regular ? id : Qnil);
        rb_ivar_set(sprite, iv_ct_tile_set, regular ? ts : Qnil);
    }
    VALUE pr = rb_attr_get(self, iv_ct_priorities);
    VALUE p = tableAt(pr, id, Qnil, Qnil, 1);
    VALUE z;
    if (!RTEST(p) || (FIXNUM_P(p) ? FIX2LONG(p) == 0 : RTEST(rb_equal(p, INT2FIX(0)))))
        z = INT2FIX(0);
    else if (FIXNUM_P(p))
        z = LONG2NUM(FIX2LONG(ypos) + FIX2LONG(p) * 32 + 32);
    else
        z = rb_funcall(rb_funcall(ypos, id_plus, 1, rb_funcall(p, rb_intern("*"), 1, INT2FIX(32))), id_plus, 1,
                       INT2FIX(32));
    if (!eng || !FIXNUM_P(z) || eng->getZ() != FIX2LONG(z))
        set1(sprite, id_z_set, z);
    return LONG2NUM(c + 2);
}

/* getRegularTile when every tile has the tileset's size (the usual case): point the sprite at the
 * tileset and pick the tile with src_rect. Other sizes keep the game's method. */
VALUE ctRegularTile(int argc, VALUE *argv, VALUE self) {
    if (argc != 2 || !FIXNUM_P(argv[1]) || RTEST(rb_attr_get(self, iv_ct_diffsizes)))
        return Qundef;
    VALUE sw = rb_attr_get(self, iv_ct_tileSrcWidth), sh = rb_attr_get(self, iv_ct_tileSrcHeight);
    if (!FIXNUM_P(sw) || !FIXNUM_P(sh))
        return Qundef;
    VALUE sprite = argv[0];
    VALUE ts = rb_attr_get(self, iv_ct_tileset);
    VALUE cur = call0(sprite, id_bitmap);
    if (cur != ts && RTEST(rb_funcallv(cur, id_neq, 1, &ts)))
        set1(sprite, id_bitmap_set, ts);
    const long n = FIX2LONG(argv[1]) - 384;
    VALUE v[4] = {LONG2NUM((n & 7) * FIX2LONG(sw)), LONG2NUM((n >> 3) * FIX2LONG(sh)), sw, sh};
    return rb_funcallv(call0(sprite, id_src_rect), id_set, 4, v);
}

/* PSystem_Controls Input.update (Uranium and Insurgence share this branch): every frame marks all
 * 256 keys not yet read and re-reads the held ones. 6-9% of the script time as a Ruby loop. The
 * first call (no @keystate yet) runs the game's method. */
ID iv_keystate, iv_stateUpdated, id_updateKeyState, id_gt;
VALUE nInputUpdate(int argc, VALUE *, VALUE self) {
    if (argc)
        return Qundef;
    VALUE ks = rb_attr_get(self, iv_keystate);
    VALUE su = rb_attr_get(self, iv_stateUpdated);
    if (!RTEST(ks))
        return Qundef;
    if (!RB_TYPE_P(ks, T_ARRAY) || !RB_TYPE_P(su, T_ARRAY) || RARRAY_LEN(ks) < 256)
        return Qundef;
    for (long i = 0; i < 256; ++i) {
        rb_ary_store(su, i, Qfalse);
        VALUE k = rb_ary_entry(ks, i);
        bool held = FIXNUM_P(k) ? FIX2LONG(k) > 0 : RTEST(rb_funcall(k, id_gt, 1, INT2FIX(0)));
        if (held) {
            VALUE idx = LONG2FIX(i);
            rb_funcallv(self, id_updateKeyState, 1, &idx);
        }
    }
    return rb_range_new(INT2FIX(0), INT2FIX(256), 1);
}

VALUE wUpdateU(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE type = rb_ivar_get(self, rb_intern("@type"));
    VALUE max = rb_ivar_get(self, rb_intern("@max"));
    /* @max is a Float while the weather fades (Game_Screen eases weather_max). */
    if (!FIXNUM_P(type) || !(FIXNUM_P(max) || RB_FLOAT_TYPE_P(max)))
        return Qundef;
    long t = FIX2LONG(type);
    long n = 0; /* `for i in 1..@max` runs 1..floor(@max) */
    if (FIXNUM_P(max)) {
        n = FIX2LONG(max);
    } else {
        double d = RFLOAT_VALUE(max);
        if (!(d > -1e9 && d < 1e9))
            return Qundef;
        n = (long)floor(d);
        if (t == 5)
            return Qundef;
    }
    VALUE wt = Qnil;
    if (t != 0 && t != 5) {
        /* everything the sprite loop reads, checked before anything changes */
        VALUE types = rb_ivar_get(self, rb_intern("@weatherTypes"));
        wt = RB_TYPE_P(types, T_ARRAY) ? rb_ary_entry(types, t) : Qnil;
        if (!RB_TYPE_P(wt, T_ARRAY) || RARRAY_LEN(wt) < 4)
            return Qundef;
    } else if (t == 5) {
        if (!FIXNUM_P(rb_ivar_get(self, rb_intern("@sun"))) || !FIXNUM_P(rb_ivar_get(self, rb_intern("@sunvalue"))))
            return Qundef;
    }
    VALUE vp = rb_ivar_get(self, rb_intern("@viewport"));
    auto toneSet = [&](VALUE a, VALUE b, VALUE c, VALUE d) {
        VALUE tn = call0(vp, id_tone);
        VALUE v[4] = {a, b, c, d};
        rb_funcallv(tn, id_set, 4, v);
    };
    auto muldiv = [](VALUE a, long m, long d) { return binop(binop(a, '*', LONG2NUM(m)), '/', LONG2NUM(d)); };
    VALUE z = INT2FIX(0);
    switch (t) {
    case 0: toneSet(z, z, z, z); break;
    case 1: toneSet(muldiv(neg(max), 3, 5), muldiv(neg(max), 3, 5), muldiv(neg(max), 3, 5), INT2FIX(10)); break;
    case 2:
    case 6: toneSet(muldiv(neg(max), 6, 5), muldiv(neg(max), 6, 5), muldiv(neg(max), 6, 5), INT2FIX(20)); break;
    case 3: toneSet(muldiv(max, 2, 4), muldiv(max, 2, 4), muldiv(max, 2, 4), z); break;
    case 4: toneSet(muldiv(max, 2, 4), z, muldiv(neg(max), 2, 4), z); break;
    case 5: {
        ID ivSun = rb_intern("@sun"), ivSv = rb_intern("@sunvalue");
        long m = FIX2LONG(max);
        long sun = FIX2LONG(rb_ivar_get(self, ivSun));
        if (!(sun == m || sun == -m))
            sun = m;
        long sv = FIX2LONG(rb_ivar_get(self, ivSv));
        if (sv > m || sv < 0)
            sun = -sun;
        rb_ivar_set(self, ivSun, LONG2NUM(sun));
        VALUE nsv = binop(LONG2NUM(sv), '+', binop(LONG2NUM(sun), '/', INT2FIX(32)));
        rb_ivar_set(self, ivSv, nsv);
        toneSet(binop(nsv, '+', INT2FIX(63)), binop(nsv, '+', INT2FIX(63)),
                binop(binop(nsv, '/', INT2FIX(2)), '+', INT2FIX(31)), z);
        break;
    }
    case 7: toneSet(muldiv(max, 3, 4), muldiv(max, 3, 4), muldiv(max, 3, 4), z); break;
    case 8: toneSet(z, max, z, z); break;
    }
    ID id_rand = rb_intern("rand");
    if (t == 2) {
        VALUE rnd = rb_funcall(self, id_rand, 1, INT2FIX(300));
        if (cmp(rnd, "<", INT2FIX(2))) {
            VALUE ca[4] = {INT2FIX(255), INT2FIX(255), INT2FIX(255), INT2FIX(230)};
            VALUE col = rb_class_new_instance(4, ca, rb_const_get(rb_cObject, rb_intern("Color")));
            rb_funcall(vp, rb_intern("flash"), 2, col, binop(rnd, '*', INT2FIX(20)));
            if (cmp(rnd, "<", INT2FIX(2)))
                rb_funcall(self, rb_intern("pbSEPlay"), 2, rb_str_new_cstr("061-Thunderclap01"), INT2FIX(80));
        }
    }
    call0(vp, id_update);
    if (t == 0 || t == 5)
        return Qnil;
    call0(self, rb_intern("ensureSprites"));
    VALUE dx = rb_ary_entry(wt, 1), dy = rb_ary_entry(wt, 2), dop = rb_ary_entry(wt, 3);
    ID ivSprites = rb_intern("@sprites"), ivOx = rb_intern("@ox"), ivOy = rb_intern("@oy");
    ID id_mirror_set = rb_intern("mirror=");
    VALUE nw = call0(g_graphics, id_width), nh = call0(g_graphics, id_height);
    for (long i = 1; i <= n; ++i) {
        VALUE s = aref1(rb_ivar_get(self, ivSprites), LONG2FIX(i));
        if (NIL_P(s))
            break;
        set1(s, id_x_set, binop(call0(s, id_x), '+', dx));
        set1(s, id_y_set, binop(call0(s, id_y), '+', dy));
        set1(s, id_opacity_set, binop(call0(s, id_opacity), '+', dop));
        if (t == 3 || t == 7) {
            static const long jit[4] = {2, 0, 0, -2};
            VALUE r = rb_funcall(self, id_rand, 1, INT2FIX(4));
            VALUE j = FIXNUM_P(r) && FIX2LONG(r) >= 0 && FIX2LONG(r) < 4 ? LONG2FIX(jit[FIX2LONG(r)])
                                                                          : Qnil;
            set1(s, id_x_set, binop(call0(s, id_x), '+', j));
        }
        VALUE x = binop(call0(s, id_x), '-', rb_ivar_get(self, ivOx));
        VALUE y = binop(call0(s, id_y), '-', rb_ivar_get(self, ivOy));
        if (cmp(call0(s, id_opacity), "<", INT2FIX(64)) || cmp(x, "<", INT2FIX(-50)) ||
            cmp(x, ">", binop(nw, '+', INT2FIX(128))) || cmp(y, "<", INT2FIX(-300)) ||
            cmp(y, ">", binop(nh, '+', INT2FIX(20)))) {
            VALUE rx = rb_funcall(self, id_rand, 1, binop(nw, '+', INT2FIX(150)));
            set1(s, id_x_set, binop(binop(rx, '-', INT2FIX(50)), '+', rb_ivar_get(self, ivOx)));
            VALUE ry = rb_funcall(self, id_rand, 1, binop(nh, '+', INT2FIX(150)));
            set1(s, id_y_set, binop(binop(ry, '-', INT2FIX(200)), '+', rb_ivar_get(self, ivOy)));
            set1(s, id_opacity_set, INT2FIX(255));
            if (t == 4)
                set1(s, id_mirror_set, cmp(rb_funcall(self, id_rand, 1, INT2FIX(2)), "==", INT2FIX(0)) ? Qtrue : Qfalse);
            else
                set1(s, id_mirror_set, Qfalse);
        }
        rb_funcall(self, id_pbDayNightTint, 1, s);
    }
    return Qnil;
}

/* ------------------------------------------------------------------ */
/* The event interpreter (Essentials v16 texts: Pokemon Insurgence 1.2.7, Uranium 1.3).
 * A map with hundreds of parallel events (Insurgence's Erebus Gym: 289, each calling a common
 * event every frame) spends most of its frame in Interpreter#update's checks. The natives keep
 * the Ruby text's order and calls; what they read directly:
 * - the interpreter's own instance variables;
 * - $game_temp / $game_map / character attributes, only while essentials_natives.rb has seen
 *   that the class's method is still a plain reader (attr_reader, or `def x; return @x; end`)
 *   and the object's class is that class. Anything else goes through Ruby.
 * Every other method (commands, setup_starting_event, Graphics.update...) is called by name. */

constexpr int kMaxNatives = 160;
int g_active[kMaxNatives];         /* 1 while the slot's native is the method in place */
VALUE g_activeClass[kMaxNatives];  /* class/singleton_class the slot was installed on */

/* Slot indices populated once in essentialsNativesInit for direct C-to-C dispatch. */
int g_slot_ip_update_ins = -1, g_slot_ip_update_v16 = -1, g_slot_ip_exec = -1, g_slot_ip_skip = -1;
int g_slot_ip_111 = -1, g_slot_ip_411 = -1, g_slot_ip_117 = -1, g_slot_ip_123 = -1, g_slot_ip_209 = -1;
int g_slot_ip_end = -1, g_slot_ip_init = -1, g_slot_ip_clear = -1, g_slot_ip_setup = -1, g_slot_ip_running = -1;
int g_slot_ip_getchar = -1, g_slot_sw_aref = -1, g_slot_sw_aset = -1, g_slot_var_aref_ins = -1;
int g_slot_ss_aref = -1, g_slot_ss_aset = -1, g_slot_pbGet = -1;
int g_slot_moving = -1, g_slot_jumping = -1, g_slot_lock = -1, g_slot_check_auto = -1;
int g_slot_ev_update = -1, g_slot_ev_refresh_ins = -1, g_slot_ev_refresh_part = -1, g_slot_ev_refresh_hm7 = -1;
int g_slot_ev_check_cmds = -1, g_slot_map_refresh = -1, g_slot_map_in_range_c = -1, g_slot_map_in_range_u = -1;
int g_slot_ss_in_range_c = -1, g_slot_ss_in_range_u = -1, g_slot_reflected_c = -1, g_slot_reflected_u = -1;
int g_slot_char_upd_ins = -1, g_slot_char_upd_walk = -1, g_slot_char_upd_hm7 = -1, g_slot_char_upd_u = -1;
int g_slot_char_upd_stop = -1, g_slot_char_mtc = -1, g_slot_char_fmr = -1, g_slot_char_turn = -1;
int g_slot_char_sx = -1, g_slot_char_sy = -1, g_slot_char_sy_hm7 = -1, g_slot_char_sz = -1, g_slot_char_map = -1;
int g_slot_bush_c = -1, g_slot_bush_u = -1, g_slot_bush_map = -1, g_slot_bush_map_u = -1, g_slot_deepbush_u = -1;
int g_slot_map_data = -1, g_slot_tilemap = -1;
int g_slot_rpg_upd = -1, g_slot_sa_clear = -1, g_slot_rpg_x = -1, g_slot_rpg_y = -1;
int g_slot_sp_x = -1, g_slot_sp_y = -1, g_slot_sp_oy_u = -1, g_slot_sp_zx = -1, g_slot_sp_zy = -1;
int g_slot_sc_ins = -1, g_slot_sc_persp = -1, g_slot_sc_shadow = -1, g_slot_sc_foot = -1;
int g_slot_sc_u = -1, g_slot_sc_persp_u = -1, g_slot_sc_foot_u = -1;
int g_slot_sm_base = -1, g_slot_sm_anim = -1, g_slot_sm_foot = -1, g_slot_sm_hm7 = -1;
int g_slot_get_meta = -1, g_slot_load_meta = -1, g_slot_get_tone_ins = -1, g_slot_tint_ins = -1, g_slot_tint_u = -1;
int g_slot_ce_update = -1;

/* Exact class match: active slot installed on obj's own class (no subclass overrides). */
inline bool slotMatch(int slot, VALUE obj) {
    return slot >= 0 && g_active[slot] && !SPECIAL_CONST_P(obj) && RBASIC_CLASS(obj) == g_activeClass[slot];
}
/* Active slot installed on a superclass (for Game_Event < Game_Character etc., when subclass did not override). */
inline bool slotOn(int slot) { return slot >= 0 && g_active[slot]; }

VALUE g_ssKey = Qnil;   /* reusable 3-element scratch Array for Game_SelfSwitches lookups */
VALUE g_float1 = Qnil;  /* reusable 1.0 Float (avoids heap Float alloc on 32-bit ARM) */
bool g_hm7AlwaysFalse = false; /* true when Game_System#hm7 is HardRPGFlatMode7#hm7 */

/* 64-bit shadow map for Game_SelfSwitches @data when keys are [Fixnum mapId, Fixnum evId, 1-char String].
 * Rebuilt automatically whenever @data changes identity or size; updated in lockstep by []=. */
std::unordered_map<uint64_t, VALUE> g_ssShadow;
VALUE g_ssDataObj = Qnil;
long g_ssDataSize = -1;

static inline bool packSsKey(VALUE mapId, VALUE evId, VALUE ch, uint64_t &out) {
    if (!FIXNUM_P(mapId) || !FIXNUM_P(evId) || !RB_TYPE_P(ch, T_STRING) || RSTRING_LEN(ch) != 1)
        return false;
    long m = FIX2LONG(mapId), e = FIX2LONG(evId);
    if (m < 0 || m >= (1L << 20) || e < 0 || e >= (1L << 20))
        return false;
    out = ((uint64_t)m << 32) | ((uint64_t)e << 12) | (uint8_t)RSTRING_PTR(ch)[0];
    return true;
}

static int ssShadowBuildCb(VALUE key, VALUE val, VALUE) {
    if (RB_TYPE_P(key, T_ARRAY) && RARRAY_LEN(key) == 3) {
        uint64_t k64;
        if (packSsKey(RARRAY_AREF(key, 0), RARRAY_AREF(key, 1), RARRAY_AREF(key, 2), k64)) {
            g_ssShadow[k64] = (val == Qtrue || val == Qfalse || NIL_P(val)) ? val : Qundef;
        }
    }
    return ST_CONTINUE;
}

static inline void ssShadowEnsure(VALUE data) {
    long sz = (long)RHASH_SIZE(data);
    if (data == g_ssDataObj && sz == g_ssDataSize)
        return;
    g_ssShadow.clear();
    if (sz > 0) {
        g_ssShadow.reserve((size_t)sz * 2);
        rb_hash_foreach(data, ssShadowBuildCb, 0);
    }
    g_ssDataObj = data;
    g_ssDataSize = sz;
}

enum ReaderSlot {
    RD_TEMP_FORCING, RD_TEMP_BATTLE, RD_TEMP_SHOP, RD_TEMP_NAME, RD_TEMP_MENU, RD_TEMP_DEXNAV,
    RD_TEMP_SAVE, RD_TEMP_GAMEOVER, RD_TEMP_IN_MENU,
    RD_MAP_ID, RD_MAP_EVENTS, RD_MAP_DISPLAY_X, RD_MAP_DISPLAY_Y, RD_MAP_NEED_REFRESH, RD_MAP_PRIORITIES,
    RD_PLAYER_MRF, RD_PLAYER_X, RD_PLAYER_Y, RD_PLAYER_REAL_X, RD_PLAYER_REAL_Y, RD_PLAYER_DIR,
    RD_EVENT_MRF, RD_EV_TRIGGER, RD_EV_X, RD_EV_Y, RD_EV_REAL_X, RD_EV_REAL_Y,
    RD_EV_TILE_ID, RD_EV_CHAR_NAME, RD_EV_CHAR_HUE, RD_EV_PATTERN, RD_EV_DIR,
    RD_EV_TRANSPARENT, RD_EV_OPACITY, RD_EV_BLEND_TYPE, RD_EV_ANIM_ID,
    RD_CMD_CODE, RD_CMD_PARAMS, RD_CMD_INDENT, RD_CE_LIST,
    RD_EV_PAGES, RD_EV_ID, RD_EV_NAME, RD_PAGE_COND, RD_C_SW1_VALID, RD_C_SW2_VALID, RD_C_VAR_VALID,
    RD_C_SELF_VALID, RD_C_SW1_ID, RD_C_SW2_ID, RD_C_SELF_CH,
    RD_MR_LIST, RD_MR_REPEAT, RD_MR_SKIPPABLE, RD_MC_CODE, RD_MC_PARAMS,
    RD_SC_CHAR, RD_PS_ALWAYSDAY2, RD_GS_HM7,
    RD_COUNT
};
struct Reader {
    const char *key; /* "Class#name" */
    ID mid, ivar;
    VALUE klass;     /* Qnil: always call the method */
};
Reader g_readers[RD_COUNT] = {
    {"Game_Temp#forcing_battler"}, {"Game_Temp#battle_calling"}, {"Game_Temp#shop_calling"},
    {"Game_Temp#name_calling"}, {"Game_Temp#menu_calling"}, {"Game_Temp#dexnav_calling"},
    {"Game_Temp#save_calling"}, {"Game_Temp#gameover"}, {"Game_Temp#in_menu"},
    {"Game_Map#map_id"}, {"Game_Map#events"}, {"Game_Map#display_x"}, {"Game_Map#display_y"},
    {"Game_Map#need_refresh"}, {"Game_Map#priorities"},
    {"Game_Player#move_route_forcing"}, {"Game_Player#x"}, {"Game_Player#y"},
    {"Game_Player#real_x"}, {"Game_Player#real_y"}, {"Game_Player#direction"},
    {"Game_Event#move_route_forcing"}, {"Game_Event#trigger"}, {"Game_Event#x"}, {"Game_Event#y"},
    {"Game_Event#real_x"}, {"Game_Event#real_y"},
    {"Game_Event#tile_id"}, {"Game_Event#character_name"}, {"Game_Event#character_hue"},
    {"Game_Event#pattern"}, {"Game_Event#direction"},
    {"Game_Event#transparent"}, {"Game_Event#opacity"}, {"Game_Event#blend_type"}, {"Game_Event#animation_id"},
    {"RPG::EventCommand#code"}, {"RPG::EventCommand#parameters"}, {"RPG::EventCommand#indent"},
    {"RPG::CommonEvent#list"},
    {"RPG::Event#pages"}, {"RPG::Event#id"}, {"RPG::Event#name"}, {"RPG::Event::Page#condition"},
    {"RPG::Event::Page::Condition#switch1_valid"}, {"RPG::Event::Page::Condition#switch2_valid"},
    {"RPG::Event::Page::Condition#variable_valid"}, {"RPG::Event::Page::Condition#self_switch_valid"},
    {"RPG::Event::Page::Condition#switch1_id"}, {"RPG::Event::Page::Condition#switch2_id"},
    {"RPG::Event::Page::Condition#self_switch_ch"},
    {"RPG::MoveRoute#list"}, {"RPG::MoveRoute#repeat"}, {"RPG::MoveRoute#skippable"},
    {"RPG::MoveCommand#code"}, {"RPG::MoveCommand#parameters"},
    {"Sprite_Character#character"}, {"PokemonSystem#alwaysday2"}, {"Game_System#hm7"},
};

inline VALUE rd(VALUE obj, int slot) {
    const Reader &r = g_readers[slot];
    if (!SPECIAL_CONST_P(obj) && RBASIC_CLASS(obj) == r.klass)
        return rb_ivar_get(obj, r.ivar);
    return rb_funcallv(obj, r.mid, 0, nullptr);
}

/* HardRPGEssentialsNative.reader("Class#name", klass_or_nil): klass's method may be read as @name. */
VALUE nevReader(VALUE, VALUE key, VALUE klass) {
    const char *k = StringValueCStr(key);
    for (Reader &r : g_readers) {
        if (strcmp(r.key, k))
            continue;
        r.klass = NIL_P(klass) ? Qnil : klass;
        return Qtrue;
    }
    return Qfalse;
}

/* HardRPGEssentialsNative.readers -> ["Class#name", ...] the natives can read directly. */
VALUE nevReaders(VALUE) {
    VALUE a = rb_ary_new();
    for (Reader &r : g_readers)
        rb_ary_push(a, rb_str_new_cstr(r.key));
    return a;
}

ID iv_ip_loop_count, iv_ip_map_id, iv_ip_event_id, iv_ip_child, iv_ip_message_waiting;
ID iv_ip_move_route_waiting, iv_ip_button_var, iv_ip_wait_count, iv_ip_list, iv_ip_main, iv_ip_index;
ID iv_ip_parameters, iv_ip_branch, iv_ip_depth, iv_ip_data;
ID id_ip_update, id_ip_running, id_ip_input_button, id_ip_setup_starting, id_ip_execute_command;
ID id_ip_command_end, id_ip_command_skip, id_ip_areConnected, id_ip_values, id_ip_size, id_ip_eq;
ID id_ip_pbExecuteScript, id_ip_setup, id_ip_need_refresh_set, id_ip_aset, id_ip_Interpreter;
ID id_ip_minus, id_ip_ge, id_ip_le, id_ip_lt, id_ip_result, id_ip_delete, id_ip_new;
ID gv_game_map, gv_game_temp, gv_game_player, gv_MapFactory, gv_game_switches, gv_game_variables;
ID gv_game_self_switches, gv_data_common_events;
ID g_ipCommand[1000]; /* execute_command's `when` codes -> command_NNN */

inline VALUE gvar(ID id) { return rb_gvar_get(id); }

inline bool gt0(VALUE v) {
    return FIXNUM_P(v) ? FIX2LONG(v) > 0 : RTEST(rb_funcall(v, id_gt, 1, INT2FIX(0)));
}

/* a == b with Ruby's == for anything but immediates and Integers. */
inline bool eqv(VALUE a, VALUE b) {
    if (a == b && (SPECIAL_CONST_P(a) || FIXNUM_P(a)))
        return true;
    if (SPECIAL_CONST_P(a) && (SPECIAL_CONST_P(b) || FIXNUM_P(b)) && !RB_FLOAT_TYPE_P(a) && !RB_FLOAT_TYPE_P(b))
        return false;
    return RTEST(rb_funcall(a, id_ip_eq, 1, b));
}

/* a == b as Ruby returns it: true/false for immediates and Integers, else what == answers. */
inline VALUE eqr(VALUE a, VALUE b) {
    if ((SPECIAL_CONST_P(a) || FIXNUM_P(a)) && (SPECIAL_CONST_P(b) || FIXNUM_P(b)) &&
        !RB_FLOAT_TYPE_P(a) && !RB_FLOAT_TYPE_P(b))
        return a == b ? Qtrue : Qfalse;
    return rb_funcall(a, id_ip_eq, 1, b);
}

/* Direct C-to-C helpers used across interpreter, character, event, map, and sprite natives. */
ID iv_ip_hr_child, id_ip_get_character, id_ip_force_move_route;
bool forceMoveRouteDirect(VALUE ch, VALUE route);
bool charUpdateDirect(VALUE self);
VALUE eventRefreshDirect(VALUE self);
VALUE eventUpdateDirect(VALUE self, bool fromRuby);
VALUE nIpExecute(int argc, VALUE *, VALUE self);
VALUE nIpSkip(int argc, VALUE *, VALUE self);
VALUE nIp111(int argc, VALUE *, VALUE self);
VALUE nIp411(int argc, VALUE *, VALUE self);
VALUE nIp117(int argc, VALUE *, VALUE self);
VALUE nIp123(int argc, VALUE *, VALUE self);
VALUE nIp209(int argc, VALUE *, VALUE self);
VALUE nIpCommandEnd(int argc, VALUE *, VALUE self);
VALUE nIpGetCharacter(int argc, VALUE *argv, VALUE self);
VALUE nCheckAuto(int argc, VALUE *, VALUE self);
VALUE nIpSetup(int argc, VALUE *argv, VALUE self);
VALUE nIpRunning(int argc, VALUE *, VALUE self);
VALUE nMoving(int argc, VALUE *, VALUE self);
VALUE nJumping(int argc, VALUE *, VALUE self);
VALUE runScript(VALUE self, VALUE script);

/* Zero-alloc Game_SelfSwitches#[mapId, evId, ch] via 64-bit shadow map when our native is active. */
inline VALUE selfSwitchGetDirect(VALUE mapId, VALUE evId, VALUE ch) {
    VALUE ss = gvar(gv_game_self_switches);
    if (slotMatch(g_slot_ss_aref, ss)) {
        VALUE data = rb_ivar_get(ss, iv_ip_data);
        if (RB_TYPE_P(data, T_HASH) && RBASIC_CLASS(data) == rb_cHash) {
            uint64_t k64;
            if (packSsKey(mapId, evId, ch, k64)) {
                ssShadowEnsure(data);
                auto it = g_ssShadow.find(k64);
                if (it == g_ssShadow.end())
                    return Qfalse;
                if (it->second != Qundef)
                    return it->second == Qtrue ? Qtrue : Qfalse;
            }
            rb_ary_store(g_ssKey, 0, mapId);
            rb_ary_store(g_ssKey, 1, evId);
            rb_ary_store(g_ssKey, 2, ch);
            VALUE v = rb_hash_lookup2(data, g_ssKey, Qnil);
            if (SPECIAL_CONST_P(v))
                return v == Qtrue ? Qtrue : Qfalse;
            return RTEST(rb_funcall(v, id_ip_eq, 1, Qtrue)) ? Qtrue : Qfalse;
        }
    }
    VALUE key = rb_ary_new_from_args(3, mapId, evId, ch);
    return rb_funcallv(ss, id_aref, 1, &key);
}

/* Zero-alloc when unchanged: Game_SelfSwitches#[mapId, evId, ch] = val. */
/* Direct Game_SelfSwitches#[key] = val. Returns false when the switch already held the exact
 * same boolean value (no change, zero allocation). */
inline bool selfSwitchSetDirect(VALUE mapId, VALUE evId, VALUE ch, VALUE val) {
    VALUE ss = gvar(gv_game_self_switches);
    if (slotMatch(g_slot_ss_aset, ss)) {
        VALUE data = rb_ivar_get(ss, iv_ip_data);
        if (RB_TYPE_P(data, T_HASH) && RBASIC_CLASS(data) == rb_cHash) {
            uint64_t k64;
            bool packed = packSsKey(mapId, evId, ch, k64);
            if (packed) {
                ssShadowEnsure(data);
                auto it = g_ssShadow.find(k64);
                if (it != g_ssShadow.end() && it->second != Qundef && it->second == val)
                    return false; /* already present with exact same value: zero alloc */
            }
            rb_ary_store(g_ssKey, 0, mapId);
            rb_ary_store(g_ssKey, 1, evId);
            rb_ary_store(g_ssKey, 2, ch);
            VALUE cur = rb_hash_lookup2(data, g_ssKey, Qundef);
            if (cur != Qundef && cur == val) {
                if (packed)
                    g_ssShadow[k64] = (val == Qtrue || val == Qfalse || NIL_P(val)) ? val : Qundef;
                return false;
            }
            VALUE key = rb_ary_new_from_args(3, mapId, evId, ch);
            rb_hash_aset(data, key, val);
            if (packed) {
                g_ssShadow[k64] = (val == Qtrue || val == Qfalse || NIL_P(val)) ? val : Qundef;
                g_ssDataSize = (long)RHASH_SIZE(data);
            } else {
                g_ssDataSize = -1;
            }
            return true;
        }
    }
    VALUE key = rb_ary_new_from_args(3, mapId, evId, ch);
    VALUE args[2] = {key, val};
    rb_funcallv(ss, id_ip_aset, 2, args);
    return true;
}

/* Direct Game_Switches#[id] = val when Game_Switches#[]= is our native. */
inline void switchesSetDirect(long id, VALUE val) {
    VALUE sw = gvar(gv_game_switches);
    if (slotMatch(g_slot_sw_aset, sw) && id <= 5000) {
        VALUE data = rb_ivar_get(sw, iv_ip_data);
        if (RB_TYPE_P(data, T_ARRAY) && RBASIC_CLASS(data) == rb_cArray) {
            rb_ary_store(data, id, val);
            return;
        }
    }
    VALUE args[2] = {LONG2FIX(id), val};
    rb_funcallv(sw, id_ip_aset, 2, args);
}

/* Direct Game_Switches#[id] when Game_Switches#[] is our native. */
inline VALUE switchesGetDirect(VALUE id) {
    VALUE sw = gvar(gv_game_switches);
    if (slotMatch(g_slot_sw_aref, sw) && FIXNUM_P(id)) {
        long n = FIX2LONG(id);
        if (n <= 5000) {
            VALUE data = rb_ivar_get(sw, iv_ip_data);
            if (RB_TYPE_P(data, T_ARRAY) && RBASIC_CLASS(data) == rb_cArray) {
                VALUE v = rb_ary_entry(data, n);
                return NIL_P(v) ? Qfalse : v;
            }
        } else {
            return Qfalse;
        }
    }
    return rb_funcallv(sw, id_aref, 1, &id);
}

/* Fast pure-C evaluator for trivial Conditional Branch (command_111 type 12) script strings
 * that only read game variables/player/event coordinates. Parsed once per unique script string;
 * returns Qundef on any unrecognized syntax, override, or non-plain type so runScript runs it. */
struct FastExpr {
    enum Kind : uint8_t {
        NONE = 0,
        PBGET_EVID,        /* pbGet(varId)[get_character(0).id] */
        PBGET_EVID_EQ,     /* pbGet(varId)[get_character(0).id] == rhs */
        PLAYER_COORD_EQ,   /* $game_player.(x|y) == get_character(0).(x|y) [+|- off] */
    } kind = NONE;
    long varId = 0;
    long rhs = 0;
    bool isY = false;
};
std::vector<std::pair<std::string, FastExpr> > g_fastExprCache;

static const char *skipSp(const char *p, const char *e) {
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
        ++p;
    return p;
}
static bool matchLit(const char *&p, const char *e, const char *lit) {
    size_t n = strlen(lit);
    if ((size_t)(e - p) < n || memcmp(p, lit, n) != 0)
        return false;
    p += n;
    return true;
}
static bool parseLong(const char *&p, const char *e, long &out) {
    if (p >= e || *p < '0' || *p > '9')
        return false;
    long v = 0;
    while (p < e && *p >= '0' && *p <= '9') {
        if (v > 100000000L)
            return false;
        v = v * 10 + (*p++ - '0');
    }
    out = v;
    return true;
}

static FastExpr parseFastExpr(const char *s, size_t len) {
    FastExpr fx;
    const char *p = s, *e = s + len;
    p = skipSp(p, e);
    /* Pattern 1: pbGet(N)[get_character(0).id]  [== K] */
    const char *q = p;
    if (matchLit(q, e, "pbGet(")) {
        long varId = 0;
        q = skipSp(q, e);
        if (parseLong(q, e, varId)) {
            q = skipSp(q, e);
            if (matchLit(q, e, ")[get_character(0).id]")) {
                q = skipSp(q, e);
                if (q == e) {
                    fx.kind = FastExpr::PBGET_EVID;
                    fx.varId = varId;
                    return fx;
                }
                if (matchLit(q, e, "==")) {
                    q = skipSp(q, e);
                    long rhs = 0;
                    if (parseLong(q, e, rhs)) {
                        q = skipSp(q, e);
                        if (q == e) {
                            fx.kind = FastExpr::PBGET_EVID_EQ;
                            fx.varId = varId;
                            fx.rhs = rhs;
                            return fx;
                        }
                    }
                }
            }
        }
    }
    /* Pattern 2: $game_player.(x|y) == get_character(0).(x|y) [+|- K] */
    q = p;
    if (matchLit(q, e, "$game_player.")) {
        if (q < e && (*q == 'x' || *q == 'y')) {
            bool isY = (*q++ == 'y');
            q = skipSp(q, e);
            if (matchLit(q, e, "==")) {
                q = skipSp(q, e);
                if (matchLit(q, e, "get_character(0).")) {
                    if (q < e && *q == (isY ? 'y' : 'x')) {
                        ++q;
                        q = skipSp(q, e);
                        if (q == e) {
                            fx.kind = FastExpr::PLAYER_COORD_EQ;
                            fx.isY = isY;
                            fx.rhs = 0;
                            return fx;
                        }
                        if (*q == '+' || *q == '-') {
                            bool negOff = (*q++ == '-');
                            q = skipSp(q, e);
                            long k = 0;
                            if (parseLong(q, e, k)) {
                                q = skipSp(q, e);
                                if (q == e) {
                                    fx.kind = FastExpr::PLAYER_COORD_EQ;
                                    fx.isY = isY;
                                    fx.rhs = negOff ? -k : k;
                                    return fx;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return fx;
}

static VALUE evalFastScript(VALUE self, VALUE script) {
    if (!RB_TYPE_P(script, T_STRING) || RSTRING_LEN(script) > 96)
        return Qundef;
    const char *ptr = RSTRING_PTR(script);
    size_t len = (size_t)RSTRING_LEN(script);
    const FastExpr *found = nullptr;
    for (size_t i = 0; i < g_fastExprCache.size(); ++i) {
        if (g_fastExprCache[i].first.size() == len &&
            memcmp(g_fastExprCache[i].first.data(), ptr, len) == 0) {
            found = &g_fastExprCache[i].second;
            break;
        }
    }
    if (!found) {
        if (g_fastExprCache.size() >= 256)
            return Qundef;
        g_fastExprCache.emplace_back(std::string(ptr, len), parseFastExpr(ptr, len));
        found = &g_fastExprCache.back().second;
    }
    if (found->kind == FastExpr::NONE)
        return Qundef;
    if (!slotOn(g_slot_ip_getchar))
        return Qundef;
    VALUE evId = rb_ivar_get(self, iv_ip_event_id);
    VALUE events = rd(gvar(gv_game_map), RD_MAP_EVENTS);
    if (!RB_TYPE_P(events, T_HASH) || RBASIC_CLASS(events) != rb_cHash)
        return Qundef;
    VALUE ev = rb_hash_lookup2(events, evId, Qnil);
    if (NIL_P(ev) || SPECIAL_CONST_P(ev))
        return Qundef;

    if (found->kind == FastExpr::PBGET_EVID || found->kind == FastExpr::PBGET_EVID_EQ) {
        if (!slotOn(g_slot_pbGet) || !slotOn(g_slot_var_aref_ins))
            return Qundef;
        VALUE gv = gvar(gv_game_variables);
        if (!slotMatch(g_slot_var_aref_ins, gv) || found->varId > 5000)
            return Qundef;
        VALUE gvData = rb_ivar_get(gv, iv_ip_data);
        if (!RB_TYPE_P(gvData, T_ARRAY) || RBASIC_CLASS(gvData) != rb_cArray)
            return Qundef;
        if (RBASIC_CLASS(ev) != g_readers[RD_EV_TRIGGER].klass)
            return Qundef;
        VALUE realEv = rb_ivar_get(ev, iv_event);
        VALUE cid = rd(realEv, RD_EV_ID);
        if (!FIXNUM_P(cid))
            return Qundef;
        long idx = FIX2LONG(cid);
        VALUE arr = rb_ary_entry(gvData, found->varId);
        VALUE elem = Qnil;
        if (NIL_P(arr)) {
            /* Game_Variables#[] returns 0; Ruby Fixnum 0[idx] is 0 for any non-negative idx. */
            elem = INT2FIX(0);
        } else if (RB_TYPE_P(arr, T_ARRAY) && RBASIC_CLASS(arr) == rb_cArray) {
            elem = rb_ary_entry(arr, idx);
        } else if (FIXNUM_P(arr)) {
            long bits = FIX2LONG(arr);
            elem = (idx >= 0 && idx < 31) ? INT2FIX((bits >> idx) & 1) : INT2FIX(bits < 0 ? 1 : 0);
        } else {
            return Qundef;
        }
        if (found->kind == FastExpr::PBGET_EVID)
            return elem;
        if (FIXNUM_P(elem))
            return FIX2LONG(elem) == found->rhs ? Qtrue : Qfalse;
        if (NIL_P(elem) || elem == Qtrue || elem == Qfalse)
            return Qfalse;
        return Qundef;
    }

    if (found->kind == FastExpr::PLAYER_COORD_EQ) {
        VALUE gp = gvar(gv_game_player);
        int pSlot = found->isY ? RD_PLAYER_Y : RD_PLAYER_X;
        int eSlot = found->isY ? RD_EV_Y : RD_EV_X;
        if (SPECIAL_CONST_P(gp) || RBASIC_CLASS(gp) != g_readers[pSlot].klass ||
            RBASIC_CLASS(ev) != g_readers[eSlot].klass)
            return Qundef;
        VALUE pv = rb_ivar_get(gp, g_readers[pSlot].ivar);
        VALUE evv = rb_ivar_get(ev, g_readers[eSlot].ivar);
        if (!FIXNUM_P(pv) || !FIXNUM_P(evv))
            return Qundef;
        return (FIX2LONG(pv) == FIX2LONG(evv) + found->rhs) ? Qtrue : Qfalse;
    }
    return Qundef;
}

/* The loop of Interpreter#update (everything up to its `@index += 1`). `dexnav`: Insurgence's
 * text, which also stops for $game_temp.dexnav_calling.
 * Direct C-to-C fast path when Interpreter's command methods are our natives: keeps @index in a
 * local variable, skips no-op/comment/continuation codes inline, reuses one child Interpreter
 * per parent across frames, and runs child frames directly without a second rb_rescue2. */
struct UpdateArgs {
    VALUE self;
    bool dexnav;
};

static inline bool ipCanFastDispatch(VALUE self, bool dexnav) {
    int updSlot = dexnav ? g_slot_ip_update_ins : g_slot_ip_update_v16;
    return slotMatch(updSlot, self) && slotOn(g_slot_ip_exec) && slotOn(g_slot_ip_skip) &&
           slotOn(g_slot_ip_111) && slotOn(g_slot_ip_411) && slotOn(g_slot_ip_117) &&
           slotOn(g_slot_ip_123) && slotOn(g_slot_ip_209) && slotOn(g_slot_ip_running) &&
           slotOn(g_slot_ip_getchar);
}

/* Inline branch skip: advance idx to the last command before the next one at `indent`. */
static inline long ipSkipInline(VALUE list, long idx, long listLen, VALUE indent) {
    while (idx + 1 < listLen) {
        VALUE next = RARRAY_AREF(list, idx + 1);
        if (eqv(rd(next, RD_CMD_INDENT), indent))
            return idx;
        ++idx;
    }
    return idx;
}

/* Check $game_temp blocking flags once; returns true if execution must pause this frame. */
static inline bool ipTempBlocked(VALUE gt, bool dexnav) {
    if (!NIL_P(rd(gt, RD_TEMP_FORCING)))
        return true;
    return RTEST(rd(gt, RD_TEMP_BATTLE)) || RTEST(rd(gt, RD_TEMP_SHOP)) || RTEST(rd(gt, RD_TEMP_NAME)) ||
           RTEST(rd(gt, RD_TEMP_MENU)) || (dexnav && RTEST(rd(gt, RD_TEMP_DEXNAV))) ||
           RTEST(rd(gt, RD_TEMP_SAVE)) || RTEST(rd(gt, RD_TEMP_GAMEOVER));
}

VALUE ipUpdateLoopDirect(VALUE self, bool dexnav) {
    if (!ipCanFastDispatch(self, dexnav)) {
        /* Generic fallback preserving every method call by name. */
        rb_ivar_set(self, iv_ip_loop_count, INT2FIX(0));
        for (;;) {
            VALUE lc = binop(rb_ivar_get(self, iv_ip_loop_count), '+', INT2FIX(1));
            rb_ivar_set(self, iv_ip_loop_count, lc);
            if (cmp(lc, ">", INT2FIX(100))) {
                rb_funcallv(g_graphics, id_update, 0, nullptr);
                rb_ivar_set(self, iv_ip_loop_count, INT2FIX(0));
            }
            VALUE gm = gvar(gv_game_map);
            VALUE mapId = rd(gm, RD_MAP_ID);
            VALUE myMap = rb_ivar_get(self, iv_ip_map_id);
            if (neq(mapId, myMap)) {
                VALUE mf = gvar(gv_MapFactory);
                VALUE args[2] = {rd(gm, RD_MAP_ID), myMap};
                if (!RTEST(mf) || !RTEST(rb_funcallv(mf, id_ip_areConnected, 2, args)))
                    rb_ivar_set(self, iv_ip_event_id, INT2FIX(0));
            }
            if (!NIL_P(rb_ivar_get(self, iv_ip_child))) {
                rb_funcallv(rb_ivar_get(self, iv_ip_child), id_ip_update, 0, nullptr);
                if (!RTEST(rb_funcallv(rb_ivar_get(self, iv_ip_child), id_ip_running, 0, nullptr)))
                    rb_ivar_set(self, iv_ip_child, Qnil);
                if (!NIL_P(rb_ivar_get(self, iv_ip_child)))
                    return Qnil;
            }
            if (RTEST(rb_ivar_get(self, iv_ip_message_waiting)))
                return Qnil;
            if (RTEST(rb_ivar_get(self, iv_ip_move_route_waiting))) {
                if (RTEST(rd(gvar(gv_game_player), RD_PLAYER_MRF)))
                    return Qnil;
                VALUE values = rb_funcallv(rd(gvar(gv_game_map), RD_MAP_EVENTS), id_ip_values, 0, nullptr);
                if (!RB_TYPE_P(values, T_ARRAY))
                    values = rb_funcall(values, rb_intern("to_a"), 0);
                for (long i = 0; i < RARRAY_LEN(values); ++i)
                    if (RTEST(rd(RARRAY_AREF(values, i), RD_EVENT_MRF)))
                        return Qnil;
                rb_ivar_set(self, iv_ip_move_route_waiting, Qfalse);
            }
            if (gt0(rb_ivar_get(self, iv_ip_button_var))) {
                rb_funcallv(self, id_ip_input_button, 0, nullptr);
                return Qnil;
            }
            VALUE wc = rb_ivar_get(self, iv_ip_wait_count);
            if (gt0(wc)) {
                rb_ivar_set(self, iv_ip_wait_count, binop(wc, '-', INT2FIX(1)));
                return Qnil;
            }
            if (ipTempBlocked(gvar(gv_game_temp), dexnav))
                return Qnil;
            if (NIL_P(rb_ivar_get(self, iv_ip_list))) {
                if (RTEST(rb_ivar_get(self, iv_ip_main)))
                    rb_funcallv(self, id_ip_setup_starting, 0, nullptr);
                if (NIL_P(rb_ivar_get(self, iv_ip_list)))
                    return Qnil;
            }
            if (rb_funcallv(self, id_ip_execute_command, 0, nullptr) == Qfalse)
                return Qnil;
            rb_ivar_set(self, iv_ip_index, binop(rb_ivar_get(self, iv_ip_index), '+', INT2FIX(1)));
        }
    }

    long loopCount = 0;
    bool dirtyState = true; /* re-check map_id / wait / game_temp / list / index */
    VALUE gm = Qnil, gt = Qnil, list = Qnil, branch = Qnil;
    long idx = 0, listLen = 0;
    bool isMain = RTEST(rb_ivar_get(self, iv_ip_main));

    /* Small C stack cache for branch results at indents 0..15; flushed to @branch before any Ruby call. */
    VALUE brVal[16];
    uint16_t brMask = 0;
    auto flushBranch = [&]() {
        if (!brMask)
            return;
        if (!RB_TYPE_P(branch, T_HASH) || RBASIC_CLASS(branch) != rb_cHash)
            branch = rb_ivar_get(self, iv_ip_branch);
        for (int b = 0; b < 16; ++b) {
            if (brMask & (1u << b)) {
                if (brVal[b] == Qundef)
                    rb_hash_delete(branch, INT2FIX(b));
                else
                    rb_hash_aset(branch, INT2FIX(b), brVal[b]);
            }
        }
        brMask = 0;
    };

    for (;;) {
        if (++loopCount > 100) {
            rb_ivar_set(self, iv_ip_index, LONG2FIX(idx));
            rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
            flushBranch();
            rb_funcallv(g_graphics, id_update, 0, nullptr);
            loopCount = 0;
            dirtyState = true;
        }
        if (dirtyState) {
            gm = gvar(gv_game_map);
            VALUE mapId = rd(gm, RD_MAP_ID);
            VALUE myMap = rb_ivar_get(self, iv_ip_map_id);
            if (neq(mapId, myMap)) {
                VALUE mf = gvar(gv_MapFactory);
                VALUE args[2] = {rd(gm, RD_MAP_ID), myMap};
                if (!RTEST(mf) || !RTEST(rb_funcallv(mf, id_ip_areConnected, 2, args)))
                    rb_ivar_set(self, iv_ip_event_id, INT2FIX(0));
            }
            VALUE child = rb_ivar_get(self, iv_ip_child);
            if (!NIL_P(child)) {
                if (ipCanFastDispatch(child, dexnav))
                    ipUpdateLoopDirect(child, dexnav);
                else
                    rb_funcallv(child, id_ip_update, 0, nullptr);
                if (NIL_P(rb_ivar_get(child, iv_ip_list)))
                    rb_ivar_set(self, iv_ip_child, Qnil);
                else {
                    rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                    return Qnil;
                }
            }
            if (RTEST(rb_ivar_get(self, iv_ip_message_waiting))) {
                rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                return Qnil;
            }
            if (RTEST(rb_ivar_get(self, iv_ip_move_route_waiting))) {
                if (RTEST(rd(gvar(gv_game_player), RD_PLAYER_MRF))) {
                    rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                    return Qnil;
                }
                VALUE evHash = rd(gvar(gv_game_map), RD_MAP_EVENTS);
                if (RB_TYPE_P(evHash, T_HASH) && RBASIC_CLASS(evHash) == rb_cHash) {
                    bool waiting = false;
                    struct CheckMrf {
                        bool *waiting;
                        static int cb(VALUE, VALUE v, VALUE arg) {
                            CheckMrf *st = reinterpret_cast<CheckMrf *>(arg);
                            if (RTEST(rd(v, RD_EVENT_MRF))) {
                                *st->waiting = true;
                                return ST_STOP;
                            }
                            return ST_CONTINUE;
                        }
                    } st{&waiting};
                    rb_hash_foreach(evHash, CheckMrf::cb, reinterpret_cast<VALUE>(&st));
                    if (waiting) {
                        rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                        return Qnil;
                    }
                } else {
                    VALUE values = rb_funcallv(evHash, id_ip_values, 0, nullptr);
                    if (!RB_TYPE_P(values, T_ARRAY))
                        values = rb_funcall(values, rb_intern("to_a"), 0);
                    for (long i = 0; i < RARRAY_LEN(values); ++i)
                        if (RTEST(rd(RARRAY_AREF(values, i), RD_EVENT_MRF))) {
                            rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                            return Qnil;
                        }
                }
                rb_ivar_set(self, iv_ip_move_route_waiting, Qfalse);
            }
            if (gt0(rb_ivar_get(self, iv_ip_button_var))) {
                rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                rb_funcallv(self, id_ip_input_button, 0, nullptr);
                return Qnil;
            }
            VALUE wc = rb_ivar_get(self, iv_ip_wait_count);
            if (gt0(wc)) {
                rb_ivar_set(self, iv_ip_wait_count, binop(wc, '-', INT2FIX(1)));
                rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                return Qnil;
            }
            gt = gvar(gv_game_temp);
            if (ipTempBlocked(gt, dexnav)) {
                rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                return Qnil;
            }
            list = rb_ivar_get(self, iv_ip_list);
            if (NIL_P(list)) {
                if (isMain) {
                    rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                    rb_funcallv(self, id_ip_setup_starting, 0, nullptr);
                    list = rb_ivar_get(self, iv_ip_list);
                }
                if (NIL_P(list)) {
                    rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                    return Qnil;
                }
            }
            if (!RB_TYPE_P(list, T_ARRAY)) {
                rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                if (rb_funcallv(self, id_ip_execute_command, 0, nullptr) == Qfalse)
                    return Qnil;
                rb_ivar_set(self, iv_ip_index, binop(rb_ivar_get(self, iv_ip_index), '+', INT2FIX(1)));
                continue;
            }
            VALUE vIdx = rb_ivar_get(self, iv_ip_index);
            if (!FIXNUM_P(vIdx)) {
                rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                if (rb_funcallv(self, id_ip_execute_command, 0, nullptr) == Qfalse)
                    return Qnil;
                rb_ivar_set(self, iv_ip_index, binop(rb_ivar_get(self, iv_ip_index), '+', INT2FIX(1)));
                continue;
            }
            idx = FIX2LONG(vIdx);
            listLen = RARRAY_LEN(list);
            branch = rb_ivar_get(self, iv_ip_branch);
            dirtyState = false;
        }

        if (idx >= listLen - 1) {
            /* command_end */
            flushBranch();
            if (!isMain && slotOn(g_slot_ip_end)) {
                rb_ivar_set(self, iv_ip_list, Qnil);
                switchesSetDirect(262, Qfalse);
                rb_ivar_set(self, iv_ip_index, LONG2FIX(idx + 1));
                rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                return Qnil;
            }
            rb_ivar_set(self, iv_ip_index, LONG2FIX(idx));
            rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
            rb_funcallv(self, id_ip_command_end, 0, nullptr);
            rb_ivar_set(self, iv_ip_index, binop(rb_ivar_get(self, iv_ip_index), '+', INT2FIX(1)));
            dirtyState = true;
            continue;
        }

        VALUE cmd = RARRAY_AREF(list, idx);
        VALUE vCode = rd(cmd, RD_CMD_CODE);
        if (!FIXNUM_P(vCode)) {
            rb_ivar_set(self, iv_ip_index, LONG2FIX(idx));
            rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
            flushBranch();
            if (rb_funcallv(self, id_ip_execute_command, 0, nullptr) == Qfalse)
                return Qnil;
            rb_ivar_set(self, iv_ip_index, binop(rb_ivar_get(self, iv_ip_index), '+', INT2FIX(1)));
            dirtyState = true;
            continue;
        }
        long code = FIX2LONG(vCode);

        /* Pure no-op / continuation / comment / branch-end codes: skip without touching ivars. */
        if (code == 0 || code == 412 || code == 509 || code == 108 || code == 408 || code == 655) {
            ++idx;
            continue;
        }

        VALUE params = rd(cmd, RD_CMD_PARAMS);

        if (code == 209 && RB_TYPE_P(params, T_ARRAY)) {
            /* Set Move Route */
            VALUE p0 = rb_ary_entry(params, 0);
            VALUE ch = Qnil;
            if (FIXNUM_P(p0)) {
                long cp = FIX2LONG(p0);
                if (cp == -1) {
                    ch = gvar(gv_game_player);
                } else {
                    VALUE events = rd(gm, RD_MAP_EVENTS);
                    if (RB_TYPE_P(events, T_HASH) && RBASIC_CLASS(events) == rb_cHash)
                        ch = rb_hash_lookup2(events, cp == 0 ? rb_ivar_get(self, iv_ip_event_id) : p0, Qnil);
                    else
                        ch = rb_funcallv(self, id_ip_get_character, 1, &p0);
                }
            } else {
                ch = rb_funcallv(self, id_ip_get_character, 1, &p0);
            }
            if (!NIL_P(ch)) {
                VALUE p1 = rb_ary_entry(params, 1);
                if (!forceMoveRouteDirect(ch, p1)) {
                    rb_ivar_set(self, iv_ip_parameters, params);
                    rb_ivar_set(self, iv_ip_index, LONG2FIX(idx));
                    rb_funcallv(ch, id_ip_force_move_route, 1, &p1);
                    dirtyState = true;
                }
            }
            ++idx;
            if (dirtyState) /* the reload at the top reads @index: it must name the next command */
                rb_ivar_set(self, iv_ip_index, LONG2FIX(idx));
            continue;
        }

        if (code == 111 && RB_TYPE_P(params, T_ARRAY) && RARRAY_LEN(params) >= 2 &&
            FIXNUM_P(RARRAY_AREF(params, 0))) {
            long type = FIX2LONG(RARRAY_AREF(params, 0));
            VALUE result = Qundef;
            if (type == 12) {
                /* A script the C evaluator can't answer runs through command_111 below, which
                 * reads and advances @index itself (the script may run events, battles, messages). */
                result = evalFastScript(self, RARRAY_AREF(params, 1));
            } else if (type == 0) {
                VALUE v = switchesGetDirect(RARRAY_AREF(params, 1));
                result = eqr(v, eqr(rb_ary_entry(params, 2), INT2FIX(0)));
            } else if (type == 1) {
                VALUE gv = gvar(gv_game_variables);
                VALUE i1 = RARRAY_AREF(params, 1);
                VALUE v1 = Qnil;
                if (slotMatch(g_slot_var_aref_ins, gv) && FIXNUM_P(i1)) {
                    long vi = FIX2LONG(i1);
                    VALUE d = rb_ivar_get(gv, iv_ip_data);
                    if (vi <= 5000 && RB_TYPE_P(d, T_ARRAY) && RBASIC_CLASS(d) == rb_cArray) {
                        VALUE e = rb_ary_entry(d, vi);
                        v1 = NIL_P(e) ? INT2FIX(0) : e;
                    } else {
                        v1 = INT2FIX(0);
                    }
                } else {
                    v1 = rb_funcallv(gv, id_aref, 1, &i1);
                }
                VALUE v2;
                if (RTEST(eqr(rb_ary_entry(params, 2), INT2FIX(0)))) {
                    v2 = rb_ary_entry(params, 3);
                } else {
                    VALUE i3 = rb_ary_entry(params, 3);
                    v2 = rb_funcallv(gvar(gv_game_variables), id_aref, 1, &i3);
                }
                VALUE op = rb_ary_entry(params, 4);
                if (FIXNUM_P(op)) {
                    long o = FIX2LONG(op);
                    result = Qfalse;
                    if (o >= 0 && o <= 5) {
                        if (FIXNUM_P(v1) && FIXNUM_P(v2)) {
                            long x = FIX2LONG(v1), y = FIX2LONG(v2);
                            bool r[] = {x == y, x >= y, x <= y, x > y, x < y, x != y};
                            result = r[o] ? Qtrue : Qfalse;
                        } else {
                            static const char *ops[] = {"==", ">=", "<=", ">", "<", "!="};
                            result = rb_funcall(v1, rb_intern(ops[o]), 1, v2);
                        }
                    }
                } else if (NIL_P(op)) {
                    result = Qfalse;
                }
            } else if (type == 2) {
                VALUE evId = rb_ivar_get(self, iv_ip_event_id);
                result = Qfalse;
                if (gt0(evId)) {
                    VALUE v = selfSwitchGetDirect(rd(gm, RD_MAP_ID), evId, RARRAY_AREF(params, 1));
                    if (RTEST(eqr(rb_ary_entry(params, 2), INT2FIX(0))))
                        result = eqr(v, Qtrue);
                    else
                        result = (SPECIAL_CONST_P(v) || FIXNUM_P(v)) ? (v != Qtrue ? Qtrue : Qfalse)
                                                                     : rb_funcall(v, id_neq, 1, Qtrue);
                }
            }
            if (result != Qundef) {
                VALUE vInd = rd(cmd, RD_CMD_INDENT);
                if (FIXNUM_P(vInd) && FIX2LONG(vInd) >= 0 && FIX2LONG(vInd) < 16 &&
                    RB_TYPE_P(branch, T_HASH) && RBASIC_CLASS(branch) == rb_cHash) {
                    long ind = FIX2LONG(vInd);
                    if (eqv(result, Qtrue)) {
                        brVal[ind] = Qundef;
                        brMask |= (uint16_t)(1u << ind);
                    } else {
                        brVal[ind] = result;
                        brMask |= (uint16_t)(1u << ind);
                        idx = ipSkipInline(list, idx, listLen, vInd);
                    }
                } else {
                    flushBranch();
                    if (RB_TYPE_P(branch, T_HASH) && RBASIC_CLASS(branch) == rb_cHash) {
                        rb_hash_aset(branch, vInd, result);
                        if (eqv(result, Qtrue))
                            rb_hash_delete(branch, vInd);
                        else
                            idx = ipSkipInline(list, idx, listLen, vInd);
                    } else {
                        rb_ivar_set(self, iv_ip_index, LONG2FIX(idx));
                        VALUE args[2] = {vInd, result};
                        rb_funcallv(branch, id_ip_aset, 2, args);
                        if (eqv(rb_funcallv(branch, id_aref, 1, &vInd), Qtrue))
                            rb_funcallv(branch, id_ip_delete, 1, &vInd);
                        else
                            idx = ipSkipInline(list, idx, listLen, vInd);
                        dirtyState = true;
                    }
                }
                ++idx;
                if (dirtyState) /* the reload at the top reads @index: it must name the next command */
                    rb_ivar_set(self, iv_ip_index, LONG2FIX(idx));
                continue;
            }
        }

        if (code == 411) {
            VALUE vInd = rd(cmd, RD_CMD_INDENT);
            VALUE got = Qnil;
            if (FIXNUM_P(vInd) && FIX2LONG(vInd) >= 0 && FIX2LONG(vInd) < 16 &&
                RB_TYPE_P(branch, T_HASH) && RBASIC_CLASS(branch) == rb_cHash) {
                long ind = FIX2LONG(vInd);
                if (brMask & (1u << ind))
                    got = (brVal[ind] == Qundef) ? Qnil : brVal[ind];
                else
                    got = rb_hash_lookup2(branch, vInd, Qnil);
                if (eqv(got, Qfalse)) {
                    brVal[ind] = Qundef;
                    brMask |= (uint16_t)(1u << ind);
                } else {
                    idx = ipSkipInline(list, idx, listLen, vInd);
                }
            } else {
                flushBranch();
                got = RB_TYPE_P(branch, T_HASH) && RBASIC_CLASS(branch) == rb_cHash
                          ? rb_hash_lookup2(branch, vInd, Qnil)
                          : rb_funcallv(branch, id_aref, 1, &vInd);
                if (eqv(got, Qfalse))
                    rb_funcallv(branch, id_ip_delete, 1, &vInd);
                else
                    idx = ipSkipInline(list, idx, listLen, vInd);
            }
            ++idx;
            continue;
        }

        if (code == 123 && RB_TYPE_P(params, T_ARRAY)) {
            VALUE evId = rb_ivar_get(self, iv_ip_event_id);
            bool changed = true;
            if (gt0(evId)) {
                changed = selfSwitchSetDirect(rd(gm, RD_MAP_ID), evId, rb_ary_entry(params, 0),
                                              eqr(rb_ary_entry(params, 1), INT2FIX(0)));
            }
            if (changed) {
                if (RBASIC_CLASS(gm) == g_readers[RD_MAP_NEED_REFRESH].klass)
                    rb_ivar_set(gm, g_readers[RD_MAP_NEED_REFRESH].ivar, Qtrue);
                else {
                    VALUE t = Qtrue;
                    rb_funcallv(gm, id_ip_need_refresh_set, 1, &t);
                }
            }
            ++idx;
            continue;
        }

        if (code == 117 && RB_TYPE_P(params, T_ARRAY) && slotOn(g_slot_ip_init) &&
            slotOn(g_slot_ip_clear) && slotOn(g_slot_ip_setup)) {
            VALUE ce = aref1(gvar(gv_data_common_events), rb_ary_entry(params, 0));
            if (!NIL_P(ce)) {
                VALUE depth = rb_ivar_get(self, iv_ip_depth);
                long nextDepth = FIXNUM_P(depth) ? FIX2LONG(depth) + 1 : 101;
                if (nextDepth <= 100) {
                    VALUE ceList = rd(ce, RD_CE_LIST);
                    /* Fast pure-C inline execution for non-waiting Common Events (e.g. Insurgence
                     * Erebus Gym's CE 55 called 289x/frame). Runs on C stack without touching child
                     * Interpreter ivars; lazily materializes child at cIdx on any non-inline command. */
                    long cIdx = 0;
                    VALUE cBrVal[16];
                    uint16_t cBrMask = 0;
                    bool inlineDone = false;
                    if (slotOn(g_slot_ip_end) && RB_TYPE_P(ceList, T_ARRAY) &&
                        RBASIC_CLASS(gm) == g_readers[RD_MAP_NEED_REFRESH].klass) {
                        long cLen = RARRAY_LEN(ceList);
                        long cLoop = 0;
                        VALUE evId = rb_ivar_get(self, iv_ip_event_id);
                        VALUE mapId = rd(gm, RD_MAP_ID);
                        VALUE events = rd(gm, RD_MAP_EVENTS);
                        bool evHashOk = RB_TYPE_P(events, T_HASH) && RBASIC_CLASS(events) == rb_cHash;
                        for (;;) {
                            if (++cLoop > 100)
                                break;
                            if (cIdx >= cLen - 1) {
                                switchesSetDirect(262, Qfalse);
                                inlineDone = true;
                                break;
                            }
                            VALUE cCmd = RARRAY_AREF(ceList, cIdx);
                            VALUE cvCode = rd(cCmd, RD_CMD_CODE);
                            if (!FIXNUM_P(cvCode))
                                break;
                            long cc = FIX2LONG(cvCode);
                            if (cc == 0 || cc == 412 || cc == 509 || cc == 108 || cc == 408 || cc == 655) {
                                ++cIdx;
                                continue;
                            }
                            VALUE cParams = rd(cCmd, RD_CMD_PARAMS);
                            if (cc == 209 && RB_TYPE_P(cParams, T_ARRAY)) {
                                VALUE p0 = rb_ary_entry(cParams, 0);
                                if (!FIXNUM_P(p0))
                                    break;
                                long cp = FIX2LONG(p0);
                                VALUE ch = Qnil;
                                if (cp == -1) {
                                    ch = gvar(gv_game_player);
                                } else if (evHashOk) {
                                    ch = rb_hash_lookup2(events, cp == 0 ? evId : p0, Qnil);
                                } else {
                                    break;
                                }
                                if (!NIL_P(ch) && !forceMoveRouteDirect(ch, rb_ary_entry(cParams, 1)))
                                    break;
                                ++cIdx;
                                continue;
                            }
                            if (cc == 111 && RB_TYPE_P(cParams, T_ARRAY) && RARRAY_LEN(cParams) >= 2 &&
                                FIXNUM_P(RARRAY_AREF(cParams, 0))) {
                                long ctype = FIX2LONG(RARRAY_AREF(cParams, 0));
                                VALUE cres = Qundef;
                                if (ctype == 12) {
                                    cres = evalFastScript(self, RARRAY_AREF(cParams, 1));
                                } else if (ctype == 0) {
                                    VALUE v = switchesGetDirect(RARRAY_AREF(cParams, 1));
                                    cres = eqr(v, eqr(rb_ary_entry(cParams, 2), INT2FIX(0)));
                                } else if (ctype == 1) {
                                    VALUE gv = gvar(gv_game_variables);
                                    VALUE i1 = RARRAY_AREF(cParams, 1);
                                    VALUE op = rb_ary_entry(cParams, 4);
                                    VALUE p2 = rb_ary_entry(cParams, 2);
                                    if (slotMatch(g_slot_var_aref_ins, gv) && FIXNUM_P(i1) &&
                                        FIXNUM_P(op) && p2 == INT2FIX(0)) {
                                        long vi = FIX2LONG(i1);
                                        VALUE d = rb_ivar_get(gv, iv_ip_data);
                                        VALUE v1 = INT2FIX(0);
                                        if (vi <= 5000 && RB_TYPE_P(d, T_ARRAY) && RBASIC_CLASS(d) == rb_cArray) {
                                            VALUE e = rb_ary_entry(d, vi);
                                            v1 = NIL_P(e) ? INT2FIX(0) : e;
                                        }
                                        VALUE v2 = rb_ary_entry(cParams, 3);
                                        long o = FIX2LONG(op);
                                        if (o >= 0 && o <= 5 && FIXNUM_P(v1) && FIXNUM_P(v2)) {
                                            long x = FIX2LONG(v1), y = FIX2LONG(v2);
                                            bool r[] = {x == y, x >= y, x <= y, x > y, x < y, x != y};
                                            cres = r[o] ? Qtrue : Qfalse;
                                        }
                                    }
                                } else if (ctype == 2) {
                                    cres = Qfalse;
                                    if (gt0(evId)) {
                                        VALUE v = selfSwitchGetDirect(mapId, evId, RARRAY_AREF(cParams, 1));
                                        if (rb_ary_entry(cParams, 2) == INT2FIX(0))
                                            cres = (v == Qtrue) ? Qtrue : Qfalse;
                                        else if (SPECIAL_CONST_P(v) || FIXNUM_P(v))
                                            cres = (v != Qtrue) ? Qtrue : Qfalse;
                                        else
                                            cres = Qundef;
                                    }
                                }
                                if (cres == Qundef)
                                    break;
                                VALUE cvInd = rd(cCmd, RD_CMD_INDENT);
                                if (!FIXNUM_P(cvInd) || FIX2LONG(cvInd) < 0 || FIX2LONG(cvInd) >= 16)
                                    break;
                                long cind = FIX2LONG(cvInd);
                                if (cres == Qtrue) {
                                    cBrVal[cind] = Qundef;
                                    cBrMask |= (uint16_t)(1u << cind);
                                } else {
                                    cBrVal[cind] = cres;
                                    cBrMask |= (uint16_t)(1u << cind);
                                    cIdx = ipSkipInline(ceList, cIdx, cLen, cvInd);
                                }
                                ++cIdx;
                                continue;
                            }
                            if (cc == 411) {
                                VALUE cvInd = rd(cCmd, RD_CMD_INDENT);
                                if (!FIXNUM_P(cvInd) || FIX2LONG(cvInd) < 0 || FIX2LONG(cvInd) >= 16)
                                    break;
                                long cind = FIX2LONG(cvInd);
                                VALUE cgot = (cBrMask & (1u << cind))
                                                 ? (cBrVal[cind] == Qundef ? Qnil : cBrVal[cind])
                                                 : Qnil;
                                if (cgot == Qfalse) {
                                    cBrVal[cind] = Qundef;
                                    cBrMask |= (uint16_t)(1u << cind);
                                } else {
                                    cIdx = ipSkipInline(ceList, cIdx, cLen, cvInd);
                                }
                                ++cIdx;
                                continue;
                            }
                            if (cc == 123 && RB_TYPE_P(cParams, T_ARRAY)) {
                                bool changed = true;
                                if (gt0(evId)) {
                                    changed = selfSwitchSetDirect(mapId, evId, rb_ary_entry(cParams, 0),
                                                                  eqr(rb_ary_entry(cParams, 1), INT2FIX(0)));
                                }
                                if (changed)
                                    rb_ivar_set(gm, g_readers[RD_MAP_NEED_REFRESH].ivar, Qtrue);
                                ++cIdx;
                                continue;
                            }
                            break;
                        }
                    }
                    if (inlineDone) {
                        ++idx;
                        if (++loopCount > 100) {
                            rb_ivar_set(self, iv_ip_index, LONG2FIX(idx));
                            rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                            flushBranch();
                            rb_funcallv(g_graphics, id_update, 0, nullptr);
                            loopCount = 0;
                            dirtyState = true;
                        }
                        continue;
                    }
                    VALUE child = rb_ivar_get(self, iv_ip_hr_child);
                    if (NIL_P(child) || SPECIAL_CONST_P(child) ||
                        RBASIC_CLASS(child) != RBASIC_CLASS(self) ||
                        !NIL_P(rb_ivar_get(child, iv_ip_list))) {
                        VALUE vDepth = LONG2FIX(nextDepth);
                        static ConstCache ccIp;
                        VALUE klass = cachedConst(ccIp, rb_cObject, id_ip_Interpreter);
                        child = rb_funcallv(klass, id_ip_new, 1, &vDepth);
                        rb_ivar_set(self, iv_ip_hr_child, child);
                    }
                    rb_ivar_set(child, iv_ip_depth, LONG2FIX(nextDepth));
                    rb_ivar_set(child, iv_ip_main, Qfalse);
                    rb_ivar_set(child, iv_ip_map_id, rd(gm, RD_MAP_ID));
                    rb_ivar_set(child, iv_ip_event_id, rb_ivar_get(self, iv_ip_event_id));
                    rb_ivar_set(child, iv_ip_message_waiting, Qfalse);
                    rb_ivar_set(child, iv_ip_move_route_waiting, Qfalse);
                    rb_ivar_set(child, iv_ip_button_var, INT2FIX(0));
                    rb_ivar_set(child, iv_ip_wait_count, INT2FIX(0));
                    rb_ivar_set(child, iv_ip_child, Qnil);
                    rb_ivar_set(child, iv_ip_list, ceList);
                    rb_ivar_set(child, iv_ip_index, LONG2FIX(cIdx));
                    VALUE cb = rb_ivar_get(child, iv_ip_branch);
                    if (RB_TYPE_P(cb, T_HASH) && RBASIC_CLASS(cb) == rb_cHash) {
                        if (RHASH_SIZE(cb) > 0)
                            rb_hash_clear(cb);
                    } else {
                        cb = rb_hash_new();
                        rb_ivar_set(child, iv_ip_branch, cb);
                    }
                    if (cBrMask) {
                        for (int b = 0; b < 16; ++b) {
                            if ((cBrMask & (1u << b)) && cBrVal[b] != Qundef)
                                rb_hash_aset(cb, INT2FIX(b), cBrVal[b]);
                        }
                    }
                    rb_ivar_set(self, iv_ip_child, child);
                    ++idx;
                    /* Execute child immediately on the same frame (matches next iteration of Interpreter#update). */
                    ipUpdateLoopDirect(child, dexnav);
                    if (NIL_P(rb_ivar_get(child, iv_ip_list))) {
                        rb_ivar_set(self, iv_ip_child, Qnil);
                        if (++loopCount > 100) {
                            rb_ivar_set(self, iv_ip_index, LONG2FIX(idx));
                            rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                            flushBranch();
                            rb_funcallv(g_graphics, id_update, 0, nullptr);
                            loopCount = 0;
                            dirtyState = true;
                        }
                        continue;
                    }
                    rb_ivar_set(self, iv_ip_index, LONG2FIX(idx));
                    rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
                    flushBranch();
                    return Qnil;
                }
            } else {
                ++idx;
                continue;
            }
        }

        /* Fallback to Ruby command method for all other commands. */
        rb_ivar_set(self, iv_ip_parameters, params);
        rb_ivar_set(self, iv_ip_index, LONG2FIX(idx));
        rb_ivar_set(self, iv_ip_loop_count, LONG2FIX(loopCount));
        flushBranch();
        VALUE res = Qtrue;
        if (code >= 0 && code < 1000 && g_ipCommand[code])
            res = rb_funcallv(self, g_ipCommand[code], 0, nullptr);
        if (res == Qfalse)
            return Qnil;
        rb_ivar_set(self, iv_ip_index, binop(rb_ivar_get(self, iv_ip_index), '+', INT2FIX(1)));
        dirtyState = true;
    }
}

VALUE ipUpdateLoop(VALUE p) {
    const UpdateArgs &a = *reinterpret_cast<UpdateArgs *>(p);
    return ipUpdateLoopDirect(a.self, a.dexnav);
}

/* `loop do` ends quietly on StopIteration and returns its result. */
VALUE ipStopIteration(VALUE, VALUE e) {
    return rb_funcallv(e, id_ip_result, 0, nullptr);
}

VALUE ipUpdate(int argc, VALUE self, bool dexnav) {
    if (argc != 0)
        return Qundef;
    UpdateArgs a{self, dexnav};
    return rb_rescue2(ipUpdateLoop, reinterpret_cast<VALUE>(&a), ipStopIteration, Qnil,
                      rb_eStopIteration, (VALUE)0);
}
VALUE nIpUpdateIns(int argc, VALUE *, VALUE self) { return ipUpdate(argc, self, true); }
VALUE nIpUpdateV16(int argc, VALUE *, VALUE self) { return ipUpdate(argc, self, false); }

/* Interpreter#execute_command: ends the list or calls the command's method by name. */
VALUE nIpExecute(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE list = rb_ivar_get(self, iv_ip_list);
    VALUE index = rb_ivar_get(self, iv_ip_index);
    if (!RB_TYPE_P(list, T_ARRAY) || !FIXNUM_P(index))
        return Qundef;
    if (FIX2LONG(index) >= RARRAY_LEN(list) - 1) {
        rb_funcallv(self, id_ip_command_end, 0, nullptr);
        return Qtrue;
    }
    VALUE cmd = rb_ary_entry(list, FIX2LONG(index));
    rb_ivar_set(self, iv_ip_parameters, rd(cmd, RD_CMD_PARAMS));
    VALUE code = rd(rb_ary_entry(rb_ivar_get(self, iv_ip_list), FIX2LONG(rb_ivar_get(self, iv_ip_index))), RD_CMD_CODE);
    if (FIXNUM_P(code)) {
        long c = FIX2LONG(code);
        if (c >= 0 && c < 1000 && g_ipCommand[c])
            return rb_funcallv(self, g_ipCommand[c], 0, nullptr);
        return Qtrue;
    }
    /* `case` compares with Integer#=== : only an Integer equal to a code matches. */
    if (RB_TYPE_P(code, T_BIGNUM) || !RB_FLOAT_TYPE_P(code))
        return Qtrue;
    double d = RFLOAT_VALUE(code);
    long c = (long)d;
    if ((double)c == d && c >= 0 && c < 1000 && g_ipCommand[c])
        return rb_funcallv(self, g_ipCommand[c], 0, nullptr);
    return Qtrue;
}

/* Interpreter#command_skip: on to the last command before the next one at this indent. */
VALUE nIpSkip(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE list = rb_ivar_get(self, iv_ip_list);
    if (!RB_TYPE_P(list, T_ARRAY) || !FIXNUM_P(rb_ivar_get(self, iv_ip_index)))
        return Qundef;
    VALUE indent = rd(rb_ary_entry(list, FIX2LONG(rb_ivar_get(self, iv_ip_index))), RD_CMD_INDENT);
    for (;;) {
        VALUE idx = rb_ivar_get(self, iv_ip_index);
        VALUE l = rb_ivar_get(self, iv_ip_list);
        VALUE next = RB_TYPE_P(l, T_ARRAY) && FIXNUM_P(idx) ? rb_ary_entry(l, FIX2LONG(idx) + 1)
                                                            : aref1(l, binop(idx, '+', INT2FIX(1)));
        if (eqv(rd(next, RD_CMD_INDENT), indent))
            return Qtrue;
        rb_ivar_set(self, iv_ip_index, binop(idx, '+', INT2FIX(1)));
    }
}

/* @branch[@list[@index].indent] = result, then true or command_skip (command_111's tail). */
VALUE ipBranch(VALUE self, VALUE result) {
    VALUE branch = rb_ivar_get(self, iv_ip_branch);
    VALUE list = rb_ivar_get(self, iv_ip_list);
    VALUE indent = rd(aref1(list, rb_ivar_get(self, iv_ip_index)), RD_CMD_INDENT);
    VALUE args[2] = {indent, result};
    if (RB_TYPE_P(branch, T_HASH) && RBASIC_CLASS(branch) == rb_cHash)
        rb_hash_aset(branch, indent, result);
    else
        rb_funcallv(branch, id_ip_aset, 2, args);
    VALUE got = RB_TYPE_P(branch, T_HASH) && RBASIC_CLASS(branch) == rb_cHash
                    ? rb_hash_aref(branch, indent) : rb_funcallv(branch, id_aref, 1, &indent);
    if (eqv(got, Qtrue)) {
        rb_funcallv(branch, id_ip_delete, 1, &indent);
        return Qtrue;
    }
    return rb_funcallv(self, id_ip_command_skip, 0, nullptr);
}


/* Interpreter set-up and tear-down (Pokemon Insurgence 1.2.7 texts). Each Call Common Event makes a
 * child interpreter (new, clear, setup, command_end): Erebus Gym does that ~290 times a frame. */
ID id_ip_clear, id_ip_altitude_set, id_ip_floating_set, id_ip_directions_set, id_ip_list, id_ip_parameters,
    id_ip_to_s, id_ip_to_i, id_ip_shl, id_ip_Hangup;

VALUE nIpInit(int argc, VALUE *argv, VALUE self) {
    if (argc > 2)
        return Qundef;
    VALUE depth = argc > 0 ? argv[0] : INT2FIX(0), main = argc > 1 ? argv[1] : Qfalse;
    if (!FIXNUM_P(depth) || FIX2LONG(depth) > 100)
        return Qundef;
    rb_ivar_set(self, iv_ip_depth, depth);
    rb_ivar_set(self, iv_ip_main, main);
    return rb_funcallv(self, id_ip_clear, 0, nullptr);
}

VALUE nIpClear(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    rb_ivar_set(self, iv_ip_map_id, INT2FIX(0));
    rb_ivar_set(self, iv_ip_event_id, INT2FIX(0));
    rb_ivar_set(self, iv_ip_message_waiting, Qfalse);
    rb_ivar_set(self, iv_ip_move_route_waiting, Qfalse);
    rb_ivar_set(self, iv_ip_button_var, INT2FIX(0));
    rb_ivar_set(self, iv_ip_wait_count, INT2FIX(0));
    rb_ivar_set(self, iv_ip_child, Qnil);
    VALUE h = rb_hash_new();
    rb_ivar_set(self, iv_ip_branch, h);
    return h;
}

VALUE nIpSetup(int argc, VALUE *argv, VALUE self) {
    if (argc < 2 || argc > 3)
        return Qundef;
    VALUE mapId = argc > 2 ? argv[2] : Qnil;
    if (slotMatch(g_slot_ip_clear, self)) {
        rb_ivar_set(self, iv_ip_message_waiting, Qfalse);
        rb_ivar_set(self, iv_ip_move_route_waiting, Qfalse);
        rb_ivar_set(self, iv_ip_button_var, INT2FIX(0));
        rb_ivar_set(self, iv_ip_wait_count, INT2FIX(0));
        rb_ivar_set(self, iv_ip_child, Qnil);
        VALUE b = rb_ivar_get(self, iv_ip_branch);
        if (RB_TYPE_P(b, T_HASH) && RBASIC_CLASS(b) == rb_cHash) {
            if (RHASH_SIZE(b) > 0)
                rb_hash_clear(b);
        } else {
            b = rb_hash_new();
            rb_ivar_set(self, iv_ip_branch, b);
        }
        rb_ivar_set(self, iv_ip_map_id, RTEST(mapId) ? mapId : rd(gvar(gv_game_map), RD_MAP_ID));
        rb_ivar_set(self, iv_ip_event_id, argv[1]);
        rb_ivar_set(self, iv_ip_list, argv[0]);
        rb_ivar_set(self, iv_ip_index, INT2FIX(0));
        return b;
    }
    rb_funcallv(self, id_ip_clear, 0, nullptr);
    rb_ivar_set(self, iv_ip_map_id, RTEST(mapId) ? mapId : rd(gvar(gv_game_map), RD_MAP_ID));
    rb_ivar_set(self, iv_ip_event_id, argv[1]);
    rb_ivar_set(self, iv_ip_list, argv[0]);
    rb_ivar_set(self, iv_ip_index, INT2FIX(0));
    VALUE b = rb_ivar_get(self, iv_ip_branch);
    if (RB_TYPE_P(b, T_HASH) && RBASIC_CLASS(b) == rb_cHash)
        return rb_hash_clear(b);
    return rb_funcallv(b, id_ip_clear, 0, nullptr);
}

/* Only the non-main branch (parallel and child interpreters): the main one runs the Ruby text. */
VALUE nIpCommandEnd(int argc, VALUE *, VALUE self) {
    if (argc != 0 || RTEST(rb_ivar_get(self, iv_ip_main)))
        return Qundef;
    rb_ivar_set(self, iv_ip_list, Qnil);
    switchesSetDirect(262, Qfalse);
    return Qfalse;
}

inline VALUE hashAref(VALUE h, VALUE k) {
    if (RB_TYPE_P(h, T_HASH) && RBASIC_CLASS(h) == rb_cHash)
        return rb_hash_aref(h, k);
    return rb_funcallv(h, id_aref, 1, &k);
}

VALUE nIpGetCharacter(int argc, VALUE *argv, VALUE self) {
    if (argc != 1 || !FIXNUM_P(argv[0]))
        return Qundef;
    long p = FIX2LONG(argv[0]);
    if (p == -1)
        return gvar(gv_game_player);
    VALUE events = rd(gvar(gv_game_map), RD_MAP_EVENTS);
    if (NIL_P(events))
        return Qnil;
    return hashAref(events, p == 0 ? rb_ivar_get(self, iv_ip_event_id) : argv[0]);
}

/* Game_SelfSwitches#[] (stock text). */
VALUE nSelfSwitchesAref(int argc, VALUE *argv, VALUE self) {
    if (argc != 1)
        return Qundef;
    VALUE data = rb_ivar_get(self, iv_ip_data);
    if (!RB_TYPE_P(data, T_HASH) || RBASIC_CLASS(data) != rb_cHash)
        return Qundef;
    VALUE k = argv[0];
    uint64_t k64;
    if (RB_TYPE_P(k, T_ARRAY) && RARRAY_LEN(k) == 3 &&
        packSsKey(RARRAY_AREF(k, 0), RARRAY_AREF(k, 1), RARRAY_AREF(k, 2), k64)) {
        ssShadowEnsure(data);
        auto it = g_ssShadow.find(k64);
        if (it == g_ssShadow.end())
            return Qfalse;
        if (it->second != Qundef)
            return it->second == Qtrue ? Qtrue : Qfalse;
    }
    VALUE v = rb_hash_aref(data, k);
    if (SPECIAL_CONST_P(v))
        return v == Qtrue ? Qtrue : Qfalse;
    return RTEST(rb_funcall(v, id_ip_eq, 1, Qtrue)) ? Qtrue : Qfalse;
}

/* ------------------------------------------------------------------ */
/* Small methods every event calls several times a frame (Essentials v16 texts, shared by Pokemon
 * Uranium 1.3 and Insurgence 1.2.7). A Ruby method costs ~1.8 us on the Vita before it does
 * anything; Erebus Gym runs these ~5000 times a frame. Every method they call is still called by
 * name, so a game's own overrides keep working. */
ID iv_c_x, iv_c_y, iv_c_real_x, iv_c_real_y, iv_c_jump_count, iv_c_locked, iv_c_trigger, iv_c_need_refresh,
    iv_c_interpreter, iv_c_event, iv_c_map_id;
ID id_c_moving, id_c_jumping, id_c_over_trigger, id_c_start, id_c_x, id_c_y, id_c_refresh, id_c_check_auto,
    id_c_running, id_c_setup, id_c_update, id_c_id, id_c_from_distance, id_c_force_move_route,
    id_c_get_character, id_c_TILEWIDTH, id_c_TILEHEIGHT, id_c_Game_Map, id_c_neq, id_c_eq, id_c_gt, id_c_le, id_c_aref;

/* obj != nil as Ruby answers it. Without a redefined != or ==, any object but nil is != nil. */
inline VALUE notNil(VALUE v) {
    if (NIL_P(v))
        return Qfalse;
    if (SPECIAL_CONST_P(v))
        return Qtrue;
    VALUE k = CLASS_OF(v);
    if (rb_method_basic_definition_p(k, id_c_neq) && rb_method_basic_definition_p(k, id_c_eq))
        return Qtrue;
    return rb_funcall(v, id_c_neq, 1, Qnil);
}

/* obj == nil as Ruby answers it. */
inline bool isNil(VALUE v) {
    if (NIL_P(v))
        return true;
    if (SPECIAL_CONST_P(v) || rb_method_basic_definition_p(CLASS_OF(v), id_c_eq))
        return false;
    return RTEST(rb_funcall(v, id_c_eq, 1, Qnil));
}

/* a != b with its Ruby value (true/false for Integers, else what != answers). */
inline VALUE neqv(VALUE a, VALUE b) {
    if (FIXNUM_P(a) && FIXNUM_P(b))
        return a != b ? Qtrue : Qfalse;
    return rb_funcall(a, id_c_neq, 1, b);
}

VALUE gameMapConst(ID name) {
    static ConstCache ccGm, ccTw, ccTh; /* a cache is for one name: the key is only scope + state */
    VALUE gm = cachedConst(ccGm, rb_cObject, id_c_Game_Map);
    if (name == id_c_TILEWIDTH)
        return cachedConst(ccTw, gm, name);
    if (name == id_c_TILEHEIGHT)
        return cachedConst(ccTh, gm, name);
    return rb_const_get(gm, name);
}

/* Game_Character#moving?:
 *   return (@real_x != @x*4*Game_Map::TILEWIDTH or @real_y != @y*4*Game_Map::TILEHEIGHT) */
VALUE nMoving(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE a = neqv(rb_ivar_get(self, iv_c_real_x),
                   binop(binop(rb_ivar_get(self, iv_c_x), '*', INT2FIX(4)), '*', gameMapConst(id_c_TILEWIDTH)));
    if (RTEST(a))
        return a;
    return neqv(rb_ivar_get(self, iv_c_real_y),
                binop(binop(rb_ivar_get(self, iv_c_y), '*', INT2FIX(4)), '*', gameMapConst(id_c_TILEHEIGHT)));
}

/* Game_Character#jumping?: return @jump_count > 0 */
VALUE nJumping(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE j = rb_ivar_get(self, iv_c_jump_count);
    if (FIXNUM_P(j))
        return FIX2LONG(j) > 0 ? Qtrue : Qfalse;
    return rb_funcall(j, id_c_gt, 1, INT2FIX(0));
}

/* Game_Character#lock?: return @locked */
VALUE nLock(int argc, VALUE *, VALUE self) {
    return argc == 0 ? rb_ivar_get(self, iv_c_locked) : Qundef;
}

/* Interpreter#running?: return @list != nil */
VALUE nIpRunning(int argc, VALUE *, VALUE self) {
    return argc == 0 ? notNil(rb_ivar_get(self, iv_ip_list)) : Qundef;
}

/* a == b as an `if` sees it. */
inline bool eqb(VALUE a, VALUE b) {
    if (FIXNUM_P(a) && FIXNUM_P(b))
        return a == b;
    return RTEST(rb_funcall(a, id_c_eq, 1, b));
}

/* Game_Event#check_event_trigger_auto:
 *   if @trigger == 2 and @x == $game_player.x and @y == $game_player.y
 *     if not jumping? and over_trigger?
 *       start
 *     end
 *   end
 *   if @trigger == 3
 *     start
 *   end */
VALUE nCheckAuto(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    if (eqb(rb_ivar_get(self, iv_c_trigger), INT2FIX(2))) {
        VALUE p = gvar(gv_game_player);
        if (eqb(rb_ivar_get(self, iv_c_x), call0(p, id_c_x)) && eqb(rb_ivar_get(self, iv_c_y), call0(p, id_c_y))) {
            if (!RTEST(call0(self, id_c_jumping)) && RTEST(call0(self, id_c_over_trigger)))
                call0(self, id_c_start);
        }
    }
    if (eqb(rb_ivar_get(self, iv_c_trigger), INT2FIX(3)))
        return call0(self, id_c_start);
    return Qnil;
}

/* Game_Event#update:
 *   last_moving=moving?
 *   super
 *   if !moving? && last_moving
 *     $game_player.pbCheckEventTriggerFromDistance([2])
 *   end
 *   if @need_refresh
 *     @need_refresh=false
 *     refresh
 *   end
 *   check_event_trigger_auto
 *   if @interpreter != nil
 *     unless @interpreter.running?
 *       @interpreter.setup(@list, @event.id, @map_id)
 *     end
 *     @interpreter.update
 *   end */
/* Fast C-to-C Game_Event#update callable both from Ruby and directly from Game_Map#update. */
VALUE eventUpdateDirect(VALUE self, bool fromRuby) {
    bool useMoving = slotOn(g_slot_moving) && !SPECIAL_CONST_P(self) &&
                     RBASIC_CLASS(self) == g_activeClass[g_slot_ev_update];
    VALUE lastMoving = useMoving ? nMoving(0, nullptr, self) : call0(self, id_c_moving);
    if (lastMoving == Qundef)
        lastMoving = call0(self, id_c_moving);
    if (!charUpdateDirect(self)) {
        if (!fromRuby)
            return Qundef; /* never rb_call_super outside Game_Event#update's Ruby frame */
        rb_call_super(0, nullptr);
    }
    VALUE curMoving = useMoving ? nMoving(0, nullptr, self) : call0(self, id_c_moving);
    if (curMoving == Qundef)
        curMoving = call0(self, id_c_moving);
    if (!RTEST(curMoving) && RTEST(lastMoving)) {
        VALUE two = rb_ary_new_from_args(1, INT2FIX(2));
        rb_funcallv(gvar(gv_game_player), id_c_from_distance, 1, &two);
    }
    if (RTEST(rb_ivar_get(self, iv_c_need_refresh))) {
        rb_ivar_set(self, iv_c_need_refresh, Qfalse);
        if (eventRefreshDirect(self) == Qundef)
            call0(self, id_c_refresh);
    }
    if (slotMatch(g_slot_check_auto, self)) {
        VALUE trig = rb_ivar_get(self, iv_c_trigger);
        if (FIXNUM_P(trig)) {
            long t = FIX2LONG(trig);
            if (t == 2 || t == 3)
                nCheckAuto(0, nullptr, self);
        } else {
            nCheckAuto(0, nullptr, self);
        }
    } else {
        call0(self, id_c_check_auto);
    }
    VALUE interp = rb_ivar_get(self, iv_c_interpreter);
    if (!NIL_P(interp) && RTEST(notNil(interp))) {
        bool ipIns = slotMatch(g_slot_ip_update_ins, interp);
        bool ipV16 = !ipIns && slotMatch(g_slot_ip_update_v16, interp);
        bool running;
        if (slotMatch(g_slot_ip_running, interp))
            running = !NIL_P(rb_ivar_get(interp, iv_ip_list));
        else
            running = RTEST(call0(interp, id_c_running));
        if (!running) {
            VALUE evObj = rb_ivar_get(self, iv_c_event);
            VALUE evId = rd(evObj, RD_EV_ID);
            VALUE args[3] = {rb_ivar_get(self, iv_ip_list), evId, rb_ivar_get(self, iv_c_map_id)};
            if (slotMatch(g_slot_ip_setup, interp))
                nIpSetup(3, args, interp);
            else
                rb_funcallv(interp, id_c_setup, 3, args);
        }
        if (ipIns || ipV16) {
            /* If we are already inside Game_Map#update's outer rb_rescue2, we can call
             * ipUpdateLoopDirect directly; otherwise wrap with rb_rescue2. */
            UpdateArgs a{interp, ipIns};
            return rb_rescue2(ipUpdateLoop, reinterpret_cast<VALUE>(&a), ipStopIteration, Qnil,
                              rb_eStopIteration, (VALUE)0);
        }
        return call0(interp, id_c_update);
    }
    return Qnil;
}

VALUE nEventUpdate(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    return eventUpdateDirect(self, true);
}

/* Interpreter#command_209 (Set Move Route):
 *   character = get_character(@parameters[0])
 *   if character == nil
 *     return true
 *   end
 *   character.force_move_route(@parameters[1])
 *   return true */
VALUE nIp209(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE p0 = aref1(rb_ivar_get(self, iv_ip_parameters), INT2FIX(0));
    VALUE character = slotMatch(g_slot_ip_getchar, self) ? nIpGetCharacter(1, &p0, self)
                                                         : rb_funcallv(self, id_c_get_character, 1, &p0);
    if (character == Qundef)
        character = rb_funcallv(self, id_c_get_character, 1, &p0);
    if (isNil(character))
        return Qtrue;
    VALUE p1 = aref1(rb_ivar_get(self, iv_ip_parameters), INT2FIX(1));
    if (!forceMoveRouteDirect(character, p1))
        rb_funcallv(character, id_c_force_move_route, 1, &p1);
    return Qtrue;
}

/* Object#pbGet:
 *   return 0 if !id || !$game_variables
 *   return $game_variables[id] */
VALUE nPbGet(int argc, VALUE *argv, VALUE) {
    if (argc != 1)
        return Qundef;
    VALUE gv = gvar(gv_game_variables);
    if (!RTEST(argv[0]) || !RTEST(gv))
        return INT2FIX(0);
    return rb_funcallv(gv, id_c_aref, 1, argv);
}

/* Game_Variables#[] (Insurgence 1.2.7):
 *   if variable_id <= 5000 and @data[variable_id] != nil
 *     return @data[variable_id]
 *   else
 *     return 0
 *   end */
VALUE nVariablesArefIns(int argc, VALUE *argv, VALUE self) {
    if (argc != 1 || !FIXNUM_P(argv[0]))
        return Qundef;
    VALUE data = rb_ivar_get(self, iv_ip_data);
    if (!RB_TYPE_P(data, T_ARRAY) || RBASIC_CLASS(data) != rb_cArray)
        return Qundef;
    if (FIX2LONG(argv[0]) <= 5000 && RTEST(notNil(rb_ary_entry(data, FIX2LONG(argv[0])))))
        return rb_ary_entry(rb_ivar_get(self, iv_ip_data), FIX2LONG(argv[0]));
    return INT2FIX(0);
}

void charInitIds() {
#define I(v, s) v = rb_intern(s)
    I(iv_c_x, "@x"); I(iv_c_y, "@y"); I(iv_c_real_x, "@real_x"); I(iv_c_real_y, "@real_y");
    I(iv_c_jump_count, "@jump_count"); I(iv_c_locked, "@locked"); I(iv_c_trigger, "@trigger");
    I(iv_c_need_refresh, "@need_refresh"); I(iv_c_interpreter, "@interpreter"); I(iv_c_event, "@event");
    I(iv_c_map_id, "@map_id");
    I(id_c_moving, "moving?"); I(id_c_jumping, "jumping?"); I(id_c_over_trigger, "over_trigger?");
    I(id_c_start, "start"); I(id_c_x, "x"); I(id_c_y, "y"); I(id_c_refresh, "refresh");
    I(id_c_check_auto, "check_event_trigger_auto"); I(id_c_running, "running?"); I(id_c_setup, "setup");
    I(id_c_update, "update"); I(id_c_id, "id"); I(id_c_from_distance, "pbCheckEventTriggerFromDistance");
    I(id_c_force_move_route, "force_move_route"); I(id_c_get_character, "get_character");
    I(id_c_TILEWIDTH, "TILEWIDTH"); I(id_c_TILEHEIGHT, "TILEHEIGHT"); I(id_c_Game_Map, "Game_Map");
    I(id_c_neq, "!="); I(id_c_eq, "=="); I(id_c_gt, ">"); I(id_c_le, "<="); I(id_c_aref, "[]");
#undef I
}

/* Game_SelfSwitches#[]= (stock text: `@data[key] = value`). Every Control Self Switch. */
VALUE nSelfSwitchesAset(int argc, VALUE *argv, VALUE self) {
    if (argc != 2)
        return Qundef;
    VALUE data = rb_ivar_get(self, iv_ip_data);
    if (!RB_TYPE_P(data, T_HASH) || RBASIC_CLASS(data) != rb_cHash)
        return Qundef;
    VALUE k = argv[0], v = argv[1];
    uint64_t k64;
    bool packed = RB_TYPE_P(k, T_ARRAY) && RARRAY_LEN(k) == 3 &&
                  packSsKey(RARRAY_AREF(k, 0), RARRAY_AREF(k, 1), RARRAY_AREF(k, 2), k64);
    if (packed) {
        ssShadowEnsure(data);
        auto it = g_ssShadow.find(k64);
        if (it != g_ssShadow.end() && it->second != Qundef && it->second == v)
            return v; /* already present with exact same value: avoid Array#hash/eql */
    }
    rb_hash_aset(data, k, v);
    if (data == g_ssDataObj) {
        if (packed) {
            g_ssShadow[k64] = (v == Qtrue || v == Qfalse || NIL_P(v)) ? v : Qundef;
            g_ssDataSize = (long)RHASH_SIZE(data);
        } else {
            g_ssDataSize = -1;
        }
    }
    return v;
}

/* Game_Event#check_commands (Insurgence's HM7 script) scans the whole page for "Altitude",
 * "Floating" and "Directions" comments on every refresh. The setter calls a page list leads to
 * are kept per list (and its length) and replayed in the same order. */
VALUE g_ccCache = Qnil;

VALUE nCheckCommands(int argc, VALUE *argv, VALUE self) {
    if (argc != 1)
        return Qundef;
    VALUE list = rb_funcallv(argv[0], id_ip_list, 0, nullptr);
    if (!RB_TYPE_P(list, T_ARRAY))
        return Qundef;
    long n = RARRAY_LEN(list);
    if (NIL_P(g_ccCache)) {
        g_ccCache = rb_hash_new();
        rb_funcall(g_ccCache, rb_intern("compare_by_identity"), 0);
        rb_gc_register_address(&g_ccCache);
    }
    VALUE hit = rb_hash_lookup2(g_ccCache, list, Qnil);
    VALUE ops;
    if (!NIL_P(hit) && RARRAY_AREF(hit, 0) == LONG2FIX(n)) {
        ops = RARRAY_AREF(hit, 1);
    } else {
        ops = rb_ary_new();
        for (long k = 0; k <= n - 2; ++k) {
            VALUE params = rb_funcallv(RARRAY_AREF(list, k), id_ip_parameters, 0, nullptr);
            if (!RB_TYPE_P(params, T_ARRAY))
                return Qundef;
            VALUE p0 = rb_ary_entry(params, 0);
            VALUE str = RB_TYPE_P(p0, T_STRING) ? p0 : rb_funcallv(p0, id_ip_to_s, 0, nullptr);
            if (!RB_TYPE_P(str, T_STRING))
                return Qundef;
            std::string text(RSTRING_PTR(str), RSTRING_LEN(str));
            ID setter = 0;
            long from = 0;
            if (text.find("Altitude") != std::string::npos) setter = id_ip_altitude_set, from = 9;
            else if (text.find("Floating") != std::string::npos) setter = id_ip_floating_set;
            else if (text.find("Directions") != std::string::npos) setter = id_ip_directions_set, from = 11;
            if (!setter)
                continue;
            VALUE value = Qtrue;
            if (from) {
                if (!RB_TYPE_P(p0, T_STRING))
                    return Qundef;
                VALUE sub = rb_str_substr(p0, from, NUM2LONG(rb_str_length(p0)) - 1);
                value = rb_funcallv(sub, id_ip_to_i, 0, nullptr);
                if (setter == id_ip_altitude_set) {
                    VALUE three = INT2FIX(3);
                    value = rb_funcallv(value, id_ip_shl, 1, &three);
                }
            }
            rb_ary_push(ops, rb_ary_new_from_args(2, ID2SYM(setter), value));
        }
        if (RHASH_SIZE(g_ccCache) > 4096)
            rb_hash_clear(g_ccCache);
        rb_hash_aset(g_ccCache, list, rb_ary_new_from_args(2, LONG2FIX(n), ops));
    }
    VALUE zero = INT2FIX(0), no = Qfalse;
    rb_funcallv(self, id_ip_altitude_set, 1, &zero);
    rb_funcallv(self, id_ip_floating_set, 1, &no);
    for (long i = 0; i < RARRAY_LEN(ops); ++i) {
        VALUE op = RARRAY_AREF(ops, i), v = RARRAY_AREF(op, 1);
        rb_funcallv(self, SYM2ID(RARRAY_AREF(op, 0)), 1, &v);
    }
    return rb_range_new(INT2FIX(0), LONG2FIX(n - 2), 0);
}

/* Conditional Branch scripts already compiled by pbExecuteScript's cache are called directly
 * (HardRPGEssentialsNatives.script_cache hands over its table and the game's own method). */
VALUE g_scriptTable = Qnil;
ID g_scriptOrig = 0;

VALUE nevScriptTable(VALUE, VALUE table, VALUE orig) {
    if (NIL_P(g_scriptTable))
        rb_gc_register_address(&g_scriptTable);
    g_scriptTable = RB_TYPE_P(table, T_HASH) ? table : Qnil;
    g_scriptOrig = SYMBOL_P(orig) ? SYM2ID(orig) : 0;
    return Qnil;
}

VALUE callScriptMethod(VALUE arg) {
    const VALUE *a = reinterpret_cast<const VALUE *>(arg);
    return rb_funcallv(a[0], SYM2ID(a[1]), 0, nullptr);
}

VALUE runScript(VALUE self, VALUE script) {
    VALUE m = (NIL_P(g_scriptTable) || !g_scriptOrig || !RB_TYPE_P(script, T_STRING))
                  ? Qnil : rb_hash_lookup2(g_scriptTable, script, Qnil);
    if (!SYMBOL_P(m))
        return rb_funcallv(self, id_ip_pbExecuteScript, 1, &script);
    VALUE a[2] = {self, m};
    int state = 0;
    VALUE r = rb_protect(callScriptMethod, reinterpret_cast<VALUE>(a), &state);
    if (!state)
        return r;
    VALUE e = rb_errinfo();
    if (!rb_obj_is_kind_of(e, rb_eException) || rb_obj_is_kind_of(e, rb_eSystemExit) ||
        (rb_const_defined(rb_cObject, id_ip_Hangup) &&
         rb_obj_is_kind_of(e, rb_const_get(rb_cObject, id_ip_Hangup))) ||
        !strcmp(rb_obj_classname(e), "Reset"))
        rb_jump_tag(state);
    rb_set_errinfo(Qnil);
    return rb_funcallv(self, g_scriptOrig, 1, &script);
}

void ipSetupInitIds() {
    id_ip_clear = rb_intern("clear");
    id_ip_altitude_set = rb_intern("altitude=");
    id_ip_floating_set = rb_intern("floating=");
    id_ip_directions_set = rb_intern("directions=");
    id_ip_list = rb_intern("list");
    id_ip_parameters = rb_intern("parameters");
    id_ip_to_s = rb_intern("to_s");
    id_ip_to_i = rb_intern("to_i");
    id_ip_shl = rb_intern("<<");
    id_ip_Hangup = rb_intern("Hangup");
}

/* Interpreter#command_111 for switch, variable, self switch and script conditions. The others
 * (timer, character, money, button...) run the game's Ruby text. */
VALUE nIp111(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE p = rb_ivar_get(self, iv_ip_parameters);
    if (!RB_TYPE_P(p, T_ARRAY) || RARRAY_LEN(p) < 2)
        return Qundef;
    VALUE type = RARRAY_AREF(p, 0);
    if (!FIXNUM_P(type))
        return Qundef;
    VALUE result = Qfalse;
    switch (FIX2LONG(type)) {
    case 0: { /* switch */
        VALUE id = RARRAY_AREF(p, 1);
        VALUE v = rb_funcallv(gvar(gv_game_switches), id_aref, 1, &id);
        result = eqr(v, eqr(rb_ary_entry(p, 2), INT2FIX(0)));
        break;
    }
    case 1: { /* variable */
        VALUE gv = gvar(gv_game_variables);
        VALUE i1 = RARRAY_AREF(p, 1);
        VALUE v1 = rb_funcallv(gv, id_aref, 1, &i1);
        VALUE v2;
        if (RTEST(eqr(rb_ary_entry(p, 2), INT2FIX(0)))) {
            v2 = rb_ary_entry(p, 3);
        } else {
            VALUE i3 = rb_ary_entry(p, 3);
            v2 = rb_funcallv(gvar(gv_game_variables), id_aref, 1, &i3);
        }
        VALUE op = rb_ary_entry(p, 4);
        long o = FIXNUM_P(op) ? FIX2LONG(op) : -1;
        if (!FIXNUM_P(op) && !NIL_P(op))
            return Qundef; /* `case` with an odd operand: leave it to Ruby */
        if (o >= 0 && o <= 5) {
            if (FIXNUM_P(v1) && FIXNUM_P(v2)) {
                long x = FIX2LONG(v1), y = FIX2LONG(v2);
                bool r[] = {x == y, x >= y, x <= y, x > y, x < y, x != y};
                result = r[o] ? Qtrue : Qfalse;
            } else {
                static const char *ops[] = {"==", ">=", "<=", ">", "<", "!="};
                result = rb_funcall(v1, rb_intern(ops[o]), 1, v2);
            }
        }
        break;
    }
    case 2: { /* self switch */
        if (gt0(rb_ivar_get(self, iv_ip_event_id))) {
            VALUE key = rb_ary_new_from_args(3, rd(gvar(gv_game_map), RD_MAP_ID),
                                             rb_ivar_get(self, iv_ip_event_id), RARRAY_AREF(p, 1));
            VALUE v = rb_funcallv(gvar(gv_game_self_switches), id_aref, 1, &key);
            if (RTEST(eqr(rb_ary_entry(p, 2), INT2FIX(0))))
                result = eqr(v, Qtrue);
            else
                result = (SPECIAL_CONST_P(v) || FIXNUM_P(v)) ? (v != Qtrue ? Qtrue : Qfalse)
                                                            : rb_funcall(v, id_neq, 1, Qtrue);
        }
        break;
    }
    case 12: { /* script */
        result = runScript(self, RARRAY_AREF(p, 1));
        break;
    }
    default:
        return Qundef;
    }
    return ipBranch(self, result);
}

/* Interpreter#command_411 (Else). */
VALUE nIp411(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE branch = rb_ivar_get(self, iv_ip_branch);
    VALUE indent = rd(aref1(rb_ivar_get(self, iv_ip_list), rb_ivar_get(self, iv_ip_index)), RD_CMD_INDENT);
    VALUE got = RB_TYPE_P(branch, T_HASH) && RBASIC_CLASS(branch) == rb_cHash
                    ? rb_hash_aref(branch, indent) : rb_funcallv(branch, id_aref, 1, &indent);
    if (eqv(got, Qfalse)) {
        rb_funcallv(branch, id_ip_delete, 1, &indent);
        return Qtrue;
    }
    return rb_funcallv(self, id_ip_command_skip, 0, nullptr);
}

/* Interpreter#command_117 (Call Common Event). */
VALUE nIp117(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE p = rb_ivar_get(self, iv_ip_parameters);
    if (!RB_TYPE_P(p, T_ARRAY))
        return Qundef;
    VALUE ce = aref1(gvar(gv_data_common_events), rb_ary_entry(p, 0));
    if (!NIL_P(ce)) {
        VALUE depth = binop(rb_ivar_get(self, iv_ip_depth), '+', INT2FIX(1));
        static ConstCache ccIp;
        VALUE klass = cachedConst(ccIp, rb_cObject, id_ip_Interpreter);
        VALUE child = rb_funcallv(klass, id_ip_new, 1, &depth);
        rb_ivar_set(self, iv_ip_child, child);
        VALUE args[2] = {rd(ce, RD_CE_LIST), rb_ivar_get(self, iv_ip_event_id)};
        rb_funcallv(rb_ivar_get(self, iv_ip_child), id_ip_setup, 2, args);
    }
    return Qtrue;
}

/* Interpreter#command_123 (Control Self Switch). */
VALUE nIp123(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE p = rb_ivar_get(self, iv_ip_parameters);
    if (!RB_TYPE_P(p, T_ARRAY))
        return Qundef;
    if (gt0(rb_ivar_get(self, iv_ip_event_id))) {
        selfSwitchSetDirect(rd(gvar(gv_game_map), RD_MAP_ID),
                            rb_ivar_get(self, iv_ip_event_id),
                            rb_ary_entry(p, 0),
                            eqr(rb_ary_entry(p, 1), INT2FIX(0)));
    }
    VALUE gm = gvar(gv_game_map);
    if (!SPECIAL_CONST_P(gm) && RBASIC_CLASS(gm) == g_readers[RD_MAP_NEED_REFRESH].klass)
        rb_ivar_set(gm, g_readers[RD_MAP_NEED_REFRESH].ivar, Qtrue);
    else {
        VALUE t = Qtrue;
        rb_funcallv(gm, id_ip_need_refresh_set, 1, &t);
    }
    return Qtrue;
}

/* Game_Switches#[] (Insurgence 1.2.7 text). */
VALUE nSwitchesAref(int argc, VALUE *argv, VALUE self) {
    if (argc != 1 || !FIXNUM_P(argv[0]))
        return Qundef;
    if (FIX2LONG(argv[0]) <= 5000) {
        VALUE data = rb_ivar_get(self, iv_ip_data);
        VALUE v = aref1(data, argv[0]);
        if (!NIL_P(v)) /* `!= nil`: true/false/objects that do not redefine != */
            return aref1(rb_ivar_get(self, iv_ip_data), argv[0]);
    }
    return Qfalse;
}

void ipInitIds() {
#define I(v, s) v = rb_intern(s)
    I(iv_ip_loop_count, "@loop_count"); I(iv_ip_map_id, "@map_id"); I(iv_ip_event_id, "@event_id");
    I(iv_ip_child, "@child_interpreter"); I(iv_ip_message_waiting, "@message_waiting");
    I(iv_ip_move_route_waiting, "@move_route_waiting"); I(iv_ip_button_var, "@button_input_variable_id");
    I(iv_ip_wait_count, "@wait_count"); I(iv_ip_list, "@list"); I(iv_ip_main, "@main"); I(iv_ip_index, "@index");
    I(iv_ip_parameters, "@parameters"); I(iv_ip_branch, "@branch"); I(iv_ip_depth, "@depth"); I(iv_ip_data, "@data");
    I(id_ip_update, "update"); I(id_ip_running, "running?"); I(id_ip_input_button, "input_button");
    I(id_ip_setup_starting, "setup_starting_event"); I(id_ip_execute_command, "execute_command");
    I(id_ip_command_end, "command_end"); I(id_ip_command_skip, "command_skip");
    I(id_ip_areConnected, "areConnected?"); I(id_ip_values, "values"); I(id_ip_size, "size"); I(id_ip_eq, "==");
    I(id_ip_pbExecuteScript, "pbExecuteScript"); I(id_ip_setup, "setup"); I(id_ip_need_refresh_set, "need_refresh=");
    I(id_ip_aset, "[]="); I(id_ip_Interpreter, "Interpreter"); I(id_ip_minus, "-"); I(id_ip_ge, ">=");
    I(id_ip_le, "<="); I(id_ip_lt, "<"); I(id_ip_result, "result"); I(id_ip_delete, "delete"); I(id_ip_new, "new");
    I(gv_game_map, "$game_map"); I(gv_game_temp, "$game_temp"); I(gv_game_player, "$game_player");
    I(gv_MapFactory, "$MapFactory"); I(gv_game_switches, "$game_switches"); I(gv_game_variables, "$game_variables");
    I(gv_game_self_switches, "$game_self_switches"); I(gv_data_common_events, "$data_common_events");
#undef I
    static const int codes[] = {101, 102, 402, 403, 103, 104, 105, 106, 111, 411, 112, 413, 113, 115, 116, 117,
        118, 119, 121, 122, 123, 124, 125, 126, 127, 128, 129, 131, 132, 133, 134, 135, 136, 201, 202, 203, 204,
        205, 206, 207, 208, 209, 210, 221, 222, 223, 224, 225, 231, 232, 233, 234, 235, 236, 241, 242, 245, 246,
        247, 248, 249, 250, 251, 301, 601, 602, 603, 302, 303, 311, 312, 313, 314, 315, 316, 317, 318, 319, 320,
        321, 322, 331, 332, 333, 334, 335, 336, 337, 338, 339, 340, 351, 352, 353, 354, 355};
    for (int c : codes) {
        char name[16];
        snprintf(name, sizeof name, "command_%d", c);
        g_ipCommand[c] = rb_intern(name);
    }
    for (Reader &r : g_readers) {
        const char *name = strchr(r.key, '#') + 1;
        r.mid = rb_intern(name);
        r.ivar = rb_intern((std::string("@") + name).c_str());
        r.klass = Qnil;
        rb_gc_register_address(&r.klass);
    }
}


/* Game_Event#refresh (Pokemon Insurgence 1.2.7). A self switch set by any event makes the map
 * refresh every event (Erebus Gym: every frame, 295 events). Choosing the page only reads
 * switches, self switches and the game's switchIsOn?; when the page did not change the text
 * returns right there, and so does this. A page with a variable condition, or a changed page,
 * runs the game's Ruby method from the start (choosing again is harmless). */
ID iv_ev_erased, iv_ev_page, iv_ev_map_id, id_ev_switchIsOn;

VALUE nEventRefreshIns(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE newPage = Qnil;
    if (!RTEST(rb_ivar_get(self, iv_ev_erased))) {
        VALUE ev = rb_ivar_get(self, iv_event);
        VALUE pages = rd(ev, RD_EV_PAGES);
        if (!RB_TYPE_P(pages, T_ARRAY))
            return Qundef;
        VALUE mapId = rb_ivar_get(self, iv_ev_map_id);
        VALUE evId = Qundef;
        for (long i = RARRAY_LEN(pages) - 1; i >= 0; --i) {
            if (i >= RARRAY_LEN(pages))
                break;
            VALUE page = RARRAY_AREF(pages, i);
            VALUE c = rd(page, RD_PAGE_COND);
            if (RTEST(rd(c, RD_C_SW1_VALID))) {
                VALUE id = rd(c, RD_C_SW1_ID);
                if (!RTEST(rb_funcallv(self, id_ev_switchIsOn, 1, &id)))
                    continue;
            }
            if (RTEST(rd(c, RD_C_SW2_VALID))) {
                VALUE id = rd(c, RD_C_SW2_ID);
                if (!RTEST(rb_funcallv(self, id_ev_switchIsOn, 1, &id)))
                    continue;
            }
            if (RTEST(rd(c, RD_C_VAR_VALID)))
                return Qundef;
            if (RTEST(rd(c, RD_C_SELF_VALID))) {
                if (evId == Qundef)
                    evId = rd(ev, RD_EV_ID);
                VALUE v = selfSwitchGetDirect(mapId, evId, rd(c, RD_C_SELF_CH));
                bool off = SPECIAL_CONST_P(v) ? v != Qtrue : RTEST(rb_funcall(v, id_neq, 1, Qtrue));
                if (off)
                    continue;
            }
            newPage = page;
            break;
        }
    }
    VALUE cur = rb_ivar_get(self, iv_ev_page);
    if (newPage == cur || RTEST(eqr(newPage, cur)))
        return Qnil;
    return Qundef;
}

void eventInitIds() {
    iv_ev_erased = rb_intern("@erased");
    iv_ev_page = rb_intern("@page");
    iv_ev_map_id = rb_intern("@map_id");
    id_ev_switchIsOn = rb_intern("switchIsOn?");
}

/* Keys.update (Pokemon Insurgence 1.2.7): the 256-key keyboard state loop. The keyboard is
 * read with the game's own GetKeyboardState/GetAsyncKeyState objects and unpack string; only
 * the loop over the keys runs here. */
ID iv_k_trigger, iv_k_repeat, iv_k_release, iv_k_press, iv_k_repeat_counter, iv_k_last_array;
ID iv_k_getKeyboardState, iv_k_getAsyncKeyState, iv_k_unpack_string, id_k_call, id_k_unpack;

inline bool kLe0(VALUE v) { return FIXNUM_P(v) ? FIX2LONG(v) <= 0 : RTEST(rb_funcall(v, rb_intern("<="), 1, INT2FIX(0))); }
inline bool kGt0(VALUE v) { return FIXNUM_P(v) ? FIX2LONG(v) > 0 : RTEST(rb_funcall(v, id_gt, 1, INT2FIX(0))); }

VALUE kAsync(VALUE self, long i) {
    VALUE arg = LONG2NUM(i);
    VALUE r = rb_funcallv(rb_ivar_get(self, iv_k_getAsyncKeyState), id_k_call, 1, &arg);
    return RTEST(eqr(r, INT2FIX(0))) ? Qfalse : Qtrue;
}

/* @x[i] with Ruby's Array#[]/[]= for plain Arrays, the object's own methods otherwise. */
inline VALUE kGet(VALUE a, long i) { return aref1(a, LONG2NUM(i)); }
inline void kSet(VALUE a, long i, VALUE v) {
    if (RB_TYPE_P(a, T_ARRAY) && RBASIC_CLASS(a) == rb_cArray) {
        rb_ary_store(a, i, v);
    } else {
        VALUE args[2] = {LONG2NUM(i), v};
        rb_funcallv(a, id_ip_aset, 2, args);
    }
}

VALUE nKeysUpdate(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE f[3];
    for (VALUE &x : f) {
        x = rb_ary_new_capa(256);
        for (int i = 0; i < 256; ++i)
            rb_ary_push(x, Qfalse);
    }
    rb_ivar_set(self, iv_k_trigger, f[0]);
    rb_ivar_set(self, iv_k_repeat, f[1]);
    rb_ivar_set(self, iv_k_release, f[2]);
    VALUE array = rb_str_times(rb_str_new_cstr("0"), INT2FIX(256));
    rb_funcallv(rb_ivar_get(self, iv_k_getKeyboardState), id_k_call, 1, &array);
    VALUE us = rb_ivar_get(self, iv_k_unpack_string);
    array = rb_funcallv(array, id_k_unpack, 1, &us);
    long n = RB_TYPE_P(array, T_ARRAY) ? RARRAY_LEN(array) : NUM2LONG(rb_funcall(array, id_ip_size, 0));
    for (long i = 0; i < n; ++i) {
        VALUE cur = kGet(array, i);
        VALUE last = kGet(rb_ivar_get(self, iv_k_last_array), i);
        bool changed = (RB_TYPE_P(cur, T_STRING) && RB_TYPE_P(last, T_STRING)) ? !RTEST(rb_str_equal(cur, last))
                                                                                : neq(cur, last);
        VALUE press = rb_ivar_get(self, iv_k_press);
        VALUE rc = rb_ivar_get(self, iv_k_repeat_counter);
        if (changed) {
            kSet(press, i, kAsync(self, i));
            if (kLe0(kGet(rb_ivar_get(self, iv_k_repeat_counter), i)) && RTEST(kGet(rb_ivar_get(self, iv_k_press), i))) {
                kSet(rb_ivar_get(self, iv_k_repeat), i, Qtrue);
                kSet(rb_ivar_get(self, iv_k_repeat_counter), i, INT2FIX(15));
            }
            if (!RTEST(kGet(rb_ivar_get(self, iv_k_press), i)))
                kSet(rb_ivar_get(self, iv_k_release), i, Qtrue);
            else
                kSet(rb_ivar_get(self, iv_k_trigger), i, Qtrue);
        } else {
            if (RTEST(eqr(kGet(press, i), Qtrue))) {
                kSet(press, i, kAsync(self, i));
                if (!RTEST(kGet(rb_ivar_get(self, iv_k_press), i)))
                    kSet(rb_ivar_get(self, iv_k_release), i, Qtrue);
            }
            VALUE c = kGet(rc, i);
            bool pressed = RTEST(eqr(kGet(rb_ivar_get(self, iv_k_press), i), Qtrue));
            if (kGt0(c) && pressed) {
                kSet(rb_ivar_get(self, iv_k_repeat_counter), i, binop(kGet(rb_ivar_get(self, iv_k_repeat_counter), i), '-', INT2FIX(1)));
            } else if (kLe0(kGet(rb_ivar_get(self, iv_k_repeat_counter), i)) &&
                       RTEST(eqr(kGet(rb_ivar_get(self, iv_k_press), i), Qtrue))) {
                kSet(rb_ivar_get(self, iv_k_repeat), i, Qtrue);
                kSet(rb_ivar_get(self, iv_k_repeat_counter), i, INT2FIX(3));
            } else if (neq(kGet(rb_ivar_get(self, iv_k_repeat_counter), i), INT2FIX(0))) {
                kSet(rb_ivar_get(self, iv_k_repeat_counter), i, INT2FIX(0));
            }
        }
    }
    rb_ivar_set(self, iv_k_last_array, array);
    return array;
}

void keysInitIds() {
#define I(v, s) v = rb_intern(s)
    I(iv_k_trigger, "@trigger"); I(iv_k_repeat, "@repeat"); I(iv_k_release, "@release"); I(iv_k_press, "@press");
    I(iv_k_repeat_counter, "@repeat_counter"); I(iv_k_last_array, "@last_array");
    I(iv_k_getKeyboardState, "@getKeyboardState"); I(iv_k_getAsyncKeyState, "@getAsyncKeyState");
    I(iv_k_unpack_string, "@unpack_string"); I(id_k_call, "call"); I(id_k_unpack, "unpack");
#undef I
}

/* ------------------------------------------------------------------ */
/* Fast Essentials v16+ Character, Event Refresh, Map, and Sprite natives */

ID iv_ch_orig_mr, iv_ch_orig_mri, iv_ch_mr, iv_ch_mri, iv_ch_mrf, iv_ch_prelock_dir, iv_ch_wait;
ID iv_ch_dir_fix, iv_ch_stop_count, iv_ch_anime_count, iv_ch_move_speed, iv_ch_move_freq;
ID iv_ch_move_type, iv_ch_walk_anime, iv_ch_step_anime, iv_ch_pattern, iv_ch_orig_pattern;
ID iv_ch_orig_dir, iv_ch_through, iv_ch_opacity, iv_ch_blend_type, iv_ch_starting;
ID iv_ch_dep_events, iv_ch_lock_pattern, iv_ch_jump_peak;
ID iv_ev_pe_refresh, iv_ev_altitude, iv_ev_floating;
ID iv_gm_scroll_rest, iv_gm_scroll_speed, iv_gm_scroll_dir, iv_gm_common_events;
ID iv_gm_fog_ox, iv_gm_fog_oy, iv_gm_fog_sx, iv_gm_fog_sy, iv_gm_fog_tone_dur, iv_gm_fog_op_dur;
ID iv_rs_whiten, iv_rs_appear, iv_rs_escape, iv_rs_collapse, iv_rs_damage, iv_rs_blink;
ID iv_sc_disposed, iv_sc_ombrelist, iv_bitmap_hidden;
ID iv_ab_bitmap, iv_gb_disposed, iv_gb_gifbitmaps;
ID iv_sm_pan_name, iv_sm_pan_hue, iv_sm_fog_name, iv_sm_fog_hue, iv_sm_pan, iv_sm_fog;
ID iv_sm_tilemap, iv_sm_vp1, iv_sm_vp1a, iv_sm_vp3, iv_sm_chars, iv_sm_refl, iv_sm_player_sp;
ID iv_sm_weather, iv_sm_pics, iv_sm_timer, iv_sm_usersprites, iv_sm_footsprites;
ID id_ch_after_turn, id_ch_update_jump, id_ch_update_move, id_ch_update_stop, id_ch_mtc;
ID id_ch_mtr, id_ch_mttp, id_ch_upd_pattern, id_gm_maps, id_gm_setCurrentMap, id_gm_refresh;
ID id_gm_need_refresh, id_gm_scroll_d, id_gm_scroll_l, id_gm_scroll_r, id_gm_scroll_u;
ID id_ce_list, id_sa_clear, id_cv_animations, id_SpriteAnimation, id_PBDayNight, id_Scene_Map;
ID id_PokemonSystem, id_MetadataOutdoor, id_ENABLESHADING, id_getTone, id_red, id_green, id_blue, id_gray;
ID id_AnimatedBitmap, id_GifBitmap, id_Game_Event, id_Game_Character;
ID id_pan_name, id_pan_hue, id_fog_name, id_fog_hue, id_fog_zoom, id_fog_op, id_fog_bt;
ID id_fog_ox, id_fog_oy, id_fog_tone, id_ox_set, id_rect, id_shake, id_weather_type, id_weather_max;
ID id_flash_color, id_color_set_sm, id_map_data, id_xsize, id_ysize, id_type_set, id_max_set, id_max;
ID id_usersprites_upd, id_footsprites, id_update_hm7_sm, id_old_update_foot, id_shadow_update, id_update_or;
ID id_nf_particles_refresh, id_refresh_hm7, id_check_commands, id_update_old2;
ID gv_PokemonSystem, gv_game_screen, gv_game_system, gv_PokemonGlobal, gv_scene, gv_RPGVX;

/* Game_Switches#[]= (stock Essentials v16: Insurgence & Uranium). */
VALUE nSwitchesAset(int argc, VALUE *argv, VALUE self) {
    if (argc != 2 || !FIXNUM_P(argv[0]))
        return Qundef;
    long id = FIX2LONG(argv[0]);
    if (id <= 5000) {
        VALUE data = rb_ivar_get(self, iv_ip_data);
        if (!RB_TYPE_P(data, T_ARRAY) || RBASIC_CLASS(data) != rb_cArray)
            return Qundef;
        rb_ary_store(data, id, argv[1]);
        return argv[1];
    }
    return Qnil;
}

/* Game_Character#turnGeneric(dir) (Insurgence & Uranium). */
static inline bool turnGenericDirect(VALUE self, long dir) {
    if (!slotOn(g_slot_char_turn))
        return false;
    if (!RTEST(rb_ivar_get(self, iv_ch_dir_fix))) {
        VALUE oldDir = rb_ivar_get(self, iv_direction);
        VALUE vDir = LONG2FIX(dir);
        rb_ivar_set(self, iv_direction, vDir);
        rb_ivar_set(self, iv_ch_stop_count, INT2FIX(0));
        if (oldDir != vDir && (!FIXNUM_P(oldDir) || FIX2LONG(oldDir) != dir))
            call0(self, id_ch_after_turn);
    }
    return true;
}

VALUE nCharTurnGeneric(int argc, VALUE *argv, VALUE self) {
    if (argc != 1 || !FIXNUM_P(argv[0]))
        return Qundef;
    if (!RTEST(rb_ivar_get(self, iv_ch_dir_fix))) {
        VALUE oldDir = rb_ivar_get(self, iv_direction);
        rb_ivar_set(self, iv_direction, argv[0]);
        rb_ivar_set(self, iv_ch_stop_count, INT2FIX(0));
        if (neq(argv[0], oldDir))
            call0(self, id_ch_after_turn);
    }
    return Qnil;
}

/* Game_Character#move_type_custom: handles end (0), wait (15), turns (16..19), and graphic/flag
 * commands (29..43) directly in C; falls back to Ruby for movement (1..14), switches (27..28),
 * complex turns (20..26), SE (44), or script (45) starting at the current @move_route_index. */
static inline bool isJumpingFast(VALUE self) {
    VALUE j = rb_ivar_get(self, iv_c_jump_count);
    return FIXNUM_P(j) ? (FIX2LONG(j) > 0) : RTEST(call0(self, id_c_jumping));
}

static inline bool isHm7On() {
    if (g_hm7AlwaysFalse)
        return false;
    return RTEST(rd(gvar(gv_game_system), RD_GS_HM7));
}

static inline bool isMovingFast(VALUE self) {
    VALUE rx = rb_ivar_get(self, iv_c_real_x), x = rb_ivar_get(self, iv_c_x);
    VALUE ry = rb_ivar_get(self, iv_c_real_y), y = rb_ivar_get(self, iv_c_y);
    VALUE tw = gameMapConst(id_c_TILEWIDTH), th = gameMapConst(id_c_TILEHEIGHT);
    if (FIXNUM_P(x) && FIXNUM_P(y) && FIXNUM_P(tw) && FIXNUM_P(th)) {
        long tx = FIX2LONG(x) * 4 * FIX2LONG(tw);
        long ty = FIX2LONG(y) * 4 * FIX2LONG(th);
        bool mx = FIXNUM_P(rx) ? (FIX2LONG(rx) != tx)
                               : (RB_FLOAT_TYPE_P(rx) ? (RFLOAT_VALUE(rx) != (double)tx) : true);
        if (mx && !FIXNUM_P(rx) && !RB_FLOAT_TYPE_P(rx))
            return RTEST(call0(self, id_c_moving));
        if (mx)
            return true;
        if (FIXNUM_P(ry))
            return FIX2LONG(ry) != ty;
        if (RB_FLOAT_TYPE_P(ry))
            return RFLOAT_VALUE(ry) != (double)ty;
    }
    return RTEST(call0(self, id_c_moving));
}

VALUE nCharMoveTypeCustom(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    if (isJumpingFast(self) || isMovingFast(self))
        return Qnil;
    VALUE mr = rb_ivar_get(self, iv_ch_mr);
    if (NIL_P(mr))
        return Qundef;
    VALUE list = rd(mr, RD_MR_LIST);
    if (!RB_TYPE_P(list, T_ARRAY))
        return Qundef;
    VALUE vIdx = rb_ivar_get(self, iv_ch_mri);
    if (!FIXNUM_P(vIdx))
        return Qundef;
    long idx = FIX2LONG(vIdx);
    long len = RARRAY_LEN(list);
    while (idx < len) {
        VALUE cmd = RARRAY_AREF(list, idx);
        VALUE vCode = rd(cmd, RD_MC_CODE);
        if (!FIXNUM_P(vCode)) {
            rb_ivar_set(self, iv_ch_mri, LONG2FIX(idx));
            return Qundef;
        }
        long code = FIX2LONG(vCode);
        if (code == 0) {
            bool rep = RTEST(rd(mr, RD_MR_REPEAT));
            if (rep) {
                rb_ivar_set(self, iv_ch_mri, INT2FIX(0));
            } else {
                if (RTEST(rb_ivar_get(self, iv_ch_mrf))) {
                    rb_ivar_set(self, iv_ch_mrf, Qfalse);
                    rb_ivar_set(self, iv_ch_mr, rb_ivar_get(self, iv_ch_orig_mr));
                    rb_ivar_set(self, iv_ch_mri, rb_ivar_get(self, iv_ch_orig_mri));
                    rb_ivar_set(self, iv_ch_orig_mr, Qnil);
                } else {
                    rb_ivar_set(self, iv_ch_mri, LONG2FIX(idx));
                }
                rb_ivar_set(self, iv_ch_stop_count, INT2FIX(0));
            }
            return Qnil;
        }
        if (code == 15) {
            VALUE p = rd(cmd, RD_MC_PARAMS);
            VALUE p0 = aref1(p, INT2FIX(0));
            if (!FIXNUM_P(p0)) {
                rb_ivar_set(self, iv_ch_mri, LONG2FIX(idx));
                return Qundef;
            }
            rb_ivar_set(self, iv_ch_wait, LONG2FIX(FIX2LONG(p0) * 2 - 1));
            rb_ivar_set(self, iv_ch_mri, LONG2FIX(idx + 1));
            return Qnil;
        }
        if (code >= 16 && code <= 19) {
            static const long dirs[4] = {2, 4, 6, 8};
            if (!turnGenericDirect(self, dirs[code - 16])) {
                rb_ivar_set(self, iv_ch_mri, LONG2FIX(idx));
                return Qundef;
            }
            rb_ivar_set(self, iv_ch_mri, LONG2FIX(idx + 1));
            return Qnil;
        }
        if (code >= 29 && code <= 43) {
            VALUE p = (code <= 30 || code >= 41) ? rd(cmd, RD_MC_PARAMS) : Qnil;
            switch (code) {
            case 29: rb_ivar_set(self, iv_ch_move_speed, aref1(p, INT2FIX(0))); break;
            case 30: rb_ivar_set(self, iv_ch_move_freq, aref1(p, INT2FIX(0))); break;
            case 31: rb_ivar_set(self, iv_ch_walk_anime, Qtrue); break;
            case 32: rb_ivar_set(self, iv_ch_walk_anime, Qfalse); break;
            case 33: rb_ivar_set(self, iv_ch_step_anime, Qtrue); break;
            case 34: rb_ivar_set(self, iv_ch_step_anime, Qfalse); break;
            case 35: rb_ivar_set(self, iv_ch_dir_fix, Qtrue); break;
            case 36: rb_ivar_set(self, iv_ch_dir_fix, Qfalse); break;
            case 37: rb_ivar_set(self, iv_ch_through, Qtrue); break;
            case 38: rb_ivar_set(self, iv_ch_through, Qfalse); break;
            case 39: rb_ivar_set(self, iv_always_on_top, Qtrue); break;
            case 40: rb_ivar_set(self, iv_always_on_top, Qfalse); break;
            case 41: {
                rb_ivar_set(self, iv_tile_id, INT2FIX(0));
                rb_ivar_set(self, iv_character_name, aref1(p, INT2FIX(0)));
                rb_ivar_set(self, iv_character_hue, aref1(p, INT2FIX(1)));
                VALUE d = aref1(p, INT2FIX(2));
                if (neq(rb_ivar_get(self, iv_ch_orig_dir), d)) {
                    rb_ivar_set(self, iv_direction, d);
                    rb_ivar_set(self, iv_ch_orig_dir, d);
                    rb_ivar_set(self, iv_ch_prelock_dir, INT2FIX(0));
                }
                VALUE pat = aref1(p, INT2FIX(3));
                if (neq(rb_ivar_get(self, iv_ch_orig_pattern), pat)) {
                    rb_ivar_set(self, iv_ch_pattern, pat);
                    rb_ivar_set(self, iv_ch_orig_pattern, pat);
                }
                break;
            }
            case 42: rb_ivar_set(self, iv_ch_opacity, aref1(p, INT2FIX(0))); break;
            case 43: rb_ivar_set(self, iv_ch_blend_type, aref1(p, INT2FIX(0))); break;
            }
            ++idx;
            continue;
        }
        rb_ivar_set(self, iv_ch_mri, LONG2FIX(idx));
        return Qundef;
    }
    rb_ivar_set(self, iv_ch_mri, LONG2FIX(idx));
    return Qnil;
}

static inline bool moveTypeCustomDirect(VALUE self) {
    if (!slotOn(g_slot_char_mtc))
        return false;
    return nCharMoveTypeCustom(0, nullptr, self) != Qundef;
}

/* Game_Character#force_move_route (Insurgence & Uranium). */
bool forceMoveRouteDirect(VALUE ch, VALUE route) {
    if (!slotOn(g_slot_char_fmr) || SPECIAL_CONST_P(ch))
        return false;
    /* Only bypass Ruby dispatch for Game_Event / Game_Player / Game_Character when unmodified. */
    VALUE k = RBASIC_CLASS(ch);
    if (k != g_readers[RD_EV_TRIGGER].klass && k != g_readers[RD_PLAYER_X].klass)
        return false;
    if (NIL_P(rb_ivar_get(ch, iv_ch_orig_mr))) {
        rb_ivar_set(ch, iv_ch_orig_mr, rb_ivar_get(ch, iv_ch_mr));
        rb_ivar_set(ch, iv_ch_orig_mri, rb_ivar_get(ch, iv_ch_mri));
    }
    rb_ivar_set(ch, iv_ch_mr, route);
    rb_ivar_set(ch, iv_ch_mri, INT2FIX(0));
    rb_ivar_set(ch, iv_ch_mrf, Qtrue);
    rb_ivar_set(ch, iv_ch_prelock_dir, INT2FIX(0));
    rb_ivar_set(ch, iv_ch_wait, INT2FIX(0));
    if (!moveTypeCustomDirect(ch))
        call0(ch, id_ch_mtc);
    return true;
}

VALUE nCharForceMoveRoute(int argc, VALUE *argv, VALUE self) {
    if (argc != 1)
        return Qundef;
    if (NIL_P(rb_ivar_get(self, iv_ch_orig_mr))) {
        rb_ivar_set(self, iv_ch_orig_mr, rb_ivar_get(self, iv_ch_mr));
        rb_ivar_set(self, iv_ch_orig_mri, rb_ivar_get(self, iv_ch_mri));
    }
    rb_ivar_set(self, iv_ch_mr, argv[0]);
    rb_ivar_set(self, iv_ch_mri, INT2FIX(0));
    rb_ivar_set(self, iv_ch_mrf, Qtrue);
    rb_ivar_set(self, iv_ch_prelock_dir, INT2FIX(0));
    rb_ivar_set(self, iv_ch_wait, INT2FIX(0));
    if (!moveTypeCustomDirect(self))
        call0(self, id_ch_mtc);
    return Qnil;
}

/* Game_Character#update_stop (Insurgence & Uranium). */
static inline void updateStopDirect(VALUE self) {
    if (RTEST(rb_ivar_get(self, iv_ch_step_anime))) {
        rb_ivar_set(self, iv_ch_anime_count, binop(rb_ivar_get(self, iv_ch_anime_count), '+', INT2FIX(1)));
    } else if (neq(rb_ivar_get(self, iv_ch_pattern), rb_ivar_get(self, iv_ch_orig_pattern))) {
        VALUE ac = rb_ivar_get(self, iv_ch_anime_count);
        double d = FIXNUM_P(ac) ? (double)FIX2LONG(ac) : (RB_FLOAT_TYPE_P(ac) ? RFLOAT_VALUE(ac) : 0.0);
        if (FIXNUM_P(ac) || RB_FLOAT_TYPE_P(ac))
            rb_ivar_set(self, iv_ch_anime_count, DBL2NUM(d + 1.5));
        else
            rb_ivar_set(self, iv_ch_anime_count, rb_funcall(ac, id_plus, 1, DBL2NUM(1.5)));
    }
    if (!RTEST(rb_ivar_get(self, iv_ch_starting)) && !RTEST(rb_ivar_get(self, iv_c_locked))) {
        VALUE sc = rb_ivar_get(self, iv_ch_stop_count);
        rb_ivar_set(self, iv_ch_stop_count, FIXNUM_P(sc) ? LONG2NUM(FIX2LONG(sc) + 1) : binop(sc, '+', INT2FIX(1)));
    }
}

VALUE nCharUpdateStop(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    updateStopDirect(self);
    return Qnil;
}

/* Game_Character#update (Insurgence base text). */
static VALUE charUpdateInsBody(VALUE self) {
    if (isJumpingFast(self)) {
        call0(self, id_ch_update_jump);
    } else if (isMovingFast(self)) {
        call0(self, id_ch_update_move);
    } else if (slotOn(g_slot_char_upd_stop)) {
        updateStopDirect(self);
    } else {
        call0(self, id_ch_update_stop);
    }
    VALUE ac = rb_ivar_get(self, iv_ch_anime_count);
    VALUE ms = rb_ivar_get(self, iv_ch_move_speed);
    bool animOver;
    double dac, dms;
    if (FIXNUM_P(ac) && FIXNUM_P(ms)) {
        animOver = FIX2LONG(ac) > 18 - FIX2LONG(ms) * 3;
    } else if (numOf(ac, dac) && numOf(ms, dms)) {
        animOver = dac > 18.0 - dms * 3.0;
    } else {
        animOver = cmp(ac, ">", binop(INT2FIX(18), '-', binop(ms, '*', INT2FIX(3))));
    }
    if (animOver) {
        VALUE sc = rb_ivar_get(self, iv_ch_stop_count);
        if (!RTEST(rb_ivar_get(self, iv_ch_step_anime)) && gt0(sc)) {
            rb_ivar_set(self, iv_ch_pattern, rb_ivar_get(self, iv_ch_orig_pattern));
        } else {
            VALUE pat = rb_ivar_get(self, iv_ch_pattern);
            rb_ivar_set(self, iv_ch_pattern, FIXNUM_P(pat) ? INT2FIX((FIX2LONG(pat) + 1) & 3)
                                                           : rb_funcall(binop(pat, '+', INT2FIX(1)), rb_intern("%"), 1, INT2FIX(4)));
        }
        rb_ivar_set(self, iv_ch_anime_count, INT2FIX(0));
    }
    VALUE wc = rb_ivar_get(self, iv_ch_wait);
    if (gt0(wc)) {
        rb_ivar_set(self, iv_ch_wait, binop(wc, '-', INT2FIX(1)));
        return Qnil;
    }
    if (RTEST(rb_ivar_get(self, iv_ch_mrf))) {
        if (!moveTypeCustomDirect(self))
            call0(self, id_ch_mtc);
        return Qnil;
    }
    if (RTEST(rb_ivar_get(self, iv_ch_starting)) || RTEST(rb_ivar_get(self, iv_c_locked)))
        return Qnil;
    VALUE mt = rb_ivar_get(self, iv_ch_move_type);
    if (FIXNUM_P(mt) && FIX2LONG(mt) == 0)
        return Qnil;
    VALUE mf = rb_ivar_get(self, iv_ch_move_freq);
    VALUE sc = rb_ivar_get(self, iv_ch_stop_count);
    double dsc, dmf;
    bool freqReady = (FIXNUM_P(sc) && FIXNUM_P(mf))
                         ? FIX2LONG(sc) > (40 - FIX2LONG(mf) * 2) * (6 - FIX2LONG(mf))
                         : (numOf(sc, dsc) && numOf(mf, dmf)
                                ? dsc > (40.0 - dmf * 2.0) * (6.0 - dmf)
                                : cmp(sc, ">", binop(binop(INT2FIX(40), '-', binop(mf, '*', INT2FIX(2))), '*',
                                                     binop(INT2FIX(6), '-', mf))));
    if (freqReady && FIXNUM_P(mt)) {
        switch (FIX2LONG(mt)) {
        case 1: call0(self, id_ch_mtr); break;
        case 2: call0(self, id_ch_mttp); break;
        case 3:
            if (!moveTypeCustomDirect(self))
                call0(self, id_ch_mtc);
            break;
        }
    }
    return Qnil;
}

VALUE nCharUpdateIns(int argc, VALUE *, VALUE self) {
    return argc == 0 ? charUpdateInsBody(self) : Qundef;
}

/* Game_Character#update (Insurgence Walk_Run wrapper around base update). */
VALUE nCharUpdateWalk(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE dep = rb_ivar_get(self, iv_ch_dep_events);
    if (RTEST(dep))
        return Qundef; /* rare: dependent events list present, let Ruby handle */
    return charUpdateInsBody(self);
}

/* Game_Character#update (Insurgence HM7 wrapper around Walk_Run). */
VALUE nCharUpdateHm7(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    if (isHm7On())
        return Qundef;
    VALUE dep = rb_ivar_get(self, iv_ch_dep_events);
    if (RTEST(dep))
        return Qundef;
    return charUpdateInsBody(self);
}

/* Game_Character#update (Uranium v17 text). */
VALUE nCharUpdateU(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    if (!RTEST(rd(gvar(gv_game_temp), RD_TEMP_IN_MENU))) {
        if (isJumpingFast(self)) {
            call0(self, id_ch_update_jump);
        } else if (isMovingFast(self)) {
            call0(self, id_ch_update_move);
        } else if (slotOn(g_slot_char_upd_stop)) {
            updateStopDirect(self);
        } else {
            call0(self, id_ch_update_stop);
        }
        VALUE wc = rb_ivar_get(self, iv_ch_wait);
        if (gt0(wc)) {
            rb_ivar_set(self, iv_ch_wait, binop(wc, '-', INT2FIX(1)));
        } else if (RTEST(rb_ivar_get(self, iv_ch_mrf))) {
            if (!moveTypeCustomDirect(self))
                call0(self, id_ch_mtc);
        } else if (!RTEST(rb_ivar_get(self, iv_ch_starting)) && !RTEST(rb_ivar_get(self, iv_c_locked))) {
            VALUE mt = rb_ivar_get(self, iv_ch_move_type);
            if (!FIXNUM_P(mt) || FIX2LONG(mt) != 0) {
                VALUE mf = rb_ivar_get(self, iv_ch_move_freq);
                VALUE sc = rb_ivar_get(self, iv_ch_stop_count);
                double dsc, dmf;
                bool freqReady = (FIXNUM_P(sc) && FIXNUM_P(mf))
                                     ? FIX2LONG(sc) > (40 - FIX2LONG(mf) * 2) * (6 - FIX2LONG(mf))
                                     : (numOf(sc, dsc) && numOf(mf, dmf)
                                            ? dsc > (40.0 - dmf * 2.0) * (6.0 - dmf)
                                            : cmp(sc, ">", binop(binop(INT2FIX(40), '-', binop(mf, '*', INT2FIX(2))), '*',
                                                                 binop(INT2FIX(6), '-', mf))));
                if (freqReady && FIXNUM_P(mt)) {
                    switch (FIX2LONG(mt)) {
                    case 1: call0(self, id_ch_mtr); break;
                    case 2: call0(self, id_ch_mttp); break;
                    case 3:
                        if (!moveTypeCustomDirect(self))
                            call0(self, id_ch_mtc);
                        break;
                    }
                }
            }
        }
    }
    /* update_pattern inline when standard */
    if (!RTEST(rb_ivar_get(self, iv_ch_lock_pattern))) {
        VALUE sc = rb_ivar_get(self, iv_ch_stop_count);
        if (!RTEST(rb_ivar_get(self, iv_ch_step_anime)) && gt0(sc))
            rb_ivar_set(self, iv_ch_anime_count, INT2FIX(20));
        VALUE ac = rb_ivar_get(self, iv_ch_anime_count);
        VALUE ms = rb_ivar_get(self, iv_ch_move_speed);
        double dac, dms;
        bool animOver = (FIXNUM_P(ac) && FIXNUM_P(ms))
                            ? FIX2LONG(ac) > 18 - FIX2LONG(ms) * 3
                            : (numOf(ac, dac) && numOf(ms, dms)
                                   ? dac > 18.0 - dms * 3.0
                                   : cmp(ac, ">", binop(INT2FIX(18), '-', binop(ms, '*', INT2FIX(3)))));
        if (animOver) {
            if (!RTEST(rb_ivar_get(self, iv_ch_step_anime)) && gt0(sc)) {
                rb_ivar_set(self, iv_ch_pattern, rb_ivar_get(self, iv_ch_orig_pattern));
            } else {
                VALUE pat = rb_ivar_get(self, iv_ch_pattern);
                rb_ivar_set(self, iv_ch_pattern, FIXNUM_P(pat) ? INT2FIX((FIX2LONG(pat) + 1) & 3)
                                                               : rb_funcall(binop(pat, '+', INT2FIX(1)), rb_intern("%"), 1, INT2FIX(4)));
            }
            rb_ivar_set(self, iv_ch_anime_count, INT2FIX(0));
        }
    }
    return Qnil;
}

bool charUpdateDirect(VALUE self) {
    if (SPECIAL_CONST_P(self) || RBASIC_CLASS(self) != g_activeClass[g_slot_ev_update])
        return false;
    if (slotOn(g_slot_char_upd_hm7)) {
        if (isHm7On() || RTEST(rb_ivar_get(self, iv_ch_dep_events)))
            return false;
        charUpdateInsBody(self);
        return true;
    }
    if (slotOn(g_slot_char_upd_walk)) {
        if (RTEST(rb_ivar_get(self, iv_ch_dep_events)))
            return false;
        charUpdateInsBody(self);
        return true;
    }
    if (slotOn(g_slot_char_upd_ins)) {
        charUpdateInsBody(self);
        return true;
    }
    if (slotOn(g_slot_char_upd_u)) {
        nCharUpdateU(0, nullptr, self);
        return true;
    }
    return false;
}

/* Game_Event#refresh Particle + HM7 wrappers (Insurgence 1.2.7). */
static inline VALUE eventRefreshParticleDirect(VALUE self) {
    VALUE r = nEventRefreshIns(0, nullptr, self);
    if (r == Qundef)
        call0(self, id_nf_particles_refresh);
    rb_ivar_set(self, iv_ev_pe_refresh, Qtrue);
    return Qtrue;
}

VALUE nEventRefreshParticle(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    return eventRefreshParticleDirect(self);
}

static inline VALUE eventRefreshHm7Direct(VALUE self) {
    /* hm7 is only installed when WRAPPER_REQUIRES confirmed particle16 was underneath it. */
    eventRefreshParticleDirect(self);
    VALUE page = rb_ivar_get(self, iv_ev_page);
    if (!NIL_P(page)) {
        if (slotOn(g_slot_ev_check_cmds)) {
            VALUE list = rb_ivar_get(page, iv_ip_list);
            if (RB_TYPE_P(list, T_ARRAY) && !NIL_P(g_ccCache)) {
                VALUE hit = rb_hash_lookup2(g_ccCache, list, Qnil);
                if (!NIL_P(hit) && RARRAY_AREF(hit, 0) == LONG2FIX(RARRAY_LEN(list))) {
                    VALUE ops = RARRAY_AREF(hit, 1);
                    if (RARRAY_LEN(ops) == 0) {
                        rb_ivar_set(self, iv_ev_altitude, INT2FIX(0));
                        rb_ivar_set(self, iv_ev_floating, Qfalse);
                        return Qnil;
                    }
                }
            }
            if (nCheckCommands(1, &page, self) == Qundef)
                rb_funcallv(self, id_check_commands, 1, &page);
        } else {
            rb_funcallv(self, id_check_commands, 1, &page);
        }
    }
    return Qnil;
}

VALUE nEventRefreshHm7(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    return eventRefreshHm7Direct(self);
}

VALUE eventRefreshDirect(VALUE self) {
    if (slotMatch(g_slot_ev_refresh_hm7, self))
        return eventRefreshHm7Direct(self);
    if (slotMatch(g_slot_ev_refresh_part, self))
        return eventRefreshParticleDirect(self);
    if (slotMatch(g_slot_ev_refresh_ins, self))
        return nEventRefreshIns(0, nullptr, self);
    return Qundef;
}

/* Game_CommonEvent#update (stock Essentials v16). Most common events have @interpreter == nil. */
static inline VALUE commonEventUpdateDirect(VALUE self) {
    VALUE interp = rb_ivar_get(self, iv_c_interpreter);
    if (NIL_P(interp))
        return Qnil;
    bool running = slotMatch(g_slot_ip_running, interp) ? !NIL_P(rb_ivar_get(interp, iv_ip_list))
                                                        : RTEST(call0(interp, id_c_running));
    if (!running) {
        VALUE args[2] = {call0(self, id_ce_list), INT2FIX(0)};
        if (slotMatch(g_slot_ip_setup, interp))
            nIpSetup(2, args, interp);
        else
            rb_funcallv(interp, id_c_setup, 2, args);
    }
    bool ipIns = slotMatch(g_slot_ip_update_ins, interp);
    bool ipV16 = !ipIns && slotMatch(g_slot_ip_update_v16, interp);
    if (ipIns || ipV16) {
        UpdateArgs a{interp, ipIns};
        return rb_rescue2(ipUpdateLoop, reinterpret_cast<VALUE>(&a), ipStopIteration, Qnil,
                          rb_eStopIteration, (VALUE)0);
    }
    return call0(interp, id_c_update);
}

VALUE nCommonEventUpdate(int argc, VALUE *, VALUE self) {
    return argc == 0 ? commonEventUpdateDirect(self) : Qundef;
}

/* hash.values: a copy to walk while event code may add to the hash (the Ruby texts' .values). */
static int hashValuesPushCb(VALUE, VALUE v, VALUE ary) {
    rb_ary_push(ary, v);
    return ST_CONTINUE;
}
static VALUE hashValuesSnapshot(VALUE h) {
    VALUE ary = rb_ary_new_capa((long)RHASH_SIZE(h));
    rb_hash_foreach(h, hashValuesPushCb, ary);
    return ary;
}

/* Game_Map#refresh (Insurgence & Uranium): walks copies of @events and @common_events. */
static int mapRefreshEvCb(VALUE, VALUE ev, VALUE) {
    if (eventRefreshDirect(ev) == Qundef)
        call0(ev, id_c_refresh);
    return ST_CONTINUE;
}
static int mapRefreshCeCb(VALUE, VALUE ce, VALUE) {
    call0(ce, id_c_refresh);
    return ST_CONTINUE;
}

static inline VALUE mapRefreshDirect(VALUE self) {
    VALUE mapId = rb_ivar_get(self, iv_map_id);
    if (FIXNUM_P(mapId) ? FIX2LONG(mapId) > 0 : gt0(mapId)) {
        VALUE evs = rb_ivar_get(self, g_readers[RD_MAP_EVENTS].ivar);
        if (RB_TYPE_P(evs, T_HASH) && RBASIC_CLASS(evs) == rb_cHash) {
            /* A snapshot, like the Ruby text's @events.values: a refresh may add events. */
            VALUE vals = hashValuesSnapshot(evs);
            for (long i = 0; i < RARRAY_LEN(vals); ++i)
                mapRefreshEvCb(Qnil, RARRAY_AREF(vals, i), 0);
        } else {
            VALUE vals = call0(evs, id_ip_values);
            for (long i = 0; i < RARRAY_LEN(vals); ++i) {
                VALUE ev = RARRAY_AREF(vals, i);
                if (eventRefreshDirect(ev) == Qundef)
                    call0(ev, id_c_refresh);
            }
        }
        VALUE ces = rb_ivar_get(self, iv_gm_common_events);
        if (RB_TYPE_P(ces, T_HASH) && RBASIC_CLASS(ces) == rb_cHash) {
            VALUE vals = hashValuesSnapshot(ces);
            for (long i = 0; i < RARRAY_LEN(vals); ++i)
                mapRefreshCeCb(Qnil, RARRAY_AREF(vals, i), 0);
        } else if (!NIL_P(ces)) {
            VALUE vals = call0(ces, id_ip_values);
            for (long i = 0; i < RARRAY_LEN(vals); ++i)
                call0(RARRAY_AREF(vals, i), id_c_refresh);
        }
    }
    rb_ivar_set(self, g_readers[RD_MAP_NEED_REFRESH].ivar, Qfalse);
    return Qfalse;
}

VALUE nMapRefresh(int argc, VALUE *, VALUE self) {
    return argc == 0 ? mapRefreshDirect(self) : Qundef;
}

/* Game_Map#update (Insurgence & Uranium). Iterates @events Hash directly (no .values Array)
 * and dispatches in_range? + Game_Event#update directly in C. */
struct MapUpdCtx {
    VALUE map;
    bool uranium;
    bool allInRange;
    double x0, x1, y0, y1;
};

static int mapUpdEvCb(VALUE, VALUE ev, VALUE arg) {
    const MapUpdCtx *ctx = reinterpret_cast<const MapUpdCtx *>(arg);
    bool run = false;
    VALUE trig = rd(ev, RD_EV_TRIGGER);
    if (FIXNUM_P(trig)) {
        long t = FIX2LONG(trig);
        if (t == 3 || t == 4)
            run = true;
    }
    if (!run && ctx->uranium && RTEST(rd(ev, RD_EVENT_MRF)))
        run = true;
    if (!run) {
        if (ctx->allInRange) {
            run = true;
        } else {
            double rx, ry;
            if (numOf(rd(ev, RD_EV_REAL_X), rx) && numOf(rd(ev, RD_EV_REAL_Y), ry)) {
                run = !(rx <= ctx->x0 || rx >= ctx->x1 || ry <= ctx->y0 || ry >= ctx->y1);
            } else {
                VALUE r = rb_funcallv(ctx->map, rb_intern("in_range?"), 1, &ev);
                run = RTEST(r);
            }
        }
    }
    if (run) {
        if (!slotMatch(g_slot_ev_update, ev) || eventUpdateDirect(ev, false) == Qundef)
            call0(ev, id_c_update);
    }
    return ST_CONTINUE;
}

static int mapUpdCeCb(VALUE, VALUE ce, VALUE) {
    if (slotMatch(g_slot_ce_update, ce))
        commonEventUpdateDirect(ce);
    else
        call0(ce, id_c_update);
    return ST_CONTINUE;
}

static VALUE mapUpdateBody(VALUE self, bool uranium) {
    VALUE mf = gvar(gv_MapFactory);
    if (RTEST(mf)) {
        VALUE maps = call0(mf, id_gm_maps);
        if (RB_TYPE_P(maps, T_ARRAY)) {
            for (long i = 0; i < RARRAY_LEN(maps); ++i) {
                VALUE m = RARRAY_AREF(maps, i);
                if (RTEST(rd(m, RD_MAP_NEED_REFRESH))) {
                    if (slotMatch(g_slot_map_refresh, m))
                        mapRefreshDirect(m);
                    else
                        call0(m, id_gm_refresh);
                }
            }
        }
        call0(mf, id_gm_setCurrentMap);
    }
    VALUE sr = rb_ivar_get(self, iv_gm_scroll_rest);
    if (gt0(sr)) {
        VALUE sp = rb_ivar_get(self, iv_gm_scroll_speed);
        VALUE dist = FIXNUM_P(sp) && FIX2LONG(sp) >= 0 && FIX2LONG(sp) < 20
                         ? LONG2FIX(1L << FIX2LONG(sp))
                         : rb_funcall(INT2FIX(2), rb_intern("**"), 1, sp);
        VALUE sd = rb_ivar_get(self, iv_gm_scroll_dir);
        if (FIXNUM_P(sd)) {
            switch (FIX2LONG(sd)) {
            case 2: rb_funcallv(self, id_gm_scroll_d, 1, &dist); break;
            case 4: rb_funcallv(self, id_gm_scroll_l, 1, &dist); break;
            case 6: rb_funcallv(self, id_gm_scroll_r, 1, &dist); break;
            case 8: rb_funcallv(self, id_gm_scroll_u, 1, &dist); break;
            }
        }
        rb_ivar_set(self, iv_gm_scroll_rest, binop(sr, '-', dist));
    }
    /* Precompute in_range? bounds once for all events on this map. */
    MapUpdCtx ctx{self, uranium, false, 0, 0, 0, 0};
    int irSlot = uranium ? g_slot_map_in_range_u : g_slot_map_in_range_c;
    bool irFast = slotMatch(irSlot, self);
    if (irFast) {
        VALUE ps = gvar(gv_PokemonSystem);
        VALUE tm = slotMatch(g_slot_tilemap, ps) ? nTilemap(0, nullptr, ps) : call0(ps, id_tilemap);
        if (FIXNUM_P(tm) && FIX2LONG(tm) == 2) {
            ctx.allInRange = true;
        } else if (FIXNUM_P(tm)) {
            double dx, dy;
            if (numOf(rd(self, RD_MAP_DISPLAY_X), dx) && numOf(rd(self, RD_MAP_DISPLAY_Y), dy)) {
                double w4 = (double)(shState->graphics().width() * 4);
                double h4 = (double)(shState->graphics().height() * 4);
                double b = uranium ? (192.0 * 4.0) : 256.0;
                ctx.x0 = dx - b;
                ctx.y0 = dy - b;
                ctx.x1 = uranium ? ((dx + w4) + b) : (dx + (w4 + b));
                ctx.y1 = uranium ? ((dy + h4) + b) : (dy + (h4 + b));
            } else {
                irFast = false;
            }
        } else {
            irFast = false;
        }
    }
    VALUE evs = rb_ivar_get(self, g_readers[RD_MAP_EVENTS].ivar);
    if (irFast && RB_TYPE_P(evs, T_HASH) && RBASIC_CLASS(evs) == rb_cHash) {
        /* A snapshot, like the Ruby text's @events.values: an event script may spawn events
         * (Uranium's Gym 8 puzzle, spawn_event), which a live hash walk refuses. */
        VALUE vals = hashValuesSnapshot(evs);
        for (long i = 0; i < RARRAY_LEN(vals); ++i)
            mapUpdEvCb(Qnil, RARRAY_AREF(vals, i), reinterpret_cast<VALUE>(&ctx));
    } else {
        VALUE vals = call0(evs, id_ip_values);
        ID id_ir = rb_intern("in_range?");
        for (long i = 0; i < RARRAY_LEN(vals); ++i) {
            VALUE ev = RARRAY_AREF(vals, i);
            VALUE trig = rd(ev, RD_EV_TRIGGER);
            bool run = (FIXNUM_P(trig) && (FIX2LONG(trig) == 3 || FIX2LONG(trig) == 4)) ||
                       (uranium && RTEST(rd(ev, RD_EVENT_MRF))) ||
                       RTEST(rb_funcallv(self, id_ir, 1, &ev));
            if (run) {
                if (!slotMatch(g_slot_ev_update, ev) || eventUpdateDirect(ev, false) == Qundef)
                    call0(ev, id_c_update);
            }
        }
    }
    VALUE ces = rb_ivar_get(self, iv_gm_common_events);
    if (RB_TYPE_P(ces, T_HASH) && RBASIC_CLASS(ces) == rb_cHash) {
        VALUE vals = hashValuesSnapshot(ces);
        for (long i = 0; i < RARRAY_LEN(vals); ++i)
            mapUpdCeCb(Qnil, RARRAY_AREF(vals, i), 0);
    } else if (!NIL_P(ces)) {
        VALUE vals = call0(ces, id_ip_values);
        for (long i = 0; i < RARRAY_LEN(vals); ++i) {
            VALUE ce = RARRAY_AREF(vals, i);
            if (slotMatch(g_slot_ce_update, ce))
                commonEventUpdateDirect(ce);
            else
                call0(ce, id_c_update);
        }
    }
    /* Fog scrolling & transitions (usually sx=0, sy=0, durations=0). */
    VALUE sx = rb_ivar_get(self, iv_gm_fog_sx), sy = rb_ivar_get(self, iv_gm_fog_sy);
    if (!(FIXNUM_P(sx) && FIX2LONG(sx) == 0)) {
        double ox = 0, dsx = 0;
        if (numOf(rb_ivar_get(self, iv_gm_fog_ox), ox) && numOf(sx, dsx))
            rb_ivar_set(self, iv_gm_fog_ox, DBL2NUM(ox - dsx / 8.0));
        else
            rb_ivar_set(self, iv_gm_fog_ox, rb_funcall(rb_ivar_get(self, iv_gm_fog_ox), id_ip_minus, 1,
                                                       rb_funcall(sx, rb_intern("/"), 1, DBL2NUM(8.0))));
    }
    if (!(FIXNUM_P(sy) && FIX2LONG(sy) == 0)) {
        double oy = 0, dsy = 0;
        if (numOf(rb_ivar_get(self, iv_gm_fog_oy), oy) && numOf(sy, dsy))
            rb_ivar_set(self, iv_gm_fog_oy, DBL2NUM(oy - dsy / 8.0));
        else
            rb_ivar_set(self, iv_gm_fog_oy, rb_funcall(rb_ivar_get(self, iv_gm_fog_oy), id_ip_minus, 1,
                                                       rb_funcall(sy, rb_intern("/"), 1, DBL2NUM(8.0))));
    }
    VALUE ftd = rb_ivar_get(self, iv_gm_fog_tone_dur);
    if (FIXNUM_P(ftd) ? FIX2LONG(ftd) >= 1 : cmp(ftd, ">=", INT2FIX(1))) {
        double d = FIXNUM_P(ftd) ? (double)FIX2LONG(ftd) : RFLOAT_VALUE(ftd);
        VALUE ft = rb_ivar_get(self, rb_intern("@fog_tone"));
        VALUE tgt = rb_ivar_get(self, rb_intern("@fog_tone_target"));
        double r = (RFLOAT_VALUE(call0(ft, id_red)) * (d - 1) + RFLOAT_VALUE(call0(tgt, id_red))) / d;
        double g = (RFLOAT_VALUE(call0(ft, id_green)) * (d - 1) + RFLOAT_VALUE(call0(tgt, id_green))) / d;
        double b = (RFLOAT_VALUE(call0(ft, id_blue)) * (d - 1) + RFLOAT_VALUE(call0(tgt, id_blue))) / d;
        double gr = (RFLOAT_VALUE(call0(ft, id_gray)) * (d - 1) + RFLOAT_VALUE(call0(tgt, id_gray))) / d;
        VALUE ta[4] = {DBL2NUM(r), DBL2NUM(g), DBL2NUM(b), DBL2NUM(gr)};
        rb_funcallv(ft, id_set, 4, ta);
        rb_ivar_set(self, iv_gm_fog_tone_dur, binop(ftd, '-', INT2FIX(1)));
    }
    VALUE fod = rb_ivar_get(self, iv_gm_fog_op_dur);
    if (FIXNUM_P(fod) ? FIX2LONG(fod) >= 1 : cmp(fod, ">=", INT2FIX(1))) {
        double d = FIXNUM_P(fod) ? (double)FIX2LONG(fod) : RFLOAT_VALUE(fod);
        double cur = 0, tgt = 0;
        if (numOf(rb_ivar_get(self, rb_intern("@fog_opacity")), cur) &&
            numOf(rb_ivar_get(self, rb_intern("@fog_opacity_target")), tgt))
            rb_ivar_set(self, rb_intern("@fog_opacity"), DBL2NUM((cur * (d - 1) + tgt) / d));
        rb_ivar_set(self, iv_gm_fog_op_dur, binop(fod, '-', INT2FIX(1)));
    }
    return Qnil;
}

VALUE nMapUpdateIns(int argc, VALUE *, VALUE self) { return argc == 0 ? mapUpdateBody(self, false) : Qundef; }
VALUE nMapUpdateU(int argc, VALUE *, VALUE self) { return argc == 0 ? mapUpdateBody(self, true) : Qundef; }

/* ------------------------------------------------------------------ */
/* Pillar 1: SpriteAnimation, RPG::Sprite, DayNightTint (Insurgence),
 * Game_Character#screen_x/y/z, Sprite_Character#update (direct C++ Sprite*),
 * and Spriteset_Map#update (batched C++ character + reflection loops). */

static inline void spriteAnimClearDirect() {
    static ConstCache ccSa;
    VALUE sa = cachedConst(ccSa, rb_cObject, id_SpriteAnimation);
    VALUE a = rb_cvar_get(sa, id_cv_animations);
    if (RB_TYPE_P(a, T_ARRAY) && RARRAY_LEN(a) > 0)
        rb_ary_clear(a);
}

VALUE nSpriteAnimClear(int argc, VALUE *, VALUE) {
    if (argc != 0)
        return Qundef;
    spriteAnimClearDirect();
    return Qnil;
}

/* Fast RPG::Sprite#update when no damage/whiten/appear/escape/collapse/blink/animations active. */
static inline bool rpgSpriteUpdateDirect(VALUE self, bool clearAnim = true) {
    if (!slotOn(g_slot_rpg_upd))
        return false;
    VALUE d;
    d = rb_ivar_get(self, iv_rs_whiten); if (!FIXNUM_P(d) || FIX2LONG(d) > 0) return false;
    d = rb_ivar_get(self, iv_rs_appear); if (!FIXNUM_P(d) || FIX2LONG(d) > 0) return false;
    d = rb_ivar_get(self, iv_rs_escape); if (!FIXNUM_P(d) || FIX2LONG(d) > 0) return false;
    d = rb_ivar_get(self, iv_rs_collapse); if (!FIXNUM_P(d) || FIX2LONG(d) > 0) return false;
    d = rb_ivar_get(self, iv_rs_damage); if (!FIXNUM_P(d) || FIX2LONG(d) > 0) return false;
    if (RTEST(rb_ivar_get(self, iv_rs_blink))) return false;
    VALUE a1 = rb_ivar_get(self, iv_animations);
    VALUE a2 = rb_ivar_get(self, iv_loopAnimations);
    if (!RB_TYPE_P(a1, T_ARRAY) || RARRAY_LEN(a1) > 0 || !RB_TYPE_P(a2, T_ARRAY) || RARRAY_LEN(a2) > 0)
        return false;
    if (plainSprite(self)) {
        Sprite *s = static_cast<Sprite *>(RTYPEDDATA_DATA(self));
        if (!s || s->isDisposed())
            return false;
        if (s->isFlashing() || s->getWaveSpeed() != 0) {
            GFX_LOCK;
            s->update();
            GFX_UNLOCK;
        }
    } else {
        rb_call_super(0, nullptr);
    }
    if (clearAnim) {
        if (slotOn(g_slot_sa_clear))
            spriteAnimClearDirect();
        else {
            static ConstCache ccSa;
            call0(cachedConst(ccSa, rb_cObject, id_SpriteAnimation), id_sa_clear);
        }
    }
    return true;
}

VALUE nRpgSpriteUpdate(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    return rpgSpriteUpdateDirect(self) ? Qnil : Qundef;
}

/* Insurgence PBDayNight.getTone: returns cachedTone while @dayNightToneLastUpdate == frame_count. */
VALUE nGetToneIns(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE ps = gvar(gv_PokemonSystem);
    VALUE ad = rd(ps, RD_PS_ALWAYSDAY2);
    if (FIXNUM_P(ad) && FIX2LONG(ad) == 1)
        return Qundef; /* returns Tone.new(0,0,0) */
    VALUE ct = rb_ivar_get(self, rb_intern("@cachedTone"));
    if (!RTEST(ct))
        return Qundef;
    VALUE last = rb_ivar_get(self, rb_intern("@dayNightToneLastUpdate"));
    if (!FIXNUM_P(last) || FIX2LONG(last) != shState->graphics().getFrameCount())
        return Qundef;
    return ct;
}

struct FrameTint {
    bool active;   /* $scene.is_a?(Scene_Map) */
    bool tilemap0; /* $PokemonSystem.tilemap == 0 */
    double r, g, b, gr;
};

static FrameTint computeFrameTintIns(VALUE caller) {
    FrameTint ft{false, false, 0, 0, 0, 0};
    static ConstCache ccScene, ccMetaOut, ccDayNight;
    VALUE sc = gvar(gv_scene);
    VALUE scCls = cachedConst(ccScene, rb_cObject, id_Scene_Map);
    if (!RTEST(rb_obj_is_kind_of(sc, scCls)))
        return ft;
    ft.active = true;
    VALUE ps = gvar(gv_PokemonSystem);
    VALUE tm = slotMatch(g_slot_tilemap, ps) ? nTilemap(0, nullptr, ps) : call0(ps, id_tilemap);
    ft.tilemap0 = FIXNUM_P(tm) && FIX2LONG(tm) == 0;
    if (ft.tilemap0)
        return ft;
    if (rb_respond_to(ps, g_readers[RD_PS_ALWAYSDAY2].mid)) {
        VALUE ad = rd(ps, RD_PS_ALWAYSDAY2);
        if (FIXNUM_P(ad) && FIX2LONG(ad) == 1)
            return ft;
    }
    VALUE gm = gvar(gv_game_map);
    if (!RTEST(gm))
        return ft;
    VALUE mid = rd(gm, RD_MAP_ID);
    VALUE mo = cachedConst(ccMetaOut, rb_cObject, id_MetadataOutdoor);
    VALUE args[2] = {mid, mo};
    VALUE out = slotOn(g_slot_get_meta) ? nGetMeta(2, args, caller) : rb_funcallv(caller, rb_intern("pbGetMetadata"), 2, args);
    if (out == Qundef)
        out = rb_funcallv(caller, rb_intern("pbGetMetadata"), 2, args);
    if (RTEST(out)) {
        VALUE dn = cachedConst(ccDayNight, rb_cObject, id_PBDayNight);
        VALUE tone = slotOn(g_slot_get_tone_ins) ? nGetToneIns(0, nullptr, dn) : call0(dn, id_getTone);
        if (tone == Qundef)
            tone = call0(dn, id_getTone);
        if (rb_typeddata_is_kind_of(tone, &ToneType)) {
            Tone *t = static_cast<Tone *>(RTYPEDDATA_DATA(tone));
            if (t) {
                ft.r = t->red; ft.g = t->green; ft.b = t->blue; ft.gr = t->gray;
                return ft;
            }
        }
        numOf(call0(tone, id_red), ft.r);
        numOf(call0(tone, id_green), ft.g);
        numOf(call0(tone, id_blue), ft.b);
        numOf(call0(tone, id_gray), ft.gr);
    }
    return ft;
}

VALUE nTintIns(int argc, VALUE *argv, VALUE self) {
    if (argc != 1)
        return Qundef;
    VALUE obj = argv[0];
    FrameTint ft = computeFrameTintIns(self);
    if (!ft.active)
        return Qnil;
    if (rb_typeddata_is_kind_of(obj, &SpriteType) && plainSprite(obj)) {
        Sprite *s = static_cast<Sprite *>(RTYPEDDATA_DATA(obj));
        if (s && !s->isDisposed()) {
            Tone &tn = s->getTone();
            if (tn.red != ft.r || tn.green != ft.g || tn.blue != ft.b || tn.gray != ft.gr) {
                GFX_LOCK;
                tn.set(ft.r, ft.g, ft.b, ft.gr);
                GFX_UNLOCK;
            }
            return Qnil;
        }
    }
    VALUE t = call0(obj, id_tone);
    VALUE v[4] = {DBL2NUM(ft.r), DBL2NUM(ft.g), DBL2NUM(ft.b), DBL2NUM(ft.gr)};
    return rb_funcallv(t, id_set, 4, v);
}

/* Game_Character#screen_x, #screen_y, #screen_z (Insurgence & Uranium). */
static inline VALUE charMapFast(VALUE ch) {
    if (slotOn(g_slot_char_map)) {
        VALUE m = rb_ivar_get(ch, iv_map);
        return RTEST(m) ? m : gvar(gv_game_map);
    }
    return call0(ch, id_map);
}

static inline long floorDiv4(long v) { return v >> 2; } /* exact for arithmetic right shift on 2's complement */

static inline bool charScreenCoords(VALUE ch, long height, long &outX, long &outY, long &outZ,
                                    bool &xFloat, double &outFx, bool &yFloat, double &outFy) {
    VALUE m = charMapFast(ch);
    VALUE rx = rb_ivar_get(ch, iv_c_real_x), ry = rb_ivar_get(ch, iv_c_real_y);
    VALUE dx = rd(m, RD_MAP_DISPLAY_X), dy = rd(m, RD_MAP_DISPLAY_Y);
    VALUE tw = gameMapConst(id_c_TILEWIDTH), th = gameMapConst(id_c_TILEHEIGHT);
    if (!FIXNUM_P(tw) || !FIXNUM_P(th))
        return false;
    long ltw = FIX2LONG(tw), lth = FIX2LONG(th);
    if (FIXNUM_P(rx) && FIXNUM_P(dx)) {
        xFloat = false;
        outX = floorDiv4(FIX2LONG(rx) - FIX2LONG(dx) + 3) + (ltw / 2);
        outFx = (double)outX;
    } else {
        double drx, ddx;
        if (!numOf(rx, drx) || !numOf(dx, ddx))
            return false;
        xFloat = true;
        outFx = (drx - ddx + 3.0) / 4.0 + (double)(ltw / 2);
        outX = (long)outFx; /* matches NUM2INT truncation in Sprite#x= */
    }
    long baseY;
    double dBaseY;
    if (FIXNUM_P(ry) && FIXNUM_P(dy)) {
        yFloat = false;
        baseY = floorDiv4(FIX2LONG(ry) - FIX2LONG(dy) + 3);
        dBaseY = (double)baseY;
    } else {
        double dry, ddy;
        if (!numOf(ry, dry) || !numOf(dy, ddy))
            return false;
        yFloat = true;
        dBaseY = (dry - ddy + 3.0) / 4.0;
        baseY = (long)dBaseY;
    }
    VALUE jc = rb_ivar_get(ch, iv_c_jump_count);
    if (!FIXNUM_P(jc))
        return false;
    long jOff = 0;
    if (FIX2LONG(jc) > 0) {
        VALUE jp = rb_ivar_get(ch, iv_ch_jump_peak);
        if (!FIXNUM_P(jp))
            return false;
        long jcl = FIX2LONG(jc), jpl = FIX2LONG(jp);
        long n = jcl >= jpl ? (jcl - jpl) : (jpl - jcl);
        jOff = (jpl * jpl - n * n) / 2;
    }
    if (!yFloat) {
        outY = baseY + lth - jOff;
        outFy = (double)outY;
    } else {
        outFy = dBaseY + (double)lth - (double)jOff;
        outY = (long)outFy;
    }
    if (RTEST(rb_ivar_get(ch, iv_always_on_top))) {
        outZ = 999;
    } else {
        VALUE tid = rb_ivar_get(ch, iv_tile_id);
        if (!FIXNUM_P(tid))
            return false;
        long ltid = FIX2LONG(tid);
        long extra = 0;
        if (ltid > 0) {
            VALUE pr = rd(m, RD_MAP_PRIORITIES);
            VALUE pv = tableAt(pr, tid, Qnil, Qnil, 1);
            if (!FIXNUM_P(pv))
                return false;
            extra = FIX2LONG(pv) * 32;
        } else {
            extra = (height > 32 ? 31 : 0);
        }
        outZ = yFloat ? (long)(dBaseY + 32.0 + (double)extra) : (baseY + 32 + extra);
    }
    return true;
}

VALUE nCharScreenX(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE m = charMapFast(self);
    VALUE rx = rb_ivar_get(self, iv_c_real_x), dx = rd(m, RD_MAP_DISPLAY_X);
    VALUE tw = gameMapConst(id_c_TILEWIDTH);
    if (!FIXNUM_P(tw))
        return Qundef;
    if (FIXNUM_P(rx) && FIXNUM_P(dx))
        return LONG2FIX(floorDiv4(FIX2LONG(rx) - FIX2LONG(dx) + 3) + (FIX2LONG(tw) / 2));
    double drx, ddx;
    if (numOf(rx, drx) && numOf(dx, ddx))
        return DBL2NUM((drx - ddx + 3.0) / 4.0 + (double)(FIX2LONG(tw) / 2));
    return Qundef;
}

VALUE nCharScreenY(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE m = charMapFast(self);
    VALUE ry = rb_ivar_get(self, iv_c_real_y), dy = rd(m, RD_MAP_DISPLAY_Y);
    VALUE th = gameMapConst(id_c_TILEHEIGHT), jc = rb_ivar_get(self, iv_c_jump_count);
    if (!FIXNUM_P(th) || !FIXNUM_P(jc))
        return Qundef;
    long jOff = 0;
    if (FIX2LONG(jc) > 0) {
        VALUE jp = rb_ivar_get(self, iv_ch_jump_peak);
        if (!FIXNUM_P(jp))
            return Qundef;
        long jcl = FIX2LONG(jc), jpl = FIX2LONG(jp);
        long n = jcl >= jpl ? (jcl - jpl) : (jpl - jcl);
        jOff = (jpl * jpl - n * n) / 2;
    }
    if (FIXNUM_P(ry) && FIXNUM_P(dy))
        return LONG2FIX(floorDiv4(FIX2LONG(ry) - FIX2LONG(dy) + 3) + FIX2LONG(th) - jOff);
    double dry, ddy;
    if (numOf(ry, dry) && numOf(dy, ddy))
        return DBL2NUM((dry - ddy + 3.0) / 4.0 + (double)FIX2LONG(th) - (double)jOff);
    return Qundef;
}

VALUE nCharScreenYHm7(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    if (isHm7On())
        return Qundef;
    return nCharScreenY(0, nullptr, self);
}

VALUE nCharScreenZ(int argc, VALUE *argv, VALUE self) {
    if (argc > 1)
        return Qundef;
    if (RTEST(rb_ivar_get(self, iv_always_on_top)))
        return INT2FIX(999);
    VALUE m = charMapFast(self);
    VALUE ry = rb_ivar_get(self, iv_c_real_y), dy = rd(m, RD_MAP_DISPLAY_Y);
    VALUE tid = rb_ivar_get(self, iv_tile_id);
    VALUE vh = argc == 1 ? argv[0] : INT2FIX(0);
    if (!FIXNUM_P(tid) || !FIXNUM_P(vh))
        return Qundef;
    long extra;
    if (FIX2LONG(tid) > 0) {
        VALUE pv = tableAt(rd(m, RD_MAP_PRIORITIES), tid, Qnil, Qnil, 1);
        if (!FIXNUM_P(pv))
            return Qundef;
        extra = FIX2LONG(pv) * 32;
    } else {
        extra = (FIX2LONG(vh) > 32 ? 31 : 0);
    }
    if (FIXNUM_P(ry) && FIXNUM_P(dy))
        return LONG2FIX(floorDiv4(FIX2LONG(ry) - FIX2LONG(dy) + 3) + 32 + extra);
    double dry, ddy;
    if (numOf(ry, dry) && numOf(dy, ddy))
        return DBL2NUM((dry - ddy + 3.0) / 4.0 + 32.0 + (double)extra);
    return Qundef;
}

/* Static GifBitmap check: for non-GIF character sheets (@gifbitmaps.length == 1 && !@disposed),
 * AnimatedBitmap#update is a no-op and #bitmap returns @gifbitmaps[0]. */
static inline VALUE animatedBitmapFast(VALUE cb) {
    static ConstCache ccAb, ccGb;
    if (SPECIAL_CONST_P(cb))
        return Qundef;
    VALUE abCls = cachedConst(ccAb, rb_cObject, id_AnimatedBitmap);
    if (RBASIC_CLASS(cb) != abCls)
        return Qundef;
    VALUE inner = rb_ivar_get(cb, iv_ab_bitmap);
    if (SPECIAL_CONST_P(inner))
        return Qundef;
    VALUE gbCls = cachedConst(ccGb, rb_cObject, id_GifBitmap);
    if (RBASIC_CLASS(inner) != gbCls)
        return Qundef;
    if (RTEST(rb_ivar_get(inner, iv_gb_disposed)))
        return Qundef;
    VALUE arr = rb_ivar_get(inner, iv_gb_gifbitmaps);
    if (!RB_TYPE_P(arr, T_ARRAY) || RARRAY_LEN(arr) != 1)
        return Qundef;
    return RARRAY_AREF(arr, 0);
}

/* Direct C++ bush_depth (classic) without Ruby dispatch. */
static inline long bushDepthClassicFast(VALUE ch) {
    VALUE tile = rb_ivar_get(ch, iv_tile_id), jump = rb_ivar_get(ch, iv_jump_count);
    if (!FIXNUM_P(tile) || !FIXNUM_P(jump))
        return -1;
    if (FIX2LONG(tile) > 0 || RTEST(rb_ivar_get(ch, iv_always_on_top)) || FIX2LONG(jump) > 0)
        return 0;
    VALUE m = charMapFast(ch);
    if (slotMatch(g_slot_bush_map, m)) {
        VALUE x = rb_ivar_get(ch, iv_x), y = rb_ivar_get(ch, iv_y);
        VALUE r = bushCheck(m, x, y, false);
        if (r == Qundef)
            return -1;
        return RTEST(r) ? 12 : 0;
    }
    return -1;
}

/* Direct-mapped cache for stationary plain Game_Event sprites (skips bushDepth,
 * screen coord math, RegularTone checks, and resized* ivar reads when unchanged). */
struct ScStationaryEntry {
    VALUE self;
    Sprite *sp;
    VALUE ch;
    VALUE bmp;
    VALUE tile;
    VALUE name;
    VALUE hue;
    VALUE realX;
    VALUE realY;
    VALUE x;
    VALUE y;
    VALUE dir;
    VALUE pat;
    VALUE op;
    VALUE bt;
    VALUE trans;
    VALUE jump;
    VALUE bob;
    VALUE mapId;
    VALUE dispX;
    VALUE dispY;
    int spX, spY, spZ;
    bool spVis;
    bool ftActive, ftTilemap0;
    double ftR, ftG, ftB, ftGr;
    uint32_t fc;
    uint8_t variant; /* 1 = ins, 2 = uranium */
};
static ScStationaryEntry g_scCache[2048];

static inline bool scStationaryHit(VALUE self, VALUE ch, const FrameTint *ft, uint8_t variant,
                                   uint32_t fc, VALUE chTile, VALUE chName, VALUE chHue) {
    if (!plainSprite(self) || !factorIs100() || NIL_P(rb_attr_get(self, iv_viewport_hidden)))
        return false;
    Sprite *sp = static_cast<Sprite *>(RTYPEDDATA_DATA(self));
    if (!sp || sp->isDisposed())
        return false;
    const size_t idx = (((uintptr_t)self >> 4) ^ ((uintptr_t)self >> 13)) & 2047u;
    const ScStationaryEntry &e = g_scCache[idx];
    if (e.self != self || e.sp != sp || e.ch != ch || e.variant != variant)
        return false;
    if ((fc - e.fc) >= (45u + (uint32_t)(idx & 31u)))
        return false;
    if (e.tile != chTile || e.name != chName || e.hue != chHue)
        return false;
    if (e.bmp != rb_attr_get(self, iv_bitmap_hidden))
        return false;
    if (sp->getX() != e.spX || sp->getY() != e.spY || sp->getZ() != e.spZ || sp->getVisible() != e.spVis)
        return false;
    if (e.realX != rb_ivar_get(ch, iv_c_real_x) || e.realY != rb_ivar_get(ch, iv_c_real_y) ||
        e.x != rb_ivar_get(ch, iv_x) || e.y != rb_ivar_get(ch, iv_y) ||
        e.dir != rb_ivar_get(ch, iv_direction) || e.pat != rb_ivar_get(ch, iv_ch_pattern) ||
        e.op != rb_ivar_get(ch, iv_ch_opacity) || e.bt != rb_ivar_get(ch, iv_ch_blend_type) ||
        e.trans != rb_ivar_get(ch, g_readers[RD_EV_TRANSPARENT].ivar) ||
        e.jump != rb_ivar_get(ch, iv_jump_count))
        return false;
    if (variant == 2 && e.bob != rb_ivar_get(ch, iv_bob_height))
        return false;
    VALUE aid = rb_ivar_get(ch, g_readers[RD_EV_ANIM_ID].ivar);
    if (aid != INT2FIX(0))
        return false;
    VALUE m = charMapFast(ch);
    if (SPECIAL_CONST_P(m))
        return false;
    if (e.mapId != rd(m, RD_MAP_ID) || e.dispX != rd(m, RD_MAP_DISPLAY_X) ||
        e.dispY != rd(m, RD_MAP_DISPLAY_Y))
        return false;
    if (ft && (e.ftActive != ft->active || e.ftTilemap0 != ft->tilemap0 ||
               e.ftR != ft->r || e.ftG != ft->g || e.ftB != ft->b || e.ftGr != ft->gr))
        return false;
    return true;
}

static inline void scStationaryStore(VALUE self, Sprite *sp, VALUE ch, const FrameTint *ft,
                                     uint8_t variant, uint32_t fc, VALUE chTile, VALUE chName,
                                     VALUE chHue) {
    VALUE m = charMapFast(ch);
    if (SPECIAL_CONST_P(m))
        return;
    const size_t idx = (((uintptr_t)self >> 4) ^ ((uintptr_t)self >> 13)) & 2047u;
    ScStationaryEntry &e = g_scCache[idx];
    e.self = self;
    e.sp = sp;
    e.ch = ch;
    e.bmp = rb_attr_get(self, iv_bitmap_hidden);
    e.tile = chTile;
    e.name = chName;
    e.hue = chHue;
    e.realX = rb_ivar_get(ch, iv_c_real_x);
    e.realY = rb_ivar_get(ch, iv_c_real_y);
    e.x = rb_ivar_get(ch, iv_x);
    e.y = rb_ivar_get(ch, iv_y);
    e.dir = rb_ivar_get(ch, iv_direction);
    e.pat = rb_ivar_get(ch, iv_ch_pattern);
    e.op = rb_ivar_get(ch, iv_ch_opacity);
    e.bt = rb_ivar_get(ch, iv_ch_blend_type);
    e.trans = rb_ivar_get(ch, g_readers[RD_EV_TRANSPARENT].ivar);
    e.jump = rb_ivar_get(ch, iv_jump_count);
    e.bob = (variant == 2) ? rb_ivar_get(ch, iv_bob_height) : Qnil;
    e.mapId = rd(m, RD_MAP_ID);
    e.dispX = rd(m, RD_MAP_DISPLAY_X);
    e.dispY = rd(m, RD_MAP_DISPLAY_Y);
    e.spX = sp->getX();
    e.spY = sp->getY();
    e.spZ = sp->getZ();
    e.spVis = sp->getVisible();
    if (ft) {
        e.ftActive = ft->active;
        e.ftTilemap0 = ft->tilemap0;
        e.ftR = ft->r;
        e.ftG = ft->g;
        e.ftB = ft->b;
        e.ftGr = ft->gr;
    } else {
        e.ftActive = false;
        e.ftTilemap0 = true;
        e.ftR = e.ftG = e.ftB = e.ftGr = 0.0;
    }
    e.fc = fc;
    e.variant = variant;
}

/* Sprite_Character#update (Insurgence 1.2.7 text) with direct C++ Sprite* updates.
 * When `frameTint` is provided by Spriteset_Map#update, avoids re-evaluating day/night tint
 * 296 times per frame. */
static VALUE scUpdateInsBody(VALUE self, const FrameTint *frameTint, bool fromRuby) {
    if (!rpgSpriteUpdateDirect(self, fromRuby)) {
        if (!fromRuby)
            return Qundef; /* never rb_call_super outside Sprite_Character#update's Ruby frame */
        rb_call_super(0, nullptr);
    }
    VALUE ch = rb_ivar_get(self, iv_character);
    bool isPlainEv = !SPECIAL_CONST_P(ch) && RBASIC_CLASS(ch) == g_readers[RD_EV_TRIGGER].klass;
    VALUE chTile = isPlainEv ? rb_ivar_get(ch, iv_tile_id) : call0(ch, id_tile_id);
    VALUE chName = isPlainEv ? rb_ivar_get(ch, iv_character_name) : call0(ch, id_character_name);
    VALUE chHue = isPlainEv ? rb_ivar_get(ch, iv_character_hue) : call0(ch, id_character_hue);
    const uint32_t fc = shState->graphics().getFrameCount();
    FrameTint localInsFt;
    const FrameTint *effFt = frameTint;
    if (isPlainEv && !effFt) {
        localInsFt = computeFrameTintIns(self);
        effFt = &localInsFt;
    }
    if (isPlainEv && effFt &&
        scStationaryHit(self, ch, effFt, 1, fc, chTile, chName, chHue))
        return Qnil;
    VALUE myTile = rb_ivar_get(self, iv_tile_id);
    VALUE myName = rb_ivar_get(self, iv_character_name);
    VALUE myHue = rb_ivar_get(self, iv_character_hue);
    bool changed = (myTile != chTile && neq(myTile, chTile)) ||
                   (myHue != chHue && neq(myHue, chHue)) ||
                   (myName != chName && neq(myName, chName));
    if (changed)
        call0(self, id_sc_changed);

    bool animated = RTEST(rb_ivar_get(self, iv_charbitmapAnimated));
    VALUE cb = rb_ivar_get(self, iv_charbitmap);
    VALUE cbBmp = Qundef;
    if (animated) {
        cbBmp = animatedBitmapFast(cb);
        if (cbBmp == Qundef) {
            call0(cb, id_update);
            cbBmp = call0(cb, id_bitmap);
        }
    } else {
        cbBmp = cb;
    }

    long bd = slotOn(g_slot_bush_c) ? bushDepthClassicFast(ch) : -1;
    bool bushZero;
    if (bd >= 0) {
        bushZero = (bd == 0);
    } else {
        VALUE vbd = call0(ch, id_bush_depth);
        bushZero = FIXNUM_P(vbd) ? FIX2LONG(vbd) == 0
                                 : RTEST(rb_funcall(vbd, rb_intern("=="), 1, INT2FIX(0)));
    }
    VALUE targetBmp;
    if (bushZero) {
        targetBmp = cbBmp;
    } else {
        VALUE bb = rb_ivar_get(self, iv_bushbitmap);
        if (!RTEST(bb)) {
            VALUE tile = rb_ivar_get(self, iv_tile_id);
            VALUE big = (FIXNUM_P(tile) ? FIX2LONG(tile) >= 384 : cmp(tile, ">=", INT2FIX(384))) ? Qtrue : Qfalse;
            VALUE args[2] = {cb, big};
            bb = rb_class_new_instance(2, args, rb_const_get(rb_cObject, rb_intern("BushBitmap")));
            rb_ivar_set(self, iv_bushbitmap, bb);
        }
        targetBmp = call0(bb, id_bitmap);
    }
    if (rb_attr_get(self, iv_bitmap_hidden) != targetBmp)
        set1(self, id_bitmap_set, targetBmp);

    bool vis = !RTEST(isPlainEv ? rb_ivar_get(ch, g_readers[RD_EV_TRANSPARENT].ivar) : call0(ch, id_transparent));
    VALUE tile = rb_ivar_get(self, iv_tile_id);
    bool tileZero = FIXNUM_P(tile) ? FIX2LONG(tile) == 0 : RTEST(eqr(tile, INT2FIX(0)));
    VALUE vcw = rb_ivar_get(self, iv_cw), vch = rb_ivar_get(self, iv_ch);
    bool isPlayer = (ch == gvar(gv_game_player));
    long bob = -1;
    bool surfBob = false;
    if (isPlayer && tileZero) {
        VALUE pg = gvar(gv_PokemonGlobal);
        if (RTEST(call0(pg, rb_intern("surfing"))) || RTEST(call0(pg, rb_intern("diving")))) {
            bob = ((shState->graphics().getFrameCount() % 60) < 30) ? 0 : 1;
            set1(self, id_oy_set, binop(binop(vch, '-', INT2FIX(16)), '-', LONG2FIX(bob > 0 ? 2 : 0)));
            if (!RTEST(call0(pg, rb_intern("fishing"))))
                surfBob = true;
        }
    }

    /* Direct C++ Sprite* fast write when plainSprite + $ResizeFactorMul == 100 + has viewport. */
    Sprite *sp = nullptr;
    bool syOk = slotOn(g_slot_char_sy) ||
                (slotOn(g_slot_char_sy_hm7) && !isHm7On());
    if (plainSprite(self) && factorIs100() && !NIL_P(rb_attr_get(self, iv_viewport_hidden)) &&
        slotOn(g_slot_sp_x) && slotOn(g_slot_sp_y) && slotOn(g_slot_sp_zx) && slotOn(g_slot_sp_zy) &&
        slotOn(g_slot_rpg_x) && slotOn(g_slot_rpg_y) && slotOn(g_slot_char_sx) &&
        syOk && slotOn(g_slot_char_sz)) {
        VALUE a1 = rb_ivar_get(self, iv_animations), a2 = rb_ivar_get(self, iv_loopAnimations);
        if (RB_TYPE_P(a1, T_ARRAY) && RARRAY_LEN(a1) == 0 &&
            RB_TYPE_P(a2, T_ARRAY) && RARRAY_LEN(a2) == 0) {
            sp = static_cast<Sprite *>(RTYPEDDATA_DATA(self));
            if (sp && sp->isDisposed())
                sp = nullptr;
        }
    }

    if (sp && FIXNUM_P(vcw) && FIXNUM_P(vch)) {
        long cw = FIX2LONG(vcw), chh = FIX2LONG(vch);
        long sx = 0, sy = 0;
        bool wantSrc = false;
        if (tileZero) {
            VALUE vDir = isPlainEv ? rb_ivar_get(ch, iv_direction) : call0(ch, id_direction);
            VALUE vPat = surfBob ? LONG2FIX(bob) : (isPlainEv ? rb_ivar_get(ch, iv_ch_pattern) : call0(ch, id_pattern));
            if (FIXNUM_P(vDir) && FIXNUM_P(vPat)) {
                sx = FIX2LONG(vPat) * cw;
                sy = ((FIX2LONG(vDir) - 2) / 2) * chh;
                wantSrc = true;
            } else {
                sp = nullptr;
            }
        }
        long ix = 0, iy = 0, iz = 0;
        bool xFloat = false, yFloat = false;
        double fx = 0.0, fy = 0.0;
        if (sp && !charScreenCoords(ch, chh, ix, iy, iz, xFloat, fx, yFloat, fy))
            sp = nullptr;
        VALUE vOp = isPlainEv ? rb_ivar_get(ch, iv_ch_opacity) : call0(ch, id_opacity);
        VALUE vBt = isPlainEv ? rb_ivar_get(ch, iv_ch_blend_type) : call0(ch, id_blend_type);
        VALUE tw = gameMapConst(id_c_TILEWIDTH), th = gameMapConst(id_c_TILEHEIGHT);
        if (sp && (!FIXNUM_P(vOp) || !FIXNUM_P(vBt) || !FIXNUM_P(tw) || !FIXNUM_P(th)))
            sp = nullptr;

        if (sp) {
            int iop = (int)FIX2LONG(vOp);
            if (iop < 0) iop = 0; else if (iop > 255) iop = 255;
            int ibt = (int)FIX2LONG(vBt);
            double dzx = FIX2LONG(tw) / 32.0, dzy = FIX2LONG(th) / 32.0;
            float fzx = (float)dzx, fzy = (float)dzy;

            bool wantTone = false;
            double tr = 0, tg = 0, tb = 0, tgr = 0;
            if (vis) {
                FrameTint localFt;
                const FrameTint *ft = frameTint;
                if (!ft) {
                    localFt = computeFrameTintIns(self);
                    ft = &localFt;
                }
                bool regTone = false;
                if (!ft->tilemap0 && isPlainEv) {
                    VALUE evName = rd(rb_ivar_get(ch, iv_event), RD_EV_NAME);
                    if (RB_TYPE_P(evName, T_STRING) && RSTRING_LEN(evName) == 11 &&
                        memcmp(RSTRING_PTR(evName), "RegularTone", 11) == 0)
                        regTone = true;
                }
                if (ft->tilemap0 || regTone) {
                    wantTone = true;
                } else if (ft->active) {
                    wantTone = true;
                    tr = ft->r; tg = ft->g; tb = ft->b; tgr = ft->gr;
                }
            }

            /* Check whether ANY C++ Sprite property actually differs before acquiring GFX_LOCK. */
            const Rect &curSr = sp->getSrcRect();
            const Tone &curTn = sp->getTone();
            bool dVis = (sp->getVisible() != vis);
            bool dSrc = wantSrc && (curSr.x != (int)sx || curSr.y != (int)sy ||
                                    curSr.width != (int)cw || curSr.height != (int)chh);
            bool dTn = wantTone && (curTn.red != tr || curTn.green != tg ||
                                    curTn.blue != tb || curTn.gray != tgr);
            bool dX = (sp->getX() != (int)ix);
            bool dY = (sp->getY() != (int)iy);
            bool dZ = (sp->getZ() != (int)iz);
            bool dZx = (sp->getZoomX() != fzx);
            bool dZy = (sp->getZoomY() != fzy);
            bool dOp = (sp->getOpacity() != iop);
            bool dBt = (sp->getBlendType() != ibt);

            if (dVis || dSrc || dTn || dX || dY || dZ || dZx || dZy || dOp || dBt) {
                GFX_LOCK;
                if (dVis) sp->setVisible(vis);
                if (dSrc) sp->getSrcRect().set((int)sx, (int)sy, (int)cw, (int)chh);
                if (dTn) sp->getTone().set(tr, tg, tb, tgr);
                if (dX) sp->setX((int)ix);
                if (dY) sp->setY((int)iy);
                if (dZ) sp->setZ((int)iz);
                if (dZx) sp->setZoomX(fzx);
                if (dZy) sp->setZoomY(fzy);
                if (dOp) sp->setOpacity(iop);
                if (dBt) sp->setBlendType(ibt);
                GFX_UNLOCK;
            }
            /* Keep SpriteResizer ivars in sync (only write when changed; zero Float alloc when unchanged). */
            if (!xFloat) {
                VALUE vx = LONG2FIX(ix);
                if (rb_ivar_get(self, iv_resizedX) != vx)
                    rb_ivar_set(self, iv_resizedX, vx);
            } else {
                VALUE curX = rb_ivar_get(self, iv_resizedX);
                if (!RB_FLOAT_TYPE_P(curX) || RFLOAT_VALUE(curX) != fx)
                    rb_ivar_set(self, iv_resizedX, DBL2NUM(fx));
            }
            if (!yFloat) {
                VALUE vy = LONG2FIX(iy);
                if (rb_ivar_get(self, iv_resizedY) != vy)
                    rb_ivar_set(self, iv_resizedY, vy);
            } else {
                VALUE curY = rb_ivar_get(self, iv_resizedY);
                if (!RB_FLOAT_TYPE_P(curY) || RFLOAT_VALUE(curY) != fy)
                    rb_ivar_set(self, iv_resizedY, DBL2NUM(fy));
            }
            VALUE curZx = rb_ivar_get(self, iv_resizedZoomX);
            if (!RB_FLOAT_TYPE_P(curZx) || RFLOAT_VALUE(curZx) != dzx)
                rb_ivar_set(self, iv_resizedZoomX, dzx == 1.0 ? g_float1 : DBL2NUM(dzx));
            VALUE curZy = rb_ivar_get(self, iv_resizedZoomY);
            if (!RB_FLOAT_TYPE_P(curZy) || RFLOAT_VALUE(curZy) != dzy)
                rb_ivar_set(self, iv_resizedZoomY, dzy == 1.0 ? g_float1 : DBL2NUM(dzy));

            VALUE aid = isPlainEv ? rb_ivar_get(ch, g_readers[RD_EV_ANIM_ID].ivar) : call0(ch, id_animation_id);
            if (FIXNUM_P(aid) ? FIX2LONG(aid) != 0 : RTEST(neqv(aid, INT2FIX(0)))) {
                VALUE anim = rb_funcall(rb_gv_get("$data_animations"), id_aref, 1, aid);
                rb_funcall(self, rb_intern("animation"), 2, anim, Qtrue);
                set1(ch, rb_intern("animation_id="), INT2FIX(0));
            } else if (isPlainEv && effFt && (!animated || cbBmp != Qundef)) {
                scStationaryStore(self, sp, ch, effFt, 1, fc, chTile, chName, chHue);
            }
            return Qnil;
        }
    }

    /* Generic fallback through Ruby setters (handles non-100% resize, animations, floats). */
    set1(self, id_visible_set, vis ? Qtrue : Qfalse);
    if (tileZero) {
        VALUE sx = binop(surfBob ? LONG2FIX(bob) : call0(ch, id_pattern), '*', vcw);
        VALUE sy = binop(binop(binop(call0(ch, id_direction), '-', INT2FIX(2)), '/', INT2FIX(2)), '*', vch);
        VALUE r[4] = {sx, sy, vcw, vch};
        rb_funcallv(call0(self, id_src_rect), id_set, 4, r);
    }
    if (vis) {
        VALUE ps = gvar(gv_PokemonSystem);
        VALUE tm = call0(ps, id_tilemap);
        bool plain = FIXNUM_P(tm) && FIX2LONG(tm) == 0;
        if (!plain && isPlainEv) {
            VALUE nm = rd(rb_ivar_get(ch, iv_event), RD_EV_NAME);
            if (RB_TYPE_P(nm, T_STRING) && RSTRING_LEN(nm) == 11 && memcmp(RSTRING_PTR(nm), "RegularTone", 11) == 0)
                plain = true;
        }
        if (plain) {
            VALUE z[4] = {INT2FIX(0), INT2FIX(0), INT2FIX(0), INT2FIX(0)};
            rb_funcallv(call0(self, id_tone), id_set, 4, z);
        } else {
            rb_funcall(self, id_pbDayNightTint, 1, self);
        }
    }
    set1(self, id_x_set, call0(ch, id_screen_x));
    set1(self, id_y_set, call0(ch, id_screen_y));
    set1(self, id_z_set, rb_funcallv(ch, id_screen_z, 1, &vch));
    VALUE tw = gameMapConst(id_c_TILEWIDTH), th = gameMapConst(id_c_TILEHEIGHT);
    set1(self, id_zoom_x_set, FIXNUM_P(tw) ? (FIX2LONG(tw) == 32 ? g_float1 : DBL2NUM(FIX2LONG(tw) / 32.0))
                                           : rb_funcall(tw, rb_intern("/"), 1, DBL2NUM(32.0)));
    set1(self, id_zoom_y_set, FIXNUM_P(th) ? (FIX2LONG(th) == 32 ? g_float1 : DBL2NUM(FIX2LONG(th) / 32.0))
                                           : rb_funcall(th, rb_intern("/"), 1, DBL2NUM(32.0)));
    set1(self, id_opacity_set, call0(ch, id_opacity));
    set1(self, id_blend_type_set, call0(ch, id_blend_type));
    VALUE aid = call0(ch, id_animation_id);
    if (FIXNUM_P(aid) ? FIX2LONG(aid) != 0 : RTEST(neqv(aid, INT2FIX(0)))) {
        VALUE anim = rb_funcall(rb_gv_get("$data_animations"), id_aref, 1, aid);
        rb_funcall(self, rb_intern("animation"), 2, anim, Qtrue);
        set1(ch, rb_intern("animation_id="), INT2FIX(0));
    } else if (sp && isPlainEv && effFt && (!animated || cbBmp != Qundef)) {
        scStationaryStore(self, sp, ch, effFt, 1, fc, chTile, chName, chHue);
    }
    return Qnil;
}

VALUE scUpdateIns(int argc, VALUE *, VALUE self) {
    return argc == 0 ? scUpdateInsBody(self, nullptr, true) : Qundef;
}

static inline VALUE scUpdatePerspBody(VALUE self, const FrameTint *ft, bool fromRuby, int knownTm = -1) {
    if (scUpdateInsBody(self, ft, fromRuby) == Qundef)
        return Qundef;
    bool isPersp = false;
    if (knownTm >= 0) {
        isPersp = (knownTm == 2);
    } else {
        VALUE ps = gvar(gv_PokemonSystem);
        VALUE tm = slotMatch(g_slot_tilemap, ps) ? nTilemap(0, nullptr, ps) : call0(ps, id_tilemap);
        isPersp = FIXNUM_P(tm) && FIX2LONG(tm) == 2;
    }
    if (isPersp) {
        VALUE ch = rb_ivar_get(self, iv_character);
        VALUE sph = rb_const_get(rb_cObject, rb_intern("ScreenPosHelper"));
        set1(self, id_zoom_y_set, rb_funcall(sph, rb_intern("pbScreenZoomY"), 1, ch));
        set1(self, id_zoom_x_set, rb_funcall(sph, rb_intern("pbScreenZoomX"), 1, ch));
        set1(self, id_x_set, rb_funcall(sph, rb_intern("pbScreenX"), 1, ch));
        set1(self, id_y_set, rb_funcall(sph, rb_intern("pbScreenY"), 1, ch));
        set1(self, id_z_set, rb_funcall(sph, rb_intern("pbScreenZ"), 2, ch, rb_ivar_get(self, iv_ch)));
    }
    return Qnil;
}

VALUE scUpdatePersp(int argc, VALUE *, VALUE self) {
    return argc == 0 ? scUpdatePerspBody(self, nullptr, true) : Qundef;
}

static inline VALUE scUpdateShadowBody(VALUE self, const FrameTint *ft, bool fromRuby, int knownTm = -1) {
    if (scUpdatePerspBody(self, ft, fromRuby, knownTm) == Qundef)
        return Qundef;
    VALUE om = rb_ivar_get(self, iv_sc_ombrelist);
    if (RB_TYPE_P(om, T_ARRAY) && RARRAY_LEN(om) > 0) {
        for (long i = 0; i < RARRAY_LEN(om); ++i)
            call0(RARRAY_AREF(om, i), id_update);
    }
    return Qnil;
}

VALUE scUpdateShadow(int argc, VALUE *, VALUE self) {
    return argc == 0 ? scUpdateShadowBody(self, nullptr, true) : Qundef;
}

static inline VALUE scUpdateFootBody(VALUE self, const FrameTint *ft, bool fromRuby, int knownTm = -1) {
    if (RTEST(rb_ivar_get(self, iv_sc_disposed)))
        return Qnil;
    return scUpdateShadowBody(self, ft, fromRuby, knownTm);
}

VALUE scUpdateFoot(int argc, VALUE *, VALUE self) {
    return argc == 0 ? scUpdateFootBody(self, nullptr, true) : Qundef;
}

/* Direct C++ bush_depth (Uranium) without Ruby dispatch. */
static inline long bushDepthUraniumFast(VALUE ch) {
    VALUE tile = rb_ivar_get(ch, iv_tile_id), jump = rb_ivar_get(ch, iv_jump_count);
    if (!FIXNUM_P(tile) || !FIXNUM_P(jump))
        return -1;
    if (FIX2LONG(tile) > 0 || RTEST(rb_ivar_get(ch, iv_always_on_top)) || FIX2LONG(jump) > 0)
        return 0;
    VALUE x = rb_ivar_get(ch, iv_x), y = rb_ivar_get(ch, iv_y), dir = rb_ivar_get(ch, iv_direction);
    if (!FIXNUM_P(x) || !FIXNUM_P(y) || !FIXNUM_P(dir))
        return -1;
    VALUE m = charMapFast(ch);
    if (!slotMatch(g_slot_bush_map_u, m) || !slotMatch(g_slot_deepbush_u, m))
        return -1;
    VALUE db1 = bushCheck(m, x, y, true);
    if (db1 == Qundef)
        return -1;
    if (RTEST(db1)) {
        long d = FIX2LONG(dir), bx = FIX2LONG(x), by = FIX2LONG(y);
        bx = d == 4 ? bx + 1 : d == 6 ? bx - 1 : bx;
        by = d == 8 ? by + 1 : d == 2 ? by - 1 : by;
        VALUE db2 = bushCheck(m, LONG2FIX(bx), LONG2FIX(by), true);
        if (db2 == Qundef)
            return -1;
        if (RTEST(db2))
            return 32;
    }
    VALUE b = bushCheck(m, x, y, false);
    if (b == Qundef)
        return -1;
    if (RTEST(b) && !isMovingFast(ch))
        return 12;
    return 0;
}

/* Per-frame cached day/night tint for Uranium (avoids 145x metadata/tone lookups per frame). */
static inline FrameTint computeFrameTintU(VALUE self) {
    static uint32_t s_fc = 0xFFFFFFFFu;
    static VALUE s_mapId = Qundef;
    static FrameTint s_ft;
    uint32_t fc = shState->graphics().getFrameCount();
    VALUE gm = gvar(gv_game_map);
    VALUE mid = RTEST(gm) ? rd(gm, RD_MAP_ID) : Qnil;
    if (fc == s_fc && mid == s_mapId)
        return s_ft;

    FrameTint ft{false, false, 0, 0, 0, 0};
    VALUE ps = gvar(gv_PokemonSystem);
    VALUE tm = slotMatch(g_slot_tilemap, ps) ? nTilemap(0, nullptr, ps) : call0(ps, id_tilemap);
    ft.tilemap0 = FIXNUM_P(tm) && FIX2LONG(tm) == 0;
    if (!ft.tilemap0) {
        static ConstCache ccSceneMap, ccEnableShading, ccMetaOutdoor, ccDayNight, ccLessDark;
        if (RTEST(rb_obj_is_kind_of(gvar(gv_scene), cachedConst(ccSceneMap, rb_cObject, rb_intern("Scene_Map"))))) {
            ft.active = true;
            bool outdoor = false;
            if (RTEST(cachedConst(ccEnableShading, rb_cObject, rb_intern("ENABLESHADING"))) && RTEST(gm)) {
                VALUE outKey = cachedConst(ccMetaOutdoor, rb_cObject, rb_intern("MetadataOutdoor"));
                VALUE a[2] = {mid, outKey};
                VALUE meta = slotOn(g_slot_get_meta) ? nGetMeta(2, a, self)
                                                     : rb_funcallv(self, rb_intern("pbGetMetadata"), 2, a);
                outdoor = RTEST(meta);
            }
            if (outdoor) {
                VALUE dn = cachedConst(ccDayNight, rb_cObject, rb_intern("PBDayNight"));
                VALUE tone = call0(dn, id_getTone);
                if (rb_typeddata_is_kind_of(tone, &ToneType)) {
                    Tone *t = static_cast<Tone *>(RTYPEDDATA_DATA(tone));
                    if (t) {
                        ft.r = t->red; ft.g = t->green; ft.b = t->blue; ft.gr = t->gray;
                    }
                } else {
                    numOf(call0(tone, id_red), ft.r);
                    numOf(call0(tone, id_green), ft.g);
                    numOf(call0(tone, id_blue), ft.b);
                    numOf(call0(tone, id_gray), ft.gr);
                }
                VALUE ld = cachedConst(ccLessDark, rb_cObject, rb_intern("LESSDARKMAPS"));
                if (RTEST(rb_funcall(ld, rb_intern("include?"), 1, mid))) {
                    ft.r /= 1.75; ft.g /= 1.75; ft.b /= 1.75; ft.gr /= 1.75;
                }
            }
        }
    }
    s_fc = fc;
    s_mapId = mid;
    s_ft = ft;
    return ft;
}

/* Sprite_Character#update (Pokemon Uranium 1.3) with direct C++ Sprite* fast path. */
static VALUE scUpdateUBody(VALUE self, bool fromRuby) {
    if (!rpgSpriteUpdateDirect(self)) {
        if (!fromRuby)
            return Qundef;
        rb_call_super(0, nullptr);
    }
    VALUE ch = rb_ivar_get(self, iv_character);
    bool isPlainEv = !SPECIAL_CONST_P(ch) && RBASIC_CLASS(ch) == g_readers[RD_EV_TRIGGER].klass;
    VALUE chTile = isPlainEv ? rb_ivar_get(ch, iv_tile_id) : call0(ch, id_tile_id);
    VALUE chName = isPlainEv ? rb_ivar_get(ch, iv_character_name) : call0(ch, id_character_name);
    VALUE chHue = isPlainEv ? rb_ivar_get(ch, iv_character_hue) : call0(ch, id_character_hue);
    const uint32_t fc = shState->graphics().getFrameCount();
    FrameTint ftU;
    bool haveFtU = false;
    if (isPlainEv) {
        ftU = computeFrameTintU(self);
        haveFtU = true;
        if (scStationaryHit(self, ch, &ftU, 2, fc, chTile, chName, chHue))
            return Qnil;
    }
    long bd = (isPlainEv && slotOn(g_slot_bush_u)) ? bushDepthUraniumFast(ch) : -1;
    VALUE vbd = (bd >= 0) ? LONG2FIX(bd) : call0(ch, id_bush_depth);
    VALUE myTile = rb_ivar_get(self, iv_tile_id);
    VALUE myName = rb_ivar_get(self, iv_character_name);
    VALUE myHue = rb_ivar_get(self, iv_character_hue);
    VALUE myObd = rb_ivar_get(self, iv_oldbushdepth);
    bool changed = (myTile != chTile && neq(myTile, chTile)) ||
                   (myHue != chHue && neq(myHue, chHue)) ||
                   (myName != chName && neq(myName, chName)) ||
                   (myObd != vbd && neq(myObd, vbd));
    if (changed) {
        call0(self, id_sc_changed);
        bd = (isPlainEv && slotOn(g_slot_bush_u)) ? bushDepthUraniumFast(ch) : -1;
        vbd = (bd >= 0) ? LONG2FIX(bd) : call0(ch, id_bush_depth);
    }

    bool animated = RTEST(rb_ivar_get(self, iv_charbitmapAnimated));
    VALUE cb = rb_ivar_get(self, iv_charbitmap);
    VALUE cbBmp = Qundef;
    if (animated) {
        cbBmp = animatedBitmapFast(cb);
        if (cbBmp == Qundef) {
            call0(cb, id_update);
            cbBmp = call0(cb, id_bitmap);
        }
    } else {
        cbBmp = cb;
    }

    bool bushZero = (bd >= 0) ? (bd == 0)
                              : (FIXNUM_P(vbd) ? FIX2LONG(vbd) == 0
                                               : RTEST(rb_funcall(vbd, rb_intern("=="), 1, INT2FIX(0))));
    VALUE targetBmp;
    if (bushZero) {
        targetBmp = cbBmp;
    } else {
        VALUE bb = rb_ivar_get(self, iv_bushbitmap);
        if (!RTEST(bb)) {
            VALUE tile = rb_ivar_get(self, iv_tile_id);
            VALUE big = (FIXNUM_P(tile) ? FIX2LONG(tile) >= 384 : cmp(tile, ">=", INT2FIX(384))) ? Qtrue : Qfalse;
            VALUE args[3] = {cb, big, vbd};
            bb = rb_class_new_instance(3, args, rb_const_get(rb_cObject, rb_intern("BushBitmap")));
            rb_ivar_set(self, iv_bushbitmap, bb);
        }
        targetBmp = call0(bb, id_bitmap);
    }
    if (rb_attr_get(self, iv_bitmap_hidden) != targetBmp)
        set1(self, id_bitmap_set, targetBmp);

    bool vis = !RTEST(isPlainEv ? rb_ivar_get(ch, g_readers[RD_EV_TRANSPARENT].ivar) : call0(ch, id_transparent));
    VALUE tile = rb_ivar_get(self, iv_tile_id);
    bool tileZero = FIXNUM_P(tile) ? FIX2LONG(tile) == 0 : RTEST(eqr(tile, INT2FIX(0)));
    VALUE vcw = rb_ivar_get(self, iv_cw), vch = rb_ivar_get(self, iv_ch);

    Sprite *sp = nullptr;
    if (plainSprite(self) && factorIs100() && !NIL_P(rb_attr_get(self, iv_viewport_hidden)) &&
        slotOn(g_slot_sp_x) && slotOn(g_slot_sp_y) && slotOn(g_slot_sp_oy_u) &&
        slotOn(g_slot_sp_zx) && slotOn(g_slot_sp_zy) &&
        slotOn(g_slot_rpg_x) && slotOn(g_slot_rpg_y) && slotOn(g_slot_char_sx) &&
        slotOn(g_slot_char_sy) && slotOn(g_slot_char_sz) && slotOn(g_slot_tint_u)) {
        VALUE a1 = rb_ivar_get(self, iv_animations), a2 = rb_ivar_get(self, iv_loopAnimations);
        if (RB_TYPE_P(a1, T_ARRAY) && RARRAY_LEN(a1) == 0 &&
            RB_TYPE_P(a2, T_ARRAY) && RARRAY_LEN(a2) == 0) {
            sp = static_cast<Sprite *>(RTYPEDDATA_DATA(self));
            if (sp && sp->isDisposed())
                sp = nullptr;
        }
    }

    if (sp && FIXNUM_P(vcw) && FIXNUM_P(vch)) {
        long cw = FIX2LONG(vcw), chh = FIX2LONG(vch);
        long sx = 0, sy = 0, oyVal = 0;
        bool wantSrc = false, wantOy = false;
        if (tileZero) {
            VALUE vDir = isPlainEv ? rb_ivar_get(ch, iv_direction) : call0(ch, id_direction);
            VALUE vPat = isPlainEv ? rb_ivar_get(ch, iv_ch_pattern) : call0(ch, id_pattern);
            VALUE vBh = isPlainEv ? rb_ivar_get(ch, iv_bob_height) : call0(ch, id_bob_height);
            long lbh = 0;
            bool bhOk = NIL_P(vBh) || FIXNUM_P(vBh);
            if (FIXNUM_P(vBh))
                lbh = FIX2LONG(vBh);
            if (FIXNUM_P(vDir) && FIXNUM_P(vPat) && bhOk) {
                sx = FIX2LONG(vPat) * cw;
                sy = ((FIX2LONG(vDir) - 2) / 2) * chh;
                oyVal = (RTEST(rb_ivar_get(self, iv_spriteoffset)) ? (chh - 16) : chh) - lbh;
                wantSrc = true;
                wantOy = true;
            } else {
                sp = nullptr;
            }
        }
        long ix = 0, iy = 0, iz = 0;
        bool xFloat = false, yFloat = false;
        double fx = 0.0, fy = 0.0;
        if (sp && !charScreenCoords(ch, chh, ix, iy, iz, xFloat, fx, yFloat, fy))
            sp = nullptr;
        VALUE vOp = isPlainEv ? rb_ivar_get(ch, iv_ch_opacity) : call0(ch, id_opacity);
        VALUE vBt = isPlainEv ? rb_ivar_get(ch, iv_ch_blend_type) : call0(ch, id_blend_type);
        VALUE tw = gameMapConst(id_c_TILEWIDTH), th = gameMapConst(id_c_TILEHEIGHT);
        if (sp && (!FIXNUM_P(vOp) || !FIXNUM_P(vBt) || !FIXNUM_P(tw) || !FIXNUM_P(th)))
            sp = nullptr;

        if (sp) {
            int iop = (int)FIX2LONG(vOp);
            if (iop < 0) iop = 0; else if (iop > 255) iop = 255;
            int ibt = (int)FIX2LONG(vBt);
            double dzx = FIX2LONG(tw) / 32.0, dzy = FIX2LONG(th) / 32.0;
            float fzx = (float)dzx, fzy = (float)dzy;

            bool wantTone = false;
            double tr = 0, tg = 0, tb = 0, tgr = 0;
            if (vis) {
                FrameTint ft = haveFtU ? ftU : computeFrameTintU(self);
                bool regTone = false;
                if (!ft.tilemap0 && isPlainEv) {
                    VALUE evName = rd(rb_ivar_get(ch, iv_event), RD_EV_NAME);
                    if (RB_TYPE_P(evName, T_STRING) && RSTRING_LEN(evName) >= 11 &&
                        memmem(RSTRING_PTR(evName), RSTRING_LEN(evName), "RegularTone", 11) != nullptr)
                        regTone = true;
                }
                if (ft.tilemap0 || regTone) {
                    wantTone = true;
                } else if (ft.active) {
                    wantTone = true;
                    tr = ft.r; tg = ft.g; tb = ft.b; tgr = ft.gr;
                }
            }

            const Rect &curSr = sp->getSrcRect();
            const Tone &curTn = sp->getTone();
            bool dVis = (sp->getVisible() != vis);
            bool dSrc = wantSrc && (curSr.x != (int)sx || curSr.y != (int)sy ||
                                    curSr.width != (int)cw || curSr.height != (int)chh);
            bool dOy = wantOy && (sp->getOY() != (int)oyVal);
            bool dTn = wantTone && (curTn.red != tr || curTn.green != tg ||
                                    curTn.blue != tb || curTn.gray != tgr);
            bool dX = (sp->getX() != (int)ix);
            bool dY = (sp->getY() != (int)iy);
            bool dZ = (sp->getZ() != (int)iz);
            bool dZx = (sp->getZoomX() != fzx);
            bool dZy = (sp->getZoomY() != fzy);
            bool dOp = (sp->getOpacity() != iop);
            bool dBt = (sp->getBlendType() != ibt);

            if (dVis || dSrc || dOy || dTn || dX || dY || dZ || dZx || dZy || dOp || dBt) {
                GFX_LOCK;
                if (dVis) sp->setVisible(vis);
                if (dSrc) sp->getSrcRect().set((int)sx, (int)sy, (int)cw, (int)chh);
                if (dOy) sp->setOY((int)oyVal);
                if (dTn) sp->getTone().set(tr, tg, tb, tgr);
                if (dX) sp->setX((int)ix);
                if (dY) sp->setY((int)iy);
                if (dZ) sp->setZ((int)iz);
                if (dZx) sp->setZoomX(fzx);
                if (dZy) sp->setZoomY(fzy);
                if (dOp) sp->setOpacity(iop);
                if (dBt) sp->setBlendType(ibt);
                GFX_UNLOCK;
            }
            if (wantOy) {
                VALUE voy = LONG2FIX(oyVal);
                if (rb_ivar_get(self, iv_resizedOy) != voy)
                    rb_ivar_set(self, iv_resizedOy, voy);
            }
            if (!xFloat) {
                VALUE vx = LONG2FIX(ix);
                if (rb_ivar_get(self, iv_resizedX) != vx)
                    rb_ivar_set(self, iv_resizedX, vx);
            } else {
                VALUE curX = rb_ivar_get(self, iv_resizedX);
                if (!RB_FLOAT_TYPE_P(curX) || RFLOAT_VALUE(curX) != fx)
                    rb_ivar_set(self, iv_resizedX, DBL2NUM(fx));
            }
            if (!yFloat) {
                VALUE vy = LONG2FIX(iy);
                if (rb_ivar_get(self, iv_resizedY) != vy)
                    rb_ivar_set(self, iv_resizedY, vy);
            } else {
                VALUE curY = rb_ivar_get(self, iv_resizedY);
                if (!RB_FLOAT_TYPE_P(curY) || RFLOAT_VALUE(curY) != fy)
                    rb_ivar_set(self, iv_resizedY, DBL2NUM(fy));
            }
            VALUE curZx = rb_ivar_get(self, iv_resizedZoomX);
            if (!RB_FLOAT_TYPE_P(curZx) || RFLOAT_VALUE(curZx) != dzx)
                rb_ivar_set(self, iv_resizedZoomX, dzx == 1.0 ? g_float1 : DBL2NUM(dzx));
            VALUE curZy = rb_ivar_get(self, iv_resizedZoomY);
            if (!RB_FLOAT_TYPE_P(curZy) || RFLOAT_VALUE(curZy) != dzy)
                rb_ivar_set(self, iv_resizedZoomY, dzy == 1.0 ? g_float1 : DBL2NUM(dzy));

            VALUE aid = isPlainEv ? rb_ivar_get(ch, g_readers[RD_EV_ANIM_ID].ivar) : call0(ch, id_animation_id);
            if (FIXNUM_P(aid) ? FIX2LONG(aid) != 0 : RTEST(neqv(aid, INT2FIX(0)))) {
                VALUE anim = rb_funcall(rb_gv_get("$data_animations"), id_aref, 1, aid);
                rb_funcall(self, rb_intern("animation"), 2, anim, Qtrue);
                set1(ch, rb_intern("animation_id="), INT2FIX(0));
                return INT2FIX(0);
            }
            if (isPlainEv && haveFtU && (!animated || cbBmp != Qundef))
                scStationaryStore(self, sp, ch, &ftU, 2, fc, chTile, chName, chHue);
            return Qnil;
        }
    }

    /* Generic fallback through Ruby setters. */
    set1(self, id_visible_set, vis ? Qtrue : Qfalse);
    if (tileZero) {
        VALUE sx = binop(call0(ch, id_pattern), '*', vcw);
        VALUE sy = binop(binop(binop(call0(ch, id_direction), '-', INT2FIX(2)), '/', INT2FIX(2)), '*', vch);
        VALUE r[4] = {sx, sy, vcw, vch};
        rb_funcallv(call0(self, id_src_rect), id_set, 4, r);
        set1(self, id_oy_set, RTEST(rb_ivar_get(self, iv_spriteoffset)) ? binop(vch, '-', INT2FIX(16)) : vch);
        set1(self, id_oy_set, binop(call0(self, id_oy), '-', call0(ch, id_bob_height)));
    }
    if (vis) {
        VALUE tm = call0(gvar(gv_PokemonSystem), id_tilemap);
        bool plain = FIXNUM_P(tm) ? FIX2LONG(tm) == 0 : RTEST(eqr(tm, INT2FIX(0)));
        static ConstCache ccEvent;
        if (!plain && RTEST(rb_obj_is_kind_of(ch, cachedConst(ccEvent, rb_cObject, rb_intern("Game_Event"))))) {
            VALUE re = g_regularTone;
            plain = RTEST(rb_funcall(call0(ch, id_name), id_aref, 1, re));
        }
        if (plain) {
            VALUE z[4] = {INT2FIX(0), INT2FIX(0), INT2FIX(0), INT2FIX(0)};
            rb_funcallv(call0(self, id_tone), id_set, 4, z);
        } else {
            rb_funcall(self, id_pbDayNightTint, 1, self);
        }
    }
    set1(self, id_x_set, call0(ch, id_screen_x));
    set1(self, id_y_set, call0(ch, id_screen_y));
    set1(self, id_z_set, rb_funcallv(ch, id_screen_z, 1, &vch));
    VALUE tw = gameMapConst(id_c_TILEWIDTH), th = gameMapConst(id_c_TILEHEIGHT);
    set1(self, id_zoom_x_set, FIXNUM_P(tw) ? (FIX2LONG(tw) == 32 ? g_float1 : DBL2NUM(FIX2LONG(tw) / 32.0))
                                           : rb_funcall(tw, rb_intern("/"), 1, DBL2NUM(32.0)));
    set1(self, id_zoom_y_set, FIXNUM_P(th) ? (FIX2LONG(th) == 32 ? g_float1 : DBL2NUM(FIX2LONG(th) / 32.0))
                                           : rb_funcall(th, rb_intern("/"), 1, DBL2NUM(32.0)));
    set1(self, id_opacity_set, call0(ch, id_opacity));
    set1(self, id_blend_type_set, call0(ch, id_blend_type));
    VALUE aid = call0(ch, id_animation_id);
    if (FIXNUM_P(aid) ? FIX2LONG(aid) != 0 : RTEST(neqv(aid, INT2FIX(0)))) {
        VALUE anim = rb_funcall(rb_gv_get("$data_animations"), id_aref, 1, aid);
        rb_funcall(self, rb_intern("animation"), 2, anim, Qtrue);
        set1(ch, rb_intern("animation_id="), INT2FIX(0));
        return INT2FIX(0);
    }
    return Qnil;
}

VALUE scUpdateU(int argc, VALUE *, VALUE self) {
    return argc == 0 ? scUpdateUBody(self, true) : Qundef;
}

static inline VALUE scUpdatePerspUBody(VALUE self) {
    if (scUpdateUBody(self, true) == Qundef)
        return Qundef;
    VALUE ps = gvar(gv_PokemonSystem);
    VALUE tm = slotMatch(g_slot_tilemap, ps) ? nTilemap(0, nullptr, ps) : call0(ps, id_tilemap);
    if (FIXNUM_P(tm) && FIX2LONG(tm) == 2) {
        VALUE ch = rb_ivar_get(self, iv_character);
        VALUE sph = rb_const_get(rb_cObject, rb_intern("ScreenPosHelper"));
        set1(self, id_zoom_y_set, rb_funcall(sph, rb_intern("pbScreenZoomY"), 1, ch));
        set1(self, id_zoom_x_set, rb_funcall(sph, rb_intern("pbScreenZoomX"), 1, ch));
        set1(self, id_x_set, rb_funcall(sph, rb_intern("pbScreenX"), 1, ch));
        set1(self, id_y_set, rb_funcall(sph, rb_intern("pbScreenY"), 1, ch));
        set1(self, id_z_set, rb_funcall(sph, rb_intern("pbScreenZ"), 2, ch, rb_ivar_get(self, iv_ch)));
    }
    return Qnil;
}

VALUE scUpdatePerspU(int argc, VALUE *, VALUE self) {
    return argc == 0 ? scUpdatePerspUBody(self) : Qundef;
}

VALUE scUpdateFootU(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    if (RTEST(rb_ivar_get(self, iv_sc_disposed)))
        return Qnil;
    return scUpdatePerspUBody(self);
}

/* Direct C call to whichever Sprite_Character#update variant is active on this sprite. */
static inline bool scUpdateDirect(VALUE spr, const FrameTint *ft, int knownTm) {
    if (slotMatch(g_slot_sc_foot, spr)) return scUpdateFootBody(spr, ft, false, knownTm) != Qundef;
    if (slotMatch(g_slot_sc_shadow, spr)) return scUpdateShadowBody(spr, ft, false, knownTm) != Qundef;
    if (slotMatch(g_slot_sc_persp, spr)) return scUpdatePerspBody(spr, ft, false, knownTm) != Qundef;
    if (slotMatch(g_slot_sc_ins, spr)) return scUpdateInsBody(spr, ft, false) != Qundef;
    return false;
}

/* Spriteset_Map#update (Insurgence base 019_Spriteset_Map.rb:241 + Anim + Foot + HM7).
 * Batches the 296-sprite @character_sprites loop and @reflectedSprites loop in C, hoisting
 * day/night tint and in_range? bounds once per frame. */
static VALUE spritesetUpdateBase(VALUE self) {
    VALUE map = rb_ivar_get(self, iv_map);
    VALUE panName = call0(map, id_pan_name), panHue = call0(map, id_pan_hue);
    VALUE fogName = call0(map, id_fog_name), fogHue = call0(map, id_fog_hue);
    if (neq(rb_ivar_get(self, iv_sm_pan_name), panName) || neq(rb_ivar_get(self, iv_sm_pan_hue), panHue) ||
        neq(rb_ivar_get(self, iv_sm_fog_name), fogName) || neq(rb_ivar_get(self, iv_sm_fog_hue), fogHue))
        return Qundef; /* rare: panorama/fog changed, let Ruby swap bitmaps */

    VALUE dx = rd(map, RD_MAP_DISPLAY_X), dy = rd(map, RD_MAP_DISPLAY_Y);
    double ddx, ddy;
    if (!numOf(dx, ddx) || !numOf(dy, ddy))
        return Qundef;
    long ldx = (long)ddx, ldy = (long)ddy;
    long tmox = floorDiv4(ldx), tmoy = floorDiv4(ldy);
    VALUE tilemap = rb_ivar_get(self, iv_sm_tilemap);
    set1(tilemap, id_ox_set, LONG2FIX(tmox));
    set1(tilemap, id_oy_set, LONG2FIX(tmoy));

    VALUE ps = gvar(gv_PokemonSystem);
    VALUE tm = slotMatch(g_slot_tilemap, ps) ? nTilemap(0, nullptr, ps) : call0(ps, id_tilemap);
    VALUE vp1 = rb_ivar_get(self, iv_sm_vp1);
    VALUE vp1a = rb_ivar_get(self, iv_sm_vp1a);
    VALUE vp3 = rb_ivar_get(self, iv_sm_vp3);
    int gw = shState->graphics().width(), gh = shState->graphics().height();
    VALUE gs = gvar(gv_game_screen);
    VALUE vShake = call0(gs, id_shake);
    long shake = FIXNUM_P(vShake) ? FIX2LONG(vShake) : 0;

    if (FIXNUM_P(tm) && FIX2LONG(tm) == 0) {
        long negX = -tmox > 0 ? -tmox : 0;
        long negY = -tmoy > 0 ? -tmoy : 0;
        VALUE md = call0(tilemap, id_map_data);
        long xs = FIX2LONG(call0(md, id_xsize)), ys = FIX2LONG(call0(md, id_ysize));
        long tw = FIX2LONG(gameMapConst(id_c_TILEWIDTH)), th = FIX2LONG(gameMapConst(id_c_TILEHEIGHT));
        long w = xs * tw - tmox; if (w > gw) w = gw;
        long h = ys * th - tmoy; if (h > gh) h = gh;
        VALUE r = call0(vp1, id_rect);
        VALUE ra[4] = {LONG2FIX(negX), LONG2FIX(negY), LONG2FIX(w), LONG2FIX(h)};
        rb_funcallv(r, id_set, 4, ra);
        set1(vp1, id_ox_set, LONG2FIX(negX + shake));
        set1(vp1, id_oy_set, LONG2FIX(negY));
    } else {
        VALUE r = call0(vp1, id_rect);
        VALUE ra[4] = {INT2FIX(0), INT2FIX(0), LONG2FIX(gw), LONG2FIX(gh)};
        rb_funcallv(r, id_set, 4, ra);
        set1(vp1, id_ox_set, LONG2FIX(shake));
        set1(vp1, id_oy_set, INT2FIX(0));
    }
    call0(tilemap, id_update);

    VALUE pan = rb_ivar_get(self, iv_sm_pan), fog = rb_ivar_get(self, iv_sm_fog);
    set1(pan, id_ox_set, LONG2FIX(ldx >> 3));
    set1(pan, id_oy_set, LONG2FIX(ldy >> 3));
    VALUE fz = call0(map, id_fog_zoom);
    double dfz = 1.0;
    if (numOf(fz, dfz)) dfz /= 100.0;
    VALUE vfz = (dfz == 1.0) ? g_float1 : DBL2NUM(dfz);
    set1(fog, id_zoom_x_set, vfz);
    set1(fog, id_zoom_y_set, vfz);
    set1(fog, id_opacity_set, call0(map, id_fog_op));
    set1(fog, id_blend_type_set, call0(map, id_fog_bt));
    set1(fog, id_ox_set, binop(LONG2FIX(tmox), '+', call0(map, id_fog_ox)));
    set1(fog, id_oy_set, binop(LONG2FIX(tmoy), '+', call0(map, id_fog_oy)));
    set1(fog, id_tone_set, call0(map, id_fog_tone));
    call0(pan, id_update);
    call0(fog, id_update);

    /* Hoist FrameTint only when an Insurgence Sprite_Character native consumes it. */
    bool needFt = slotOn(g_slot_sc_ins) || slotOn(g_slot_sc_persp) ||
                  slotOn(g_slot_sc_shadow) || slotOn(g_slot_sc_foot);
    FrameTint ft = needFt ? computeFrameTintIns(self) : FrameTint{false, false, 0, 0, 0, 0};
    const FrameTint *ftPtr = needFt ? &ft : nullptr;
    bool allInRange = (FIXNUM_P(tm) && FIX2LONG(tm) == 2);
    double x0 = ddx - 512.0, y0 = ddy - 512.0;
    double x1 = ddx + (double)(gw * 4) + 512.0;
    double y1 = ddy + (double)(gh * 4) + 512.0;
    VALUE evClass = g_readers[RD_EV_TRIGGER].klass;

    VALUE chars = rb_ivar_get(self, iv_sm_chars);
    int knownTm = FIXNUM_P(tm) ? (int)FIX2LONG(tm) : -1;
    bool ranDirectSc = false;
    if (RB_TYPE_P(chars, T_ARRAY)) {
        long n = RARRAY_LEN(chars);
        for (long i = 0; i < n; ++i) {
            VALUE spr = RARRAY_AREF(chars, i);
            VALUE ch = rd(spr, RD_SC_CHAR);
            bool run = true;
            if (!SPECIAL_CONST_P(ch) && RBASIC_CLASS(ch) == evClass) {
                VALUE trig = rb_ivar_get(ch, iv_c_trigger);
                if (!(FIXNUM_P(trig) && (FIX2LONG(trig) == 3 || FIX2LONG(trig) == 4))) {
                    if (!allInRange) {
                        double rx, ry;
                        if (numOf(rb_ivar_get(ch, iv_c_real_x), rx) &&
                            numOf(rb_ivar_get(ch, iv_c_real_y), ry)) {
                            run = !(rx <= x0 || rx >= x1 || ry <= y0 || ry >= y1);
                        } else {
                            run = RTEST(rb_funcallv(self, rb_intern("in_range?"), 1, &ch));
                        }
                    }
                }
            }
            if (run) {
                if (ftPtr && scUpdateDirect(spr, ftPtr, knownTm))
                    ranDirectSc = true;
                else
                    call0(spr, id_update);
            }
        }
    }
    if (ranDirectSc) {
        if (slotOn(g_slot_sa_clear))
            spriteAnimClearDirect();
        else {
            static ConstCache ccSa;
            call0(cachedConst(ccSa, rb_cObject, id_SpriteAnimation), id_sa_clear);
        }
    }

    VALUE refl = rb_ivar_get(self, iv_sm_refl);
    VALUE gm = gvar(gv_game_map), gp = gvar(gv_game_player);
    if (RB_TYPE_P(refl, T_ARRAY)) {
        long n = RARRAY_LEN(refl);
        for (long i = 0; i < n; ++i) {
            VALUE rs = RARRAY_AREF(refl, i);
            VALUE rev = rb_ivar_get(rs, iv_event);
            VALUE rvis = (rev == gp) ? (map == gm ? Qtrue : Qfalse) : Qtrue;
            if (slotMatch(g_slot_reflected_c, rs)) {
                /* Classic ReflectedSprite#update never draws; just set @visible and dispose @sprite if any. */
                if (rb_ivar_get(rs, iv_ct_visible) != rvis)
                    rb_ivar_set(rs, iv_ct_visible, rvis);
                VALUE sp = rb_ivar_get(rs, iv_sprite);
                if (RTEST(sp)) {
                    call0(sp, id_dispose);
                    rb_ivar_set(rs, iv_sprite, Qnil);
                }
            } else {
                set1(rs, id_visible_set, rvis);
                call0(rs, id_update);
            }
        }
    }

    /* @playersprite.visible = @playersprite.visible && (self.map == $game_map || ...) */
    VALUE psp = rb_ivar_get(self, iv_sm_player_sp);
    if (RTEST(call0(psp, id_visible))) {
        bool keep = (map == gm);
        if (!keep) {
            VALUE px = rd(gp, RD_PLAYER_X), py = rd(gp, RD_PLAYER_Y);
            keep = (FIXNUM_P(px) && FIX2LONG(px) <= 0) || (FIXNUM_P(py) && FIX2LONG(py) <= 0);
            if (!keep && RTEST(gm)) {
                keep = cmp(px, ">=", call0(gm, id_width)) || cmp(py, ">=", call0(gm, id_height));
            }
        }
        if (!keep)
            set1(psp, id_visible_set, Qfalse);
    }

    VALUE weather = rb_ivar_get(self, iv_sm_weather);
    if (map != gm) {
        VALUE wmax = call0(weather, id_max);
        if (gt0(wmax)) {
            wmax = binop(wmax, '-', INT2FIX(2));
            set1(weather, id_max_set, wmax);
        }
        if (cmp(wmax, "<", INT2FIX(0))) {
            wmax = INT2FIX(0);
            set1(weather, id_max_set, wmax);
        }
        if (FIXNUM_P(wmax) && FIX2LONG(wmax) == 0) {
            set1(weather, id_type_set, INT2FIX(0));
            set1(weather, id_ox_set, INT2FIX(0));
            set1(weather, id_oy_set, INT2FIX(0));
        }
    } else {
        set1(weather, id_type_set, call0(gs, id_weather_type));
        set1(weather, id_max_set, call0(gs, id_weather_max));
        set1(weather, id_ox_set, LONG2FIX(tmox));
        set1(weather, id_oy_set, LONG2FIX(tmoy));
    }
    call0(weather, id_update);

    VALUE pics = rb_ivar_get(self, iv_sm_pics);
    if (RB_TYPE_P(pics, T_ARRAY)) {
        for (long i = 0; i < RARRAY_LEN(pics); ++i)
            call0(RARRAY_AREF(pics, i), id_update);
    }
    call0(rb_ivar_get(self, iv_sm_timer), id_update);
    set1(vp1, id_tone_set, call0(gs, id_tone));
    if (shake != 0)
        set1(vp1a, id_ox_set, binop(call0(vp1a, rb_intern("ox")), '+', vShake));
    set1(vp3, id_color_set_sm, call0(gs, id_flash_color));
    call0(vp1, id_update);
    call0(vp1a, id_update);
    call0(vp3, id_update);
    return Qnil;
}

VALUE nSpritesetUpdateBase(int argc, VALUE *, VALUE self) {
    return argc == 0 ? spritesetUpdateBase(self) : Qundef;
}

static inline VALUE spritesetAnimBody(VALUE self) {
    VALUE tilemap = rb_ivar_get(self, iv_sm_tilemap);
    if (RTEST(call0(tilemap, id_disposed)))
        return Qnil;
    VALUE ps = gvar(gv_PokemonSystem);
    VALUE tm = slotMatch(g_slot_tilemap, ps) ? nTilemap(0, nullptr, ps) : call0(ps, id_tilemap);
    VALUE vp3 = rb_ivar_get(self, iv_sm_vp3);
    if (RTEST(gvar(gv_RPGVX)) || (FIXNUM_P(tm) && FIX2LONG(tm) == 0)) {
        if (rb_ivar_get(self, iv_map) == gvar(gv_game_map)) {
            rb_funcall(self, id_pbDayNightTint, 1, vp3);
        } else {
            VALUE z[4] = {INT2FIX(0), INT2FIX(0), INT2FIX(0), INT2FIX(0)};
            rb_funcallv(call0(vp3, id_tone), id_set, 4, z);
        }
    } else {
        rb_funcall(self, id_pbDayNightTint, 1, tilemap);
        VALUE z[4] = {INT2FIX(0), INT2FIX(0), INT2FIX(0), INT2FIX(0)};
        rb_funcallv(call0(vp3, id_tone), id_set, 4, z);
    }
    if (spritesetUpdateBase(self) == Qundef)
        call0(self, rb_intern("_animationSprite_update"));
    VALUE us = rb_ivar_get(self, iv_sm_usersprites);
    if (RB_TYPE_P(us, T_ARRAY)) {
        for (long i = 0; i < RARRAY_LEN(us); ++i) {
            VALUE s = RARRAY_AREF(us, i);
            if (!RTEST(call0(s, id_disposed)))
                call0(s, id_update);
        }
    }
    return Qnil;
}

VALUE nSpritesetAnimUpdate(int argc, VALUE *, VALUE self) {
    return argc == 0 ? spritesetAnimBody(self) : Qundef;
}

static inline VALUE spritesetFootBody(VALUE self) {
    spritesetAnimBody(self);
    VALUE fs = rb_ivar_get(self, iv_sm_footsprites);
    if (RB_TYPE_P(fs, T_ARRAY) && RARRAY_LEN(fs) > 0) {
        for (long i = 0; i < RARRAY_LEN(fs); ++i)
            call0(RARRAY_AREF(fs, i), id_update);
    }
    return Qnil;
}

VALUE nSpritesetFootUpdate(int argc, VALUE *, VALUE self) {
    return argc == 0 ? spritesetFootBody(self) : Qundef;
}

VALUE nSpritesetHm7Update(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    if (isHm7On())
        return Qundef;
    return spritesetFootBody(self);
}

/* ------------------------------------------------------------------ */
/* Modern Essentials (v19-v22) C++ natives: Game_Character#moving?,
 * Game_Character#jumping?, Game_Event#should_update?, and pure-C
 * Game_Event page-unchanged check (eliminates ~50% of Ecruteak Gym CPU). */
ID iv_mod_jump_dist, iv_mod_to_update, iv_mod_sprite_size, iv_mod_width, iv_mod_name_upd;
ID id_c_REAL_RES_X, id_c_REAL_RES_Y, id_c_X_SUBPIXELS, id_c_Y_SUBPIXELS, id_c_TILE_WIDTH, id_c_TILE_HEIGHT;
ID id_mod_switches, id_mod_var_id, id_mod_var_val, gv_data_system;
ID iv_mod_anim_id, iv_mod_shadow, iv_mod_quest_icon, iv_mod_manual_refresh, iv_mod_pending_bitmap;
ID iv_mod_hr_st, iv_mod_transparent, iv_mod_moved_last, iv_mod_moved_this, iv_mod_stopped_last;
ID iv_mod_stopped_this, iv_mod_in_menu;
ID iv_mod_move_timer, iv_mod_jump_timer, iv_mod_updated_last, iv_mod_moveto, id_mod_variables;

static inline long gameMapIntConst(ID cid, long fallback) {
    VALUE v = gameMapConst(cid);
    return FIXNUM_P(v) ? FIX2LONG(v) : fallback;
}

VALUE nMovingModern(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE rx = rb_ivar_get(self, iv_c_real_x), x = rb_ivar_get(self, iv_x);
    VALUE ry = rb_ivar_get(self, iv_c_real_y), y = rb_ivar_get(self, iv_y);
    long rrx = gameMapIntConst(id_c_REAL_RES_X, 128);
    long rry = gameMapIntConst(id_c_REAL_RES_Y, 128);
    if (FIXNUM_P(rx) && FIXNUM_P(x) && FIXNUM_P(ry) && FIXNUM_P(y)) {
        return (FIX2LONG(rx) != FIX2LONG(x) * rrx || FIX2LONG(ry) != FIX2LONG(y) * rry) ? Qtrue : Qfalse;
    }
    double drx, dx, dry, dy;
    if (numOf(rx, drx) && numOf(x, dx) && numOf(ry, dry) && numOf(y, dy)) {
        return (drx != dx * (double)rrx || dry != dy * (double)rry) ? Qtrue : Qfalse;
    }
    return Qundef;
}

VALUE nJumpingModern(int argc, VALUE *, VALUE self) {
    if (argc != 0)
        return Qundef;
    VALUE jdl = rb_ivar_get(self, iv_mod_jump_dist);
    if (FIXNUM_P(jdl)) {
        if (FIX2LONG(jdl) > 0)
            return Qtrue;
    } else if (RB_FLOAT_TYPE_P(jdl)) {
        if (RFLOAT_VALUE(jdl) > 0.0)
            return Qtrue;
    } else if (!NIL_P(jdl)) {
        return Qundef;
    }
    VALUE jc = rb_ivar_get(self, iv_jump_count);
    if (FIXNUM_P(jc))
        return FIX2LONG(jc) > 0 ? Qtrue : Qfalse;
    if (RB_FLOAT_TYPE_P(jc))
        return RFLOAT_VALUE(jc) > 0.0 ? Qtrue : Qfalse;
    return NIL_P(jc) ? Qfalse : Qundef;
}

/* v20/v21: a move or a jump is a timer, nil when there is none. */
VALUE nMovingTimer(int argc, VALUE *, VALUE self) {
    return argc != 0 ? Qundef : NIL_P(rb_ivar_get(self, iv_mod_move_timer)) ? Qfalse : Qtrue;
}
VALUE nJumpingTimer(int argc, VALUE *, VALUE self) {
    return argc != 0 ? Qundef : NIL_P(rb_ivar_get(self, iv_mod_jump_timer)) ? Qfalse : Qtrue;
}

static inline bool containsUpdateCI(const char *s, long len) {
    if (len < 6)
        return false;
    for (long i = 0; i <= len - 6; ++i) {
        if ((s[i] | 32) == 'u' && (s[i + 1] | 32) == 'p' && (s[i + 2] | 32) == 'd' &&
            (s[i + 3] | 32) == 'a' && (s[i + 4] | 32) == 't' && (s[i + 5] | 32) == 'e')
            return true;
    }
    return false;
}

VALUE nShouldUpdateModern(int argc, VALUE *argv, VALUE self) {
    if (argc > 1)
        return Qundef;
    bool recalc = (argc == 1) ? RTEST(argv[0]) : false;
    if (!recalc)
        return rb_ivar_get(self, iv_mod_to_update);
    VALUE trig = rb_ivar_get(self, iv_c_trigger);
    if (FIXNUM_P(trig)) {
        long t = FIX2LONG(trig);
        if (t == 3 || t == 4)
            return Qtrue;
    }
    if (RTEST(rb_ivar_get(self, iv_ch_mrf)))
        return Qtrue;
    VALUE cachedUpd = rb_ivar_get(self, iv_mod_name_upd);
    if (NIL_P(cachedUpd)) {
        VALUE ev = rb_ivar_get(self, iv_event);
        VALUE nm = (!SPECIAL_CONST_P(ev) && !NIL_P(ev)) ? rd(ev, RD_EV_NAME) : Qnil;
        bool hasUpd = RB_TYPE_P(nm, T_STRING) && containsUpdateCI(RSTRING_PTR(nm), RSTRING_LEN(nm));
        cachedUpd = hasUpd ? Qtrue : Qfalse;
        rb_ivar_set(self, iv_mod_name_upd, cachedUpd);
    }
    if (cachedUpd == Qtrue)
        return Qtrue;
    VALUE ss = rb_ivar_get(self, iv_mod_sprite_size);
    if (!RB_TYPE_P(ss, T_ARRAY) || RARRAY_LEN(ss) < 2)
        return Qundef;
    VALUE sw0 = RARRAY_AREF(ss, 0), sh0 = RARRAY_AREF(ss, 1);
    if (!FIXNUM_P(sw0) || !FIXNUM_P(sh0))
        return Qundef;
    VALUE m = charMapFast(self);
    if (SPECIAL_CONST_P(m))
        return Qundef;
    double rx, ry, dx, dy;
    if (!numOf(rb_ivar_get(self, iv_c_real_x), rx) || !numOf(rb_ivar_get(self, iv_c_real_y), ry) ||
        !numOf(rd(m, RD_MAP_DISPLAY_X), dx) || !numOf(rd(m, RD_MAP_DISPLAY_Y), dy))
        return Qundef;
    VALUE vw = rb_ivar_get(self, iv_mod_width);
    long cw = FIXNUM_P(vw) ? FIX2LONG(vw) : 1;
    long xsub = gameMapIntConst(id_c_X_SUBPIXELS, 4);
    long ysub = gameMapIntConst(id_c_Y_SUBPIXELS, 4);
    long tw = gameMapIntConst(id_c_TILE_WIDTH, 32);
    long th = gameMapIntConst(id_c_TILE_HEIGHT, 32);
    long sx = (long)llround((rx - dx) / (double)xsub) + (cw * tw) / 2;
    long hw = FIX2LONG(sw0) / 2;
    long gw = shState->graphics().width();
    if (sx - hw > gw + 2 * tw)
        return Qfalse;
    if (sx + hw < -2 * tw)
        return Qfalse;
    long sy = (long)llround((ry - dy) / (double)ysub) + th;
    long gh = shState->graphics().height();
    if (sy - FIX2LONG(sh0) > gh + 2 * th)
        return Qfalse;
    if (sy < -2 * th)
        return Qfalse;
    return Qtrue;
}

/* v20/v21: an event that was updated once keeps being updated, and one that was moved elsewhere is
 * updated once. Anything the flags do not settle is left to the game's method. */
VALUE nShouldUpdateTimer(int argc, VALUE *argv, VALUE self) {
    if (argc > 1)
        return Qundef;
    if (argc == 0 || !RTEST(argv[0]))
        return rb_ivar_get(self, iv_mod_to_update);
    if (RTEST(rb_ivar_get(self, iv_mod_updated_last)) || RTEST(rb_ivar_get(self, iv_ch_mrf)) ||
        RTEST(rb_ivar_get(self, iv_mod_moveto)))
        return Qtrue;
    VALUE trig = rb_ivar_get(self, iv_c_trigger);
    if (trig == INT2FIX(3) || trig == INT2FIX(4))
        return Qtrue;
    return Qundef;
}

/* Fast pure-C check whether a modern Essentials Game_Event's active page is unchanged.
 * Returns Qtrue only when we proved new_page == @page with zero side effects;
 * returns Qfalse on any page change, erased event, script `s:` switch, or unknown type
 * so Ruby's full Game_Event#refresh (and ParticleEngine / mod wrappers) runs untouched. */
VALUE nevEventPageSame(VALUE, VALUE self) {
    if (SPECIAL_CONST_P(self) || RTEST(rb_ivar_get(self, iv_ev_erased)))
        return Qfalse;
    VALUE cur = rb_ivar_get(self, iv_ev_page);
    VALUE ev = rb_ivar_get(self, iv_event);
    if (SPECIAL_CONST_P(ev))
        return Qfalse;
    VALUE pages = rd(ev, RD_EV_PAGES);
    if (!RB_TYPE_P(pages, T_ARRAY))
        return Qfalse;
    VALUE mapId = rb_ivar_get(self, iv_ev_map_id);
    VALUE evId = Qundef;
    VALUE ds = gvar(gv_data_system);
    VALUE swNames = (!SPECIAL_CONST_P(ds) && !NIL_P(ds)) ? call0(ds, id_mod_switches) : Qnil;
    if (!RB_TYPE_P(swNames, T_ARRAY))
        return Qfalse;
    VALUE gv = gvar(gv_game_variables);
    VALUE gvData = (!SPECIAL_CONST_P(gv) && !NIL_P(gv)) ? rb_ivar_get(gv, iv_ip_data) : Qnil;
    bool gvArrOk = RB_TYPE_P(gvData, T_ARRAY) && RBASIC_CLASS(gvData) == rb_cArray;

    VALUE newPage = Qnil;
    for (long i = RARRAY_LEN(pages) - 1; i >= 0; --i) {
        VALUE page = RARRAY_AREF(pages, i);
        VALUE c = rd(page, RD_PAGE_COND);
        if (SPECIAL_CONST_P(c))
            return Qfalse;
        if (RTEST(rd(c, RD_C_SW1_VALID))) {
            VALUE id = rd(c, RD_C_SW1_ID);
            if (!FIXNUM_P(id))
                return Qfalse;
            long sid = FIX2LONG(id);
            VALUE nm = rb_ary_entry(swNames, sid);
            if (!RB_TYPE_P(nm, T_STRING))
                return Qfalse; /* no name: the versions answer differently */
            if (RSTRING_LEN(nm) >= 2 && RSTRING_PTR(nm)[0] == 's' && RSTRING_PTR(nm)[1] == ':')
                return Qfalse; /* script switch: let Ruby evaluate */
            if (!RTEST(switchesGetDirect(id)))
                continue;
        }
        if (RTEST(rd(c, RD_C_SW2_VALID))) {
            VALUE id = rd(c, RD_C_SW2_ID);
            if (!FIXNUM_P(id))
                return Qfalse;
            long sid = FIX2LONG(id);
            VALUE nm = rb_ary_entry(swNames, sid);
            if (!RB_TYPE_P(nm, T_STRING))
                return Qfalse; /* no name: the versions answer differently */
            if (RSTRING_LEN(nm) >= 2 && RSTRING_PTR(nm)[0] == 's' && RSTRING_PTR(nm)[1] == ':')
                return Qfalse;
            if (!RTEST(switchesGetDirect(id)))
                continue;
        }
        if (RTEST(rd(c, RD_C_VAR_VALID))) {
            if (!gvArrOk)
                return Qfalse;
            VALUE vid = call0(c, id_mod_var_id);
            /* v21 also has script variables ("s:..." names, as for switches) */
            VALUE varNames = call0(ds, id_mod_variables);
            VALUE vnm = RB_TYPE_P(varNames, T_ARRAY) && FIXNUM_P(vid) ? rb_ary_entry(varNames, FIX2LONG(vid)) : Qnil;
            if (RB_TYPE_P(vnm, T_STRING) && RSTRING_LEN(vnm) >= 2 && RSTRING_PTR(vnm)[0] == 's' && RSTRING_PTR(vnm)[1] == ':')
                return Qfalse;
            VALUE vval = call0(c, id_mod_var_val);
            if (!FIXNUM_P(vid) || !FIXNUM_P(vval))
                return Qfalse;
            long vi = FIX2LONG(vid);
            VALUE curV = (vi >= 0 && vi <= 5000) ? rb_ary_entry(gvData, vi) : INT2FIX(0);
            if (NIL_P(curV))
                curV = INT2FIX(0);
            if (!FIXNUM_P(curV))
                return Qfalse;
            if (FIX2LONG(curV) < FIX2LONG(vval))
                continue;
        }
        if (RTEST(rd(c, RD_C_SELF_VALID))) {
            if (evId == Qundef)
                evId = rd(ev, RD_EV_ID);
            VALUE v = selfSwitchGetDirect(mapId, evId, rd(c, RD_C_SELF_CH));
            if (v != Qtrue)
                continue;
        }
        newPage = page;
        break;
    }
    return (newPage == cur) ? Qtrue : Qfalse;
}

static inline bool isNilOrEmptyStr(VALUE v) {
    return NIL_P(v) || (RB_TYPE_P(v, T_STRING) && RSTRING_LEN(v) == 0);
}

static inline bool valEqStr(VALUE a, VALUE b) {
    if (a == b)
        return true;
    if (RB_TYPE_P(a, T_STRING) && RB_TYPE_P(b, T_STRING))
        return RSTRING_LEN(a) == RSTRING_LEN(b) &&
               memcmp(RSTRING_PTR(a), RSTRING_PTR(b), (size_t)RSTRING_LEN(a)) == 0;
    return false;
}

static ID iv_mod_tone, iv_mod_reflection, iv_mod_shadow_visible;

static inline long floorDivLong(long a, long b) {
    long q = a / b;
    long r = a % b;
    if (r != 0 && ((r < 0) != (b < 0)))
        --q;
    return q;
}

/* Pure-C fast skip & scroll update for modern Essentials Sprite_Character#update.
 * Reads @character / @__hr_st directly and updates Sprite + @shadow coordinates in C++
 * on scroll-only frames, bypassing all 5 Ruby Sprite_Character#update wrappers. */
VALUE nevModernSpriteSkip(VALUE, VALUE self) {
    if (SPECIAL_CONST_P(self))
        return Qfalse;
    VALUE ch = rb_ivar_get(self, iv_character);
    if (SPECIAL_CONST_P(ch))
        return Qfalse;
    VALUE geClass = rb_const_defined(rb_cObject, id_Game_Event) ? rb_const_get(rb_cObject, id_Game_Event) : Qnil;
    if (RBASIC_CLASS(ch) != geClass)
        return Qfalse;
    if (!RB_TYPE_P(self, T_DATA) || RTYPEDDATA_TYPE(self) != &SpriteType)
        return Qfalse;
    Sprite *sp = static_cast<Sprite *>(RTYPEDDATA_DATA(self));
    if (!sp || sp->isDisposed())
        return Qfalse;

    VALUE chAnim = rb_ivar_get(ch, iv_mod_anim_id);
    VALUE shadow = rb_ivar_get(self, iv_mod_shadow);
    VALUE qicon = rb_ivar_get(self, iv_mod_quest_icon);
    VALUE refl = rb_ivar_get(self, iv_mod_reflection);

    /* Fast path 1: graphicless, animationless, already-hidden event */
    if (rb_ivar_get(self, iv_tile_id) == INT2FIX(0) &&
        isNilOrEmptyStr(rb_ivar_get(self, iv_character_name)) &&
        rb_ivar_get(ch, iv_tile_id) == INT2FIX(0) &&
        isNilOrEmptyStr(rb_ivar_get(ch, iv_character_name)) &&
        chAnim == INT2FIX(0) &&
        sp->getBitmap() == nullptr &&
        NIL_P(qicon) &&
        NIL_P(refl)) {
        if (NIL_P(shadow))
            return Qtrue;
        if (RB_TYPE_P(shadow, T_DATA) && RTYPEDDATA_TYPE(shadow) == &SpriteType) {
            Sprite *sh = static_cast<Sprite *>(RTYPEDDATA_DATA(shadow));
            if (!sh || sh->isDisposed() || !sh->getVisible())
                return Qtrue;
        }
    }

    /* Fast path 2: static visible/tile/NPC event (stationary or pure scroll) */
    VALUE st = rb_ivar_get(self, iv_mod_hr_st);
    if (!RB_TYPE_P(st, T_ARRAY) || RARRAY_LEN(st) < 26)
        return Qfalse;
    if (RARRAY_AREF(st, 0) != ch)
        return Qfalse;
    VALUE vFc = RARRAY_AREF(st, 14), vTtl = RARRAY_AREF(st, 15);
    if (!FIXNUM_P(vFc) || !FIXNUM_P(vTtl))
        return Qfalse;
    long fc = (long)shState->graphics().getFrameCount();
    if (fc - FIX2LONG(vFc) >= FIX2LONG(vTtl))
        return Qfalse;
    if (RTEST(rb_ivar_get(self, iv_mod_manual_refresh)) || RTEST(rb_ivar_get(self, iv_mod_pending_bitmap)))
        return Qfalse;
    if (chAnim != INT2FIX(0))
        return Qfalse;
    if (nJumpingModern(0, nullptr, ch) != Qfalse || !NIL_P(rb_ivar_get(ch, iv_mod_jump_timer)))
        return Qfalse;
    if (RARRAY_AREF(st, 1) != rb_ivar_get(ch, iv_ev_page))
        return Qfalse;
    VALUE rx = rb_ivar_get(ch, iv_c_real_x), ry = rb_ivar_get(ch, iv_c_real_y);
    if (!eqv(RARRAY_AREF(st, 2), rx) || !eqv(RARRAY_AREF(st, 3), ry))
        return Qfalse;
    if (RARRAY_AREF(st, 4) != rb_ivar_get(ch, iv_tile_id))
        return Qfalse;
    if (!valEqStr(RARRAY_AREF(st, 5), rb_ivar_get(ch, iv_character_name)))
        return Qfalse;
    if (RARRAY_AREF(st, 6) != rb_ivar_get(ch, iv_character_hue) ||
        RARRAY_AREF(st, 7) != rb_ivar_get(ch, iv_direction) ||
        RARRAY_AREF(st, 8) != rb_ivar_get(ch, iv_ch_pattern) ||
        RARRAY_AREF(st, 9) != rb_ivar_get(ch, iv_ch_opacity) ||
        RARRAY_AREF(st, 10) != rb_ivar_get(ch, iv_ch_blend_type) ||
        RARRAY_AREF(st, 11) != rb_ivar_get(ch, iv_mod_transparent))
        return Qfalse;
    VALUE chTone = rb_ivar_get(ch, iv_mod_tone);
    if (!NIL_P(chTone)) {
        Tone *tn = getPrivateDataNoRaise<Tone>(chTone);
        if (!tn || tn->hasEffect())
            return Qfalse;
    }
    if (RARRAY_LEN(st) >= 31 && RARRAY_AREF(st, 30) != rb_ivar_get(ch, iv_mod_shadow_visible))
        return Qfalse;

    VALUE m = charMapFast(ch);
    if (SPECIAL_CONST_P(m))
        return Qfalse;
    VALUE dx = rd(m, RD_MAP_DISPLAY_X), dy = rd(m, RD_MAP_DISPLAY_Y);
    bool prevOn = RTEST(RARRAY_AREF(st, 22));
    if (eqv(dx, RARRAY_AREF(st, 12)) && eqv(dy, RARRAY_AREF(st, 13))) {
        if (!NIL_P(refl) && prevOn)
            rb_funcallv(refl, id_update, 0, nullptr);
        return Qtrue;
    }

    if (!RTEST(RARRAY_AREF(st, 25)))
        return Qfalse;
    VALUE vXsub = RARRAY_AREF(st, 16), vYsub = RARRAY_AREF(st, 17);
    VALUE vXoff = RARRAY_AREF(st, 18), vYoff = RARRAY_AREF(st, 19);
    VALUE vGw96 = RARRAY_AREF(st, 20), vGh96 = RARRAY_AREF(st, 21);
    if (!FIXNUM_P(vXsub) || !FIXNUM_P(vYsub) || !FIXNUM_P(vXoff) || !FIXNUM_P(vYoff) ||
        !FIXNUM_P(vGw96) || !FIXNUM_P(vGh96))
        return Qfalse;
    long xsub = FIX2LONG(vXsub), ysub = FIX2LONG(vYsub);
    if (xsub <= 0 || ysub <= 0)
        return Qfalse;
    const long stLen = RARRAY_LEN(st);
    const long roundMode = (stLen >= 30 && FIXNUM_P(RARRAY_AREF(st, 29))) ? FIX2LONG(RARRAY_AREF(st, 29)) : 0;
    long sx, sy;
    double dsyFloat = 0.0;
    bool syIsFloat = false;
    if (roundMode == 1) {
        if (FIXNUM_P(rx) && FIXNUM_P(dx)) {
            sx = floorDivLong(FIX2LONG(rx) - FIX2LONG(dx) + 3, xsub) + FIX2LONG(vXoff);
        } else {
            double drx, ddx;
            if (!numOf(rx, drx) || !numOf(dx, ddx))
                return Qfalse;
            sx = (long)((drx - ddx + 3.0) / (double)xsub + (double)FIX2LONG(vXoff));
        }
        if (FIXNUM_P(ry) && FIXNUM_P(dy)) {
            sy = floorDivLong(FIX2LONG(ry) - FIX2LONG(dy) + 3, ysub) + FIX2LONG(vYoff);
        } else {
            double dry, ddy;
            if (!numOf(ry, dry) || !numOf(dy, ddy))
                return Qfalse;
            dsyFloat = (dry - ddy + 3.0) / (double)ysub + (double)FIX2LONG(vYoff);
            sy = (long)dsyFloat;
            syIsFloat = true;
        }
    } else {
        double drx, dry, ddx, ddy;
        if (!numOf(rx, drx) || !numOf(ry, dry) || !numOf(dx, ddx) || !numOf(dy, ddy))
            return Qfalse;
        sx = (long)llround((drx - ddx) / (double)xsub) + FIX2LONG(vXoff);
        sy = (long)llround((dry - ddy) / (double)ysub) + FIX2LONG(vYoff);
    }
    bool on = !(sx < -96 || sx > FIX2LONG(vGw96) || sy < -96 || sy > FIX2LONG(vGh96));
    if (!on && !prevOn) {
        rb_ary_store(st, 12, dx);
        rb_ary_store(st, 13, dy);
        ++g_essSpriteScrollSkips;
        return Qtrue;
    }
    if (on && prevOn) {
        Bitmap *bm = sp->getBitmap();
        if (!bm || bm->isDisposed())
            return Qfalse;
        VALUE anims = rb_ivar_get(self, iv_animations);
        VALUE lanims = rb_ivar_get(self, iv_loopAnimations);
        if ((RB_TYPE_P(anims, T_ARRAY) && RARRAY_LEN(anims) > 0) ||
            (RB_TYPE_P(lanims, T_ARRAY) && RARRAY_LEN(lanims) > 0))
            return Qfalse;
        VALUE vZconst = RARRAY_AREF(st, 23), vZoff = RARRAY_AREF(st, 24);
        long nz;
        if (FIXNUM_P(vZconst))
            nz = FIX2LONG(vZconst);
        else if (FIXNUM_P(vZoff))
            nz = syIsFloat ? (long)(dsyFloat + (double)FIX2LONG(vZoff)) : (sy + FIX2LONG(vZoff));
        else
            return Qfalse;
        sp->setX((int)sx);
        sp->setY((int)sy);
        sp->setZ((int)nz);
        if (!NIL_P(rb_ivar_get(self, iv_resizedX)))
            rb_ivar_set(self, iv_resizedX, LONG2NUM(sx));
        if (!NIL_P(rb_ivar_get(self, iv_resizedY)))
            rb_ivar_set(self, iv_resizedY, LONG2NUM(sy));
        if (!NIL_P(shadow)) {
            if (RB_TYPE_P(shadow, T_DATA) && RTYPEDDATA_TYPE(shadow) == &SpriteType) {
                Sprite *sh = static_cast<Sprite *>(RTYPEDDATA_DATA(shadow));
                if (sh && !sh->isDisposed() && sh->getVisible()) {
                    const long shDx = (stLen >= 29 && FIXNUM_P(RARRAY_AREF(st, 26))) ? FIX2LONG(RARRAY_AREF(st, 26)) : 0;
                    const long shDy = (stLen >= 29 && FIXNUM_P(RARRAY_AREF(st, 27))) ? FIX2LONG(RARRAY_AREF(st, 27)) : -6;
                    const long shDz = (stLen >= 29 && FIXNUM_P(RARRAY_AREF(st, 28))) ? FIX2LONG(RARRAY_AREF(st, 28)) : -1;
                    long shx = sx + shDx;
                    long shy = syIsFloat ? (long)(dsyFloat + (double)shDy) : (sy + shDy);
                    sh->setX((int)shx);
                    sh->setY((int)shy);
                    sh->setZ((int)(nz + shDz));
                    if (!NIL_P(rb_ivar_get(shadow, iv_resizedX)))
                        rb_ivar_set(shadow, iv_resizedX, LONG2NUM(shx));
                    if (!NIL_P(rb_ivar_get(shadow, iv_resizedY)))
                        rb_ivar_set(shadow, iv_resizedY, LONG2NUM(shy));
                }
            } else {
                return Qfalse;
            }
        }
        if (!NIL_P(refl))
            rb_funcallv(refl, id_update, 0, nullptr);
        rb_ary_store(st, 12, dx);
        rb_ary_store(st, 13, dy);
        ++g_essSpriteScrollSkips;
        return Qtrue;
    }
    return Qfalse;
}

/* Pure-C fast skip for idle static Game_Event#update in modern Essentials (v19).
 * Computes @to_update = should_update?(true); skips offscreen events immediately,
 * and for static idle onscreen events (@move_type == 0, not moving/jumping, no route/
 * interpreter/auto-trigger/step-anime, Fixnum @stop_count) increments @stop_count and skips. */
VALUE nevModernEventUpdateSkip(VALUE, VALUE self) {
    if (SPECIAL_CONST_P(self))
        return Qfalse;
    VALUE trueVal = Qtrue;
    VALUE upd = nShouldUpdateModern(1, &trueVal, self);
    if (upd == Qundef)
        return Qfalse;
    rb_ivar_set(self, iv_mod_to_update, upd);
    if (!RTEST(upd))
        return Qtrue;

    if (nMovingModern(0, nullptr, self) != Qfalse)
        return Qfalse;
    if (nJumpingModern(0, nullptr, self) != Qfalse)
        return Qfalse;
    if (RTEST(rb_ivar_get(self, iv_ch_mrf)) || RTEST(rb_ivar_get(self, iv_c_need_refresh)))
        return Qfalse;
    if (!NIL_P(rb_ivar_get(self, iv_c_interpreter)))
        return Qfalse;
    VALUE trig = rb_ivar_get(self, iv_c_trigger);
    if (FIXNUM_P(trig)) {
        long t = FIX2LONG(trig);
        if (t == 2 || t == 3)
            return Qfalse;
    }
    if (rb_ivar_get(self, iv_ch_move_type) != INT2FIX(0))
        return Qfalse;
    if (RTEST(rb_ivar_get(self, iv_ch_step_anime)))
        return Qfalse;
    VALUE wc = rb_ivar_get(self, iv_ch_wait);
    if (!NIL_P(wc) && wc != INT2FIX(0))
        return Qfalse;
    VALUE ac = rb_ivar_get(self, iv_ch_anime_count);
    if (!NIL_P(ac) && ac != INT2FIX(0))
        return Qfalse;
    if (RTEST(rb_ivar_get(self, iv_mod_moved_last)) ||
        RTEST(rb_ivar_get(self, iv_mod_moved_this)) ||
        RTEST(rb_ivar_get(self, iv_mod_stopped_last)) ||
        RTEST(rb_ivar_get(self, iv_mod_stopped_this)))
        return Qfalse;
    VALUE gt = gvar(gv_game_temp);
    if (SPECIAL_CONST_P(gt) || NIL_P(gt))
        return Qfalse;
    if (!RTEST(rb_ivar_get(gt, iv_mod_in_menu))) {
        if (!RTEST(rb_ivar_get(self, iv_ch_starting)) && !RTEST(rb_ivar_get(self, iv_c_locked))) {
            VALUE sc = rb_ivar_get(self, iv_ch_stop_count);
            if (!FIXNUM_P(sc) || FIX2LONG(sc) >= 100000000L)
                return Qfalse;
            rb_ivar_set(self, iv_ch_stop_count, LONG2FIX(FIX2LONG(sc) + 1));
        }
    }
    return Qtrue;
}

VALUE nevHm7Off(VALUE, VALUE on) {
    g_hm7AlwaysFalse = RTEST(on);
    return Qnil;
}

void fastExtrasInitIds() {
#define I(v, s) v = rb_intern(s)
    I(iv_ip_hr_child, "@__hr_child");
    I(iv_mod_tone, "@tone");
    I(id_ip_get_character, "get_character");
    I(id_ip_force_move_route, "force_move_route");
    I(iv_ch_orig_mr, "@original_move_route"); I(iv_ch_orig_mri, "@original_move_route_index");
    I(iv_ch_mr, "@move_route"); I(iv_ch_mri, "@move_route_index"); I(iv_ch_mrf, "@move_route_forcing");
    I(iv_ch_prelock_dir, "@prelock_direction"); I(iv_ch_wait, "@wait_count");
    I(iv_ch_dir_fix, "@direction_fix"); I(iv_ch_stop_count, "@stop_count");
    I(iv_ch_anime_count, "@anime_count"); I(iv_ch_move_speed, "@move_speed");
    I(iv_ch_move_freq, "@move_frequency"); I(iv_ch_move_type, "@move_type");
    I(iv_ch_walk_anime, "@walk_anime"); I(iv_ch_step_anime, "@step_anime");
    I(iv_ch_pattern, "@pattern"); I(iv_ch_orig_pattern, "@original_pattern");
    I(iv_ch_orig_dir, "@original_direction"); I(iv_ch_through, "@through");
    I(iv_ch_opacity, "@opacity"); I(iv_ch_blend_type, "@blend_type"); I(iv_ch_starting, "@starting");
    I(iv_ch_dep_events, "@dependentEvents"); I(iv_ch_lock_pattern, "@lock_pattern");
    I(iv_ch_jump_peak, "@jump_peak");
    I(iv_ev_pe_refresh, "@pe_refresh"); I(iv_ev_altitude, "@altitude"); I(iv_ev_floating, "@floating");
    I(iv_gm_scroll_rest, "@scroll_rest"); I(iv_gm_scroll_speed, "@scroll_speed");
    I(iv_gm_scroll_dir, "@scroll_direction"); I(iv_gm_common_events, "@common_events");
    I(iv_gm_fog_ox, "@fog_ox"); I(iv_gm_fog_oy, "@fog_oy"); I(iv_gm_fog_sx, "@fog_sx");
    I(iv_gm_fog_sy, "@fog_sy"); I(iv_gm_fog_tone_dur, "@fog_tone_duration");
    I(iv_gm_fog_op_dur, "@fog_opacity_duration");
    I(iv_rs_whiten, "@_whiten_duration"); I(iv_rs_appear, "@_appear_duration");
    I(iv_rs_escape, "@_escape_duration"); I(iv_rs_collapse, "@_collapse_duration");
    I(iv_rs_damage, "@_damage_duration"); I(iv_rs_blink, "@_blink");
    I(iv_sc_disposed, "@disposed"); I(iv_sc_ombrelist, "@ombrelist"); I(iv_bitmap_hidden, "bitmap");
    I(iv_ab_bitmap, "@bitmap"); I(iv_gb_disposed, "@disposed"); I(iv_gb_gifbitmaps, "@gifbitmaps");
    I(iv_sm_pan_name, "@panorama_name"); I(iv_sm_pan_hue, "@panorama_hue");
    I(iv_sm_fog_name, "@fog_name"); I(iv_sm_fog_hue, "@fog_hue");
    I(iv_sm_pan, "@panorama"); I(iv_sm_fog, "@fog"); I(iv_sm_tilemap, "@tilemap");
    I(iv_sm_vp1, "@viewport1"); I(iv_sm_vp1a, "@viewport1a"); I(iv_sm_vp3, "@viewport3");
    I(iv_sm_chars, "@character_sprites"); I(iv_sm_refl, "@reflectedSprites");
    I(iv_sm_player_sp, "@playersprite"); I(iv_sm_weather, "@weather");
    I(iv_sm_pics, "@picture_sprites"); I(iv_sm_timer, "@timer_sprite");
    I(iv_sm_usersprites, "@usersprites"); I(iv_sm_footsprites, "@footsprites");
    I(id_ch_after_turn, "pbCheckEventTriggerAfterTurning");
    I(id_ch_update_jump, "update_jump"); I(id_ch_update_move, "update_move");
    I(id_ch_update_stop, "update_stop"); I(id_ch_mtc, "move_type_custom");
    I(id_ch_mtr, "move_type_random"); I(id_ch_mttp, "move_type_toward_player");
    I(id_ch_upd_pattern, "update_pattern"); I(id_gm_maps, "maps");
    I(id_gm_setCurrentMap, "setCurrentMap"); I(id_gm_refresh, "refresh");
    I(id_gm_need_refresh, "need_refresh"); I(id_gm_scroll_d, "scroll_down");
    I(id_gm_scroll_l, "scroll_left"); I(id_gm_scroll_r, "scroll_right"); I(id_gm_scroll_u, "scroll_up");
    I(id_ce_list, "list"); I(id_sa_clear, "clear"); I(id_cv_animations, "@@_animations");
    I(id_SpriteAnimation, "SpriteAnimation"); I(id_PBDayNight, "PBDayNight"); I(id_Scene_Map, "Scene_Map");
    I(id_PokemonSystem, "PokemonSystem"); I(id_MetadataOutdoor, "MetadataOutdoor");
    I(id_ENABLESHADING, "ENABLESHADING"); I(id_getTone, "getTone");
    I(id_red, "red"); I(id_green, "green"); I(id_blue, "blue"); I(id_gray, "gray");
    I(id_AnimatedBitmap, "AnimatedBitmap"); I(id_GifBitmap, "GifBitmap");
    I(id_Game_Event, "Game_Event"); I(id_Game_Character, "Game_Character");
    I(id_pan_name, "panorama_name"); I(id_pan_hue, "panorama_hue");
    I(id_fog_name, "fog_name"); I(id_fog_hue, "fog_hue"); I(id_fog_zoom, "fog_zoom");
    I(id_fog_op, "fog_opacity"); I(id_fog_bt, "fog_blend_type");
    I(id_fog_ox, "fog_ox"); I(id_fog_oy, "fog_oy"); I(id_fog_tone, "fog_tone");
    I(id_ox_set, "ox="); I(id_rect, "rect"); I(id_shake, "shake");
    I(id_weather_type, "weather_type"); I(id_weather_max, "weather_max");
    I(id_flash_color, "flash_color"); I(id_color_set_sm, "color=");
    I(id_map_data, "map_data"); I(id_xsize, "xsize"); I(id_ysize, "ysize");
    I(id_type_set, "type="); I(id_max_set, "max="); I(id_max, "max");
    I(id_usersprites_upd, "update"); I(id_footsprites, "footsprites");
    I(id_update_hm7_sm, "update_hm7_spriteset_map"); I(id_old_update_foot, "old_update_foot");
    I(id_shadow_update, "shadow_update"); I(id_update_or, "update_or");
    I(id_nf_particles_refresh, "nf_particles_game_map_refresh");
    I(id_refresh_hm7, "refresh_hm7_game_character"); I(id_check_commands, "check_commands");
    I(id_update_old2, "update_old2");
    I(gv_PokemonSystem, "$PokemonSystem"); I(gv_game_screen, "$game_screen");
    I(gv_game_system, "$game_system"); I(gv_PokemonGlobal, "$PokemonGlobal");
    I(gv_scene, "$scene"); I(gv_RPGVX, "$RPGVX");
    I(iv_mod_jump_dist, "@jump_distance_left"); I(iv_mod_to_update, "@to_update");
    I(iv_mod_sprite_size, "@sprite_size"); I(iv_mod_width, "@width");
    I(iv_mod_name_upd, "@__hr_name_upd");
    I(id_c_REAL_RES_X, "REAL_RES_X"); I(id_c_REAL_RES_Y, "REAL_RES_Y");
    I(id_c_X_SUBPIXELS, "X_SUBPIXELS"); I(id_c_Y_SUBPIXELS, "Y_SUBPIXELS");
    I(id_c_TILE_WIDTH, "TILE_WIDTH"); I(id_c_TILE_HEIGHT, "TILE_HEIGHT");
    I(id_mod_switches, "switches"); I(id_mod_var_id, "variable_id");
    I(id_mod_var_val, "variable_value"); I(gv_data_system, "$data_system");
    I(iv_mod_anim_id, "@animation_id"); I(iv_mod_shadow, "@shadow");
    I(iv_mod_reflection, "@reflection"); I(iv_mod_shadow_visible, "@shadow_visible");
    I(iv_mod_quest_icon, "@quest_icon"); I(iv_mod_manual_refresh, "@manual_refresh");
    I(iv_mod_pending_bitmap, "@pending_bitmap"); I(iv_mod_hr_st, "@__hr_st");
    I(iv_mod_transparent, "@transparent"); I(iv_mod_moved_last, "@moved_last_frame");
    I(iv_mod_moved_this, "@moved_this_frame"); I(iv_mod_stopped_last, "@stopped_last_frame");
    I(iv_mod_stopped_this, "@stopped_this_frame"); I(iv_mod_in_menu, "@in_menu");
    I(iv_mod_move_timer, "@move_timer"); I(iv_mod_jump_timer, "@jump_timer");
    I(iv_mod_updated_last, "@updated_last_frame"); I(iv_mod_moveto, "@moveto_happened");
    I(id_mod_variables, "variables");
#undef I
    g_ssKey = rb_ary_new_from_args(3, Qnil, Qnil, Qnil);
    rb_gc_register_address(&g_ssKey);
    g_float1 = DBL2NUM(1.0);
    rb_gc_register_address(&g_float1);
}

/* ------------------------------------------------------------------ */
/* Shared Essentials v19-v21 natives: Kernel#validate, GameData lookups,
 * and Game_Map#valid? / #terrain_tag / #bush?. All strictly text-checked
 * and fall back to Ruby (Qundef) on any unexpected type or error. */

ID id_v21_DATA, id_v21_id, id_v21_GameData, id_v21_TerrainTag;
ID id_v21_MapMetadata, id_v21_TilemapRenderer, id_v21_Settings, id_v21_Game_Map;
ID id_v21_ZOOM_X, id_v21_ZOOM_Y, id_v21_ANIMATE_REFLECTIONS, id_v21_TIME_SHADING;
ID id_v21_ground_y, id_v21_x_offset, id_v21_bob_height, id_v21_map_id, id_v21_Game_Picture;
ID iv_v21_id, iv_v21_ignore_passability, iv_v21_bridge, iv_v21_width, iv_v21_height;
ID iv_v21_x_offset, iv_v21_picture, iv_v21_picture_name, iv_v21_name;
ID iv_v21_disposed, iv_v21_parent_sprite, iv_v21_fixedheight, iv_v21_no_reflections, iv_v21_still_reflections;
ID iv_v21_last_update_time, iv_v21_delta_t, iv_v21_command_delay;
VALUE sym_v21_None = Qnil;
ConstCache cc_GameData = {}, cc_TerrainTag = {}, cc_MapMetadata = {};
ConstCache cc_GameMapV21 = {}, cc_TilemapRenderer = {}, cc_Settings = {}, cc_GamePicture = {};
long g_v21SinFrame = -1;
double g_v21SinVal = 0.0;

void v21FastInitIds() {
#define I(v, s) v = rb_intern(s)
    I(id_v21_DATA, "DATA"); I(id_v21_id, "id");
    I(id_v21_GameData, "GameData"); I(id_v21_TerrainTag, "TerrainTag");
    I(id_v21_MapMetadata, "MapMetadata"); I(id_v21_TilemapRenderer, "TilemapRenderer");
    I(id_v21_Settings, "Settings"); I(id_v21_Game_Map, "Game_Map");
    I(id_v21_ZOOM_X, "ZOOM_X"); I(id_v21_ZOOM_Y, "ZOOM_Y");
    I(id_v21_ANIMATE_REFLECTIONS, "ANIMATE_REFLECTIONS");
    I(id_v21_TIME_SHADING, "TIME_SHADING");
    I(id_v21_ground_y, "ground_y"); I(id_v21_x_offset, "x_offset");
    I(id_v21_bob_height, "bob_height"); I(id_v21_map_id, "map_id");
    I(id_v21_Game_Picture, "Game_Picture");
    I(iv_v21_id, "@id"); I(iv_v21_ignore_passability, "@ignore_passability");
    I(iv_v21_bridge, "@bridge"); I(iv_v21_width, "@width"); I(iv_v21_height, "@height");
    I(iv_v21_x_offset, "@x_offset"); I(iv_v21_picture, "@picture");
    I(iv_v21_picture_name, "@picture_name"); I(iv_v21_name, "@name");
    I(iv_v21_disposed, "@disposed"); I(iv_v21_parent_sprite, "@parent_sprite");
    I(iv_v21_fixedheight, "@fixedheight");
    I(iv_v21_no_reflections, "@no_reflections"); I(iv_v21_still_reflections, "@still_reflections");
    I(iv_v21_last_update_time, "@last_update_time"); I(iv_v21_delta_t, "@delta_t");
    I(iv_v21_command_delay, "@command_delay");
#undef I
    sym_v21_None = ID2SYM(rb_intern("None"));
}

struct ValidateCtx {
    bool ok;
};

int validateIter(VALUE value, VALUE cond, VALUE arg) {
    ValidateCtx *ctx = reinterpret_cast<ValidateCtx *>(arg);
    if (RB_TYPE_P(cond, T_ARRAY)) {
        const long n = RARRAY_LEN(cond);
        for (long i = 0; i < n; ++i) {
            VALUE c = RARRAY_AREF(cond, i);
            if (!RB_TYPE_P(c, T_CLASS) && !RB_TYPE_P(c, T_MODULE)) {
                ctx->ok = false;
                return ST_STOP;
            }
            if (RTEST(rb_obj_is_kind_of(value, c)))
                return ST_CONTINUE;
        }
        ctx->ok = false;
        return ST_STOP;
    }
    if (SYMBOL_P(cond)) {
        if (!rb_respond_to(value, SYM2ID(cond))) {
            ctx->ok = false;
            return ST_STOP;
        }
        return ST_CONTINUE;
    }
    if (RB_TYPE_P(cond, T_CLASS) || RB_TYPE_P(cond, T_MODULE)) {
        if (!RTEST(rb_obj_is_kind_of(value, cond))) {
            ctx->ok = false;
            return ST_STOP;
        }
        return ST_CONTINUE;
    }
    ctx->ok = false;
    return ST_STOP;
}

VALUE nKernelValidate(int argc, VALUE *argv, VALUE) {
    if (argc != 1 || !RB_TYPE_P(argv[0], T_HASH))
        return Qundef;
    ValidateCtx ctx = {true};
    rb_hash_foreach(argv[0], validateIter, reinterpret_cast<VALUE>(&ctx));
    return ctx.ok ? Qnil : Qundef;
}

inline VALUE gdDataHash(VALUE self) {
    if ((!RB_TYPE_P(self, T_CLASS) && !RB_TYPE_P(self, T_MODULE)) || !rb_const_defined(self, id_v21_DATA))
        return Qundef;
    VALUE data = rb_const_get(self, id_v21_DATA);
    return RB_TYPE_P(data, T_HASH) ? data : Qundef;
}

template <bool AllowSym, bool AllowStr, bool AllowInt, int Mode>
VALUE gdLookup(int argc, VALUE *argv, VALUE self) {
    /* Mode: 0 = exists?, 1 = get, 2 = try_get */
    if (argc != 1)
        return Qundef;
    VALUE other = argv[0];
    if (NIL_P(other)) {
        if (Mode == 0) return Qfalse;
        if (Mode == 2) return Qnil;
        return Qundef;
    }
    VALUE data = gdDataHash(self);
    if (data == Qundef)
        return Qundef;
    if (RTEST(rb_obj_is_kind_of(other, self))) {
        if (Mode != 0)
            return other;
        other = rb_funcallv(other, id_v21_id, 0, nullptr);
    } else if (AllowStr && RB_TYPE_P(other, T_STRING)) {
        other = ID2SYM(rb_intern_str(other));
    } else if (!((AllowSym && SYMBOL_P(other)) ||
                 (AllowInt && (FIXNUM_P(other) || RB_TYPE_P(other, T_BIGNUM))))) {
        return Qundef;
    }
    if (Mode == 0)
        return NIL_P(rb_hash_lookup2(data, other, Qnil)) ? Qfalse : Qtrue;
    VALUE v = rb_hash_lookup2(data, other, Qundef);
    if (v != Qundef)
        return v;
    return Mode == 2 ? Qnil : Qundef;
}

VALUE nTerrainTagTryGetV21(int argc, VALUE *argv, VALUE self) {
    if (argc != 1)
        return Qundef;
    VALUE data = gdDataHash(self);
    if (data == Qundef)
        return Qundef;
    VALUE other = argv[0];
    if (NIL_P(other))
        return rb_hash_lookup2(data, sym_v21_None, Qundef);
    if (RTEST(rb_obj_is_kind_of(other, self)))
        return other;
    if (RB_TYPE_P(other, T_STRING))
        other = ID2SYM(rb_intern_str(other));
    else if (!SYMBOL_P(other) && !FIXNUM_P(other) && !RB_TYPE_P(other, T_BIGNUM))
        return Qundef;
    VALUE v = rb_hash_lookup2(data, other, Qundef);
    if (v != Qundef)
        return v;
    return rb_hash_lookup2(data, sym_v21_None, Qundef);
}

VALUE nPlayerMetaGetV21(int argc, VALUE *argv, VALUE self) {
    if (argc > 1)
        return Qundef;
    VALUE data = gdDataHash(self);
    if (data == Qundef)
        return Qundef;
    VALUE pid = (argc == 0) ? INT2FIX(1) : argv[0];
    if (!FIXNUM_P(pid) && !RB_TYPE_P(pid, T_BIGNUM))
        return Qundef;
    VALUE v = rb_hash_lookup2(data, pid, Qundef);
    if (v != Qundef)
        return v;
    return rb_hash_lookup2(data, INT2FIX(1), Qnil);
}

inline VALUE terrainTagDataHash() {
    if (!rb_const_defined(rb_cObject, id_v21_GameData))
        return Qundef;
    VALUE gd = cachedConst(cc_GameData, rb_cObject, id_v21_GameData);
    if (SPECIAL_CONST_P(gd) || !rb_const_defined(gd, id_v21_TerrainTag))
        return Qundef;
    VALUE tt = cachedConst(cc_TerrainTag, gd, id_v21_TerrainTag);
    return gdDataHash(tt);
}

inline bool mapRawTable(VALUE self, Table *&dataT, long &mw, long &mh) {
    VALUE mp = rb_ivar_get(self, iv_map);
    if (SPECIAL_CONST_P(mp))
        return false;
    VALUE vw = rb_ivar_get(mp, iv_v21_width), vh = rb_ivar_get(mp, iv_v21_height);
    if (!FIXNUM_P(vw) || !FIXNUM_P(vh))
        return false;
    VALUE d = rb_ivar_get(mp, iv_data_raw);
    if (!rb_typeddata_is_kind_of(d, &TableType))
        return false;
    dataT = static_cast<Table *>(RTYPEDDATA_DATA(d));
    if (!dataT)
        return false;
    mw = FIX2LONG(vw);
    mh = FIX2LONG(vh);
    return true;
}

inline bool globalBridgeVal(long &out) {
    VALUE pg = gvar(gv_PokemonGlobal);
    if (SPECIAL_CONST_P(pg))
        return false;
    VALUE b = rb_ivar_get(pg, iv_v21_bridge);
    if (FIXNUM_P(b)) {
        out = FIX2LONG(b);
        return true;
    }
    b = call0(pg, id_bridge);
    if (!FIXNUM_P(b))
        return false;
    out = FIX2LONG(b);
    return true;
}

VALUE nMapValidV21(int argc, VALUE *argv, VALUE self) {
    if (argc != 2 || !FIXNUM_P(argv[0]) || !FIXNUM_P(argv[1]))
        return Qundef;
    VALUE mp = rb_ivar_get(self, iv_map);
    if (SPECIAL_CONST_P(mp))
        return Qundef;
    VALUE vw = rb_ivar_get(mp, iv_v21_width), vh = rb_ivar_get(mp, iv_v21_height);
    if (!FIXNUM_P(vw) || !FIXNUM_P(vh))
        return Qundef;
    const long x = FIX2LONG(argv[0]), y = FIX2LONG(argv[1]);
    return (x >= 0 && x < FIX2LONG(vw) && y >= 0 && y < FIX2LONG(vh)) ? Qtrue : Qfalse;
}

VALUE nMapTerrainTagV21(int argc, VALUE *argv, VALUE self) {
    if (argc < 2 || argc > 3 || !FIXNUM_P(argv[0]) || !FIXNUM_P(argv[1]))
        return Qundef;
    VALUE ttData = terrainTagDataHash();
    if (ttData == Qundef)
        return Qundef;
    VALUE noneTag = rb_hash_lookup2(ttData, sym_v21_None, Qundef);
    if (noneTag == Qundef)
        return Qundef;
    Table *dataT = nullptr;
    long mw = 0, mh = 0;
    if (!mapRawTable(self, dataT, mw, mh))
        return Qundef;
    const long x = FIX2LONG(argv[0]), y = FIX2LONG(argv[1]);
    if (x < 0 || x >= mw || y < 0 || y >= mh)
        return noneTag;
    if (x >= dataT->xSize() || y >= dataT->ySize())
        return Qundef;
    VALUE ttTableV = rb_ivar_get(self, iv_terrain_tags);
    if (!rb_typeddata_is_kind_of(ttTableV, &TableType))
        return Qundef;
    Table *ttTable = static_cast<Table *>(RTYPEDDATA_DATA(ttTableV));
    if (!ttTable)
        return Qundef;
    const bool countBridge = (argc > 2 && RTEST(argv[2]));
    const int ttLen = ttTable->xSize();
    for (int layer = dataT->zSize() - 1; layer >= 0; --layer) {
        const int tileId = dataT->get((int)x, (int)y, layer);
        if (tileId == 0)
            continue;
        VALUE terrain = noneTag;
        if (tileId >= 0 && tileId < ttLen) {
            const int tag = ttTable->get(tileId);
            terrain = rb_hash_lookup2(ttData, INT2FIX(tag), noneTag);
        }
        if (SPECIAL_CONST_P(terrain))
            return Qundef;
        if (rb_ivar_get(terrain, iv_v21_id) == sym_v21_None ||
            RTEST(rb_ivar_get(terrain, iv_v21_ignore_passability)))
            continue;
        if (!countBridge && RTEST(rb_ivar_get(terrain, iv_v21_bridge))) {
            long br = 0;
            if (!globalBridgeVal(br))
                return Qundef;
            if (br == 0)
                continue;
        }
        return terrain;
    }
    return noneTag;
}

VALUE nMapBushV21(int argc, VALUE *argv, VALUE self) {
    if (argc != 2 || !FIXNUM_P(argv[0]) || !FIXNUM_P(argv[1]))
        return Qundef;
    VALUE ttData = terrainTagDataHash();
    if (ttData == Qundef)
        return Qundef;
    VALUE noneTag = rb_hash_lookup2(ttData, sym_v21_None, Qundef);
    if (noneTag == Qundef)
        return Qundef;
    Table *dataT = nullptr;
    long mw = 0, mh = 0;
    if (!mapRawTable(self, dataT, mw, mh))
        return Qundef;
    const long x = FIX2LONG(argv[0]), y = FIX2LONG(argv[1]);
    if (x < 0 || x >= dataT->xSize() || y < 0 || y >= dataT->ySize())
        return Qundef;
    VALUE ttTableV = rb_ivar_get(self, iv_terrain_tags);
    VALUE passV = rb_ivar_get(self, iv_passages);
    if (!rb_typeddata_is_kind_of(ttTableV, &TableType) || !rb_typeddata_is_kind_of(passV, &TableType))
        return Qundef;
    Table *ttTable = static_cast<Table *>(RTYPEDDATA_DATA(ttTableV));
    Table *passT = static_cast<Table *>(RTYPEDDATA_DATA(passV));
    if (!ttTable || !passT)
        return Qundef;
    const int ttLen = ttTable->xSize(), passLen = passT->xSize();
    for (int layer = dataT->zSize() - 1; layer >= 0; --layer) {
        const int tileId = dataT->get((int)x, (int)y, layer);
        if (tileId == 0)
            continue;
        VALUE terrain = noneTag;
        if (tileId >= 0 && tileId < ttLen) {
            const int tag = ttTable->get(tileId);
            terrain = rb_hash_lookup2(ttData, INT2FIX(tag), noneTag);
        }
        if (SPECIAL_CONST_P(terrain))
            return Qundef;
        if (RTEST(rb_ivar_get(terrain, iv_v21_bridge))) {
            long br = 0;
            if (!globalBridgeVal(br))
                return Qundef;
            if (br > 0)
                return Qfalse;
        }
        if (tileId < 0 || tileId >= passLen)
            return Qundef;
        if ((passT->get(tileId) & 0x40) == 0x40)
            return Qtrue;
    }
    return Qfalse;
}

inline bool strContainsIcaseAscii(const char *hay, long hayLen, const char *needle, long needleLen) {
    if (needleLen <= 0 || hayLen < needleLen)
        return false;
    for (long i = 0; i <= hayLen - needleLen; ++i) {
        long j = 0;
        for (; j < needleLen; ++j) {
            unsigned char a = (unsigned char)hay[i + j];
            unsigned char b = (unsigned char)needle[j];
            if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + 32);
            if (a != b) break;
        }
        if (j == needleLen)
            return true;
    }
    return false;
}

VALUE nCharScreenXV21(int argc, VALUE *, VALUE self) {
    if (argc != 0 || SPECIAL_CONST_P(self))
        return Qundef;
    VALUE m = charMapFast(self);
    if (SPECIAL_CONST_P(m))
        return Qundef;
    double rx = 0.0, dx = 0.0;
    if (!numOf(rb_ivar_get(self, iv_c_real_x), rx) || !numOf(rd(m, RD_MAP_DISPLAY_X), dx))
        return Qundef;
    VALUE vw = rb_ivar_get(self, iv_mod_width);
    if (!FIXNUM_P(vw))
        return Qundef;
    if (!rb_const_defined(rb_cObject, id_v21_Game_Map))
        return Qundef;
    VALUE gmClass = cachedConst(cc_GameMapV21, rb_cObject, id_v21_Game_Map);
    VALUE vxsub = rb_const_get(gmClass, id_c_X_SUBPIXELS);
    VALUE vtw = rb_const_get(gmClass, id_c_TILE_WIDTH);
    double xsub = 0.0;
    if (!numOf(vxsub, xsub) || xsub <= 0.0 || !FIXNUM_P(vtw))
        return Qundef;
    VALUE xoffV = rb_ivar_get(self, iv_v21_x_offset);
    long xoff = 0;
    if (NIL_P(xoffV)) {
        xoff = 0;
    } else if (FIXNUM_P(xoffV)) {
        xoff = FIX2LONG(xoffV);
    } else {
        return Qundef;
    }
    const long ret = (long)llround((rx - dx) / xsub) + (FIX2LONG(vw) * FIX2LONG(vtw)) / 2 + xoff;
    return LONG2NUM(ret);
}

VALUE nCharScreenYGroundV21(int argc, VALUE *, VALUE self) {
    if (argc != 0 || SPECIAL_CONST_P(self))
        return Qundef;
    VALUE m = charMapFast(self);
    if (SPECIAL_CONST_P(m))
        return Qundef;
    double ry = 0.0, dy = 0.0;
    if (!numOf(rb_ivar_get(self, iv_c_real_y), ry) || !numOf(rd(m, RD_MAP_DISPLAY_Y), dy))
        return Qundef;
    if (!rb_const_defined(rb_cObject, id_v21_Game_Map))
        return Qundef;
    VALUE gmClass = cachedConst(cc_GameMapV21, rb_cObject, id_v21_Game_Map);
    VALUE vysub = rb_const_get(gmClass, id_c_Y_SUBPIXELS);
    VALUE vth = rb_const_get(gmClass, id_c_TILE_HEIGHT);
    double ysub = 0.0;
    if (!numOf(vysub, ysub) || ysub <= 0.0 || !FIXNUM_P(vth))
        return Qundef;
    const long ret = (long)llround((ry - dy) / ysub) + FIX2LONG(vth);
    return LONG2NUM(ret);
}

VALUE nSpritePictureUpdateV21(int argc, VALUE *, VALUE self) {
    if (argc != 0 || SPECIAL_CONST_P(self))
        return Qundef;
    if (!NIL_P(rb_ivar_get(self, iv_sprite)))
        return Qundef;
    VALUE pname = rb_ivar_get(self, iv_v21_picture_name);
    if (!RB_TYPE_P(pname, T_STRING) || RSTRING_LEN(pname) != 0)
        return Qundef;
    VALUE pic = rb_ivar_get(self, iv_v21_picture);
    if (SPECIAL_CONST_P(pic))
        return Qundef;
    if (!rb_const_defined(rb_cObject, id_v21_Game_Picture))
        return Qundef;
    VALUE gpClass = cachedConst(cc_GamePicture, rb_cObject, id_v21_Game_Picture);
    if (RBASIC_CLASS(pic) != gpClass)
        return Qundef;
    VALUE cur = rb_ivar_get(pic, iv_v21_name);
    if (RB_TYPE_P(cur, T_STRING) && RSTRING_LEN(cur) == 0)
        return Qnil;
    return Qundef;
}

inline VALUE mapMetadataDataHash() {
    if (!rb_const_defined(rb_cObject, id_v21_GameData))
        return Qundef;
    VALUE gd = cachedConst(cc_GameData, rb_cObject, id_v21_GameData);
    if (SPECIAL_CONST_P(gd) || !rb_const_defined(gd, id_v21_MapMetadata))
        return Qundef;
    VALUE mm = cachedConst(cc_MapMetadata, gd, id_v21_MapMetadata);
    return gdDataHash(mm);
}

VALUE nSpriteReflectionUpdateV21(int argc, VALUE *, VALUE self) {
    if (argc != 0 || SPECIAL_CONST_P(self))
        return Qundef;
    if (RTEST(rb_ivar_get(self, iv_v21_disposed)))
        return Qnil;
    VALUE parentV = rb_ivar_get(self, iv_v21_parent_sprite);
    if (!RB_TYPE_P(parentV, T_DATA) || RTYPEDDATA_TYPE(parentV) != &SpriteType)
        return Qundef;
    Sprite *psp = static_cast<Sprite *>(RTYPEDDATA_DATA(parentV));
    if (!psp || psp->isDisposed())
        return Qundef;
    VALUE ev = rb_ivar_get(parentV, iv_character);
    if (SPECIAL_CONST_P(ev))
        return Qundef;

    VALUE mapId = rb_ivar_get(ev, iv_map_id);
    if (NIL_P(mapId)) {
        VALUE gm = gvar(gv_game_map);
        if (SPECIAL_CONST_P(gm))
            return Qundef;
        mapId = rd(gm, RD_MAP_ID);
    }
    if (!FIXNUM_P(mapId))
        return Qundef;
    VALUE mmData = mapMetadataDataHash();
    if (mmData == Qundef)
        return Qundef;
    VALUE meta = rb_hash_lookup2(mmData, mapId, Qnil);

    bool shouldShow = psp->getVisible();
    if (shouldShow && !SPECIAL_CONST_P(meta) && RTEST(rb_ivar_get(meta, iv_v21_no_reflections)))
        shouldShow = false;

    VALUE spriteV = rb_ivar_get(self, iv_sprite);
    if (!shouldShow) {
        if (NIL_P(spriteV))
            return Qnil;
        return Qundef; /* let Ruby dispose @sprite */
    }
    if (NIL_P(spriteV))
        return Qundef; /* let Ruby create Sprite.new(@viewport) */
    if (!RB_TYPE_P(spriteV, T_DATA) || RTYPEDDATA_TYPE(spriteV) != &SpriteType)
        return Qundef;
    Sprite *rsp = static_cast<Sprite *>(RTYPEDDATA_DATA(spriteV));
    if (!rsp || rsp->isDisposed())
        return Qundef;

    if (!rb_const_defined(rb_cObject, id_v21_TilemapRenderer) ||
        !rb_const_defined(rb_cObject, id_v21_Game_Map) ||
        !rb_const_defined(rb_cObject, id_v21_Settings))
        return Qundef;
    VALUE trClass = cachedConst(cc_TilemapRenderer, rb_cObject, id_v21_TilemapRenderer);
    VALUE gmClass = cachedConst(cc_GameMapV21, rb_cObject, id_v21_Game_Map);
    VALUE setMod = cachedConst(cc_Settings, rb_cObject, id_v21_Settings);
    double zoomX = 1.0, zoomY = 1.0;
    if (!numOf(rb_const_get(trClass, id_v21_ZOOM_X), zoomX) ||
        !numOf(rb_const_get(trClass, id_v21_ZOOM_Y), zoomY))
        return Qundef;
    VALUE vth = rb_const_get(gmClass, id_c_TILE_HEIGHT);
    if (!FIXNUM_P(vth))
        return Qundef;
    const long tileH = FIX2LONG(vth);

    double x = (double)psp->getX() - (double)psp->getOX() * zoomX;
    double y = (double)psp->getY() - (double)psp->getOY() * zoomY;
    VALUE cname = rb_ivar_get(ev, iv_character_name);
    if (!RB_TYPE_P(cname, T_STRING))
        return Qundef;
    if (strContainsIcaseAscii(RSTRING_PTR(cname), RSTRING_LEN(cname), "offset", 6))
        y -= (double)tileH * zoomY;

    long heightVal = 0;
    if (!RTEST(rb_ivar_get(self, iv_v21_fixedheight))) {
        if (!globalBridgeVal(heightVal))
            return Qundef;
        rb_ivar_set(self, iv_v21_height, LONG2NUM(heightVal));
    } else {
        VALUE vh = rb_ivar_get(self, iv_v21_height);
        if (!FIXNUM_P(vh))
            return Qundef;
        heightVal = FIX2LONG(vh);
    }
    y += (double)heightVal * zoomY * (double)tileH / 2.0;

    Rect &psrc = psp->getSrcRect();
    const int pw = psrc.width;
    const int ph = psrc.height;

    VALUE bobV = rb_ivar_get(ev, iv_bob_height);
    long bob = 0;
    if (FIXNUM_P(bobV))
        bob = FIX2LONG(bobV);
    else if (!NIL_P(bobV))
        return Qundef;

    /* Compute ground_y directly via v21 screen_y_ground if available, else Ruby ground_y. */
    VALUE gyV = nCharScreenYGroundV21(0, nullptr, ev);
    if (gyV == Qundef)
        gyV = call0(parentV, id_v21_ground_y);
    if (!FIXNUM_P(gyV))
        return Qundef;
    long z = FIX2LONG(gyV) - (shState->graphics().height() / 2) - 1000;
    if (ev == gvar(gv_game_player))
        z += 1;

    const int rx = (int)(x + ((double)(pw / 2) * zoomX));
    const int ry = (int)(y + ((double)(ph + (ph / 2)) * zoomY));
    const int rox = pw / 2;
    const int roy = (ph / 2) - 2 - (int)(bob * 2);

    float rzx = psp->getZoomX();
    const bool animRefl = RTEST(rb_const_get(setMod, id_v21_ANIMATE_REFLECTIONS));
    const bool stillRefl = !SPECIAL_CONST_P(meta) && RTEST(rb_ivar_get(meta, iv_v21_still_reflections));
    if (animRefl && !stillRefl) {
        const long fc = (long)shState->graphics().getFrameCount();
        if (fc != g_v21SinFrame) {
            g_v21SinFrame = fc;
            g_v21SinVal = sin(2.0 * 3.14159265358979323846 * shState->runTime());
        }
        rzx = (float)((double)rzx + 0.05 * (double)rzx * g_v21SinVal);
    }

    if (rsp->getX() != rx) rsp->setX(rx);
    if (rsp->getY() != ry) rsp->setY(ry);
    if (rsp->getOX() != rox) rsp->setOX(rox);
    if (rsp->getOY() != roy) rsp->setOY(roy);
    if (rsp->getZ() != (int)z) rsp->setZ((int)z);
    if (rsp->getZoomX() != rzx) rsp->setZoomX(rzx);
    if (rsp->getZoomY() != psp->getZoomY()) rsp->setZoomY(psp->getZoomY());
    if (rsp->getAngle() != 180.0f) rsp->setAngle(180.0f);
    if (!rsp->getMirror()) rsp->setMirror(true);

    if (rsp->getBitmap() != psp->getBitmap()) {
        VALUE pbm = call0(parentV, id_bitmap);
        rb_funcall(spriteV, id_bitmap_set, 1, pbm);
    }

    Tone &pt = psp->getTone();
    if (!(rsp->getTone() == pt))
        rsp->setTone(pt);

    Color &rc = rsp->getColor();
    const int pop = psp->getOpacity();
    if (heightVal > 0) {
        if (rc.red != 48.0 || rc.green != 96.0 || rc.blue != 160.0 || rc.alpha != 255.0)
            rc.set(48.0, 96.0, 160.0, 255.0);
        if (rsp->getOpacity() != pop) rsp->setOpacity(pop);
        const bool vis = !RTEST(rb_const_get(setMod, id_v21_TIME_SHADING));
        if (rsp->getVisible() != vis) rsp->setVisible(vis);
    } else {
        if (rc.red != 224.0 || rc.green != 224.0 || rc.blue != 224.0 || rc.alpha != 96.0)
            rc.set(224.0, 224.0, 224.0, 96.0);
        const int rop = (pop * 3) / 4;
        if (rsp->getOpacity() != rop) rsp->setOpacity(rop);
        if (!rsp->getVisible()) rsp->setVisible(true);
    }

    Rect &rsrc = rsp->getSrcRect();
    if (rsrc.x != psrc.x || rsrc.y != psrc.y || rsrc.width != psrc.width || rsrc.height != psrc.height)
        rsp->setSrcRect(psrc);

    return Qnil;
}

/* Pure-C fast skip for Essentials v21 Game_Event#update (timer-based delta_t).
 * Handles offscreen events immediately, and for static/paused idle onscreen events
 * performs the exact @last_update_time/@delta_t/@stop_count update in C++. */
static VALUE evUpdateSkipV21(VALUE self) {
    if (SPECIAL_CONST_P(self))
        return Qfalse;
    VALUE trueVal = Qtrue;
    VALUE upd = nShouldUpdateTimer(1, &trueVal, self);
    if (upd == Qundef) {
        VALUE vXo = rb_ivar_get(self, iv_v21_x_offset);
        if (!NIL_P(vXo) && vXo != INT2FIX(0))
            return Qfalse;
        upd = nShouldUpdateModern(1, &trueVal, self);
        if (upd == Qundef)
            return Qfalse;
    }
    rb_ivar_set(self, iv_mod_to_update, upd);
    if (!RTEST(upd)) {
        rb_ivar_set(self, iv_mod_updated_last, Qfalse);
        return Qtrue;
    }

    if (!NIL_P(rb_ivar_get(self, iv_mod_move_timer)) ||
        !NIL_P(rb_ivar_get(self, iv_mod_jump_timer)) ||
        RTEST(rb_ivar_get(self, iv_ch_mrf)) ||
        RTEST(rb_ivar_get(self, iv_c_need_refresh)) ||
        !NIL_P(rb_ivar_get(self, iv_c_interpreter)))
        return Qfalse;

    VALUE trig = rb_ivar_get(self, iv_c_trigger);
    if (FIXNUM_P(trig)) {
        long t = FIX2LONG(trig);
        if (t == 2 || t == 3)
            return Qfalse;
    }
    if (RTEST(rb_ivar_get(self, iv_ch_step_anime)))
        return Qfalse;
    if (rb_ivar_get(self, iv_ch_pattern) != rb_ivar_get(self, iv_ch_orig_pattern))
        return Qfalse;
    if (RTEST(rb_ivar_get(self, iv_mod_moved_last)) ||
        RTEST(rb_ivar_get(self, iv_mod_moved_this)) ||
        RTEST(rb_ivar_get(self, iv_mod_stopped_last)) ||
        RTEST(rb_ivar_get(self, iv_mod_stopped_this)))
        return Qfalse;

    double wc = 0.0;
    VALUE vWc = rb_ivar_get(self, iv_ch_wait);
    if (!NIL_P(vWc) && (!numOf(vWc, wc) || wc > 0.0))
        return Qfalse;

    double ac = 0.0;
    VALUE vAc = rb_ivar_get(self, iv_ch_anime_count);
    if (!NIL_P(vAc) && (!numOf(vAc, ac) || ac != 0.0))
        return Qfalse;

    VALUE gt = gvar(gv_game_temp);
    if (SPECIAL_CONST_P(gt) || NIL_P(gt) || RTEST(rb_ivar_get(gt, iv_mod_in_menu)))
        return Qfalse;

    VALUE vMt = rb_ivar_get(self, iv_ch_move_type);
    if (!FIXNUM_P(vMt))
        return Qfalse;
    long mt = FIX2LONG(vMt);
    if (mt < 0 || mt > 3)
        return Qfalse;

    double dsc = 0.0;
    if (!numOf(rb_ivar_get(self, iv_ch_stop_count), dsc))
        return Qfalse;
    if (mt != 0) {
        double dcd = 0.0;
        if (!numOf(rb_ivar_get(self, iv_v21_command_delay), dcd) || dsc >= dcd)
            return Qfalse;
    }

    double now = shState->runTime();
    double last = now;
    VALUE vLast = rb_ivar_get(self, iv_v21_last_update_time);
    if (!NIL_P(vLast)) {
        if (!numOf(vLast, last))
            return Qfalse;
        if (last > now)
            last = now;
    }
    double dt = now - last;

    rb_ivar_set(self, iv_mod_updated_last, Qtrue);
    rb_ivar_set(self, iv_mod_moveto, Qfalse);
    rb_ivar_set(self, iv_v21_delta_t, DBL2NUM(dt));
    rb_ivar_set(self, iv_v21_last_update_time, DBL2NUM(now));
    if (dt <= 0.25 &&
        !RTEST(rb_ivar_get(self, iv_ch_starting)) &&
        !RTEST(rb_ivar_get(self, iv_c_locked))) {
        rb_ivar_set(self, iv_ch_stop_count, DBL2NUM(dsc + dt));
    }
    return Qtrue;
}

VALUE nevModernEventUpdateSkipV21(VALUE, VALUE self) {
    return evUpdateSkipV21(self);
}

struct HashActiveBuf {
    VALUE stack[64];
    int count;
    VALUE overflow;
};

static inline void hashActivePush(HashActiveBuf *b, VALUE val) {
    if (b->count < 64) {
        b->stack[b->count++] = val;
    } else {
        if (NIL_P(b->overflow))
            b->overflow = rb_ary_new();
        rb_ary_push(b->overflow, val);
    }
}

static void hashActiveUpdateAll(HashActiveBuf *b) {
    for (int i = 0; i < b->count; ++i)
        rb_funcallv(b->stack[i], id_update, 0, nullptr);
    if (!NIL_P(b->overflow)) {
        const long n = RARRAY_LEN(b->overflow);
        for (long i = 0; i < n; ++i)
            rb_funcallv(RARRAY_AREF(b->overflow, i), id_update, 0, nullptr);
    }
}

static int collectActiveEventsV21(VALUE, VALUE val, VALUE arg) {
    HashActiveBuf *b = reinterpret_cast<HashActiveBuf *>(arg);
    if (evUpdateSkipV21(val) == Qfalse)
        hashActivePush(b, val);
    return ST_CONTINUE;
}

VALUE nevUpdateEventsV21(VALUE, VALUE hash) {
    if (!RB_TYPE_P(hash, T_HASH))
        return Qfalse;
    HashActiveBuf buf;
    buf.count = 0;
    buf.overflow = Qnil;
    rb_hash_foreach(hash, collectActiveEventsV21, reinterpret_cast<VALUE>(&buf));
    hashActiveUpdateAll(&buf);
    return Qtrue;
}

static int collectActiveCommonEvents(VALUE, VALUE val, VALUE arg) {
    HashActiveBuf *b = reinterpret_cast<HashActiveBuf *>(arg);
    if (SPECIAL_CONST_P(val) || !NIL_P(rb_ivar_get(val, iv_c_interpreter)))
        hashActivePush(b, val);
    return ST_CONTINUE;
}

VALUE nevUpdateCommonEvents(VALUE, VALUE hash) {
    if (!RB_TYPE_P(hash, T_HASH))
        return Qfalse;
    HashActiveBuf buf;
    buf.count = 0;
    buf.overflow = Qnil;
    rb_hash_foreach(hash, collectActiveCommonEvents, reinterpret_cast<VALUE>(&buf));
    hashActiveUpdateAll(&buf);
    return Qtrue;
}

VALUE nevUpdatePictures(VALUE, VALUE ary, VALUE vFirst, VALUE vLast) {
    if (!RB_TYPE_P(ary, T_ARRAY) || !FIXNUM_P(vFirst) || !FIXNUM_P(vLast))
        return Qfalse;
    const long len = RARRAY_LEN(ary);
    long i = FIX2LONG(vFirst);
    long last = FIX2LONG(vLast);
    if (i < 0) i = 0;
    if (last >= len) last = len - 1;
    for (; i <= last; ++i) {
        VALUE pic = RARRAY_AREF(ary, i);
        if (SPECIAL_CONST_P(pic))
            continue;
        if (!isNilOrEmptyStr(rb_ivar_get(pic, iv_v21_name)))
            rb_funcallv(pic, id_update, 0, nullptr);
    }
    return Qtrue;
}

VALUE nevUpdatePictureSprites(VALUE, VALUE ary) {
    if (!RB_TYPE_P(ary, T_ARRAY))
        return Qfalse;
    const long len = RARRAY_LEN(ary);
    for (long i = 0; i < len; ++i) {
        VALUE sp = RARRAY_AREF(ary, i);
        if (SPECIAL_CONST_P(sp))
            continue;
        if (nSpritePictureUpdateV21(0, nullptr, sp) == Qundef)
            rb_funcallv(sp, id_update, 0, nullptr);
    }
    return Qtrue;
}

/* ------------------------------------------------------------------ */
/* The table. Each entry keeps the Ruby method it replaced, for the slow path and for restore. */

struct NativeDef {
    const char *key;     /* "Class#method" */
    const char *variant; /* the text it matches (essentials_natives.rb KNOWN) */
    NativeFn fn;
};

const NativeDef g_natives[] = {
    {"Game_Map#terrain_tag", "uranium", nTerrainU},
    {"Game_Map#terrain_tag", "classic", nTerrainC},
    {"Game_Map#bush?", "uranium", nBush},
    {"Game_Map#bush?", "classic", nBush},
    {"Game_Map#deepBush?", "uranium", nDeepBush},
    {"Game_Character#bush_depth", "uranium", nBushDepthU},
    {"Game_Character#bush_depth", "classic", nBushDepthC},
    {"Spriteset_Map#in_range?", "uranium", nSpritesetInRangeU},
    {"Spriteset_Map#in_range?", "classic", nSpritesetInRangeC},
    {"Game_Map#in_range?", "uranium", nMapInRangeU},
    {"Game_Map#in_range?", "classic", nMapInRangeC},
    {"ReflectedSprite#update", "uranium", nReflectedU},
    {"ReflectedSprite#update", "classic", nReflectedC},
    {"Sprite#x=", "resizer", nXSet},
    {"Sprite#y=", "resizer", nYSet},
    {"Sprite#zoom_x=", "resizer", nZoomXSet},
    {"Sprite#zoom_y=", "resizer", nZoomYSet},
    {"Sprite#ox=", "uranium", nOxSetU},
    {"Sprite#oy=", "uranium", nOySetU},
    {"Sprite#ox=", "classic", nOxSetC},
    {"Sprite#oy=", "classic", nOySetC},
    {"Sprite#x", "resizer", nX},
    {"Sprite#y", "resizer", nY},
    {"Sprite#ox", "resizer", nOx},
    {"Sprite#oy", "resizer", nOy},
    {"Sprite#zoom_x", "resizer", nZoomX},
    {"Sprite#zoom_y", "resizer", nZoomY},
    {"RPG::Sprite#x=", "default", nRpgSpriteX},
    {"RPG::Sprite#y=", "default", nRpgSpriteY},
    {"Game_Character#map", "default", nCharMap},
    {"Game_Map#data", "default", nMapData},
    {"PokemonSystem#tilemap", "default", nTilemap},
    {"Sprite_Character#update", "uranium", scUpdateU},
    {"Object#pbLoadMetadata", "default", nLoadMeta},
    {"Object#pbGetMetadata", "default", nGetMeta},
    {"PBDayNight.self#getTone", "uranium", nGetToneU},
    {"Object#pbDayNightTint", "uranium", nTintU},
    {"RPG::Weather#update", "uranium", wUpdateU},
    {"Input.self#update", "default", nInputUpdate},
    {"CustomTilemap#addTile", "default", ctAddTile},
    {"CustomTilemap#getRegularTile", "default", ctRegularTile},
    {"Interpreter#update", "ins16", nIpUpdateIns},
    {"Interpreter#update", "v16", nIpUpdateV16},
    {"Interpreter#execute_command", "v16", nIpExecute},
    {"Interpreter#command_skip", "v16", nIpSkip},
    {"Interpreter#command_111", "v16", nIp111},
    {"Interpreter#command_411", "v16", nIp411},
    {"Interpreter#command_117", "v16", nIp117},
    {"Interpreter#command_123", "v16", nIp123},
    {"Game_Switches#[]", "v16", nSwitchesAref},
    {"Keys.self#update", "ins16", nKeysUpdate},
    {"Game_Event#refresh", "ins16", nEventRefreshIns},
    {"Game_Event#nf_particles_game_map_refresh", "ins16", nEventRefreshIns},
    {"Interpreter#initialize", "ins16", nIpInit}, {"Interpreter#clear", "ins16", nIpClear},
    {"Interpreter#setup", "ins16", nIpSetup}, {"Interpreter#command_end", "ins16", nIpCommandEnd},
    {"Interpreter#get_character", "ins16", nIpGetCharacter},
    {"Game_SelfSwitches#[]", "v16", nSelfSwitchesAref},
    {"Game_SelfSwitches#[]=", "v16", nSelfSwitchesAset},
    {"Game_Character#moving?", "v16", nMoving},
    {"Game_Character#jumping?", "v16", nJumping},
    {"Game_Character#lock?", "v16", nLock},
    {"Interpreter#running?", "v16", nIpRunning},
    {"Game_Event#check_event_trigger_auto", "v16", nCheckAuto},
    {"Game_Event#update", "v16", nEventUpdate},
    {"Interpreter#command_209", "v16", nIp209},
    {"Object#pbGet", "v16", nPbGet},
    {"Game_Variables#[]", "ins16", nVariablesArefIns},
    {"Game_Event#check_commands", "ins16", nCheckCommands},
    {"Game_Switches#[]=", "v16", nSwitchesAset},
    {"Game_Character#turnGeneric", "v16", nCharTurnGeneric},
    {"Game_Character#move_type_custom", "v16", nCharMoveTypeCustom},
    {"Game_Character#force_move_route", "v16", nCharForceMoveRoute},
    {"Game_Character#update_stop", "v16", nCharUpdateStop},
    {"Game_Character#update", "ins16", nCharUpdateIns},
    {"Game_Character#update", "walk16", nCharUpdateWalk},
    {"Game_Character#update", "uranium", nCharUpdateU},
    {"Game_Event#refresh", "particle16", nEventRefreshParticle},
    {"Game_Event#refresh", "hm7", nEventRefreshHm7},
    {"Game_CommonEvent#update", "v16", nCommonEventUpdate},
    {"Game_Map#refresh", "v16", nMapRefresh},
    {"Game_Map#update", "ins16", nMapUpdateIns},
    {"Game_Map#update", "uranium", nMapUpdateU},
    {"SpriteAnimation.self#clear", "v16", nSpriteAnimClear},
    {"RPG::Sprite#update", "v16", nRpgSpriteUpdate},
    {"PBDayNight.self#getTone", "ins16", nGetToneIns},
    {"Object#pbDayNightTint", "ins16", nTintIns},
    {"Game_Character#screen_x", "v16", nCharScreenX},
    {"Game_Character#screen_y", "v16", nCharScreenY},
    {"Game_Character#screen_z", "v16", nCharScreenZ},
    {"Sprite_Character#update", "ins16", scUpdateIns},
    {"Sprite_Character#update", "persp16", scUpdatePersp},
    {"Sprite_Character#update", "shadow16", scUpdateShadow},
    {"Sprite_Character#update", "foot16", scUpdateFoot},
    {"Sprite_Character#update", "perspU", scUpdatePerspU},
    {"Sprite_Character#update", "footU", scUpdateFootU},
    {"Spriteset_Map#update", "ins16", nSpritesetUpdateBase},
    {"Spriteset_Map#update", "anim16", nSpritesetAnimUpdate},
    {"Spriteset_Map#update", "foot16", nSpritesetFootUpdate},
    {"Spriteset_Map#update", "hm7", nSpritesetHm7Update},
    {"Game_Character#update", "hm7", nCharUpdateHm7},
    {"Game_Character#screen_y", "hm7", nCharScreenYHm7},
    {"Game_Character#moving?", "modern", nMovingModern},
    {"Game_Character#jumping?", "modern", nJumpingModern},
    {"Game_Event#should_update?", "modern", nShouldUpdateModern},
    {"Game_Character#moving?", "timer", nMovingTimer},
    {"Game_Character#jumping?", "timer", nJumpingTimer},
    {"Game_Event#should_update?", "timer", nShouldUpdateTimer},
    {"Kernel#validate", "v21", nKernelValidate},
    {"GameData::ClassMethods#exists?", "v21", gdLookup<true, true, true, 0>},
    {"GameData::ClassMethods#get", "v21", gdLookup<true, true, true, 1>},
    {"GameData::ClassMethods#try_get", "v21", gdLookup<true, true, true, 2>},
    {"GameData::ClassMethodsSymbols#exists?", "v21", gdLookup<true, true, false, 0>},
    {"GameData::ClassMethodsSymbols#get", "v21", gdLookup<true, true, false, 1>},
    {"GameData::ClassMethodsSymbols#try_get", "v21", gdLookup<true, true, false, 2>},
    {"GameData::ClassMethodsIDNumbers#exists?", "v21", gdLookup<false, false, true, 0>},
    {"GameData::ClassMethodsIDNumbers#get", "v21", gdLookup<false, false, true, 1>},
    {"GameData::ClassMethodsIDNumbers#try_get", "v21", gdLookup<false, false, true, 2>},
    {"GameData::TerrainTag.self#try_get", "v21", nTerrainTagTryGetV21},
    {"GameData::PlayerMetadata.self#get", "v21", nPlayerMetaGetV21},
    {"Game_Map#valid?", "v21", nMapValidV21},
    {"Game_Map#terrain_tag", "v21", nMapTerrainTagV21},
    {"Game_Map#bush?", "v21", nMapBushV21},
    {"Game_Character#screen_x", "v21", nCharScreenXV21},
    {"Game_Character#screen_y_ground", "v21", nCharScreenYGroundV21},
    {"Sprite_Picture#update", "v21", nSpritePictureUpdateV21},
    {"Sprite_Reflection#update", "v21", nSpriteReflectionUpdateV21},
    {"Sprite_Reflection#__reflection_force_opacity", "v21", nSpriteReflectionUpdateV21},
};
const int kNatives = sizeof(g_natives) / sizeof(g_natives[0]);
static_assert(kNatives <= kMaxNatives, "increase kMaxNatives");

VALUE g_orig[kNatives];
ID g_origId[kNatives]; /* the replaced Ruby method, kept as __hardrpg_<i>_<name> */
unsigned long g_calls[kNatives], g_slow[kNatives];

VALUE slowPath(int i, VALUE self, int argc, VALUE *argv) {
    ++g_slow[i];
    return rb_funcallv(self, g_origId[i], argc, argv);
}

/* One C entry point per table slot (rb_define_method passes no context). */
template <int I>
VALUE entry(int argc, VALUE *argv, VALUE self) {
    ++g_calls[I];
    VALUE r = g_natives[I].fn(argc, argv, self);
    return r == Qundef ? slowPath(I, self, argc, argv) : r;
}

const NativeFn g_entries[] = {
    entry<0>, entry<1>, entry<2>, entry<3>, entry<4>, entry<5>, entry<6>, entry<7>, entry<8>,
    entry<9>, entry<10>, entry<11>, entry<12>, entry<13>, entry<14>, entry<15>, entry<16>,
    entry<17>, entry<18>, entry<19>, entry<20>, entry<21>, entry<22>, entry<23>, entry<24>,
    entry<25>, entry<26>, entry<27>, entry<28>, entry<29>, entry<30>, entry<31>, entry<32>,
    entry<33>, entry<34>, entry<35>, entry<36>, entry<37>, entry<38>, entry<39>, entry<40>,
    entry<41>, entry<42>, entry<43>, entry<44>, entry<45>, entry<46>, entry<47>, entry<48>, entry<49>,
    entry<50>, entry<51>, entry<52>, entry<53>, entry<54>, entry<55>, entry<56>, entry<57>, entry<58>,
    entry<59>, entry<60>, entry<61>, entry<62>, entry<63>, entry<64>, entry<65>, entry<66>, entry<67>,
    entry<68>, entry<69>, entry<70>, entry<71>, entry<72>, entry<73>, entry<74>, entry<75>, entry<76>,
    entry<77>, entry<78>, entry<79>, entry<80>, entry<81>, entry<82>, entry<83>, entry<84>, entry<85>,
    entry<86>, entry<87>, entry<88>, entry<89>, entry<90>, entry<91>, entry<92>, entry<93>, entry<94>,
    entry<95>, entry<96>, entry<97>, entry<98>, entry<99>, entry<100>, entry<101>, entry<102>,
    entry<103>, entry<104>, entry<105>, entry<106>, entry<107>, entry<108>,
    entry<109>, entry<110>, entry<111>, entry<112>, entry<113>, entry<114>, entry<115>, entry<116>,
    entry<117>, entry<118>, entry<119>, entry<120>, entry<121>, entry<122>, entry<123>,
    entry<124>, entry<125>, entry<126>, entry<127>, entry<128>,
};
static_assert(sizeof(g_entries) / sizeof(g_entries[0]) == kNatives, "one entry per native");

int findNative(const char *key, const char *variant) {
    for (int i = 0; i < kNatives; ++i)
        if (!strcmp(g_natives[i].key, key) && !strcmp(g_natives[i].variant, variant))
            return i;
    return -1;
}

/* HardRPGEssentialsNative.deactivate("Class#method"): clear g_active when Ruby redefined it. */
VALUE nevDeactivate(VALUE, VALUE key) {
    const char *k = StringValueCStr(key);
    for (int i = 0; i < kNatives; ++i) {
        if (!strcmp(g_natives[i].key, k)) {
            g_active[i] = 0;
            g_activeClass[i] = Qnil;
        }
    }
    return Qnil;
}

/* HardRPGEssentialsNative.replace(klass, "Class#method", variant) -> true when swapped. */
VALUE nevReplace(VALUE, VALUE klass, VALUE key, VALUE variant) {
    const char *ks = StringValueCStr(key);
    int i = findNative(ks, StringValueCStr(variant));
    if (i < 0)
        return Qfalse;
    for (int j = 0; j < kNatives; ++j) {
        if (!strcmp(g_natives[j].key, ks)) {
            g_active[j] = 0;
            g_activeClass[j] = Qnil;
        }
    }
    const char *name = strchr(g_natives[i].key, '#') + 1;
    g_orig[i] = rb_funcall(klass, rb_intern("instance_method"), 1, ID2SYM(rb_intern(name)));
    char alias[96];
    snprintf(alias, sizeof alias, "__hardrpg_%d_%s", i, name);
    g_origId[i] = rb_intern(alias);
    rb_alias(klass, g_origId[i], rb_intern(name));
    g_tags.ready = false; /* re-read constants when first used */
    if (RTEST(rb_funcall(klass, rb_intern("private_method_defined?"), 1, ID2SYM(rb_intern(name)))))
        rb_define_private_method(klass, name, RUBY_METHOD_FUNC(g_entries[i]), -1);
    else
        rb_define_method(klass, name, RUBY_METHOD_FUNC(g_entries[i]), -1);
    g_active[i] = 1;
    g_activeClass[i] = klass;
    return Qtrue;
}

/* HardRPGEssentialsNative.restore(klass, "Class#method"): put the kept Ruby method back. */
VALUE nevRestore(VALUE, VALUE klass, VALUE key) {
    const char *k = StringValueCStr(key);
    for (int i = 0; i < kNatives; ++i) {
        if (!g_active[i] || strcmp(g_natives[i].key, k))
            continue;
        const char *name = strchr(k, '#') + 1;
        rb_funcall(klass, rb_intern("define_method"), 2, ID2SYM(rb_intern(name)), g_orig[i]);
        g_active[i] = 0;
        g_activeClass[i] = Qnil;
        return Qtrue;
    }
    return Qfalse;
}

/* HardRPGEssentialsNative.stats -> {"Class#method/variant" => [calls, slow], ...} (used ones) */
VALUE nevStats(VALUE) {
    VALUE h = rb_hash_new();
    for (int i = 0; i < kNatives; ++i) {
        if (!g_calls[i] && !g_active[i])
            continue;
        VALUE k = rb_sprintf("%s/%s", g_natives[i].key, g_natives[i].variant);
        rb_hash_aset(h, k, rb_ary_new_from_args(2, ULONG2NUM(g_calls[i]), ULONG2NUM(g_slow[i])));
    }
    return h;
}

/* HardRPGEssentialsNative.variants(key) -> variants the engine has for "Class#method". */
VALUE nevVariants(VALUE, VALUE key) {
    VALUE a = rb_ary_new();
    const char *k = StringValueCStr(key);
    for (int i = 0; i < kNatives; ++i)
        if (!strcmp(g_natives[i].key, k))
            rb_ary_push(a, rb_str_new_cstr(g_natives[i].variant));
    return a;
}

/* HardRPGEssentialsNative.memory_rules: turn on the Essentials memory rules (Ruby heap pages from
 * kernel blocks, collections for pixel memory). Called once by essentials_natives.rb. */
VALUE nevMemoryRules(VALUE) {
#ifdef __vita__
    vitaEssentialsMemory = 1;
#endif
    return Qnil;
}

/* HardRPGByteReader: getbyte/read over a String from a byte position, all in C. Marshal reads a
 * non-String port through those two methods; Essentials' StringInput answers them in Ruby, one
 * method call per byte (Pokemon Uranium's messages.dat: 1.4 s at the first battle). Used by
 * essentials_compat.rb in place of a StringInput for the duration of one Marshal.load. */
ID iv_br_str, iv_br_pos;
VALUE brInit(VALUE self, VALUE str, VALUE pos) {
    Check_Type(str, T_STRING);
    rb_ivar_set(self, iv_br_str, str);
    rb_ivar_set(self, iv_br_pos, LONG2NUM(NUM2LONG(pos)));
    return self;
}
VALUE brGetbyte(VALUE self) {
    VALUE str = rb_ivar_get(self, iv_br_str);
    long pos = NUM2LONG(rb_ivar_get(self, iv_br_pos));
    if (pos < 0 || pos >= RSTRING_LEN(str))
        return Qnil;
    rb_ivar_set(self, iv_br_pos, LONG2NUM(pos + 1));
    return INT2FIX((unsigned char)RSTRING_PTR(str)[pos]);
}
VALUE brRead(int argc, VALUE *argv, VALUE self) {
    VALUE str = rb_ivar_get(self, iv_br_str);
    long pos = NUM2LONG(rb_ivar_get(self, iv_br_pos));
    const long size = RSTRING_LEN(str);
    if (pos < 0) pos = 0;
    long len = size - pos;
    if (argc > 0 && !NIL_P(argv[0])) {
        len = NUM2LONG(argv[0]);
        if (len < 0) rb_raise(rb_eArgError, "negative length");
        if (pos >= size) return len == 0 ? rb_str_new(0, 0) : Qnil;
        if (len > size - pos) len = size - pos;
    } else if (pos >= size) {
        return rb_str_new(0, 0);
    }
    VALUE out = rb_str_new(RSTRING_PTR(str) + pos, len);
    rb_ivar_set(self, iv_br_pos, LONG2NUM(pos + len));
    return out;
}
VALUE brPos(VALUE self) { return rb_ivar_get(self, iv_br_pos); }

/* HardRPGEssentialsNative.file_head(path): the first byte of a game file (archive included) as a
 * one-byte String, "" for an empty file, nil when there is none. Essentials' pbGetFileChar, in a
 * packed game, reads the whole file with load_data only to see whether it exists (Uranium: ~11 ms
 * per character sheet, 85 of them entering one gym), then the bitmap reads it again. */
VALUE nevFileHead(VALUE, VALUE path) {
    if (!RB_TYPE_P(path, T_STRING) || RSTRING_LEN(path) == 0 || memchr(RSTRING_PTR(path), 0, RSTRING_LEN(path)))
        return Qnil;
    SDL_RWops *ops = SDL_AllocRW();
    if (!ops)
        return Qnil;
    try {
        shState->fileSystem().openReadRaw(*ops, RSTRING_PTR(path));
    } catch (...) {
        SDL_FreeRW(ops);
        return Qnil;
    }
    const Sint64 size = SDL_RWsize(ops);
    unsigned char b = 0;
    const size_t got = size > 0 ? SDL_RWread(ops, &b, 1, 1) : 0;
    SDL_RWclose(ops);
    SDL_FreeRW(ops);
    if (size < 0)
        return Qnil; /* a directory: load_data fails on it too */
    return got == 1 ? rb_str_new(reinterpret_cast<const char *>(&b), 1) : rb_str_new(0, 0);
}

/* HardRPGEssentialsNative.load_messages(path, sparse_class): Marshal.load of an Essentials message
 * file (messages.dat), except that an Array of 100,000 or more entries comes back as a
 * sparse_class (a Hash subclass) holding only its entries that are not nil or "", with @length set
 * to the array's length. Pokemon Infinite Fusion's messages.dat keeps species names, kinds, Pokedex
 * entries and form names in four arrays of 1,000,030 entries (one per possible fusion) of which 596
 * are filled: Marshal.load makes 4 million strings (~150 MB with the loader's object table), more
 * than the Vita has. The rest of the file loads as Marshal.load would; an unknown kind of object
 * makes it return nil (the caller then uses Marshal.load). */
namespace {
struct MsgLoader {
    SDL_RWops *ops;
    unsigned char buf[65536];
    size_t pos = 0, len = 0;
    bool eof = false, bad = false;
    uint32_t objCount = 0;
    std::vector<std::pair<uint32_t, VALUE> > objs; /* real objects by Marshal object index */
    VALUE syms; /* Ruby Array of symbols in order */
    VALUE sparseClass;
    VALUE empty;

    int byte() {
        if (pos == len) {
            if (eof) { bad = true; return 0; }
            const size_t got = SDL_RWread(ops, buf, 1, sizeof(buf));
            if (got == 0) { eof = true; bad = true; return 0; }
            pos = 0;
            len = got;
        }
        return buf[pos++];
    }
    int peek() {
        const int c = byte();
        if (!bad) --pos;
        return c;
    }
    void bytes(char *out, long n) {
        for (long i = 0; i < n && !bad; ++i)
            out[i] = (char)byte();
    }
    long rlong() {
        const int c = (signed char)byte();
        if (c == 0) return 0;
        if (c > 0) {
            if (c > 4) return c - 5;
            long x = 0;
            for (int i = 0; i < c; ++i) x |= (long)byte() << (8 * i);
            return x;
        }
        if (c < -4) return c + 5;
        long x = -1;
        for (int i = 0; i < -c; ++i) {
            x &= ~(0xffL << (8 * i));
            x |= (long)byte() << (8 * i);
        }
        return x;
    }
    VALUE rstr() { /* raw byte string, ASCII-8BIT */
        const long n = rlong();
        if (bad || n < 0 || n > (1L << 28)) { bad = true; return Qnil; }
        VALUE s = rb_str_new(0, n);
        bytes(RSTRING_PTR(s), n);
        return s;
    }
    uint32_t enter(VALUE v) {
        objs.push_back(std::make_pair(objCount, v));
        return objCount++;
    }
    VALUE link(long i) {
        if (i < 0 || (uint32_t)i >= objCount) { bad = true; return Qnil; }
        size_t lo = 0, hi = objs.size();
        while (lo < hi) {
            const size_t mid = (lo + hi) / 2;
            if (objs[mid].first < (uint32_t)i) lo = mid + 1; else hi = mid;
        }
        if (lo < objs.size() && objs[lo].first == (uint32_t)i) return objs[lo].second;
        return empty; /* a dropped "" of a sparse array */
    }
    VALUE symbol() {
        const int t = byte();
        if (t == ':') {
            VALUE s = rstr();
            if (bad) return Qnil;
            VALUE sym = ID2SYM(rb_intern_str(s));
            rb_ary_push(syms, sym);
            return sym;
        }
        if (t == ';') {
            const long i = rlong();
            if (i < 0 || i >= RARRAY_LEN(syms)) { bad = true; return Qnil; }
            return rb_ary_entry(syms, i);
        }
        bad = true;
        return Qnil;
    }
    /* Encoding and other instance variables after an 'I' object. */
    void ivars(VALUE obj, bool frozen) {
        const long n = rlong();
        for (long i = 0; i < n && !bad; ++i) {
            VALUE sym = symbol();
            VALUE val = read(false);
            if (bad || frozen) continue;
            const char *name = rb_id2name(SYM2ID(sym));
            if (RB_TYPE_P(obj, T_STRING) && !strcmp(name, "E")) {
                rb_enc_associate_index(obj, RTEST(val) ? rb_utf8_encindex() : rb_usascii_encindex());
            } else if (RB_TYPE_P(obj, T_STRING) && !strcmp(name, "encoding") && RB_TYPE_P(val, T_STRING)) {
                const int idx = rb_enc_find_index(StringValueCStr(val));
                if (idx >= 0) rb_enc_associate_index(obj, idx);
            } else {
                rb_ivar_set(obj, SYM2ID(sym), val);
            }
        }
    }
    VALUE read(bool inSparse) {
        if (bad) return Qnil;
        const int t = byte();
        switch (t) {
        case '0': return Qnil;
        case 'T': return Qtrue;
        case 'F': return Qfalse;
        case 'i': return LONG2NUM(rlong());
        case ':': case ';': --pos; return symbol();
        case '@': return link(rlong());
        case '"': {
            const long n = rlong();
            if (bad || n < 0 || n > (1L << 28)) { bad = true; return Qnil; }
            if (n == 0 && inSparse) { ++objCount; return empty; }
            VALUE s = rb_utf8_str_new(0, n);
            bytes(RSTRING_PTR(s), n);
            enter(s);
            return s;
        }
        case 'I': {
            VALUE obj;
            if (peek() == 'u') {
                byte();
                VALUE klass = rb_path_to_class(rb_sym2str(symbol()));
                VALUE data = rstr();
                ivars(data, false);
                if (bad) return Qnil;
                obj = rb_funcall(klass, rb_intern("_load"), 1, data);
                enter(obj);
                return obj;
            }
            obj = read(inSparse);
            ivars(obj, obj == empty || SYMBOL_P(obj));
            return obj;
        }
        case 'u': {
            VALUE klass = rb_path_to_class(rb_sym2str(symbol()));
            VALUE data = rstr();
            if (bad) return Qnil;
            VALUE obj = rb_funcall(klass, rb_intern("_load"), 1, data);
            enter(obj);
            return obj;
        }
        case 'f': {
            VALUE s = rstr();
            if (bad) return Qnil;
            const char *p = StringValueCStr(s);
            double d = !strcmp(p, "nan") ? NAN : !strcmp(p, "inf") ? INFINITY : !strcmp(p, "-inf") ? -INFINITY : strtod(p, 0);
            VALUE v = rb_float_new(d);
            enter(v);
            return v;
        }
        case '[': {
            const long n = rlong();
            if (bad || n < 0) { bad = true; return Qnil; }
            if (n >= 100000) {
                VALUE h = rb_obj_alloc(sparseClass);
                enter(h);
                rb_ivar_set(h, rb_intern("@length"), LONG2NUM(n));
                for (long i = 0; i < n && !bad; ++i) {
                    VALUE e = read(true);
                    if (!NIL_P(e) && e != empty && !(RB_TYPE_P(e, T_STRING) && RSTRING_LEN(e) == 0))
                        rb_hash_aset(h, LONG2NUM(i), e);
                }
                return h;
            }
            VALUE a = rb_ary_new_capa(n);
            enter(a);
            for (long i = 0; i < n && !bad; ++i)
                rb_ary_push(a, read(false));
            return a;
        }
        case '{': case '}': {
            const long n = rlong();
            if (bad || n < 0) { bad = true; return Qnil; }
            VALUE h = rb_hash_new();
            enter(h);
            for (long i = 0; i < n && !bad; ++i) {
                VALUE k = read(false);
                VALUE v = read(false);
                rb_hash_aset(h, k, v);
            }
            if (t == '}') rb_hash_set_ifnone(h, read(false));
            return h;
        }
        case 'o': {
            VALUE klass = rb_path_to_class(rb_sym2str(symbol()));
            if (bad) return Qnil;
            VALUE obj = rb_obj_alloc(klass);
            enter(obj);
            ivars(obj, false);
            return obj;
        }
        default:
            bad = true; /* bignum, regexp, struct, ...: not in message files */
            return Qnil;
        }
    }
};
} // namespace

VALUE nevLoadMessages(VALUE, VALUE path, VALUE sparseClass) {
    if (!RB_TYPE_P(path, T_STRING) || RSTRING_LEN(path) == 0 || memchr(RSTRING_PTR(path), 0, RSTRING_LEN(path)))
        return Qnil;
    SDL_RWops *ops = SDL_AllocRW();
    if (!ops)
        return Qnil;
    try {
        shState->fileSystem().openReadRaw(*ops, RSTRING_PTR(path));
    } catch (...) {
        SDL_FreeRW(ops);
        return Qnil;
    }
    MsgLoader *ld = new MsgLoader();
    ld->ops = ops;
    ld->syms = rb_ary_new();
    ld->sparseClass = sparseClass;
    ld->empty = rb_obj_freeze(rb_utf8_str_new("", 0));
    VALUE syms = ld->syms, empty = ld->empty; /* on the stack for the collector */
    VALUE result = Qnil;
    if (ld->byte() == 4 && ld->byte() == 8 && !ld->bad) {
        int state = 0;
        struct Call { static VALUE run(VALUE p) { return reinterpret_cast<MsgLoader *>(p)->read(false); } };
        result = rb_protect(Call::run, reinterpret_cast<VALUE>(ld), &state);
        if (state) { rb_set_errinfo(Qnil); result = Qnil; ld->bad = true; }
    }
    const bool ok = !ld->bad;
    SDL_RWclose(ops);
    SDL_FreeRW(ops);
    delete ld;
    RB_GC_GUARD(syms);
    RB_GC_GUARD(empty);
    return ok ? result : Qnil;
}

/* HardRPGEssentialsNative.png_region(path, x, y, w, h): the w x h pixels at (x, y) of a PNG game
 * file as an RGBA String for Bitmap#raw_data= (pixels outside the image are clear), decoding rows
 * only down to y + h and keeping only that square; nil for an interlaced or unreadable PNG.
 * Pokemon Infinite Fusion cuts each 96x96 battler out of a 1920x2784 sheet that it loads whole
 * (21 MB of pixels per sprite), which the Vita's memory cannot give it during a map change. */
namespace {
struct PngRegionRead {
    SDL_RWops *ops;
};
void pngRegionRead(png_structp png, png_bytep out, png_size_t n) {
    PngRegionRead *r = static_cast<PngRegionRead *>(png_get_io_ptr(png));
    if (SDL_RWread(r->ops, out, 1, n) != n)
        png_error(png, "short read");
}
void pngRegionWarn(png_structp, png_const_charp) {}
}

VALUE nevPngRegion(VALUE, VALUE path, VALUE vx, VALUE vy, VALUE vw, VALUE vh) {
    if (!RB_TYPE_P(path, T_STRING) || RSTRING_LEN(path) == 0 || memchr(RSTRING_PTR(path), 0, RSTRING_LEN(path)))
        return Qnil;
    const long rx = NUM2LONG(vx), ry = NUM2LONG(vy), rw = NUM2LONG(vw), rh = NUM2LONG(vh);
    if (rw <= 0 || rh <= 0 || rw > 4096 || rh > 4096 || rx < 0 || ry < 0)
        return Qnil;
    SDL_RWops *ops = SDL_AllocRW();
    if (!ops)
        return Qnil;
    try {
        shState->fileSystem().openReadRaw(*ops, RSTRING_PTR(path));
    } catch (...) {
        SDL_FreeRW(ops);
        return Qnil;
    }
    VALUE out = rb_str_new(0, rw * rh * 4);
    memset(RSTRING_PTR(out), 0, rw * rh * 4);
    unsigned char *dst = reinterpret_cast<unsigned char *>(RSTRING_PTR(out));
    PngRegionRead reader = { ops };
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, 0, 0, pngRegionWarn);
    png_infop info = png ? png_create_info_struct(png) : 0;
    unsigned char *volatile row = 0;
    volatile bool ok = false;
    if (png && info && !setjmp(png_jmpbuf(png))) {
        png_set_read_fn(png, &reader, pngRegionRead);
        png_read_info(png, info);
        const png_uint_32 width = png_get_image_width(png, info), height = png_get_image_height(png, info);
        const int type = png_get_color_type(png, info);
        if (png_get_interlace_type(png, info) == PNG_INTERLACE_NONE && width > 0 && width < 65536) {
            png_set_expand(png);
            png_set_strip_16(png);
            if (type == PNG_COLOR_TYPE_GRAY || type == PNG_COLOR_TYPE_GRAY_ALPHA)
                png_set_gray_to_rgb(png);
            if (!(type & PNG_COLOR_MASK_ALPHA) && !png_get_valid(png, info, PNG_INFO_tRNS))
                png_set_add_alpha(png, 0xff, PNG_FILLER_AFTER);
            png_read_update_info(png, info);
            if (png_get_rowbytes(png, info) == width * 4) {
                row = static_cast<unsigned char *>(malloc(width * 4));
                if (row) {
                    const long last = std::min<long>(height, ry + rh);
                    for (long yy = 0; yy < last; ++yy) {
                        png_read_row(png, row, 0);
                        if (yy < ry || rx >= (long)width)
                            continue;
                        const long n = std::min<long>(rw, (long)width - rx);
                        memcpy(dst + (yy - ry) * rw * 4, row + rx * 4, n * 4);
                    }
                    ok = true;
                }
            }
        }
    }
    free(row);
    png_destroy_read_struct(png ? &png : 0, info ? &info : 0, 0);
    SDL_RWclose(ops);
    SDL_FreeRW(ops);
    return ok ? out : Qnil;
}

/* HardRPGEssentialsNative.png_rows(path, band, rows): the bands of `band` pixel rows starting at
 * row * band for each of `rows`, in that order, as one RGBA String (width x band x rows.size),
 * read in one pass down to the last band; nil for an interlaced or unreadable PNG. Lets Pokemon
 * Infinite Fusion's map renderer use only the rows of its 256x35968 indoor tileset that a map
 * shows instead of a 2304x4096 copy of all of it (37 MB the Vita cannot give it). */
VALUE nevPngRows(VALUE, VALUE path, VALUE vband, VALUE rows) {
    if (!RB_TYPE_P(path, T_STRING) || RSTRING_LEN(path) == 0 || memchr(RSTRING_PTR(path), 0, RSTRING_LEN(path)) ||
        !RB_TYPE_P(rows, T_ARRAY))
        return Qnil;
    const long band = NUM2LONG(vband), count = RARRAY_LEN(rows);
    if (band <= 0 || band > 4096 || count <= 0 || count > 4096)
        return Qnil;
    std::vector<std::pair<long, long> > want; /* (first pixel row, output slot) */
    want.reserve(count);
    for (long i = 0; i < count; ++i) {
        const long r = NUM2LONG(rb_ary_entry(rows, i));
        if (r < 0 || r > (1L << 20))
            return Qnil;
        want.push_back(std::make_pair(r * band, i));
    }
    std::sort(want.begin(), want.end());
    SDL_RWops *ops = SDL_AllocRW();
    if (!ops)
        return Qnil;
    try {
        shState->fileSystem().openReadRaw(*ops, RSTRING_PTR(path));
    } catch (...) {
        SDL_FreeRW(ops);
        return Qnil;
    }
    VALUE out = Qnil;
    PngRegionRead reader = { ops };
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, 0, 0, pngRegionWarn);
    png_infop info = png ? png_create_info_struct(png) : 0;
    unsigned char *volatile row = 0;
    volatile bool ok = false;
    volatile VALUE outv = Qnil;
    if (png && info && !setjmp(png_jmpbuf(png))) {
        png_set_read_fn(png, &reader, pngRegionRead);
        png_read_info(png, info);
        const png_uint_32 width = png_get_image_width(png, info), height = png_get_image_height(png, info);
        const int type = png_get_color_type(png, info);
        if (png_get_interlace_type(png, info) == PNG_INTERLACE_NONE && width > 0 && width <= 4096) {
            png_set_expand(png);
            png_set_strip_16(png);
            if (type == PNG_COLOR_TYPE_GRAY || type == PNG_COLOR_TYPE_GRAY_ALPHA)
                png_set_gray_to_rgb(png);
            if (!(type & PNG_COLOR_MASK_ALPHA) && !png_get_valid(png, info, PNG_INFO_tRNS))
                png_set_add_alpha(png, 0xff, PNG_FILLER_AFTER);
            png_read_update_info(png, info);
            const long rowBytes = (long)width * 4;
            if ((long)png_get_rowbytes(png, info) == rowBytes) {
                outv = rb_str_new(0, rowBytes * band * count);
                unsigned char *dst = reinterpret_cast<unsigned char *>(RSTRING_PTR(outv));
                memset(dst, 0, rowBytes * band * count);
                row = static_cast<unsigned char *>(malloc(rowBytes));
                if (row) {
                    const long last = std::min<long>(height, want.back().first + band);
                    size_t w = 0;
                    for (long yy = 0; yy < last; ++yy) {
                        png_read_row(png, row, 0);
                        while (w < want.size() && want[w].first + band <= yy)
                            ++w;
                        for (size_t k = w; k < want.size() && want[k].first <= yy; ++k)
                            memcpy(dst + (want[k].second * band + (yy - want[k].first)) * rowBytes, row, rowBytes);
                    }
                    ok = true;
                }
            }
        }
    }
    out = outv;
    free(row);
    png_destroy_read_struct(png ? &png : 0, info ? &info : 0, 0);
    SDL_RWclose(ops);
    SDL_FreeRW(ops);
    return ok ? out : Qnil;
}

/* HardRPGEssentialsNative.pixel_block_bytes: kernel memory now held by image pixels (0 off the
 * Vita). Lets the transfer collection (essentials_compat.rb) skip a full collection when images
 * are not near the 56 MB budget. */
VALUE nevPixelBlockBytes(VALUE) {
#ifdef __vita__
    return UINT2NUM(vitaPixelBlockBytes());
#else
    return INT2FIX(0);
#endif
}

/* ============================================================================
 * HardRPGBatchedTilemap: native C++ batched GPU tile renderer for
 * Pokemon Essentials v19-v22 TilemapRenderer (Infinite Fusion, Nova, etc.).
 * ============================================================================ */
static void btmFree(void *ptr) {
    BatchedTilemap *bt = static_cast<BatchedTilemap *>(ptr);
    if (bt) {
        GFX_LOCK;
        delete bt;
        GFX_UNLOCK;
    }
}

static const rb_data_type_t HardRPGBatchedTilemapType = {
    "HardRPGBatchedTilemap",
    { 0, btmFree, 0, },
    0, 0, RUBY_TYPED_FREE_IMMEDIATELY
};

static VALUE btmAlloc(VALUE klass) {
    return TypedData_Wrap_Struct(klass, &HardRPGBatchedTilemapType, 0);
}

static BatchedTilemap *btmUnwrap(VALUE self) {
    BatchedTilemap *bt = 0;
    TypedData_Get_Struct(self, BatchedTilemap, &HardRPGBatchedTilemapType, bt);
    return bt;
}

static VALUE btmInitialize(int argc, VALUE *argv, VALUE self) {
    Viewport *vp = 0;
    if (argc >= 1 && !NIL_P(argv[0]))
        vp = getPrivateDataCheck<Viewport>(argv[0], ViewportType);
    GFX_LOCK;
    BatchedTilemap *bt = new BatchedTilemap(vp);
    GFX_UNLOCK;
    RTYPEDDATA_DATA(self) = bt;
    return self;
}

static VALUE btmDispose(VALUE self) {
    BatchedTilemap *bt = btmUnwrap(self);
    if (bt && !bt->isDisposed()) {
        GFX_LOCK;
        bt->dispose();
        GFX_UNLOCK;
    }
    return Qnil;
}

static VALUE btmDisposed(VALUE self) {
    BatchedTilemap *bt = btmUnwrap(self);
    return (!bt || bt->isDisposed()) ? Qtrue : Qfalse;
}

static VALUE btmVisibleSet(VALUE self, VALUE val) {
    BatchedTilemap *bt = btmUnwrap(self);
    if (bt && !bt->isDisposed()) {
        GFX_LOCK;
        bt->setVisible(RTEST(val));
        GFX_UNLOCK;
    }
    return val;
}

static VALUE btmSetTone(VALUE self, VALUE r, VALUE g, VALUE b, VALUE a) {
    BatchedTilemap *bt = btmUnwrap(self);
    if (bt && !bt->isDisposed()) {
        Vec4 t((float)NUM2DBL(r) / 255.0f, (float)NUM2DBL(g) / 255.0f,
               (float)NUM2DBL(b) / 255.0f, (float)NUM2DBL(a) / 255.0f);
        GFX_LOCK;
        bt->setTone(t);
        GFX_UNLOCK;
    }
    return Qnil;
}

static VALUE btmSetColor(VALUE self, VALUE r, VALUE g, VALUE b, VALUE a) {
    BatchedTilemap *bt = btmUnwrap(self);
    if (bt && !bt->isDisposed()) {
        Vec4 c((float)NUM2DBL(r) / 255.0f, (float)NUM2DBL(g) / 255.0f,
               (float)NUM2DBL(b) / 255.0f, (float)NUM2DBL(a) / 255.0f);
        GFX_LOCK;
        bt->setColor(c);
        GFX_UNLOCK;
    }
    return Qnil;
}

static VALUE btmSetTranslation(VALUE self, VALUE x, VALUE y) {
    BatchedTilemap *bt = btmUnwrap(self);
    if (bt && !bt->isDisposed()) {
        GFX_LOCK;
        bt->setTranslation(NUM2INT(x), NUM2INT(y));
        GFX_UNLOCK;
    }
    return Qnil;
}

static VALUE btmSetScrollOffset(VALUE self, VALUE x, VALUE y, VALUE zd) {
    BatchedTilemap *bt = btmUnwrap(self);
    if (bt && !bt->isDisposed()) {
        GFX_LOCK;
        bt->setScrollOffset(NUM2INT(x), NUM2INT(y), NUM2INT(zd));
        GFX_UNLOCK;
    }
    return Qnil;
}

static VALUE nevTableUsedRows(VALUE, VALUE tableV, VALUE prevRevV) {
    Table *t = NIL_P(tableV) ? 0 : getPrivateDataNoRaise<Table>(tableV);
    if (!t)
        return Qnil;
    const uint32_t rev = t->revision();
    if (FIXNUM_P(prevRevV) && (uint32_t)FIX2ULONG(prevRevV) == rev)
        return Qfalse; /* unchanged sentinel */
    const int16_t *p = t->rawData();
    const size_t n = t->rawSize();
    std::vector<uint8_t> seen;
    for (size_t i = 0; i < n; ++i) {
        const int tile = p[i];
        if (tile < 384)
            continue;
        const size_t row = (size_t)((tile - 384) >> 3);
        if (row >= seen.size())
            seen.resize(row + 1, 0);
        seen[row] = 1;
    }
    VALUE rows = rb_ary_new();
    for (size_t r = 0; r < seen.size(); ++r) {
        if (seen[r])
            rb_ary_push(rows, ULONG2NUM(r));
    }
    VALUE out = rb_ary_new_capa(2);
    rb_ary_push(out, ULONG2NUM(rev));
    rb_ary_push(out, rows);
    return out;
}

static inline int btmFloorDiv(int a, int b) {
    int q = a / b;
    int r = a % b;
    if (r != 0 && ((r < 0) != (b < 0)))
        --q;
    return q;
}

static Bitmap *btmBitmapFromVal(VALUE v) {
    if (NIL_P(v))
        return 0;
    Bitmap *b = getPrivateDataNoRaise<Bitmap>(v);
    if (!b || b->isDisposed() || b->isMega())
        return 0;
    return b;
}

struct BtmExtraSlot {
    Bitmap *bmp;
    bool wrap;
    int frame;
};

struct BtmExtraOverride {
    int tileId;
    Bitmap *bmp;
    bool wrap;
    int frame;
};

struct BtmMapDraw {
    const Table *data;
    const Table *priorities;
    const Table *terrainTags;
    Bitmap *tileset;
    bool tsWrap;
    std::vector<int> packedRows; /* original tileset row -> packed row, -1 if unused */
    BtmExtraSlot at[7];
    std::vector<BtmExtraSlot> extraLarge;
    std::vector<BtmExtraSlot> extraSingle;
    std::vector<BtmExtraOverride> extraOverrides;
    int startX, endX, startY, endY;
    int dispXTile, dispYTile;
};

static ID id_btm_map_id, id_btm_tileset_name, id_btm_autotile_names;
static ID id_btm_priorities, id_btm_terrain_tags;

struct BtmHashExtraCtx {
    VALUE atBmps, atWraps, atFrames;
    std::vector<BtmExtraOverride> *out;
};

static int btmCollectExtraOverride(VALUE key, VALUE val, VALUE arg) {
    BtmHashExtraCtx *ctx = reinterpret_cast<BtmHashExtraCtx *>(arg);
    if (!FIXNUM_P(key) || NIL_P(val))
        return ST_CONTINUE;
    VALUE bv = rb_hash_aref(ctx->atBmps, val);
    Bitmap *bmp = btmBitmapFromVal(bv);
    if (!bmp)
        return ST_CONTINUE;
    BtmExtraOverride ov;
    ov.tileId = FIX2INT(key);
    ov.bmp = bmp;
    ov.wrap = RTEST(rb_hash_aref(ctx->atWraps, val));
    VALUE fv = rb_hash_aref(ctx->atFrames, val);
    ov.frame = FIXNUM_P(fv) ? FIX2INT(fv) : 0;
    ctx->out->push_back(ov);
    return ST_CONTINUE;
}

struct BtmFlagCtx {
    uint8_t *flags;
};

static int btmCollectFlag(VALUE key, VALUE val, VALUE arg) {
    BtmFlagCtx *ctx = reinterpret_cast<BtmFlagCtx *>(arg);
    if (FIXNUM_P(key) && FIXNUM_P(val)) {
        int k = FIX2INT(key);
        if (k >= 0 && k < 256)
            ctx->flags[k] = (uint8_t)FIX2INT(val);
    }
    return ST_CONTINUE;
}

static inline void btmResolveAutotileSrc(const BtmExtraSlot &slot, int tileId, int srcW, int srcH,
                                         int &sx, int &sy) {
    const int bh = slot.bmp->height();
    if (bh == srcH) {
        sx = slot.frame * srcW;
        sy = 0;
        return;
    }
    const int sub = tileId % 48;
    const bool high = (sub >= 24);
    sx = 0;
    sy = sub * srcH;
    if (slot.wrap && high) {
        sx = srcW;
        sy -= srcH * 24;
    }
    sx += slot.frame * srcW * (slot.wrap ? 2 : 1);
}

/* render_maps(maps, ts_bmps, ts_wraps, packed_rows, at_bmps, at_wraps, at_frames,
 *             terrain_flags, extra_auto, cfg) */
static VALUE btmRenderMaps(int argc, VALUE *argv, VALUE self) {
    if (argc < 10)
        return Qfalse;
    BatchedTilemap *bt = btmUnwrap(self);
    if (!bt || bt->isDisposed())
        return Qfalse;

    VALUE mapsV = argv[0];
    VALUE tsBmps = argv[1];
    VALUE tsWraps = argv[2];
    VALUE packedRowsH = argv[3];
    VALUE atBmps = argv[4];
    VALUE atWraps = argv[5];
    VALUE atFrames = argv[6];
    VALUE terrainFlagsH = argv[7];
    VALUE extraAutoH = argv[8];
    VALUE cfgV = argv[9];

    if (!RB_TYPE_P(mapsV, T_ARRAY) || !RB_TYPE_P(cfgV, T_ARRAY) || RARRAY_LEN(cfgV) < 18)
        return Qfalse;

    const int tilesH     = NUM2INT(RARRAY_AREF(cfgV, 0));
    const int tilesV     = NUM2INT(RARRAY_AREF(cfgV, 1));
    const int dispW      = NUM2INT(RARRAY_AREF(cfgV, 2));
    const int dispH      = NUM2INT(RARRAY_AREF(cfgV, 3));
    const int srcW       = NUM2INT(RARRAY_AREF(cfgV, 4));
    const int srcH       = NUM2INT(RARRAY_AREF(cfgV, 5));
    const int zoomX      = NUM2INT(RARRAY_AREF(cfgV, 6));
    const int zoomY      = NUM2INT(RARRAY_AREF(cfgV, 7));
    const int bridgeOn   = NUM2INT(RARRAY_AREF(cfgV, 8));
    const int zBias      = NUM2INT(RARRAY_AREF(cfgV, 9));
    const int reflZ      = NUM2INT(RARRAY_AREF(cfgV, 10));
    const int uwZ        = NUM2INT(RARRAY_AREF(cfgV, 11));
    const int pixOx      = NUM2INT(RARRAY_AREF(cfgV, 12));
    const int pixOy      = NUM2INT(RARRAY_AREF(cfgV, 13));
    const double xSub    = NUM2DBL(RARRAY_AREF(cfgV, 14));
    const double ySub    = NUM2DBL(RARRAY_AREF(cfgV, 15));
    const int screenW    = NUM2INT(RARRAY_AREF(cfgV, 16));
    const int screenH    = NUM2INT(RARRAY_AREF(cfgV, 17));
    const int margin     = (RARRAY_LEN(cfgV) >= 19) ? std::max(0, std::min(4, NUM2INT(RARRAY_AREF(cfgV, 18)))) : 0;

    if (tilesH <= 0 || tilesV <= 0 || tilesH > 64 || tilesV > 64 || dispW <= 0 || dispH <= 0)
        return Qfalse;

    uint8_t tflags[256];
    memset(tflags, 0, sizeof(tflags));
    if (RB_TYPE_P(terrainFlagsH, T_HASH)) {
        BtmFlagCtx fc{tflags};
        rb_hash_foreach(terrainFlagsH, btmCollectFlag, reinterpret_cast<VALUE>(&fc));
    }

    const long nmap = RARRAY_LEN(mapsV);
    std::vector<BtmMapDraw> draws;
    draws.reserve((size_t)nmap);

    for (long mi = 0; mi < nmap; ++mi) {
        VALUE map = RARRAY_AREF(mapsV, mi);
        if (NIL_P(map))
            continue;
        VALUE dataV = rb_funcallv(map, id_data, 0, 0);
        if (NIL_P(dataV))
            continue;
        Table *dataT = getPrivateDataNoRaise<Table>(dataV);
        if (!dataT)
            continue;

        const double rawDx = NUM2DBL(rb_funcallv(map, id_display_x, 0, 0));
        const double rawDy = NUM2DBL(rb_funcallv(map, id_display_y, 0, 0));
        int mapDispX = (int)llround(rawDx / xSub);
        if (zoomX != 1)
            mapDispX = ((mapDispX + (screenW / 2)) * zoomX) - (screenW / 2);
        int mapDispY = (int)llround(rawDy / ySub);
        if (zoomY != 1)
            mapDispY = ((mapDispY + (screenH / 2)) * zoomY) - (screenH / 2);

        const int mapDispXTile = btmFloorDiv(mapDispX, dispW);
        const int mapDispYTile = btmFloorDiv(mapDispY, dispH);
        const int mapW = NUM2INT(rb_funcallv(map, id_width, 0, 0));
        const int mapH = NUM2INT(rb_funcallv(map, id_height, 0, 0));

        int startX = std::max(-mapDispXTile, -margin);
        int startY = std::max(-mapDispYTile, -margin);
        int endX = std::min(tilesH - 1 + margin, mapW - mapDispXTile - 1);
        int endY = std::min(tilesV - 1 + margin, mapH - mapDispYTile - 1);
        if (startX > endX || startY > endY || endX < -margin || endY < -margin)
            continue;

        BtmMapDraw md;
        md.data = dataT;
        VALUE prioV = rb_funcallv(map, id_btm_priorities, 0, 0);
        md.priorities = NIL_P(prioV) ? 0 : getPrivateDataNoRaise<Table>(prioV);
        VALUE ttagV = rb_funcallv(map, id_btm_terrain_tags, 0, 0);
        md.terrainTags = NIL_P(ttagV) ? 0 : getPrivateDataNoRaise<Table>(ttagV);
        md.startX = startX; md.endX = endX;
        md.startY = startY; md.endY = endY;
        md.dispXTile = mapDispXTile;
        md.dispYTile = mapDispYTile;

        VALUE tsName = rb_funcallv(map, id_btm_tileset_name, 0, 0);
        md.tileset = (!NIL_P(tsName) && RB_TYPE_P(tsBmps, T_HASH))
            ? btmBitmapFromVal(rb_hash_aref(tsBmps, tsName)) : 0;
        md.tsWrap = (!NIL_P(tsName) && RB_TYPE_P(tsWraps, T_HASH))
            ? RTEST(rb_hash_aref(tsWraps, tsName)) : false;

        if (!NIL_P(tsName) && RB_TYPE_P(packedRowsH, T_HASH)) {
            VALUE pr = rb_hash_aref(packedRowsH, tsName);
            if (RB_TYPE_P(pr, T_ARRAY)) {
                const long n = RARRAY_LEN(pr);
                md.packedRows.resize((size_t)n, -1);
                for (long k = 0; k < n; ++k) {
                    VALUE v = RARRAY_AREF(pr, k);
                    md.packedRows[(size_t)k] = FIXNUM_P(v) ? FIX2INT(v) : -1;
                }
            }
        }

        for (int a = 0; a < 7; ++a) {
            md.at[a] = {0, false, 0};
        }
        VALUE atNames = rb_funcallv(map, id_btm_autotile_names, 0, 0);
        if (RB_TYPE_P(atNames, T_ARRAY) && RB_TYPE_P(atBmps, T_HASH)) {
            const long nat = std::min<long>(7, RARRAY_LEN(atNames));
            for (long a = 0; a < nat; ++a) {
                VALUE fn = RARRAY_AREF(atNames, a);
                if (NIL_P(fn) || (RB_TYPE_P(fn, T_STRING) && RSTRING_LEN(fn) == 0))
                    continue;
                Bitmap *ab = btmBitmapFromVal(rb_hash_aref(atBmps, fn));
                if (!ab)
                    continue;
                md.at[a].bmp = ab;
                md.at[a].wrap = RB_TYPE_P(atWraps, T_HASH) && RTEST(rb_hash_aref(atWraps, fn));
                VALUE fv = RB_TYPE_P(atFrames, T_HASH) ? rb_hash_aref(atFrames, fn) : Qnil;
                md.at[a].frame = FIXNUM_P(fv) ? FIX2INT(fv) : 0;
            }
        }

        if (RB_TYPE_P(extraAutoH, T_HASH) && RB_TYPE_P(atBmps, T_HASH)) {
            VALUE mapIdV = rb_funcallv(map, id_btm_map_id, 0, 0);
            VALUE ex = rb_hash_aref(extraAutoH, mapIdV);
            if (RB_TYPE_P(ex, T_HASH)) {
                BtmHashExtraCtx ctx{atBmps, atWraps, atFrames, &md.extraOverrides};
                rb_hash_foreach(ex, btmCollectExtraOverride, reinterpret_cast<VALUE>(&ctx));
            } else if (RB_TYPE_P(ex, T_ARRAY) && RARRAY_LEN(ex) >= 2) {
                VALUE largeArr = RARRAY_AREF(ex, 0);
                VALUE singleArr = RARRAY_AREF(ex, 1);
                if (RB_TYPE_P(largeArr, T_ARRAY)) {
                    for (long k = 0; k < RARRAY_LEN(largeArr); ++k) {
                        VALUE fn = RARRAY_AREF(largeArr, k);
                        Bitmap *ab = NIL_P(fn) ? 0 : btmBitmapFromVal(rb_hash_aref(atBmps, fn));
                        bool wr = !NIL_P(fn) && RB_TYPE_P(atWraps, T_HASH) && RTEST(rb_hash_aref(atWraps, fn));
                        VALUE fv = (!NIL_P(fn) && RB_TYPE_P(atFrames, T_HASH)) ? rb_hash_aref(atFrames, fn) : Qnil;
                        md.extraLarge.push_back({ab, wr, FIXNUM_P(fv) ? FIX2INT(fv) : 0});
                    }
                }
                if (RB_TYPE_P(singleArr, T_ARRAY)) {
                    for (long k = 0; k < RARRAY_LEN(singleArr); ++k) {
                        VALUE fn = RARRAY_AREF(singleArr, k);
                        Bitmap *ab = NIL_P(fn) ? 0 : btmBitmapFromVal(rb_hash_aref(atBmps, fn));
                        bool wr = !NIL_P(fn) && RB_TYPE_P(atWraps, T_HASH) && RTEST(rb_hash_aref(atWraps, fn));
                        VALUE fv = (!NIL_P(fn) && RB_TYPE_P(atFrames, T_HASH)) ? rb_hash_aref(atFrames, fn) : Qnil;
                        md.extraSingle.push_back({ab, wr, FIXNUM_P(fv) ? FIX2INT(fv) : 0});
                    }
                }
            }
        }

        draws.push_back(std::move(md));
    }

    /* Pure C++ batch emission under GFX_LOCK (zero Ruby calls inside lock). */
    GFX_LOCK;
    bt->setTranslation(-pixOx, -pixOy);
    bt->beginFrame();

    const int tilesetStart = 384;
    for (const auto &md : draws) {
        const Table &data = *md.data;
        const int zsize = data.zSize();
        const int dataX = data.xSize();
        const int dataY = data.ySize();
        const int prioN = md.priorities ? md.priorities->xSize() : 0;
        const int ttagN = md.terrainTags ? md.terrainTags->xSize() : 0;
        const int largeCount = (int)md.extraLarge.size();
        const int singleCount = (int)md.extraSingle.size();
        const int singleStart = tilesetStart + largeCount * 48;
        const int trueTsStart = singleStart + singleCount;

        for (int i = md.startX; i <= md.endX; ++i) {
            const int tx = i + md.dispXTile;
            if (tx < 0 || tx >= dataX)
                continue;
            const float dx = (float)(i * dispW);
            for (int j = md.startY; j <= md.endY; ++j) {
                const int ty = j + md.dispYTile;
                if (ty < 0 || ty >= dataY)
                    continue;
                const float dy = (float)(j * dispH);
                for (int layer = 0; layer < zsize; ++layer) {
                    const int tileId = data.at(tx, ty, layer);
                    if (tileId < 48)
                        continue;

                    Bitmap *bmp = 0;
                    int sx = 0, sy = 0;
                    bool matchedExtra = false;

                    if (!md.extraOverrides.empty()) {
                        for (const auto &ov : md.extraOverrides) {
                            if (ov.tileId == tileId) {
                                bmp = ov.bmp;
                                BtmExtraSlot tmp{ov.bmp, ov.wrap, ov.frame};
                                btmResolveAutotileSrc(tmp, tileId, srcW, srcH, sx, sy);
                                matchedExtra = true;
                                break;
                            }
                        }
                    }

                    if (!matchedExtra) {
                        if (tileId < trueTsStart) {
                            const BtmExtraSlot *slot = 0;
                            if (tileId < tilesetStart) {
                                int aidx = (tileId / 48) - 1;
                                if (aidx >= 0 && aidx < 7)
                                    slot = &md.at[aidx];
                            } else if (tileId < singleStart) {
                                int lidx = (tileId - tilesetStart) / 48;
                                if (lidx >= 0 && lidx < largeCount)
                                    slot = &md.extraLarge[(size_t)lidx];
                            } else {
                                int sidx = tileId - singleStart;
                                if (sidx >= 0 && sidx < singleCount)
                                    slot = &md.extraSingle[(size_t)sidx];
                            }
                            if (!slot || !slot->bmp)
                                continue;
                            bmp = slot->bmp;
                            btmResolveAutotileSrc(*slot, tileId, srcW, srcH, sx, sy);
                        } else {
                            if (!md.tileset)
                                continue;
                            bmp = md.tileset;
                            const int tsOff = tileId - tilesetStart;
                            const int colIdx = tsOff & 7;
                            int rowIdx = tsOff >> 3;
                            if (!md.packedRows.empty()) {
                                if (rowIdx < 0 || rowIdx >= (int)md.packedRows.size())
                                    continue;
                                rowIdx = md.packedRows[(size_t)rowIdx];
                                if (rowIdx < 0)
                                    continue;
                                /* PACKED_ROWS (launcher/essentials_natives.rb): 128 rows, then the next column */
                                sx = (colIdx + (rowIdx >> 7) * 8) * srcW;
                                sy = (rowIdx & 127) * srcH;
                            } else {
                                sx = colIdx * srcW;
                                sy = rowIdx * srcH;
                                if (md.tsWrap) {
                                    const int bh = bmp->height();
                                    if (bh > 0) {
                                        const int col = (tsOff * srcH) / (8 * bh);
                                        sx += col * 8 * srcW;
                                        sy -= col * bh;
                                    }
                                }
                            }
                        }
                    }

                    if (!bmp)
                        continue;

                    const int prio = (md.priorities && tileId < prioN) ? md.priorities->at(tileId) : 0;
                    const int ttag = (md.terrainTags && tileId < ttagN) ? md.terrainTags->at(tileId) : 0;
                    const uint8_t tf = (ttag >= 0 && ttag < 256) ? tflags[ttag] : 0;

                    int z;
                    bool zScrolls = false;
                    if (uwZ != 0 && (tf & 2))
                        z = uwZ;
                    else if (reflZ != 0 && (tf & 1))
                        z = reflZ;
                    else if (bridgeOn && (tf & 4))
                        z = 0;
                    else if (prio == 0)
                        z = 0;
                    else {
                        z = (j * dispH) + (prio * srcH) + srcH + zBias;
                        zScrolls = true;
                    }

                    bt->addTile(bmp, (float)sx, (float)sy, (float)srcW, (float)srcH,
                                dx, dy, (float)dispW, (float)dispH, z, zScrolls);
                }
            }
        }
    }

    bt->endFrame();
    GFX_UNLOCK;
    return Qtrue;
}

/* ============================================================================
 * HardRPGCustomSpritesIndex: compact C++ index for Infinite Fusion's 226k-line
 * Data/sprites/CUSTOM_SPRITES file. Keeps ~1.8 MB in C++ vectors instead of
 * ~600k live Ruby Symbols/Arrays/Strings (~40 MB permanent Ruby heap).
 * ============================================================================ */
struct CustomSpritesIndex {
    struct Entry {
        uint32_t key;    /* (body << 16) | head */
        uint32_t offset; /* start in pool */
        uint16_t count;  /* number of NUL-terminated alt strings */
    };
    std::vector<Entry> entries;
    std::vector<char> pool;
};

static void csiFree(void *ptr) {
    delete static_cast<CustomSpritesIndex *>(ptr);
}

static const rb_data_type_t CustomSpritesIndexType = {
    "HardRPGCustomSpritesIndex",
    { 0, csiFree, 0, },
    0, 0, RUBY_TYPED_FREE_IMMEDIATELY
};

static bool csiParseKey(VALUE symOrStr, uint32_t &outKey) {
    const char *s = 0;
    long len = 0;
    if (SYMBOL_P(symOrStr)) {
        VALUE str = rb_sym2str(symOrStr);
        s = RSTRING_PTR(str);
        len = RSTRING_LEN(str);
    } else if (RB_TYPE_P(symOrStr, T_STRING)) {
        s = RSTRING_PTR(symOrStr);
        len = RSTRING_LEN(symOrStr);
    } else {
        return false;
    }
    if (len < 4 || s[0] != 'B')
        return false;
    long i = 1;
    uint32_t body = 0;
    bool hasBody = false;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
        body = body * 10u + (uint32_t)(s[i] - '0');
        hasBody = true;
        ++i;
    }
    if (!hasBody || i >= len || s[i] != 'H' || body > 0xFFFFu)
        return false;
    ++i;
    uint32_t head = 0;
    bool hasHead = false;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
        head = head * 10u + (uint32_t)(s[i] - '0');
        hasHead = true;
        ++i;
    }
    if (!hasHead || i != len || head > 0xFFFFu)
        return false;
    outKey = (body << 16) | head;
    return true;
}

static const CustomSpritesIndex::Entry *csiFind(const CustomSpritesIndex *idx, uint32_t key) {
    const auto &v = idx->entries;
    size_t lo = 0, hi = v.size();
    while (lo < hi) {
        size_t mid = lo + ((hi - lo) >> 1);
        if (v[mid].key < key) lo = mid + 1;
        else hi = mid;
    }
    if (lo < v.size() && v[lo].key == key)
        return &v[lo];
    return 0;
}

static VALUE csiLoad(VALUE klass, VALUE pathV) {
    Check_Type(pathV, T_STRING);
    const char *path = StringValueCStr(pathV);
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return Qnil;

    /* Read the entire index file in one sequential pass rather than 226k fgets calls. */
    std::vector<char> fileBuf;
    if (fseek(fp, 0, SEEK_END) == 0) {
        long sz = ftell(fp);
        if (sz > 0 && sz <= 32 * 1024 * 1024 && fseek(fp, 0, SEEK_SET) == 0) {
            fileBuf.resize((size_t)sz);
            size_t got = fread(fileBuf.data(), 1, (size_t)sz, fp);
            fileBuf.resize(got);
        }
    }
    if (fileBuf.empty()) {
        fseek(fp, 0, SEEK_SET);
        char chunk[65536];
        size_t nread;
        while ((nread = fread(chunk, 1, sizeof(chunk), fp)) > 0)
            fileBuf.insert(fileBuf.end(), chunk, chunk + nread);
    }
    fclose(fp);

    /* Flat 12-byte rows + flat char pool avoid ~240k std::string allocations and
     * multi-megabyte std::stable_sort merge copies on the Vita's 444 MHz CPU. */
    struct RawRow {
        uint32_t key;
        uint32_t off;
        uint16_t len;
    };
    std::vector<RawRow> rows;
    rows.reserve(fileBuf.size() / 11 + 64);
    std::vector<char> tmpPool;
    tmpPool.reserve(fileBuf.size() / 8 + 64);

    uint32_t maxHead = 0, maxBody = 0;
    const char *cur = fileBuf.data();
    const char *const bufEnd = cur + fileBuf.size();
    while (cur < bufEnd) {
        const char *nl = static_cast<const char *>(memchr(cur, '\n', (size_t)(bufEnd - cur)));
        const char *lineEnd = nl ? nl : bufEnd;
        const char *p = cur;
        cur = nl ? nl + 1 : bufEnd;
        while (p < lineEnd && (*p == ' ' || *p == '\t')) ++p;
        while (lineEnd > p && (lineEnd[-1] == '\r' || lineEnd[-1] == '\n' ||
                               lineEnd[-1] == ' ' || lineEnd[-1] == '\t'))
            --lineEnd;
        size_t len = (size_t)(lineEnd - p);
        if (len < 7 || memcmp(p + len - 4, ".png", 4) != 0)
            continue;
        size_t end = len - 4;
        size_t i = 0;
        uint32_t head = 0;
        bool hasHead = false;
        while (i < end && p[i] >= '0' && p[i] <= '9') {
            head = head * 10u + (uint32_t)(p[i] - '0');
            hasHead = true;
            ++i;
        }
        if (!hasHead || i >= end || p[i] != '.' || head > 0xFFFFu)
            continue;
        ++i;
        uint32_t body = 0;
        bool hasBody = false;
        while (i < end && p[i] >= '0' && p[i] <= '9') {
            body = body * 10u + (uint32_t)(p[i] - '0');
            hasBody = true;
            ++i;
        }
        if (!hasBody || body > 0xFFFFu)
            continue;
        bool okLetters = true;
        for (size_t j = i; j < end; ++j) {
            char c = p[j];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
                okLetters = false;
                break;
            }
        }
        if (!okLetters)
            continue;
        uint32_t key = (body << 16) | head;
        if (head > maxHead) maxHead = head;
        if (body > maxBody) maxBody = body;
        size_t alLen = end - i;
        uint32_t off = (uint32_t)tmpPool.size();
        if (alLen > 0)
            tmpPool.insert(tmpPool.end(), p + i, p + end);
        rows.push_back({key, off, (uint16_t)(alLen > 0xFFFFu ? 0xFFFFu : alLen)});
    }
    std::vector<char>().swap(fileBuf);

    /* Linear 2-pass LSD counting sort when IDs fit in small buckets (all Pokemon games);
     * preserves input order of alt letters per key, identical to std::stable_sort. */
    const size_t n = rows.size();
    if (n > 1 && maxHead < 4096u && maxBody < 4096u) {
        std::vector<RawRow> scratch(n);
        std::vector<uint32_t> counts(std::max(maxHead, maxBody) + 2u, 0u);
        /* Pass 1: stable sort by low 16 bits (head) */
        for (size_t i = 0; i < n; ++i) ++counts[(rows[i].key & 0xFFFFu) + 1u];
        for (uint32_t b = 1; b <= maxHead + 1u; ++b) counts[b] += counts[b - 1u];
        for (size_t i = 0; i < n; ++i) scratch[counts[rows[i].key & 0xFFFFu]++] = rows[i];
        /* Pass 2: stable sort by high 16 bits (body) */
        std::fill(counts.begin(), counts.begin() + (size_t)(maxBody + 2u), 0u);
        for (size_t i = 0; i < n; ++i) ++counts[(scratch[i].key >> 16) + 1u];
        for (uint32_t b = 1; b <= maxBody + 1u; ++b) counts[b] += counts[b - 1u];
        for (size_t i = 0; i < n; ++i) rows[counts[scratch[i].key >> 16]++] = scratch[i];
    } else if (n > 1) {
        std::stable_sort(rows.begin(), rows.end(),
                         [](const RawRow &a, const RawRow &b) { return a.key < b.key; });
    }

    CustomSpritesIndex *idx = new CustomSpritesIndex();
    idx->entries.reserve(n / 2 + 16);
    idx->pool.reserve(tmpPool.size() + n + 16);
    for (size_t i = 0; i < n;) {
        uint32_t key = rows[i].key;
        uint32_t off = (uint32_t)idx->pool.size();
        uint16_t cnt = 0;
        while (i < n && rows[i].key == key) {
            if (rows[i].len > 0)
                idx->pool.insert(idx->pool.end(),
                                 tmpPool.data() + rows[i].off,
                                 tmpPool.data() + rows[i].off + rows[i].len);
            idx->pool.push_back('\0');
            if (cnt < 0xFFFFu) ++cnt;
            ++i;
        }
        idx->entries.push_back({key, off, cnt});
    }
    return TypedData_Wrap_Struct(klass, &CustomSpritesIndexType, idx);
}

static VALUE csiAref(VALUE self, VALUE keyV) {
    CustomSpritesIndex *idx = 0;
    TypedData_Get_Struct(self, CustomSpritesIndex, &CustomSpritesIndexType, idx);
    uint32_t key = 0;
    if (!idx || !csiParseKey(keyV, key))
        return Qnil;
    const CustomSpritesIndex::Entry *e = csiFind(idx, key);
    if (!e)
        return Qnil;
    VALUE ary = rb_ary_new_capa(e->count);
    const char *p = idx->pool.data() + e->offset;
    for (uint16_t i = 0; i < e->count; ++i) {
        size_t slen = strlen(p);
        rb_ary_push(ary, rb_utf8_str_new(p, (long)slen));
        p += slen + 1;
    }
    return ary;
}

static VALUE csiInclude(VALUE self, VALUE keyV) {
    CustomSpritesIndex *idx = 0;
    TypedData_Get_Struct(self, CustomSpritesIndex, &CustomSpritesIndexType, idx);
    uint32_t key = 0;
    if (!idx || !csiParseKey(keyV, key))
        return Qfalse;
    return csiFind(idx, key) ? Qtrue : Qfalse;
}

static VALUE csiSize(VALUE self) {
    CustomSpritesIndex *idx = 0;
    TypedData_Get_Struct(self, CustomSpritesIndex, &CustomSpritesIndexType, idx);
    return LONG2NUM(idx ? (long)idx->entries.size() : 0);
}

static VALUE csiEmpty(VALUE self) {
    CustomSpritesIndex *idx = 0;
    TypedData_Get_Struct(self, CustomSpritesIndex, &CustomSpritesIndexType, idx);
    return (!idx || idx->entries.empty()) ? Qtrue : Qfalse;
}

static VALUE csiKeyAt(VALUE self, VALUE posV) {
    CustomSpritesIndex *idx = 0;
    TypedData_Get_Struct(self, CustomSpritesIndex, &CustomSpritesIndexType, idx);
    long pos = NUM2LONG(posV);
    if (!idx || pos < 0 || (size_t)pos >= idx->entries.size())
        return Qnil;
    uint32_t k = idx->entries[(size_t)pos].key;
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "B%uH%u", (unsigned)(k >> 16), (unsigned)(k & 0xFFFFu));
    return ID2SYM(rb_intern2(buf, n));
}

/* HardRPGCustomSpritesIndex.load_base(path): fast C++ parser for Data/sprites/BASE_SPRITES
 * (9.7k lines matching /^(\d+)([a-zA-Z]*)\.png$/), returning { dex_num => ["", "a", ...] }. */
static VALUE csiLoadBase(VALUE /*klass*/, VALUE pathV) {
    const char *path = StringValueCStr(pathV);
    FILE *f = fopen(path, "rb");
    if (!f)
        return Qnil;
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::string raw;
    if (fsize > 0 && fsize < 32 * 1024 * 1024) {
        raw.resize((size_t)fsize);
        size_t got = fread(&raw[0], 1, (size_t)fsize, f);
        raw.resize(got);
    } else {
        char buf[16384];
        size_t got;
        while ((got = fread(buf, 1, sizeof(buf), f)) > 0)
            raw.append(buf, got);
    }
    fclose(f);

    VALUE out = rb_hash_new();
    VALUE emptyStr = rb_utf8_str_new("", 0);
    const char *cur = raw.data();
    const char *end = cur + raw.size();
    while (cur < end) {
        const char *nl = (const char *)memchr(cur, '\n', (size_t)(end - cur));
        const char *lineEnd = nl ? nl : end;
        const char *s = cur;
        cur = nl ? (nl + 1) : end;
        while (s < lineEnd && (unsigned char)*s <= ' ') ++s;
        while (lineEnd > s && (unsigned char)lineEnd[-1] <= ' ') --lineEnd;
        size_t len = (size_t)(lineEnd - s);
        if (len < 5 || memcmp(lineEnd - 4, ".png", 4) != 0)
            continue;
        const char *stemEnd = lineEnd - 4;
        const char *p = s;
        if (p >= stemEnd || *p < '0' || *p > '9')
            continue;
        long dex = 0;
        while (p < stemEnd && *p >= '0' && *p <= '9') {
            dex = dex * 10 + (*p - '0');
            ++p;
        }
        const char *letters = p;
        bool ok = true;
        while (p < stemEnd) {
            char c = *p;
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
                ok = false;
                break;
            }
            ++p;
        }
        if (!ok)
            continue;
        VALUE k = LONG2NUM(dex);
        VALUE ary = rb_hash_aref(out, k);
        if (NIL_P(ary)) {
            ary = rb_ary_new_capa(4);
            rb_hash_aset(out, k, ary);
        }
        if (letters == stemEnd)
            rb_ary_push(ary, rb_str_dup(emptyStr));
        else
            rb_ary_push(ary, rb_utf8_str_new(letters, (long)(stemEnd - letters)));
    }
    return out;
}

/* HardRPGCustomSpritesIndex.species_list(path, nb): what getCustomSpeciesList of Infinite Fusion 6.x
 * makes of its sprite list, one "head.body[letters].png" a line: body * nb + head for each line, in
 * order, repeats included, without 0 and those over nb * nb + nb. The numbers are read as by
 * line.split(".")[0].to_i and [1].to_i (0 for a name such as "desktop.ini"); nil for a line where
 * to_i has more to it (signs, spaces, "_" after a digit, very long). */
static VALUE csiSpeciesList(VALUE, VALUE pathV, VALUE nbV) {
    Check_Type(pathV, T_STRING);
    const char *path = StringValueCStr(pathV);
    const long nb = NUM2LONG(nbV);
    if (nb <= 0 || nb > 30000)
        return Qnil;
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return Qnil;
    std::vector<int32_t> ids;
    char line[256];
    bool ok = true;
    while (ok && fgets(line, sizeof(line), fp)) {
        ok = strlen(line) < sizeof(line) - 1;
        const char *p = line;
        long long part[2] = {0, 0};
        for (int k = 0; k < 2 && ok; ++k) {
            if ((*p && strchr("+-_ \t\v\f", *p)) || (*p == '\r' && p[1] && p[1] != '\n'))
                ok = false;
            const char *start = p;
            while (*p >= '0' && *p <= '9' && p - start < 10)
                part[k] = part[k] * 10 + (*p++ - '0');
            if (p - start >= 10 || (p > start && *p == '_'))
                ok = false;
            p = strchr(p, '.');
            if (!p)
                break;
            ++p;
        }
        const long long id = part[1] * nb + part[0];
        if (ok && id > 0 && id <= (long long)nb * nb + nb)
            ids.push_back((int32_t)id);
    }
    if (ferror(fp))
        ok = false;
    fclose(fp);
    if (!ok)
        return Qnil;
    VALUE ary = rb_ary_new_capa((long)ids.size());
    for (size_t i = 0; i < ids.size(); ++i)
        rb_ary_push(ary, INT2NUM(ids[i]));
    return ary;
}

static void batchedTilemapInit() {
    id_btm_map_id = rb_intern("map_id");
    id_btm_tileset_name = rb_intern("tileset_name");
    id_btm_autotile_names = rb_intern("autotile_names");
    id_btm_priorities = rb_intern("priorities");
    id_btm_terrain_tags = rb_intern("terrain_tags");
    VALUE c = rb_define_class("HardRPGBatchedTilemap", rb_cObject);
    rb_define_alloc_func(c, btmAlloc);
    rb_define_method(c, "initialize", RUBY_METHOD_FUNC(btmInitialize), -1);
    rb_define_method(c, "dispose", RUBY_METHOD_FUNC(btmDispose), 0);
    rb_define_method(c, "disposed?", RUBY_METHOD_FUNC(btmDisposed), 0);
    rb_define_method(c, "visible=", RUBY_METHOD_FUNC(btmVisibleSet), 1);
    rb_define_method(c, "set_tone", RUBY_METHOD_FUNC(btmSetTone), 4);
    rb_define_method(c, "set_color", RUBY_METHOD_FUNC(btmSetColor), 4);
    rb_define_method(c, "set_translation", RUBY_METHOD_FUNC(btmSetTranslation), 2);
    rb_define_method(c, "set_scroll_offset", RUBY_METHOD_FUNC(btmSetScrollOffset), 3);
    rb_define_method(c, "render_maps", RUBY_METHOD_FUNC(btmRenderMaps), -1);

    VALUE csi = rb_define_class("HardRPGCustomSpritesIndex", rb_cObject);
    rb_define_singleton_method(csi, "load", RUBY_METHOD_FUNC(csiLoad), 1);
    rb_define_method(csi, "[]", RUBY_METHOD_FUNC(csiAref), 1);
    rb_define_method(csi, "include?", RUBY_METHOD_FUNC(csiInclude), 1);
    rb_define_method(csi, "key?", RUBY_METHOD_FUNC(csiInclude), 1);
    rb_define_method(csi, "has_key?", RUBY_METHOD_FUNC(csiInclude), 1);
    rb_define_method(csi, "size", RUBY_METHOD_FUNC(csiSize), 0);
    rb_define_method(csi, "length", RUBY_METHOD_FUNC(csiSize), 0);
    rb_define_method(csi, "empty?", RUBY_METHOD_FUNC(csiEmpty), 0);
    rb_define_method(csi, "key_at", RUBY_METHOD_FUNC(csiKeyAt), 1);
    rb_define_singleton_method(csi, "species_list", RUBY_METHOD_FUNC(csiSpeciesList), 2);
    rb_define_singleton_method(csi, "load_base", RUBY_METHOD_FUNC(csiLoadBase), 1);
}

} // namespace

void essentialsNativesInit(int rgssVersion) {
    if (rgssVersion != 1)
        return;
#define I(v, s) v = rb_intern(s)
    I(iv_map_id, "@map_id"); I(iv_terrain_tags, "@terrain_tags"); I(iv_passages, "@passages");
    I(id_data, "data"); I(id_bridge, "bridge"); I(id_aref, "[]"); I(id_Bridge, "Bridge");
    I(id_Shadow, "Shadow"); I(id_TallGrass, "TallGrass"); I(id_StillWater, "StillWater");
    I(id_TILEHEIGHT, "TILEHEIGHT"); I(iv_tile_id, "@tile_id"); I(iv_always_on_top, "@always_on_top");
    I(iv_jump_count, "@jump_count"); I(iv_direction, "@direction"); I(iv_x, "@x"); I(iv_y, "@y");
    I(id_map, "map"); I(id_bush, "bush?"); I(id_deepBush, "deepBush?"); I(id_moving, "moving?");
    I(id_terrain_tag, "terrain_tag"); I(id_display_x, "display_x"); I(id_display_y, "display_y"); I(id_tilemap, "tilemap");
    I(id_real_x, "real_x"); I(id_real_y, "real_y"); I(id_width, "width"); I(id_height, "height");
    I(id_x, "x"); I(id_y, "y"); I(id_xeq_plain, "x="); I(iv_animations, "@animations");
    I(iv_loopAnimations, "@loopAnimations"); I(id_visible, "visible"); I(id_disposed, "disposed?"); I(id_dispose, "dispose");
    I(id_src_rect, "src_rect"); I(id_to_i, "to_i"); I(id_viewport, "viewport"); I(id_plus, "+");
    I(iv_map, "@map"); I(iv_event, "@event"); I(iv_rsprite, "@rsprite"); I(iv_sprite, "@sprite");
    I(iv_resizedX, "@resizedX"); I(iv_resizedY, "@resizedY"); I(iv_resizedOx, "@resizedOx");
    I(iv_resizedOy, "@resizedOy"); I(iv_resizedZoomX, "@resizedZoomX"); I(iv_resizedZoomY, "@resizedZoomY");
    I(id_xeq, "_xeq_SpriteResizer"); I(id_yeq, "_yeq_SpriteResizer"); I(id_oxeq, "_oxeq_SpriteResizer");
    I(id_oyeq, "_oyeq_SpriteResizer"); I(id_zoomxeq, "_zoomxeq_SpriteResizer");
    I(id_zoomyeq, "_zoomyeq_SpriteResizer");
    I(id_MAPVIEWMODE, "MAPVIEWMODE"); I(iv_character, "@character"); I(iv_character_name, "@character_name");
    I(iv_character_hue, "@character_hue"); I(iv_oldbushdepth, "@oldbushdepth");
    I(iv_charbitmapAnimated, "@charbitmapAnimated"); I(iv_charbitmap, "@charbitmap");
    I(iv_bushbitmap, "@bushbitmap"); I(iv_cw, "@cw"); I(iv_ch, "@ch"); I(iv_spriteoffset, "@spriteoffset");
    I(id_tile_id, "tile_id"); I(id_character_name, "character_name"); I(id_character_hue, "character_hue");
    I(id_bush_depth, "bush_depth"); I(id_sc_changed, "__hardrpg_sc_changed"); I(id_update, "update");
    I(id_bitmap, "bitmap"); I(id_bitmap_set, "bitmap="); I(id_visible_set, "visible=");
    I(id_transparent, "transparent"); I(id_pattern, "pattern"); I(id_direction, "direction");
    I(id_set, "set"); I(id_oy_set, "oy="); I(id_oy, "oy"); I(id_bob_height, "bob_height"); I(id_name, "name");
    I(id_tone, "tone"); I(id_pbDayNightTint, "pbDayNightTint"); I(id_x_set, "x="); I(id_y_set, "y=");
    I(id_z_set, "z="); I(id_screen_x, "screen_x"); I(id_screen_y, "screen_y"); I(id_screen_z, "screen_z");
    I(id_zoom_x_set, "zoom_x="); I(id_zoom_y_set, "zoom_y="); I(id_opacity_set, "opacity=");
    I(id_opacity, "opacity"); I(id_blend_type_set, "blend_type="); I(id_blend_type, "blend_type");
    I(id_animation_id, "animation_id");
    I(iv_viewport_hidden, "viewport"); I(id_instance_method, "instance_method"); I(id_owner, "owner");
    I(id_source_location, "source_location"); I(iv_keystate, "@keystate");
    I(iv_stateUpdated, "@stateUpdated"); I(id_updateKeyState, "updateKeyState"); I(id_gt, ">");
    I(iv_ct_visible, "@visible"); I(iv_ct_tone, "@tone"); I(iv_ct_color, "@color");
    I(iv_ct_viewport, "@viewport"); I(iv_ct_priorities, "@priorities"); I(iv_ct_diffsizes, "@diffsizes");
    I(iv_ct_tileset, "@tileset"); I(iv_ct_tileSrcWidth, "@tileSrcWidth"); I(iv_ct_tileSrcHeight, "@tileSrcHeight"); I(iv_ct_tile_id, "__hardrpg_tile_id"); I(iv_ct_tile_set, "__hardrpg_tile_set");
    I(id_getRegularTile, "getRegularTile"); I(id_getAutotile, "getAutotile"); I(id_tone_set, "tone=");
    I(id_color_set, "color="); I(id_neq, "!="); I(id_CustomTilemapSprite, "CustomTilemapSprite");
    I(iv_bob_height, "@bob_height"); I(iv_data_raw, "@data");
#undef I
    g_regularTone = rb_reg_new("RegularTone", 11, 0);
    rb_gc_register_mark_object(g_regularTone);
    for (int i = 0; i < kNatives; ++i) {
        g_orig[i] = Qnil;
        g_activeClass[i] = Qnil;
        rb_gc_register_address(&g_orig[i]);
        rb_gc_register_address(&g_activeClass[i]);
    }
    g_graphics = rb_path2class("Graphics");
    VALUE m = rb_define_module("HardRPGEssentialsNative");
    rb_define_singleton_method(m, "replace", RUBY_METHOD_FUNC(nevReplace), 3);
    rb_define_singleton_method(m, "restore", RUBY_METHOD_FUNC(nevRestore), 2);
    rb_define_singleton_method(m, "deactivate", RUBY_METHOD_FUNC(nevDeactivate), 1);
    rb_define_singleton_method(m, "hm7_off", RUBY_METHOD_FUNC(nevHm7Off), 1);
    rb_gc_register_address(&g_ssDataObj);
    rb_define_singleton_method(m, "stats", RUBY_METHOD_FUNC(nevStats), 0);
    rb_define_singleton_method(m, "variants", RUBY_METHOD_FUNC(nevVariants), 1);
    rb_define_singleton_method(m, "memory_rules", RUBY_METHOD_FUNC(nevMemoryRules), 0);
    rb_define_singleton_method(m, "pixel_block_bytes", RUBY_METHOD_FUNC(nevPixelBlockBytes), 0);
    rb_define_singleton_method(m, "file_head", RUBY_METHOD_FUNC(nevFileHead), 1);
    rb_define_singleton_method(m, "load_messages", RUBY_METHOD_FUNC(nevLoadMessages), 2);
    rb_define_singleton_method(m, "png_region", RUBY_METHOD_FUNC(nevPngRegion), 5);
    rb_define_singleton_method(m, "png_rows", RUBY_METHOD_FUNC(nevPngRows), 3);
    rb_define_singleton_method(m, "table_used_rows", RUBY_METHOD_FUNC(nevTableUsedRows), 2);
    rb_define_singleton_method(m, "reader", RUBY_METHOD_FUNC(nevReader), 2);
    rb_define_singleton_method(m, "readers", RUBY_METHOD_FUNC(nevReaders), 0);
    rb_define_singleton_method(m, "script_table", RUBY_METHOD_FUNC(nevScriptTable), 2);
    rb_define_singleton_method(m, "event_page_same?", RUBY_METHOD_FUNC(nevEventPageSame), 1);
    rb_define_singleton_method(m, "modern_sprite_skip", RUBY_METHOD_FUNC(nevModernSpriteSkip), 1);
    rb_define_singleton_method(m, "modern_event_update_skip", RUBY_METHOD_FUNC(nevModernEventUpdateSkip), 1);
    rb_define_singleton_method(m, "modern_event_update_skip_v21", RUBY_METHOD_FUNC(nevModernEventUpdateSkipV21), 1);
    rb_define_singleton_method(m, "update_events_v21", RUBY_METHOD_FUNC(nevUpdateEventsV21), 1);
    rb_define_singleton_method(m, "update_common_events", RUBY_METHOD_FUNC(nevUpdateCommonEvents), 1);
    rb_define_singleton_method(m, "update_pictures", RUBY_METHOD_FUNC(nevUpdatePictures), 3);
    rb_define_singleton_method(m, "update_picture_sprites", RUBY_METHOD_FUNC(nevUpdatePictureSprites), 1);
    ipInitIds();
    charInitIds();
    keysInitIds();
    eventInitIds();
    ipSetupInitIds();
    fastExtrasInitIds();
    v21FastInitIds();
    g_slot_ip_update_ins = findNative("Interpreter#update", "ins16");
    g_slot_ip_update_v16 = findNative("Interpreter#update", "v16");
    g_slot_ip_exec = findNative("Interpreter#execute_command", "v16");
    g_slot_ip_skip = findNative("Interpreter#command_skip", "v16");
    g_slot_ip_111 = findNative("Interpreter#command_111", "v16");
    g_slot_ip_411 = findNative("Interpreter#command_411", "v16");
    g_slot_ip_117 = findNative("Interpreter#command_117", "v16");
    g_slot_ip_123 = findNative("Interpreter#command_123", "v16");
    g_slot_ip_209 = findNative("Interpreter#command_209", "v16");
    g_slot_ip_end = findNative("Interpreter#command_end", "ins16");
    g_slot_ip_init = findNative("Interpreter#initialize", "ins16");
    g_slot_ip_clear = findNative("Interpreter#clear", "ins16");
    g_slot_ip_setup = findNative("Interpreter#setup", "ins16");
    g_slot_ip_running = findNative("Interpreter#running?", "v16");
    g_slot_ip_getchar = findNative("Interpreter#get_character", "ins16");
    g_slot_sw_aref = findNative("Game_Switches#[]", "v16");
    g_slot_sw_aset = findNative("Game_Switches#[]=", "v16");
    g_slot_var_aref_ins = findNative("Game_Variables#[]", "ins16");
    g_slot_ss_aref = findNative("Game_SelfSwitches#[]", "v16");
    g_slot_ss_aset = findNative("Game_SelfSwitches#[]=", "v16");
    g_slot_pbGet = findNative("Object#pbGet", "v16");
    g_slot_moving = findNative("Game_Character#moving?", "v16");
    g_slot_jumping = findNative("Game_Character#jumping?", "v16");
    g_slot_lock = findNative("Game_Character#lock?", "v16");
    g_slot_check_auto = findNative("Game_Event#check_event_trigger_auto", "v16");
    g_slot_ev_update = findNative("Game_Event#update", "v16");
    g_slot_ev_refresh_ins = findNative("Game_Event#refresh", "ins16");
    g_slot_ev_refresh_part = findNative("Game_Event#refresh", "particle16");
    g_slot_ev_refresh_hm7 = findNative("Game_Event#refresh", "hm7");
    g_slot_ev_check_cmds = findNative("Game_Event#check_commands", "ins16");
    g_slot_map_refresh = findNative("Game_Map#refresh", "v16");
    g_slot_map_in_range_c = findNative("Game_Map#in_range?", "classic");
    g_slot_map_in_range_u = findNative("Game_Map#in_range?", "uranium");
    g_slot_ss_in_range_c = findNative("Spriteset_Map#in_range?", "classic");
    g_slot_ss_in_range_u = findNative("Spriteset_Map#in_range?", "uranium");
    g_slot_reflected_c = findNative("ReflectedSprite#update", "classic");
    g_slot_reflected_u = findNative("ReflectedSprite#update", "uranium");
    g_slot_char_upd_ins = findNative("Game_Character#update", "ins16");
    g_slot_char_upd_walk = findNative("Game_Character#update", "walk16");
    g_slot_char_upd_hm7 = findNative("Game_Character#update", "hm7");
    g_slot_char_upd_u = findNative("Game_Character#update", "uranium");
    g_slot_char_upd_stop = findNative("Game_Character#update_stop", "v16");
    g_slot_char_mtc = findNative("Game_Character#move_type_custom", "v16");
    g_slot_char_fmr = findNative("Game_Character#force_move_route", "v16");
    g_slot_char_turn = findNative("Game_Character#turnGeneric", "v16");
    g_slot_char_sx = findNative("Game_Character#screen_x", "v16");
    g_slot_char_sy = findNative("Game_Character#screen_y", "v16");
    g_slot_char_sy_hm7 = findNative("Game_Character#screen_y", "hm7");
    g_slot_char_sz = findNative("Game_Character#screen_z", "v16");
    g_slot_char_map = findNative("Game_Character#map", "default");
    g_slot_bush_c = findNative("Game_Character#bush_depth", "classic");
    g_slot_bush_u = findNative("Game_Character#bush_depth", "uranium");
    g_slot_bush_map = findNative("Game_Map#bush?", "classic");
    g_slot_bush_map_u = findNative("Game_Map#bush?", "uranium");
    g_slot_deepbush_u = findNative("Game_Map#deepBush?", "uranium");
    g_slot_map_data = findNative("Game_Map#data", "default");
    g_slot_tilemap = findNative("PokemonSystem#tilemap", "default");
    g_slot_rpg_upd = findNative("RPG::Sprite#update", "v16");
    g_slot_sa_clear = findNative("SpriteAnimation.self#clear", "v16");
    g_slot_rpg_x = findNative("RPG::Sprite#x=", "default");
    g_slot_rpg_y = findNative("RPG::Sprite#y=", "default");
    g_slot_sp_x = findNative("Sprite#x=", "resizer");
    g_slot_sp_y = findNative("Sprite#y=", "resizer");
    g_slot_sp_oy_u = findNative("Sprite#oy=", "uranium");
    g_slot_sp_zx = findNative("Sprite#zoom_x=", "resizer");
    g_slot_sp_zy = findNative("Sprite#zoom_y=", "resizer");
    g_slot_sc_ins = findNative("Sprite_Character#update", "ins16");
    g_slot_sc_persp = findNative("Sprite_Character#update", "persp16");
    g_slot_sc_shadow = findNative("Sprite_Character#update", "shadow16");
    g_slot_sc_foot = findNative("Sprite_Character#update", "foot16");
    g_slot_sc_u = findNative("Sprite_Character#update", "uranium");
    g_slot_sc_persp_u = findNative("Sprite_Character#update", "perspU");
    g_slot_sc_foot_u = findNative("Sprite_Character#update", "footU");
    g_slot_sm_base = findNative("Spriteset_Map#update", "ins16");
    g_slot_sm_anim = findNative("Spriteset_Map#update", "anim16");
    g_slot_sm_foot = findNative("Spriteset_Map#update", "foot16");
    g_slot_sm_hm7 = findNative("Spriteset_Map#update", "hm7");
    g_slot_get_meta = findNative("Object#pbGetMetadata", "default");
    g_slot_load_meta = findNative("Object#pbLoadMetadata", "default");
    g_slot_get_tone_ins = findNative("PBDayNight.self#getTone", "ins16");
    g_slot_tint_ins = findNative("Object#pbDayNightTint", "ins16");
    g_slot_tint_u = findNative("Object#pbDayNightTint", "uranium");
    g_slot_ce_update = findNative("Game_CommonEvent#update", "v16");
    iv_br_str = rb_intern("@__str");
    iv_br_pos = rb_intern("@__pos");
    VALUE br = rb_define_class("HardRPGByteReader", rb_cObject);
    rb_define_method(br, "initialize", RUBY_METHOD_FUNC(brInit), 2);
    rb_define_method(br, "getbyte", RUBY_METHOD_FUNC(brGetbyte), 0);
    rb_define_method(br, "read", RUBY_METHOD_FUNC(brRead), -1);
    rb_define_method(br, "pos", RUBY_METHOD_FUNC(brPos), 0);
    batchedTilemapInit();
}
