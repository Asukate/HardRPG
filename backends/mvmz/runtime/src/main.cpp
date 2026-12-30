// main.cpp - host spike runner.
//
// Boots the game scripts on QuickJS with the DOM/canvas shim and renders
// the CPU rasterizer's canvas output through GLES2. Goal for this phase:
// reach Scene_Title with the title graphic visible.

#include "jsbridge.h"
#include "host_fs.h"
#include "canvas2d.h"
#include "host_draw_log.h"
#include "host_js_profile.h"
#include "dom_shim.h"
#include "mv_page_scripts.h"
#include <iterator>
#include <fstream>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <unordered_map>
#include <unistd.h>

#include <SDL2/SDL.h>
#include <cstdio>

extern "C" {
#include "quickjs.h"
}

static dom::Window g_win;
static JSRuntime *g_rt = nullptr;
static JSContext *g_ctx = nullptr;
static SDL_Window *g_sdlWin = nullptr;
static SDL_Renderer *g_sdlRenderer = nullptr;
static SDL_Texture *g_gameTex = nullptr;
static int g_texW = 0, g_texH = 0;
// per-canvas cached texture so multiple DOM canvases don't clobber each other
static std::unordered_map<dom::Canvas *, SDL_Texture *> g_canvasTex;

static void initSDL() {
    g_sdlRenderer = SDL_CreateRenderer(g_sdlWin, -1,
        SDL_RENDERER_ACCELERATED | (getenv("FH_FAST") ? 0 : SDL_RENDERER_PRESENTVSYNC));
    if (!g_sdlRenderer) {
        g_sdlRenderer = SDL_CreateRenderer(g_sdlWin, -1, 0);
    }
}

static void uploadCanvas(dom::Canvas *c) {
    if (!c->dirty) return;
    SDL_Texture *tex = nullptr;
    auto it = g_canvasTex.find(c);
    if (it != g_canvasTex.end()) tex = it->second;
    // recreate when the canvas size changed (GameCanvas starts at 1x1 and
    // resizes to 816x624 after appendChild)
    if (tex) {
        int tw = 0, th = 0;
        SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
        if (tw != c->width || th != c->height) {
            SDL_DestroyTexture(tex);
            g_canvasTex.erase(c);
            tex = nullptr;
        }
    }
    if (!tex) {
        tex = SDL_CreateTexture(g_sdlRenderer, SDL_PIXELFORMAT_RGBA32,
                                SDL_TEXTUREACCESS_STREAMING,
                                c->width, c->height);
        if (!tex) return;
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        g_canvasTex[c] = tex;
    }
    if (c->pixels.size() < (size_t)c->width * c->height && !canvas2d::syncToCpu(c)) return;
    SDL_UpdateTexture(tex, nullptr, c->pixels.data(), c->width * 4);
    c->dirty = false;
}

static void renderCanvas(dom::Canvas *c) {
    canvas2d::finishRepaints();
    uploadCanvas(c);
    auto it = g_canvasTex.find(c);
    if (it == g_canvasTex.end()) return;
    SDL_Rect dst = {c->offsetX, c->offsetY, c->width, c->height};
    SDL_RenderCopy(g_sdlRenderer, it->second, nullptr, &dst);
}

// ---- boot -----------------------------------------------------------------

static bool loadScript(const std::string &path) {
    jsbridge::BootResult r = jsbridge::evalFile(g_ctx, path);
    if (!r.ok) {
        printf("[boot] ERROR in %s: %s\n", path.c_str(), r.error.c_str());
        return false;
    }
    return true;
}

static std::string readTextFile(const std::string &path) {
    std::string out;
    if (FILE *f = fopen(path.c_str(), "rb")) {
        char buf[65536];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
        fclose(f);
    }
    return out;
}

// Folder that stands in for app0:/ (the runtime's own scripts).
static std::string app0Dir() {
    if (const char *dir = getenv("FH_APP0")) return dir;
#ifdef HOST_APP0_DIR
    return HOST_APP0_DIR;
#else
    return "src";
#endif
}

// MZ fonts are named in data/System.json; fall back to the packaged font.
static void loadMzFonts(const std::string &root) {
    const std::string sys = readTextFile(root + "/data/System.json");
    const std::pair<const char *, const char *> specs[] = {
        {"rmmz-mainfont", "\"mainFontFilename\""},
        {"rmmz-numberfont", "\"numberFontFilename\""}};
    for (const auto &spec : specs) {
        size_t p = sys.find(spec.second);
        if (p != std::string::npos) p = sys.find(':', p);
        if (p != std::string::npos) p = sys.find('"', p);
        const size_t e = p == std::string::npos ? p : sys.find('"', p + 1);
        if (e != std::string::npos && e > p + 1)
            canvas2d::loadFont(spec.first, root + "/fonts/" + sys.substr(p + 1, e - p - 1));
        if (!canvas2d::isFontLoaded(spec.first))
            canvas2d::loadFont(spec.first, app0Dir() + "/mz/mz_font_fallback.ttf");
    }
}

// Same scripts in the same order as the MZ branch of vita_main.cpp's bootGame.
static bool bootMz(const std::string &root) {
    const std::string app0 = app0Dir();
    std::string pixi = app0 + "/mz/pixi-legacy-5.2.4.min.js";
    {
        const std::string head = readTextFile(root + "/js/libs/pixi.js").substr(0, 600);
        const size_t vp = head.find(" v5.");
        int major = 0, minor = 0, patch = 0;
        if (vp != std::string::npos &&
            sscanf(head.c_str() + vp + 1, "v%d.%d.%d", &major, &minor, &patch) == 3) {
            const std::string cand = app0 + "/mz/pixi-legacy-" + std::to_string(major) + "." +
                                     std::to_string(minor) + "." + std::to_string(patch) + ".min.js";
            if (!readTextFile(cand).empty()) pixi = cand;
        }
    }
    const std::string js = root + "/js/";
    const std::string scripts[] = {
        js + "plugins.js", pixi, app0 + "/mz/mz_adapter_early.js",
        js + "libs/pako.min.js", js + "libs/localforage.min.js", js + "libs/effekseer.min.js",
        js + "rmmz_core.js", js + "rmmz_managers.js", js + "rmmz_objects.js",
        js + "rmmz_scenes.js", js + "rmmz_sprites.js", js + "rmmz_windows.js",
        app0 + "/rpg_update_helpers.js", app0 + "/mz/mz_file_store.js",
        app0 + "/mz/mz_adapter_late.js",
        app0 + "/mz/mz_canvas_tiles.js", app0 + "/mz/mz_webaudio_stream.js",
        app0 + "/mz/mz_pattern_release.js", app0 + "/mv_plugin_rewrites.js",
    };
    for (const std::string &s : scripts)
        if (!loadScript(s)) return false;
    static const char kMzBoot[] = R"JS(
(function() {
    PluginManager.setup($plugins);
    // No __vitaInstallMzAudioStreams(): the PC tool has no native audio
    // streams, so music takes the stock path and gets silent buffers.
    window.__vitaMzFilesReady.then(function() {
        main.onEffekseerLoad();
    });
})())JS";
    JSValue bv = JS_Eval(g_ctx, kMzBoot, sizeof(kMzBoot) - 1, "<mz-boot>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(bv)) {
        JSValue exc = JS_GetException(g_ctx);
        const char *msg = JS_ToCString(g_ctx, exc);
        printf("[boot] MZ boot failed: %s\n", msg ? msg : "?");
        if (msg) JS_FreeCString(g_ctx, msg);
        JS_FreeValue(g_ctx, exc);
        return false;
    }
    JS_FreeValue(g_ctx, bv);
    for (const char *s : {"/mv_window_release.js", "/mv_image_adopt.js", "/mv_logic_fast.js",
                          "/pixi_walk_fast.js", "/canvas_filters.js"})
        if (!loadScript(app0 + s)) return false;
    if (const char *hooks = getenv("FH_PROFILE_HOOKS"))
        if (!loadScript(hooks)) return false;
    printf("[boot] MZ boot complete, entering frame loop\n");
    fflush(stdout);
    return true;
}

static const char kIsPixi7[] =
    "(typeof PIXI!=='undefined'&&PIXI&&!PIXI.CanvasRenderer&&typeof PIXI.Renderer==='function')";

static bool evalText(const std::string &code, const char *name) {
    JSValue v = JS_Eval(g_ctx, code.c_str(), code.size(), name, JS_EVAL_TYPE_GLOBAL);
    const bool ok = !JS_IsException(v);
    if (!ok) {
        JSValue exc = JS_GetException(g_ctx);
        const char *msg = JS_ToCString(g_ctx, exc);
        printf("[boot] ERROR in %s: %s\n", name, msg ? msg : "?");
        if (msg) JS_FreeCString(g_ctx, msg);
        JS_FreeValue(g_ctx, exc);
    }
    JS_FreeValue(g_ctx, v);
    return ok;
}

// As evalHtmlScriptList in vita_main.cpp: only a broken engine script stops the boot.
static bool runPageScripts(const std::string &root, const std::vector<std::string> &list,
                           const std::vector<std::string> &inlineBodies) {
    for (const std::string &s : list) {
        if (s[0] == '\x01') {
            evalText(inlineBodies[std::stoul(s.substr(1))], "<index.html inline>");
            continue;
        }
        if (!loadScript(root + "/" + s)) {
            if (s == "js/libs/pixi.js" || s.rfind("js/rpg_", 0) == 0) return false;
            continue;
        }
        if (s != "js/libs/pixi.js") continue;
        evalText("if(typeof __hrpgInstallPixiFilterGuards==='function')__hrpgInstallPixiFilterGuards();",
                 "<pixi-filter-guard>");
        JSValue p7 = JS_Eval(g_ctx, kIsPixi7, sizeof(kIsPixi7) - 1, "<check-pixi7>",
                             JS_EVAL_TYPE_GLOBAL);
        const bool isPixi7 = JS_ToBool(g_ctx, p7) == 1;
        JS_FreeValue(g_ctx, p7);
        if (isPixi7 && (!loadScript(app0Dir() + "/mz/mz_adapter_early.js") ||
                        !loadScript(app0Dir() + "/pixi7_canvas.js"))) return false;
    }
    return true;
}

static bool bootGame(const std::string &root) {
    host::hostimpl::setGameRoot(root);
    canvas2d::init();
    // rmmz_core.js exists only in MZ projects.
    const bool mzGame = !readTextFile(root + "/js/rmmz_core.js").empty();
    if (mzGame) loadMzFonts(root);
    else if (!canvas2d::loadCssFonts(root + "/fonts/")) canvas2d::loadFont("GameFont", root + "/fonts/Eczar-Regular.ttf");

#ifdef QUICKJS_ON_V8
    // For example --prof: a CPU profile for tools/linux-tick-processor.
    if (const char *flags = getenv("FH_V8_FLAGS")) JS_V8_SetFlags(flags);
#endif
    g_rt = JS_NewRuntime();
    g_ctx = JS_NewContext(g_rt);
    g_win.gameRoot = root;
#ifdef QUICKJS_ON_V8
    JS_V8_BeginCodeCachePack("host");   // FH_CODE_CACHE=folder
    struct PackEnd { ~PackEnd() { JS_V8_EndCodeCachePack(); JS_V8_TriggerPendingCodeCacheFlush(); } } packEnd;
#endif
    jsbridge::install(g_ctx, &g_win);
    if (getenv("FH_JSPROF")) host_js_profile::install(g_rt, g_ctx);
    if (canvas2d::backend()) {   // FH_DRAWLOG: scripts choose what they do on the Vita
        JSValue global = JS_GetGlobalObject(g_ctx);
        JS_SetPropertyStr(g_ctx, global, "__vitaGpuCanvas", JS_TRUE);
        JS_FreeValue(g_ctx, global);
    }

    // engine polyfills: RegExp.$1 statics used by YEP plugins
    {
        FILE *pf = fopen("polyfills.js", "rb");
        if (!pf) {
            char exePath[4096];
            ssize_t n = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
            if (n > 0) {
                exePath[n] = '\0';
                std::string dir = exePath;
                dir = dir.substr(0, dir.find_last_of('/'));
                pf = fopen((dir + "/polyfills.js").c_str(), "rb");
            }
        }
        if (pf) {
            fseek(pf, 0, SEEK_END);
            long sz = ftell(pf);
            fseek(pf, 0, SEEK_SET);
            std::vector<char> buf(sz + 1);
            if (sz > 0 && fread(buf.data(), 1, sz, pf) == (size_t)sz) {
                buf[sz] = '\0';
                JS_Eval(g_ctx, buf.data(), sz, "polyfills.js", JS_EVAL_TYPE_GLOBAL);
            }
            fclose(pf);
        }
    }

    if (mzGame) return bootMz(root);

    const std::string jsDir = root + "/js";
    // plugins.js must be first: it defines $plugins, which PluginManager.setup
    // (called from main.js) iterates to load enabled plugins via script tags.
    if (!loadScript(jsDir + "/plugins.js")) return false;
    // The rest as index.html lists it (custom libraries, PixiJS 7, mod loaders).
    const MvPageScripts page = mvPageScripts(readTextFile(root + "/index.html"));
    if (!runPageScripts(root, page.before, page.inlineBodies)) return false;
    // The same runtime scripts as the Vita boot, in the same order.
    // FH_STOCK=1 leaves them out, to compare with the game's own code.
    const std::string app0 = app0Dir();
    const bool stock = getenv("FH_STOCK") != nullptr;
    if (!stock)
        for (const char *s : {"/rpg_update_helpers.js", "/mv_plugin_rewrites.js",
                              "/mv_window_release.js", "/mv_image_adopt.js"})
            if (!loadScript(app0 + s)) return false;

    // main.js evaluates every plugin synchronously here (PluginManager.setup),
    // while a browser runs them only after the setup loop.
    // main.js sets window.onload -> SceneManager.run(Scene_Boot)
    if (!loadScript(jsDir + "/main.js")) return false;
    if (!runPageScripts(root, page.after, page.inlineBodies)) return false;
    {
        // As in vita_main.cpp: the font check of MV before 1.5.
        static const char kFontCheck[] =
            "(function(){if(typeof Graphics==='undefined'||typeof Graphics.isFontLoaded!=='function'"
            "||typeof __hrpgFontLoaded!=='function')return;var o=Graphics.isFontLoaded;"
            "Graphics.isFontLoaded=function(n){if(__hrpgFontLoaded(String(n)))return true;"
            "return o.apply(this,arguments);};})();";
        JS_FreeValue(g_ctx, JS_Eval(g_ctx, kFontCheck, sizeof(kFontCheck) - 1, "<font-check>",
                                    JS_EVAL_TYPE_GLOBAL));
    }
    printf("[boot] main.js loaded, firing onload\n");
    fflush(stdout);

    if (!stock)
        for (const char *s : {"/mv_natives.js", "/mv_logic_fast.js", "/pixi_walk_fast.js",
                              "/canvas_filters.js"})
            if (!loadScript(app0 + s)) return false;

    if (!stock) {   // as in vita_main.cpp
        static const char kCap[] = "__hrpgCapImageCache(24e6)";
        JS_FreeValue(g_ctx, JS_Eval(g_ctx, kCap, sizeof(kCap) - 1, "<image-cache-cap>", JS_EVAL_TYPE_GLOBAL));
    }

    // Scripted profiler, as on the Vita (FH_PROFILE_HOOKS=path). It reads
    // and writes ux0:/data/... relative to the working directory.
    if (const char *hooks = getenv("FH_PROFILE_HOOKS"))
        if (!loadScript(hooks)) return false;

    // main.js sets window.onload -> SceneManager.run(Scene_Boot)
    jsbridge::fireOnload(g_ctx);
    return true;
}

int main(int argc, char **argv) {
    if (getenv("FH_DRAWLOG")) host_draw_log::install();
    if (getenv("FH_NOTRIM")) canvas2d::setTrimDraws(false);
    if (getenv("FH_SLOWPIXELS")) canvas2d::setFastPixels(false);
    if (getenv("FH_NOPLAINPATHS")) canvas2d::setPlainPaths(false);
    if (getenv("FH_NOFASTTONE")) canvas2d::setFastTone(false);
    if (getenv("FH_NOOUTLINEEDGE")) canvas2d::setOutlineEdge(false);
    if (getenv("FH_NOLAZYGLYPHS")) canvas2d::setLazyGlyphs(false);
    if (getenv("FH_NOREPEATPIXELS")) canvas2d::setRepeatPixels(false);
    if (getenv("FH_NOLIGHTTARGETS")) canvas2d::setRedrawnTextures(false);
    if (getenv("FH_NOSRCCLIP")) canvas2d::setClipSources(false);
    canvas2d::setLazyBlankAll(!getenv("FH_EAGER_BLANK_CANVAS"));
    std::string root = (argc > 1) ? argv[1]
                                  : "game/www";

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        printf("[sdl] init failed: %s\n", SDL_GetError());
        return 1;
    }
    g_sdlWin = SDL_CreateWindow("VitaRuntime spike - Fear & Hunger",
                                SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                816, 624, SDL_WINDOW_SHOWN);
    SDL_SetWindowMinimumSize(g_sdlWin, 816, 624);
    if (!g_sdlWin) {
        printf("[sdl] window failed: %s\n", SDL_GetError());
        return 1;
    }
    initSDL();

    if (!bootGame(root)) {
        printf("[boot] failed; entering error loop (close window to exit)\n");
    }

    // map SDL scancodes to browser keyCodes the engine's keyMapper expects
    static const std::unordered_map<SDL_Scancode, int> kKeyMap = {
        {SDL_SCANCODE_RETURN, 13},  {SDL_SCANCODE_SPACE, 32},
        {SDL_SCANCODE_ESCAPE, 27},  {SDL_SCANCODE_LEFT, 37},
        {SDL_SCANCODE_UP, 38},      {SDL_SCANCODE_RIGHT, 39},
        {SDL_SCANCODE_DOWN, 40},    {SDL_SCANCODE_Z, 90},
        {SDL_SCANCODE_X, 88},       {SDL_SCANCODE_Q, 81},
        {SDL_SCANCODE_W, 87},       {SDL_SCANCODE_TAB, 9},
        {SDL_SCANCODE_LSHIFT, 16},  {SDL_SCANCODE_RSHIFT, 16},
        {SDL_SCANCODE_LCTRL, 17},   {SDL_SCANCODE_RCTRL, 17},
        {SDL_SCANCODE_LALT, 18},    {SDL_SCANCODE_RALT, 18},
        {SDL_SCANCODE_PAGEUP, 33},  {SDL_SCANCODE_PAGEDOWN, 34},
        {SDL_SCANCODE_F2, 113},     {SDL_SCANCODE_F3, 114},
        {SDL_SCANCODE_F4, 115},     {SDL_SCANCODE_F9, 120},
    };

    bool running = true;
    uint32_t lastTicks = SDL_GetTicks();
    int shotIdx = 0;
    // --auto-shot N: dump GameCanvas every N frames (host-side debugging)
    int autoShot = 0;
    if (argc > 2 && strncmp(argv[2], "--auto-shot", 11) == 0)
        autoShot = argc > 3 ? atoi(argv[3]) : 600;
    uint32_t frameCount = 0;
    // FH_KEYSCRIPT="450:x,470:x,600:x" — frame-accurate key injection so the
    // game can be driven without window focus (debug/repro harness).
    struct KeyEvt { uint32_t frame; SDL_Scancode sc; bool down; };
    static std::vector<KeyEvt> script;
    {
        const char *ks = getenv("FH_KEYSCRIPT");
        if (ks) {
            std::string s = ks;
            size_t pos = 0;
            while (pos < s.size()) {
                size_t comma = s.find(',', pos);
                if (comma == std::string::npos) comma = s.size();
                std::string item = s.substr(pos, comma - pos);
                size_t colon = item.find(':');
                if (colon != std::string::npos) {
                    uint32_t fr = (uint32_t)atoi(item.substr(0, colon).c_str());
                    SDL_Scancode sc = SDL_GetScancodeFromName(item.substr(colon + 1).c_str());
                    if (sc != SDL_SCANCODE_UNKNOWN) {
                        script.push_back({fr, sc, true});
                        script.push_back({fr + 3, sc, false});
                    }
                }
                pos = comma + 1;
            }
        }
    }
    bool fastPace = getenv("FH_FAST") != nullptr;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) running = false;
            else if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
                // F10: dump the GameCanvas framebuffer as raw RGBA
                if (ev.type == SDL_KEYDOWN &&
                    ev.key.keysym.scancode == SDL_SCANCODE_F10) {
                    for (dom::Canvas *c : g_win.doc.allCanvases) {
                        if (c->width == 816 && c->height == 624) {
                            char path[128];
                            snprintf(path, sizeof(path),
                                     "shot%02d.raw", shotIdx++);
                            FILE *f = fopen(path, "wb");
                            if (f) {
                                fwrite(c->pixels.data(), 4,
                                       c->width * c->height, f);
                                fclose(f);
                                printf("[shot] wrote %s (%dx%d)\n",
                                       path, c->width, c->height);
                            }
                        }
                    }
                }
                auto it = kKeyMap.find(ev.key.keysym.scancode);
                if (it != kKeyMap.end() && g_ctx) {
                    jsbridge::dispatchKeyEvent(g_ctx,
                        ev.type == SDL_KEYDOWN, it->second);
                }
            }
        }

        for (const KeyEvt &ke : script) {
            if (ke.frame == frameCount && g_ctx)
                jsbridge::dispatchKeyEvent(g_ctx, ke.down, kKeyMap.at(ke.sc));
        }
        // drive one JS frame per loop iteration; the engine's fluid
        // timestep accumulator handles logic pacing internally.
        // Host CPU rasterization is expensive (~10M px/frame in software),
        // so render at ~30fps and let the accumulator run 2 logic ticks.
        uint32_t before = SDL_GetTicks();
        if (g_ctx) jsbridge::frame(g_ctx);

        static const unsigned drawEvery = getenv("FH_DRAWLOG") ? atoi(getenv("FH_DRAWLOG")) : 0;
        if (drawEvery) host_draw_log::frame(frameCount, drawEvery);

        static const unsigned picEvery = getenv("FH_PICLOG") ? atoi(getenv("FH_PICLOG")) : 0;
        if (picEvery) host_draw_log::pictures(frameCount, picEvery);

        static const unsigned profEvery = getenv("FH_JSPROF") ? atoi(getenv("FH_JSPROF")) : 0;
        if (profEvery) host_js_profile::frame(frameCount, profEvery);

        static const unsigned allocEvery = getenv("FH_JSALLOC") ? atoi(getenv("FH_JSALLOC")) : 0;
        if (allocEvery) host_js_profile::allocations(frameCount, allocEvery);

        // FH_HEAPSNAP=N:file: every N frames, file.<frame>.
        if (static const char *snap = getenv("FH_HEAPSNAP"); snap && atoi(snap) > 0 && strchr(snap, ':') &&
            frameCount && frameCount % atoi(snap) == 0)
            host_js_profile::heapSnapshot((std::string(strchr(snap, ':') + 1) + "." + std::to_string(frameCount)).c_str());

        // FH_MEMLOG=N: what is still alive after a full collection, every N
        // frames. A number that keeps rising on one map is a leak.
        static const int memEvery = getenv("FH_MEMLOG") ? atoi(getenv("FH_MEMLOG")) : 0;
        if (memEvery > 0 && g_ctx && frameCount && frameCount % memEvery == 0) {
            JS_RunGC(g_rt);
            JSMemoryUsage m;
            JS_ComputeMemoryUsage(g_rt, &m);
            printf("[mem] frame=%u heap=%lldK objects=%lld props=%lld strings=%lld arrays=%lld functions=%lld\n",
                   frameCount, (long long)m.memory_used_size / 1024, (long long)m.obj_count,
                   (long long)m.prop_count, (long long)m.str_count, (long long)m.array_count,
                   (long long)m.js_func_count);
        }

        // present DOM-attached canvases EVERY frame: upload when dirty,
        // otherwise blit the cached texture. Per-canvas textures keep
        // GameCanvas and UpperCanvas independent (no shared-texture
        // clobbering, no flicker on pixi skip frames).
        SDL_SetRenderDrawColor(g_sdlRenderer, 0, 0, 0, 255);
        SDL_RenderClear(g_sdlRenderer);
        static int canvasDbg = 0;
        canvasDbg++;
        if (canvasDbg % 300 == 0) {
            printf("[canvas] %zu canvases:", g_win.doc.allCanvases.size());
            for (dom::Canvas *c : g_win.doc.allCanvases) {
                printf(" %s=%dx%d%s", c->id.empty() ? "?" : c->id.c_str(),
                       c->width, c->height, c->dirty ? "*" : "");
            }
            printf("\n");
            for (dom::Canvas *c : g_win.doc.allCanvases) {
                if (c->attachedToDOM) {
                    uint64_t sum = 0, nonzero = 0;
                    for (auto &p : c->pixels) {
                        sum += p.r + p.g + p.b + p.a;
                        if (p.a > 0) nonzero++;
                    }
                    printf("[canvas] %s sum=%llu nonzero=%llu dirty=%d\n",
                           c->id.c_str(), (unsigned long long)sum,
                           (unsigned long long)nonzero, c->dirty);
                }
            }
            fflush(stdout);
        }
        for (dom::Canvas *c : g_win.doc.allCanvases) {
            if (!c->attachedToDOM || c->width <= 0 || c->height <= 0) continue;
            renderCanvas(c);
        }
        SDL_RenderPresent(g_sdlRenderer);

        // pace to 30fps host rendering
        uint32_t after = SDL_GetTicks();
        uint32_t elapsed = after - before;
        if (!fastPace && elapsed < 32) {
            SDL_Delay(32 - elapsed);
        }
        frameCount++;
        // A test script names a picture in window.__hostShot: write it, then
        // clear the name so the script can go on. __hostExit ends the run.
        if (g_ctx) {
            JSValue global = JS_GetGlobalObject(g_ctx);
            JSValue name = JS_GetPropertyStr(g_ctx, global, "__hostShot");
            if (JS_IsString(name)) {
                const char *cs = JS_ToCString(g_ctx, name);
                const std::string base = cs ? cs : "shot";
                if (cs) JS_FreeCString(g_ctx, cs);
                for (dom::Canvas *c : g_win.doc.allCanvases) {
                    if (!c->attachedToDOM || c->width <= 0 || c->height <= 0) continue;
                    if (c->id != "GameCanvas" && c->id != "gameCanvas") continue;
                    if (FILE *f = fopen((base + ".raw").c_str(), "wb")) {
                        if (canvas2d::syncToCpu(c)) {
                            const int32_t size[2] = {c->width, c->height};
                            fwrite(size, sizeof size, 1, f);
                            fwrite(c->pixels.data(), 4, (size_t)c->width * c->height, f);
                        }
                        fclose(f);
                    }
                }
                JS_SetPropertyStr(g_ctx, global, "__hostShot", JS_NULL);
            }
            JS_FreeValue(g_ctx, name);
            JSValue stop = JS_GetPropertyStr(g_ctx, global, "__hostExit");
            if (JS_ToBool(g_ctx, stop) == 1) running = false;
            JS_FreeValue(g_ctx, stop);
            stop = JS_GetPropertyStr(g_ctx, global, "__hrpgQuit");
            if (JS_ToBool(g_ctx, stop) == 1) {
                printf("[host] the game quit\n");
                running = false;
            }
            JS_FreeValue(g_ctx, stop);
            JS_FreeValue(g_ctx, global);
        }
        if (autoShot && (frameCount % autoShot) == 0) {
            dom::Canvas *best = nullptr;
            for (dom::Canvas *c : g_win.doc.allCanvases) {
                if (c->id == "GameCanvas") { best = c; break; }
                if (!best || c->width * c->height > best->width * best->height)
                    best = c;
            }
            if (best) {
                char path[128];
                snprintf(path, sizeof(path), "shot%02d.raw", shotIdx++);
                FILE *f = fopen(path, "wb");
                if (f) {
                    fwrite(best->pixels.data(), 4,
                           best->width * best->height, f);
                    fclose(f);
                    printf("[auto-shot] wrote %s (%dx%d) frame=%u\n",
                           path, best->width, best->height, frameCount);
                }
            }
        }
    }

    if (g_ctx) JS_FreeContext(g_ctx);
    if (g_rt) JS_FreeRuntime(g_rt);
    SDL_DestroyWindow(g_sdlWin);
    SDL_Quit();
    return 0;
}
