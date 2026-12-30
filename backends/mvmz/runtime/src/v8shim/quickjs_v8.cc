// QuickJS API on V8: see quickjs.h in this directory for the value model.
//
// One isolate and one context per process, both entered for the life of the
// runtime: the MV runtime runs all JS on one thread. Every entry point opens a
// HandleScope; owned results outlive it as v8::Global slots.
#include "../code_pack.h"
#include "../note_tags.h"
#include "../script_compact.h"
#include "quickjs.h"

#include <chrono>
#include <condition_variable>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
#include <thread>
#include <math.h>
#include <atomic>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <algorithm>
#include <time.h>
#include <deque>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(__vita__) || defined(VITA)
#include "../vita_mem.h"
#include <pthread.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#else
#include <time.h>
#endif

#include <functional>
#include "libplatform/libplatform.h"
#include "v8.h"
#include "turbofan_turns.h"
#include "../gc_rules.h"

using v8::Local;
using v8::Value;

static uint64_t shimNowUs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}
static uint64_t g_gcStartUs = 0, g_gcMinorUs = 0, g_gcMajorUs = 0;
static uint32_t g_gcMinorCount = 0, g_gcMajorCount = 0;
static int g_gcStartType = 0;
static bool g_marking = false;   // a major GC marks step by step
static uint64_t g_finalUs = 0;
static uint32_t g_finalCount = 0;

struct JSRuntime {
    v8::Isolate *iso = nullptr;
    v8::ArrayBuffer::Allocator *allocator = nullptr;
    JSContext *ctx = nullptr;
    JSHostPromiseRejectionTracker *tracker = nullptr;
    void *trackerOpaque = nullptr;
};

struct JSContext {
    JSRuntime *rt = nullptr;
    v8::Global<v8::Context> context;
    v8::Global<v8::ObjectTemplate> classTemplate;
    v8::Global<v8::Function> promiseHelper;
    void *opaque = nullptr;
    JSValue pending = JS_UNINITIALIZED;
    bool hasPending = false;
};

#ifdef VITA
// The 16 MB VM code window (v8_vita_code_bytes) holds V8's code range only; half
// a megabyte stays free for the range's own alignment.
constexpr unsigned kCodeRangeBytes = (15u << 20) + (512u << 10);
extern "C" size_t v8_vita_data_live_bytes();
extern "C" int v8_vita_heap_pages __attribute__((weak));   // platform-vita.cc, since v8-lib5
#endif

static void zoneMemory(unsigned *used, unsigned *peak);   // 32 KB pieces, see below

// In our V8 build (v8-12.4.254.21-vita.patch); missing in others.
extern "C" {
extern unsigned hrpg_v8_switches __attribute__((weak));
extern unsigned hrpg_v8_stub_sets __attribute__((weak));
extern unsigned hrpg_v8_code_trial __attribute__((weak));
extern unsigned hrpg_v8_trial_functions __attribute__((weak));
extern unsigned hrpg_v8_trial_returned __attribute__((weak));
int hrpg_v8_sweep_pages(void *heap, int pages) __attribute__((weak));
void hrpg_v8_code_census(void *heap, unsigned *bytes, unsigned *counts, unsigned *deoptimized) __attribute__((weak));
const char *hrpg_v8_code_kind(int kind) __attribute__((weak));
void hrpg_v8_code_holders(void *heap, unsigned *out) __attribute__((weak));
// Functions compiled when first called, that time, and the time the optimizing
// compilers took on the main thread.
extern unsigned hrpg_v8_lazy_count __attribute__((weak));
extern uint64_t hrpg_v8_lazy_us __attribute__((weak)), hrpg_v8_optimize_us __attribute__((weak));
// Time marking may still take inside the script in this frame, see JS_V8_MarkingShare.
extern int hrpg_v8_alloc_mark_left_us __attribute__((weak));
extern int64_t hrpg_v8_alloc_mark_until_us __attribute__((weak));
// Marking since the start, in steps between frames [0], in steps while the
// script allocates [1] and with the game stopped [2].
extern uint64_t hrpg_v8_mark_us[3] __attribute__((weak)), hrpg_v8_mark_bytes[3] __attribute__((weak));
extern unsigned hrpg_v8_mark_objects[3] __attribute__((weak)), hrpg_v8_mark_steps[3] __attribute__((weak));
}
namespace {

uint32_t compiledLazy() { return &hrpg_v8_lazy_count ? hrpg_v8_lazy_count : 0; }

static_assert(sizeof(v8::Global<Value>) == sizeof(void *), "Global is one pointer");
static_assert(sizeof(Local<Value>) == sizeof(void *), "Local is one pointer");

std::unique_ptr<v8::Platform> g_platform;
// V8's slowest compiler gets fewer turns (turbofan_turns.h). Off, each on its own:
// ux0:/data/v8runtime_two_turbofans.flag (it may use both helper threads) and
// ux0:/data/v8runtime_no_turbofan_hold.flag (it also works while a scene loads).
// PC: FH_TWO_TURBOFANS, FH_NO_TURBOFAN_HOLD.
turbofan_turns::Platform *g_turns = nullptr;
bool g_turnsHold = false;
v8::Platform *compilePlatform() {
#if defined(__vita__) || defined(VITA)
    const auto asked = [](const char *path) {
        FILE *f = fopen(path, "rb");
        if (f) fclose(f);
        return f != nullptr;
    };
    const bool one = !asked("ux0:/data/v8runtime_two_turbofans.flag");
    g_turnsHold = !asked("ux0:/data/v8runtime_no_turbofan_hold.flag");
#else
    const bool one = getenv("FH_TWO_TURBOFANS") == nullptr;
    g_turnsHold = getenv("FH_NO_TURBOFAN_HOLD") == nullptr;
#endif
    if (!one && !g_turnsHold) return g_platform.get();
    // Never freed: V8's threads may still ask it for the time while the program ends.
    g_turns = new turbofan_turns::Platform(g_platform.get(), one);
    return g_turns;
}
v8::Isolate *g_iso = nullptr;
JSRuntime *g_rt = nullptr;
JSContext *g_ctx = nullptr;
std::string g_flags;
bool g_oldGc = false;                     // --hrpg-old-gc (JS_V8_SetFlags)
bool g_sweepSome = true;                  // off: --hrpg-sweep-at-once
bool g_sweepLeft = false;                 // pages of the last full collection wait for sweeping
bool g_startWaits = false;                // a collection in steps starts once those are swept
bool g_oldSteps = false;                  // --hrpg-old-steps
bool g_shortRest = false;                 // --hrpg-short-rest
bool g_markInScript = false;              // --hrpg-mark-in-script
uint64_t g_markStartUs = 0;
// Marking inside the script per frame: [0] with the limit, [1] without.
struct { uint64_t us; unsigned frames; uint64_t longestUs; } g_markFrames[2];
bool g_earlyCleanups = false;             // --hrpg-early-cleanups
bool g_oldSceneStop = false;              // --hrpg-old-scene-stop
std::string g_ourFlags;                   // the --hrpg- switches given, for the log
uint64_t g_taskUs = 0, g_sweepUs = 0, g_startUs = 0;   // JS_V8_TaskTimes
bool g_slowStacks = false;                // --hrpg-slow-stacks
bool g_codeCensus = false;                // --hrpg-code-census
bool g_codeHolders = false;               // --hrpg-code-holders
bool g_codeTrials = true;                 // off: --hrpg-keep-cold-code
// Compiled functions V8 found no room for in the code window (any thread).
std::atomic<unsigned> g_codeRefused{0}, g_codeRefusedBytes{0};
unsigned g_codeBansSkipped = 0;           // main thread: functions V8 may compile again later
int64_t g_fullGcBefore = 0, g_fullGcFreed = 0;   // script memory, last mark-compact
uint32_t g_fullGcCount = 0;
void *g_heap = nullptr;                   // v8::internal::Heap of the isolate (its first page sets it)
std::atomic<void *> g_codeHeap{nullptr};  // v8::internal::Heap of the isolate
bool g_codeNoRoom = false;             // main thread: no room since the last full collection
std::atomic<int> g_codeMustFit{0};     // the main thread is allocating code that must fit
size_t g_codeRangeLimit = 0;           // the code range, 0: V8's default (no reserve)
#ifdef VITA
// Why the last collection started and, after marking in steps, why it was
// finished (v8::internal::GarbageCollectionReason; -1: not set).
int g_gcReason = -1, g_gcFinishReason = -1;
#endif
// Script text before and after compactScript(), for the log.
size_t g_scriptTextBefore = 0, g_scriptTextAfter = 0;
double g_scriptTextMs = 0;             // time it took
note_tags::Stats g_noteTags;  // loops over note tags made quicker (note_tags.h), for the log
bool noteTagsOff();
void (*g_log)(const char *msg) = nullptr;
uint8_t g_emptyBuffer[8];

void logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void logf(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf - 1, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    if (n > (int)sizeof buf - 2) n = (int)sizeof buf - 2;
    // The Vita logger writes the text as is; one line per message.
    if (n == 0 || buf[n - 1] != '\n') { buf[n] = '\n'; buf[n + 1] = 0; }
    if (g_log) g_log(buf);
    else fputs(buf, stderr);
}

// ---- native-call profile (diagnostic) ------------------------------------
// On when ux0:/data/v8runtime_native_prof.flag exists (host: env
// V8SHIM_NATIVE_PROF): times every JS->C call per function and counts C->V8
// traffic, logged every 10 s.
bool g_nativeProf = false;
uint64_t g_profSince = 0;
enum { kCntGet, kCntSet, kCntCall, kCntStr, kCntNew, kCntConv, kCntN };
uint64_t g_cnt[kCntN];
const char *const kCntName[kCntN] = {"get", "set", "call", "tostring", "new", "toNumber"};
#define PROF_COUNT(k) do { if (g_nativeProf) ++g_cnt[k]; } while (0)

uint64_t nowUs()
{
#if defined(__vita__) || defined(VITA)
    return sceKernelGetProcessTimeWide();
#else
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + ts.tv_nsec / 1000;
#endif
}

// ---- value slots ---------------------------------------------------------------

std::vector<JSV8Slot *> g_freeSlots;
std::vector<JSV8Slot *> g_releaseQueue;
size_t g_liveSlots = 0;
bool g_warnedStale = false;

// Between frames: slots still at zero go back to the free list; slots that
// JS_DupValue revived in the meantime stay.
void flushReleases()
{
    for (JSV8Slot *s : g_releaseQueue) {
        s->kind &= ~JSV8_SLOT_QUEUED;
        if (s->rc > 0) continue;
        reinterpret_cast<v8::Global<Value> *>(&s->global)->Reset();
        s->rc = 0;
        s->kind = 0;
        --g_liveSlots;
        g_freeSlots.push_back(s);
    }
    g_releaseQueue.clear();
}

inline v8::Global<Value> *G(JSV8Slot *s) { return reinterpret_cast<v8::Global<Value> *>(&s->global); }

// A Local naming the same handle as the slot or borrowed value, without a new
// handle. Only for checks that cannot run JS or free slots.
inline Local<Value> alias(JSValueConst v)
{
    Local<Value> l;
    if (v.tag == JS_TAG_V8_REF) {
        memcpy(&l, &((JSV8Slot *)v.u.ptr)->global, sizeof l);
    } else if (v.tag == JS_TAG_V8_LOCAL) {
        memcpy(&l, &v.u.ptr, sizeof l);
    }
    return l;
}

uint32_t kindOf(Local<Value> l)
{
    if (l->IsString()) return JSV8_KIND_STRING;
    if (!l->IsObject()) return 0;
    uint32_t k = JSV8_KIND_OBJECT;
    if (l->IsFunction()) k |= JSV8_KIND_FUNCTION;
    else if (l->IsArray()) k |= JSV8_KIND_ARRAY;
    return k;
}

JSValue newRef(Local<Value> l)
{
    if (g_freeSlots.empty()) {
        const size_t n = 4096;
        JSV8Slot *chunk = new JSV8Slot[n];
        for (size_t i = 0; i < n; ++i) {
            chunk[i].global = nullptr;
            chunk[i].rc = 0;
            chunk[i].kind = 0;
            g_freeSlots.push_back(&chunk[n - 1 - i]);
        }
    }
    JSV8Slot *s = g_freeSlots.back();
    g_freeSlots.pop_back();
    G(s)->Reset(g_iso, l);
    s->rc = 1;
    s->kind = kindOf(l);
    ++g_liveSlots;
    JSValue v;
    v.u.ptr = s;
    v.tag = JS_TAG_V8_REF;
    return v;
}

// Owned: numbers and other immediates inline, everything else a slot.
JSValue fromOwned(Local<Value> l)
{
    if (l.IsEmpty() || l->IsUndefined()) return JS_UNDEFINED;
    if (l->IsInt32()) return JS_MKVAL(JS_TAG_INT, l.As<v8::Int32>()->Value());
    if (l->IsNumber()) return JS_NewFloat64(nullptr, l.As<v8::Number>()->Value());
    if (l->IsNull()) return JS_NULL;
    if (l->IsTrue()) return JS_TRUE;
    if (l->IsFalse()) return JS_FALSE;
    return newRef(l);
}

// Borrowed: valid until the current V8 callback returns.
JSValue fromBorrowed(Local<Value> l)
{
    if (l.IsEmpty() || l->IsUndefined()) return JS_UNDEFINED;
    if (l->IsInt32()) return JS_MKVAL(JS_TAG_INT, l.As<v8::Int32>()->Value());
    if (l->IsNumber()) return JS_NewFloat64(nullptr, l.As<v8::Number>()->Value());
    if (l->IsNull()) return JS_NULL;
    if (l->IsTrue()) return JS_TRUE;
    if (l->IsFalse()) return JS_FALSE;
    JSValue v;
    memcpy(&v.u.ptr, &l, sizeof l);
    v.tag = JS_TAG_V8_LOCAL;
    return v;
}

// A fresh handle in the current HandleScope.
Local<Value> toLocal(JSValueConst v)
{
    switch (v.tag) {
    case JS_TAG_INT: return v8::Integer::New(g_iso, v.u.int32);
    case JS_TAG_FLOAT64: return v8::Number::New(g_iso, v.u.float64);
    case JS_TAG_BOOL: return v8::Boolean::New(g_iso, v.u.int32 != 0);
    case JS_TAG_NULL: return v8::Null(g_iso);
    case JS_TAG_V8_REF: {
        Local<Value> l = Local<Value>::New(g_iso, *G((JSV8Slot *)v.u.ptr));
        if (l.IsEmpty()) {
            // A value used after its release (kept past a frame without
            // JS_DupValue). Undefined instead of a crash, logged once.
            if (!g_warnedStale) {
                g_warnedStale = true;
                logf("[v8] value used after release (missing JS_DupValue)");
            }
            return v8::Undefined(g_iso);
        }
        return l;
    }
    case JS_TAG_V8_LOCAL: return alias(v);
    default: return v8::Undefined(g_iso);
    }
}

inline Local<v8::Context> ctxLocal(JSContext *ctx) { return Local<v8::Context>::New(g_iso, ctx->context); }

#define ENTER(ctx)                         \
    v8::Isolate *iso = g_iso;              \
    v8::HandleScope hs_(iso);              \
    Local<v8::Context> c = ctxLocal(ctx);  \
    (void)c

// ---- keys ---------------------------------------------------------------------

// Most property names are string literals: remember the key per address
// (checked by content, since some callers pass reused buffers).
struct KeyEntry {
    const char *ptr = nullptr;
    std::string text;
    v8::Global<v8::String> key;
};
KeyEntry g_keys[1024];

Local<v8::String> key(const char *s)
{
    KeyEntry &e = g_keys[((uintptr_t)s >> 2) & 1023];
    if (e.ptr == s && e.text == s) return Local<v8::String>::New(g_iso, e.key);
    Local<v8::String> k =
        v8::String::NewFromUtf8(g_iso, s, v8::NewStringType::kInternalized).ToLocalChecked();
    e.ptr = s;
    e.text = s;
    e.key.Reset(g_iso, k);
    return k;
}

std::deque<v8::Global<v8::String>> g_atoms;   // index = atom
std::unordered_map<std::string, JSAtom> g_atomIds;

Local<v8::String> atomKey(JSAtom a)
{
    if (a == 0 || a >= g_atoms.size()) return v8::String::Empty(g_iso);
    return Local<v8::String>::New(g_iso, g_atoms[a]);
}

v8::PropertyAttribute attrs(int flags, bool accessor)
{
    int a = v8::None;
    if (!accessor && !(flags & JS_PROP_WRITABLE)) a |= v8::ReadOnly;
    if (!(flags & JS_PROP_ENUMERABLE)) a |= v8::DontEnum;
    if (!(flags & JS_PROP_CONFIGURABLE)) a |= v8::DontDelete;
    return (v8::PropertyAttribute)a;
}

// ---- exceptions ------------------------------------------------------------------

void setPending(JSContext *ctx, JSValue v)
{
    if (ctx->hasPending) JS_FreeValue(ctx, ctx->pending);
    ctx->pending = v;
    ctx->hasPending = true;
}

JSValue caught(JSContext *ctx, v8::TryCatch &tc)
{
    if (tc.HasCaught() && !tc.Exception().IsEmpty()) {
        setPending(ctx, fromOwned(tc.Exception()));
    } else {
        setPending(ctx, fromOwned(v8::Exception::Error(
            v8::String::NewFromUtf8Literal(g_iso, "execution terminated"))));
    }
    return JS_EXCEPTION;
}

enum ErrKind { kError, kTypeError, kRangeError };

JSValue throwMsg(JSContext *ctx, ErrKind kind, const char *msg)
{
    v8::HandleScope hs(g_iso);
    Local<v8::String> m;
    if (!v8::String::NewFromUtf8(g_iso, msg).ToLocal(&m)) m = v8::String::Empty(g_iso);
    Local<Value> e = kind == kTypeError    ? v8::Exception::TypeError(m)
                     : kind == kRangeError ? v8::Exception::RangeError(m)
                                           : v8::Exception::Error(m);
    setPending(ctx, fromOwned(e));
    return JS_EXCEPTION;
}

JSValue throwV(JSContext *ctx, ErrKind kind, const char *fmt, va_list ap)
{
    char buf[512];
    vsnprintf(buf, sizeof buf, fmt, ap);
    return throwMsg(ctx, kind, buf);
}

// Back into V8 when a C function returns JS_EXCEPTION.
void rethrow(JSContext *ctx)
{
    if (!ctx->hasPending) {
        g_iso->ThrowException(v8::Exception::Error(v8::String::NewFromUtf8Literal(
            g_iso, "native function failed without an exception")));
        return;
    }
    Local<Value> e = toLocal(ctx->pending);
    JS_FreeValue(ctx, ctx->pending);
    ctx->pending = JS_UNINITIALIZED;
    ctx->hasPending = false;
    g_iso->ThrowException(e);
}

// ---- C functions ---------------------------------------------------------------------

struct FnRec {
    JSCFunctionType fn;
    uint8_t cproto;
    int16_t magic;
    uint16_t length;
    v8::Global<v8::External> ext;
    std::string name;
    uint64_t us = 0;
    uint64_t calls = 0;
};

struct FnKey {
    void *fn;
    uint32_t bits;
    bool operator==(const FnKey &o) const { return fn == o.fn && bits == o.bits; }
};
struct FnKeyHash {
    size_t operator()(const FnKey &k) const { return std::hash<void *>()(k.fn) ^ (k.bits * 2654435761u); }
};
std::unordered_map<FnKey, FnRec *, FnKeyHash> g_fns;

FnRec *fnRec(JSCFunctionType fn, int cproto, int magic, int length)
{
    FnKey k{(void *)fn.generic, ((uint32_t)cproto << 24) ^ ((uint32_t)(uint16_t)magic << 8) ^ (uint32_t)length};
    auto it = g_fns.find(k);
    if (it != g_fns.end()) return it->second;
    FnRec *r = new FnRec;
    r->fn = fn;
    r->cproto = (uint8_t)cproto;
    r->magic = (int16_t)magic;
    r->length = (uint16_t)(length < 0 ? 0 : length);
    v8::HandleScope hs(g_iso);
    r->ext.Reset(g_iso, v8::External::New(g_iso, r));
    g_fns.emplace(k, r);
    return r;
}

void setReturn(const v8::FunctionCallbackInfo<Value> &info, JSContext *ctx, JSValue res)
{
    v8::ReturnValue<Value> rv = info.GetReturnValue();
    switch (res.tag) {
    case JS_TAG_INT: rv.Set(res.u.int32); break;
    case JS_TAG_FLOAT64: rv.Set(res.u.float64); break;
    case JS_TAG_BOOL: rv.Set(res.u.int32 != 0); break;
    case JS_TAG_NULL: rv.SetNull(); break;
    case JS_TAG_EXCEPTION: rethrow(ctx); break;
    case JS_TAG_V8_REF:
        rv.Set(toLocal(res));
        JS_FreeValue(ctx, res);
        break;
    case JS_TAG_V8_LOCAL: rv.Set(alias(res)); break;
    default: rv.SetUndefined(); break;
    }
}

void trampoline(const v8::FunctionCallbackInfo<Value> &info)
{
    FnRec *r = static_cast<FnRec *>(info.Data().As<v8::External>()->Value());
    JSContext *ctx = g_ctx;
    v8::HandleScope hs(g_iso);
    const int argc = info.Length();
    const int n = argc > r->length ? argc : r->length;
    JSValue stackArgs[12];
    std::unique_ptr<JSValue[]> heapArgs;
    JSValue *argv = stackArgs;
    if (n > 12) {
        heapArgs.reset(new JSValue[n]);
        argv = heapArgs.get();
    }
    for (int i = 0; i < argc; ++i) argv[i] = fromBorrowed(info[i]);
    for (int i = argc; i < n; ++i) argv[i] = JS_UNDEFINED;

    const uint64_t t0 = g_nativeProf ? nowUs() : 0;
    JSValue res;
    switch (r->cproto) {
    case JS_CFUNC_generic:
        res = r->fn.generic(ctx, fromBorrowed(info.This()), argc, argv);
        break;
    case JS_CFUNC_generic_magic:
        res = r->fn.generic_magic(ctx, fromBorrowed(info.This()), argc, argv, r->magic);
        break;
    case JS_CFUNC_constructor:
    case JS_CFUNC_constructor_magic:
        if (!info.IsConstructCall()) {
            g_iso->ThrowException(v8::Exception::TypeError(
                v8::String::NewFromUtf8Literal(g_iso, "constructor requires 'new'")));
            return;
        }
        res = r->cproto == JS_CFUNC_constructor
                  ? r->fn.constructor(ctx, fromBorrowed(info.NewTarget()), argc, argv)
                  : r->fn.constructor_magic(ctx, fromBorrowed(info.NewTarget()), argc, argv, r->magic);
        break;
    case JS_CFUNC_constructor_or_func: {
        JSValue t = info.IsConstructCall() ? fromBorrowed(info.NewTarget()) : fromBorrowed(info.This());
        res = r->fn.constructor_or_func(ctx, t, argc, argv);
        break;
    }
    case JS_CFUNC_getter:
        res = r->fn.getter(ctx, fromBorrowed(info.This()));
        break;
    case JS_CFUNC_setter:
        res = r->fn.setter(ctx, fromBorrowed(info.This()), argv[0]);
        break;
    case JS_CFUNC_getter_magic:
        res = r->fn.getter_magic(ctx, fromBorrowed(info.This()), r->magic);
        break;
    case JS_CFUNC_setter_magic:
        res = r->fn.setter_magic(ctx, fromBorrowed(info.This()), argv[0], r->magic);
        break;
    case JS_CFUNC_f_f: {
        double a = 0;
        if (JS_ToFloat64(ctx, &a, argv[0]) < 0) { rethrow(ctx); return; }
        res = JS_NewFloat64(ctx, r->fn.f_f(a));
        break;
    }
    case JS_CFUNC_f_f_f: {
        double a = 0, b = 0;
        if (JS_ToFloat64(ctx, &a, argv[0]) < 0 || JS_ToFloat64(ctx, &b, argv[1]) < 0) { rethrow(ctx); return; }
        res = JS_NewFloat64(ctx, r->fn.f_f_f(a, b));
        break;
    }
    default:
        res = JS_ThrowInternalError(ctx, "unsupported C function kind %d", r->cproto);
        break;
    }
    if (g_nativeProf) {
        r->us += nowUs() - t0;
        ++r->calls;
    }
    setReturn(info, ctx, res);
}

Local<v8::Function> newFunction(JSContext *ctx, Local<v8::Context> c, JSCFunctionType fn,
                                const char *name, int length, int cproto, int magic)
{
    FnRec *r = fnRec(fn, cproto, magic, length);
    if (r->name.empty() && name) {
        r->name = cproto == JS_CFUNC_getter || cproto == JS_CFUNC_getter_magic   ? std::string("get ") + name
                  : cproto == JS_CFUNC_setter || cproto == JS_CFUNC_setter_magic ? std::string("set ") + name
                                                                                 : std::string(name);
    }
    const bool ctor = cproto == JS_CFUNC_constructor || cproto == JS_CFUNC_constructor_magic ||
                      cproto == JS_CFUNC_constructor_or_func ||
                      cproto == JS_CFUNC_constructor_or_func_magic;
    Local<v8::Function> f;
    if (!v8::Function::New(c, trampoline, Local<v8::External>::New(g_iso, r->ext), r->length,
                           ctor ? v8::ConstructorBehavior::kAllow : v8::ConstructorBehavior::kThrow)
             .ToLocal(&f))
        return f;
    if (name && *name) f->SetName(key(name));
    (void)ctx;
    return f;
}

// ---- classes ------------------------------------------------------------------------------

struct ClassRec {
    bool registered = false;
    std::string name;
    JSClassFinalizer *finalizer = nullptr;
    JSValue proto = JS_NULL;
};
std::vector<ClassRec> g_classes;
JSClassID g_lastClassId = 63;

ClassRec &classRec(JSClassID id)
{
    if (id >= g_classes.size()) g_classes.resize(id + 16);
    return g_classes[id];
}

const uint32_t kObjMagic = 0x4a535638;   // "JSV8"
struct ObjRec {
    uint32_t magic = kObjMagic;
    JSClassID id = 0;
    void *opaque = nullptr;
    v8::Global<v8::Object> weak;
};

void finalizeSecondPass(const v8::WeakCallbackInfo<ObjRec> &d)
{
    ObjRec *rec = d.GetParameter();
    if (rec->id < g_classes.size() && g_classes[rec->id].finalizer) {
        JSValue v;
        v.u.ptr = rec;
        v.tag = JS_TAG_V8_FINAL;
        const uint64_t t0 = shimNowUs();
        g_classes[rec->id].finalizer(g_rt, v);
        const uint64_t us = shimNowUs() - t0;
        g_finalUs += us;
        ++g_finalCount;
        if (us >= 10000)
            logf("[v8-final] %s finalizer took %.1f ms", g_classes[rec->id].name.c_str(), us / 1000.0);
    }
    rec->magic = 0;
    delete rec;
}

void finalizeFirstPass(const v8::WeakCallbackInfo<ObjRec> &d)
{
    ObjRec *rec = d.GetParameter();
    rec->weak.Reset();
    if (rec->id < g_classes.size() && g_classes[rec->id].finalizer) {
        d.SetSecondPassCallback(finalizeSecondPass);
    } else {
        rec->magic = 0;
        delete rec;
    }
}

ObjRec *objRec(JSValueConst v)
{
    if (v.tag == JS_TAG_V8_FINAL) return (ObjRec *)v.u.ptr;
    if (v.tag != JS_TAG_V8_REF && v.tag != JS_TAG_V8_LOCAL) return nullptr;
    Local<Value> l = alias(v);
    if (!l->IsObject()) return nullptr;
    Local<v8::Object> o = l.As<v8::Object>();
    if (o->InternalFieldCount() < 1) return nullptr;
    ObjRec *rec = (ObjRec *)o->GetAlignedPointerFromInternalField(0);
    return rec && rec->magic == kObjMagic ? rec : nullptr;
}

JSValue newClassObject(JSContext *ctx, Local<v8::Context> c, JSClassID id, Local<Value> proto, bool setProto)
{
    Local<v8::ObjectTemplate> t = Local<v8::ObjectTemplate>::New(g_iso, ctx->classTemplate);
    Local<v8::Object> o;
    v8::TryCatch tc(g_iso);
    if (!t->NewInstance(c).ToLocal(&o)) return caught(ctx, tc);
    ObjRec *rec = new ObjRec;
    rec->id = id;
    o->SetAlignedPointerInInternalField(0, rec);
    rec->weak.Reset(g_iso, o);
    rec->weak.SetWeak(rec, finalizeFirstPass, v8::WeakCallbackType::kParameter);
    if (setProto && (proto->IsObject() || proto->IsNull())) {
        if (o->SetPrototype(c, proto).IsNothing()) return caught(ctx, tc);
    }
    return fromOwned(o);
}

// ---- misc helpers ---------------------------------------------------------------------------

bool objectOf(JSContext *ctx, Local<v8::Context> c, JSValueConst v, Local<v8::Object> *out, const char *what)
{
    Local<Value> l = toLocal(v);
    if (l->IsObject()) {
        *out = l.As<v8::Object>();
        return true;
    }
    if (l->IsNullOrUndefined()) {
        char buf[256];
        snprintf(buf, sizeof buf, "cannot read property '%s' of %s", what ? what : "?",
                 l->IsNull() ? "null" : "undefined");
        throwMsg(ctx, kTypeError, buf);
        return false;
    }
    v8::TryCatch tc(g_iso);
    if (!l->ToObject(c).ToLocal(out)) {
        caught(ctx, tc);
        return false;
    }
    return true;
}

struct LocalArgs {
    Local<Value> stack[12];
    std::unique_ptr<Local<Value>[]> heap;
    Local<Value> *p = stack;
    LocalArgs(int argc, JSValueConst *argv)
    {
        if (argc > 12) {
            heap.reset(new Local<Value>[argc]);
            p = heap.get();
        }
        for (int i = 0; i < argc; ++i) p[i] = toLocal(argv[i]);
    }
};

int32_t doubleToInt32(double d)
{
    if (!isfinite(d)) return 0;
    if (d >= -2147483648.0 && d <= 2147483647.0) return (int32_t)d;
    d = fmod(trunc(d), 4294967296.0);
    if (d < 0) d += 4294967296.0;
    return (int32_t)(uint32_t)d;
}

void onMessage(Local<v8::Message> msg, Local<Value> error)
{
    v8::String::Utf8Value e(g_iso, error);
    v8::String::Utf8Value file(g_iso, msg->GetScriptResourceName());
    logf("[v8] uncaught: %s (%s:%d)", *e ? *e : "?", *file ? *file : "?",
         msg->GetLineNumber(g_iso->GetCurrentContext()).FromMaybe(0));
}

void onPromiseReject(v8::PromiseRejectMessage m)
{
    if (!g_rt || !g_rt->tracker || !g_ctx) return;
    int handled;
    switch (m.GetEvent()) {
    case v8::kPromiseRejectWithNoHandler: handled = 0; break;
    case v8::kPromiseHandlerAddedAfterReject: handled = 1; break;
    default: return;
    }
    v8::HandleScope hs(g_iso);
    Local<Value> reason = m.GetValue();
    if (reason.IsEmpty()) reason = v8::Undefined(g_iso);
    g_rt->tracker(g_ctx, fromBorrowed(m.GetPromise()), fromBorrowed(reason), handled, g_rt->trackerOpaque);
}

#if defined(__vita__) || defined(VITA)
// vita_main.cpp: logs, reports to the HardRPG launcher, returns to it.
extern "C" [[noreturn]] void hrpg_fatal(const char *what);
#define V8SHIM_FATAL(msg) hrpg_fatal(msg)
#else
#define V8SHIM_FATAL(msg) abort()
#endif

void onFatal(const char *location, const char *message)
{
    logf("[v8] FATAL %s: %s", location ? location : "?", message ? message : "?");
    char what[200];
    snprintf(what, sizeof what, "JavaScript engine error at %s: %s",
             location ? location : "?", message ? message : "?");
    V8SHIM_FATAL(what);
}

// The script memory limit is nearly reached: V8 ends the program at it, also
// with much memory left (Karryn's Prison after a long session). A little more
// room lets this frame finish; the frame loop then frees pictures and collects,
// and the old limit counts again once half of it is free. Off:
// ux0:/data/runtime_hard_script_limit.flag.
constexpr size_t kLimitStep = 8u << 20;
constexpr unsigned kLimitSteps = 3;
unsigned g_limitRaised = 0;
bool g_limitAsks = false;

bool hardScriptLimit()
{
#if defined(__vita__) || defined(VITA)
    static const char kFlag[] = "ux0:/data/runtime_hard_script_limit.flag";
    if (!vita_mem::ux0DataMayExist(kFlag)) return false;
    FILE *f = fopen(kFlag, "rb");
    if (f) fclose(f);
    return f != nullptr;
#else
    return getenv("FH_HARD_LIMIT") != nullptr;
#endif
}

size_t onNearLimit(void *, size_t current, size_t initial)
{
    g_limitAsks = true;
    if (current >= initial + kLimitSteps * kLimitStep) return current;
    ++g_limitRaised;
    logf("[v8] script memory limit %uMB nearly reached: %uMB for now, cleaning up after this frame",
         (unsigned)(current >> 20), (unsigned)((current + kLimitStep) >> 20));
    return current + kLimitStep;
}

void onOOM(const char *location, const v8::OOMDetails &details)
{
    logf("[v8] OUT OF MEMORY at %s (%s heap)%s%s", location ? location : "?",
         details.is_heap_oom ? "JS" : "C++", details.detail ? ": " : "",
         details.detail ? details.detail : "");
    char what[200];
    snprintf(what, sizeof what, "JavaScript engine out of memory (%s heap) at %s",
             details.is_heap_oom ? "JS" : "C++", location ? location : "?");
    V8SHIM_FATAL(what);
}

const char *typedArrayCtor(JSTypedArrayEnum t)
{
    switch (t) {
    case JS_TYPED_ARRAY_UINT8C: return "Uint8ClampedArray";
    case JS_TYPED_ARRAY_INT8: return "Int8Array";
    case JS_TYPED_ARRAY_UINT8: return "Uint8Array";
    case JS_TYPED_ARRAY_INT16: return "Int16Array";
    case JS_TYPED_ARRAY_UINT16: return "Uint16Array";
    case JS_TYPED_ARRAY_INT32: return "Int32Array";
    case JS_TYPED_ARRAY_UINT32: return "Uint32Array";
    case JS_TYPED_ARRAY_BIG_INT64: return "BigInt64Array";
    case JS_TYPED_ARRAY_BIG_UINT64: return "BigUint64Array";
    case JS_TYPED_ARRAY_FLOAT16: return "Float16Array";
    case JS_TYPED_ARRAY_FLOAT32: return "Float32Array";
    case JS_TYPED_ARRAY_FLOAT64: return "Float64Array";
    }
    return "Uint8Array";
}

// Route large JS ArrayBuffers (>= 256 KB) through global operator new(nothrow)
// so Vita routes them to the zero-fragmentation kernel MMU allocator (vita_mem)
// with automatic cache reclaim instead of exhausting the 200 MB newlib heap.
#ifndef VITA
// Tests: no more than this many bytes for the buffers of scripts.
extern "C" { size_t hrpg_test_buffer_limit = SIZE_MAX; std::atomic<size_t> hrpg_test_buffer_bytes{0}; }
#endif
class HrpgArrayBufferAllocator final : public v8::ArrayBuffer::Allocator {
public:
    void *Allocate(size_t length) override {
        void *p = AllocateUninitialized(length);
        if (p && length) memset(p, 0, length);
        return p;
    }
    void *AllocateUninitialized(size_t length) override {
#ifndef VITA
        if (hrpg_test_buffer_bytes + length > hrpg_test_buffer_limit) return nullptr;
        hrpg_test_buffer_bytes += length;
#endif
        return ::operator new(length ? length : 1, std::nothrow);
    }
    void Free(void *data, size_t length) override {
#ifndef VITA
        hrpg_test_buffer_bytes -= length;
#endif
        (void)length;
        ::operator delete(data);
    }
};

void freeMallocBacking(void *data, size_t, void *) { ::operator delete(data); }

struct ArrayBufferOwner {
    JSFreeArrayBufferDataFunc *fn;
    void *opaque;
};
void freeOwnedBacking(void *data, size_t, void *deleterData)
{
    ArrayBufferOwner *o = (ArrayBufferOwner *)deleterData;
    if (o->fn) o->fn(g_rt, o->opaque, data);
    delete o;
}

void dumpNativeProfile()
{
    const uint64_t now = nowUs();
    if (!g_profSince) {
        g_profSince = now;
        return;
    }
    const double sec = (now - g_profSince) / 1e6;
    if (sec < 10.0) return;
    std::vector<FnRec *> v;
    uint64_t totalUs = 0, totalCalls = 0;
    for (auto &kv : g_fns) {
        if (!kv.second->calls) continue;
        v.push_back(kv.second);
        totalUs += kv.second->us;
        totalCalls += kv.second->calls;
    }
    std::sort(v.begin(), v.end(), [](FnRec *a, FnRec *b) { return a->us > b->us; });
    logf("[native] %.1f s: JS->C %.0f calls/s, %.1f ms/s inside C; C->V8 per s: get %.0f set %.0f call %.0f "
         "tostring %.0f new %.0f toNumber %.0f",
         sec, totalCalls / sec, totalUs / 1000.0 / sec, g_cnt[kCntGet] / sec, g_cnt[kCntSet] / sec,
         g_cnt[kCntCall] / sec, g_cnt[kCntStr] / sec, g_cnt[kCntNew] / sec, g_cnt[kCntConv] / sec);
    for (size_t i = 0; i < v.size() && i < 25; ++i)
        logf("[native]   %-28s %8.0f calls/s %7.2f ms/s %6.2f us/call", v[i]->name.c_str(), v[i]->calls / sec,
             v[i]->us / 1000.0 / sec, (double)v[i]->us / v[i]->calls);
    for (FnRec *r : v) r->us = r->calls = 0;
    memset(g_cnt, 0, sizeof g_cnt);
    g_profSince = now;
}

}  // namespace

// ==== exported: value helpers =======================================================================

void jsv8_slot_release(JSV8Slot *s)
{
    if (s->kind & JSV8_SLOT_QUEUED) return;
    s->kind |= JSV8_SLOT_QUEUED;
    g_releaseQueue.push_back(s);
}

JSValue jsv8_dup_local(JSValueConst v) { return newRef(alias(v)); }

JS_BOOL jsv8_local_is(JSValueConst v, uint32_t kind)
{
    Local<Value> l = alias(v);
    switch (kind) {
    case JSV8_KIND_OBJECT: return l->IsObject();
    case JSV8_KIND_FUNCTION: return l->IsFunction();
    case JSV8_KIND_STRING: return l->IsString();
    case JSV8_KIND_ARRAY: return l->IsArray();
    }
    return 0;
}

JS_BOOL JS_IsFunction(JSContext *, JSValueConst val) { return jsv8_is(val, JSV8_KIND_FUNCTION); }
int JS_IsArray(JSContext *, JSValueConst val) { return jsv8_is(val, JSV8_KIND_ARRAY); }

// ==== runtime / context ================================================================================


// Takes `name` out of the flags; true when it was there.
static bool takeOurFlag(std::string &text, const char *name)
{
    bool found = false;
    for (size_t at; (at = text.find(name)) != std::string::npos; found = true)
        text.erase(at, strlen(name));
    if (found) (g_ourFlags += ' ') += name;
    return found;
}

void JS_V8_SetFlags(const char *flags)
{
    if (!flags) return;
    // Ours, not V8's (V8 stops reading at a flag it does not know), to compare
    // on the same build:
    std::string text = flags;
    // collects as before
    if (takeOurFlag(text, "--hrpg-old-gc")) g_oldGc = true;
    // sweeps everything in one go when the next marking starts
    if (takeOurFlag(text, "--hrpg-sweep-at-once")) g_sweepSome = false;
    // a collection in steps starts before the last one is swept, and slow
    // frames give it 60 ms
    if (takeOurFlag(text, "--hrpg-old-steps")) g_oldSteps = true;
    // the next collection may start 5 s after the last, however much memory is left
    if (takeOurFlag(text, "--hrpg-short-rest")) g_shortRest = true;
    // clean-ups start as early with plenty of memory left as with little
    if (takeOurFlag(text, "--hrpg-early-cleanups")) g_earlyCleanups = true;
    // a scene change stops the game for all that such a change took in 20 s
    if (takeOurFlag(text, "--hrpg-old-scene-stop")) g_oldSceneStop = true;
    // V8 stops the game when no memory is left outside the game heap
    const bool never = takeOurFlag(text, "--hrpg-no-heap-pages");
    const bool first = takeOurFlag(text, "--hrpg-heap-pages-first");   // for tests
#if defined(__vita__) || defined(VITA)
    if (&v8_vita_heap_pages && (never || first)) v8_vita_heap_pages = never ? 0 : 2;
#else
    (void)never;
    (void)first;
#endif
    // small collections read the whole marking queue
    if (takeOurFlag(text, "--hrpg-slow-queue") && &hrpg_v8_switches) hrpg_v8_switches |= 1;
    // marking takes as much of the script's time as V8 likes
    if (takeOurFlag(text, "--hrpg-mark-in-script")) g_markInScript = true;
    // marking reads the clock for every second object, as in V8
    if (takeOurFlag(text, "--hrpg-clock-per-object") && &hrpg_v8_switches) hrpg_v8_switches |= 4;
    // the shared property lookup table behaves like V8's own size
    if (takeOurFlag(text, "--hrpg-small-lookup") && &hrpg_v8_switches) hrpg_v8_switches |= 2;
    // optimized code stays as long as its function lives, as in V8
    if (takeOurFlag(text, "--hrpg-keep-cold-code")) g_codeTrials = false;
    // logs what the code window holds after each full collection
    if (takeOurFlag(text, "--hrpg-code-census")) g_codeCensus = true;
    // and what keeps the optimized part alive: walks the whole heap each time
    if (takeOurFlag(text, "--hrpg-code-holders")) g_codeHolders = true;
    // logs where the script is while a frame takes longer than 0.3 s
    if (takeOurFlag(text, "--hrpg-slow-stacks")) g_slowStacks = true;
    g_flags += ' ';
    g_flags += text;
}

void JS_V8_SetLogger(void (*log)(const char *msg)) { g_log = log; }

void JS_V8_AdjustExternalMemory(JSContext *, int64_t delta)
{
    if (g_iso) g_iso->AdjustAmountOfExternalAllocatedMemory(delta);
}

extern "C" size_t _ZN2v88internal4Heap25CommittedMemoryExecutableEv(void *heap);

static void codeWindow(v8::Isolate *iso, size_t *used, size_t *pages)
{
    *used = *pages = 0;
    for (size_t i = 0; i < iso->NumberOfHeapSpaces(); ++i) {
        v8::HeapSpaceStatistics sp;
        if (!iso->GetHeapSpaceStatistics(&sp, i) || strncmp(sp.space_name(), "code_", 5)) continue;
        *used += sp.space_used_size();
        *pages += sp.space_size();
    }
}

// Before a full collection marks: what it does with optimized code. V8 frees
// that only with its function, so a long game fills the window with code that
// ran once. From two thirds of the window on, a collection puts all of it on
// trial (marking-visitor-inl.h): what is not called until the next one goes.
// Collections that follow within 10 s, and all others, keep what is on trial.
static uint64_t g_trialUs = 0;
static uint64_t codeWaitUs(unsigned seconds)
{
#ifndef VITA
    // Tests: a PC plays several times as many frames in the same time.
    static const char *faster = getenv("FH_CODE_FASTER");
    if (faster) return seconds * 1000000ull / (unsigned)atoi(faster);
#endif
    return seconds * 1000000ull;
}
static size_t g_codePagesAfterGc = 0;     // code pages after the last full collection
static void chooseCodeTrial(v8::Isolate *iso)
{
    if (!&hrpg_v8_code_trial) return;
    hrpg_v8_code_trial = 0;
    hrpg_v8_trial_functions = 0;
    size_t used, pages;
    codeWindow(iso, &used, &pages);
    if (g_codeCensus && &hrpg_v8_trial_returned)
        logf("[v8-code] before: used %u KB, pages %u KB, called again since the trial: %u", (unsigned)(used >> 10),
             (unsigned)(pages >> 10), hrpg_v8_trial_returned);
    hrpg_v8_trial_returned = 0;
    if (!g_codeTrials || !g_codeRangeLimit) return;
    const uint64_t now = shimNowUs();
    const bool filling = pages > g_codeRangeLimit / 3 * 2;
    if (filling && (!g_trialUs || now - g_trialUs > codeWaitUs(10))) {
        hrpg_v8_code_trial = 1;
        g_trialUs = now;
    } else {
        hrpg_v8_code_trial = 2;
    }
}

static void logCodeWindow(v8::Isolate *iso)
{
    if (g_codeHeap) g_codePagesAfterGc = _ZN2v88internal4Heap25CommittedMemoryExecutableEv(g_codeHeap);
    if (!g_codeCensus) return;
    size_t used, pages;
    codeWindow(iso, &used, &pages);
    logf("[v8-code] used %u KB, pages %u KB, mode %u, on trial %u functions, refused so far %u",
         (unsigned)(used >> 10), (unsigned)(pages >> 10),
         &hrpg_v8_code_trial ? hrpg_v8_code_trial : 0,
         &hrpg_v8_trial_functions ? hrpg_v8_trial_functions : 0, g_codeRefused.load());
    if (!hrpg_v8_code_census || !g_heap) return;
    unsigned bytes[16] = {}, counts[16] = {}, dead = 0;
    hrpg_v8_code_census(g_heap, bytes, counts, &dead);
    char line[300];
    int n = 0;
    for (int k = 0; k < 16; ++k)
        if (counts[k] && n < 250)
            n += snprintf(line + n, sizeof(line) - n, "%s %u KB (%u), ", hrpg_v8_code_kind(k), bytes[k] >> 10, counts[k]);
    logf("[v8-code] %sdeoptimized %u KB", line, dead >> 10);
}

// Room runs out at 14.2 of 15.5 MB, and functions refused then stay slow for a
// while. So start a collection in steps before that: from four fifths on, when
// a megabyte was added since the last one.
static bool codeWindowFilling()
{
    if (!g_codeTrials || !&hrpg_v8_code_trial || !g_codeRangeLimit || !g_codeHeap || g_marking) return false;
    const size_t pages = _ZN2v88internal4Heap25CommittedMemoryExecutableEv(g_codeHeap);
    return pages > g_codeRangeLimit / 5 * 4 && pages >= g_codePagesAfterGc + (1u << 20);
}

static int64_t scriptMemory(v8::Isolate *iso)
{
    v8::HeapStatistics h;
    iso->GetHeapStatistics(&h);
    return (int64_t)h.used_heap_size() + (int64_t)h.external_memory();
}

// During a collection V8 sets how far the script heap may grow before the next
// one starts by itself: about 30 %. Termina used that up with every map change
// or two, and paid for it while the map was played. With plenty of memory left
// (gc_rules.h, growPercent) it may grow by 60 or 100 %. When memory gets short
// later, our rules start one. The flag is back at its default after each collection: the
// code cache is only accepted with the flags it was written with.
static int g_growPercent = 0;
static void letHeapGrow(bool on)
{
    static int is = 0;
    const int percent = on && !g_earlyCleanups ? g_growPercent : 0;
    if (percent == is) return;
    is = percent;
    v8::V8::SetFlagsFromString(("--heap-growing-percent=" + std::to_string(percent)).c_str());
}

// What marking cost in the full collection that just ended.
static void logMarking()
{
    if (!hrpg_v8_mark_us) return;
    static uint64_t us[3], bytes[3];
    static unsigned objects[3], steps[3];
    static const char *const kWhere[3] = {"between frames", "in script", "stopped"};
    char line[320];
    int n = 0;
    line[0] = 0;
    for (int i = 0; i < 3; ++i) {
        n += snprintf(line + n, sizeof(line) - n, "%s %s: %.0f ms, %.1f MB, %u objects, %u steps", i ? " |" : "",
                      kWhere[i], (hrpg_v8_mark_us[i] - us[i]) / 1000.0,
                      (hrpg_v8_mark_bytes[i] - bytes[i]) / 1048576.0,
                      hrpg_v8_mark_objects[i] - objects[i], hrpg_v8_mark_steps[i] - steps[i]);
        us[i] = hrpg_v8_mark_us[i];
        bytes[i] = hrpg_v8_mark_bytes[i];
        objects[i] = hrpg_v8_mark_objects[i];
        steps[i] = hrpg_v8_mark_steps[i];
    }
    logf("[v8-marking]%s", line);
    logf("[v8-marking] in script, frames with the limit: %.0f ms in %u, longest %.1f | without: %.0f ms in %u, longest %.1f",
         g_markFrames[0].us / 1000.0, g_markFrames[0].frames, g_markFrames[0].longestUs / 1000.0,
         g_markFrames[1].us / 1000.0, g_markFrames[1].frames, g_markFrames[1].longestUs / 1000.0);
    for (auto &f : g_markFrames) f = {};
}

JSRuntime *JS_NewRuntime(void)
{
    if (g_rt) return nullptr;   // one isolate per process
    if (!g_platform) {
#if defined(__vita__) || defined(VITA)
        // Pin the main V8 game thread exclusively to Core 0; V8 background
        // compiler & parallel-scavenge workers (and engine audio/IO/image/render
        // threads) run on Cores 1 and 2 so Core 0 is never preempted mid-frame.
        // Concurrent TurboFan + Turboshaft + Maglev + parallel Scavenge run on
        // Cores 1-2; concurrent marking/sweeping stay off because they acquire
        // CodePageHeaderModificationScope (Vita's exclusive VM domain) while
        // Core 0 may request a safepoint. Keep compiled bytecode & baseline
        // code across GCs, drop --always-sparkplug so the 14 MB RX code range
        // focuses on hot Maglev/TurboFan code, lower post-IC tier-up delay for
        // per-frame loops, and widen polymorphic ICs to 6 for RPG Maker
        // Sprite/Window/Character subclass loops.
        int mainAffRc = sceKernelChangeThreadCpuAffinityMask(0, SCE_KERNEL_CPU_MASK_USER_0);
        logf("[v8-main] pinned tid=0x%x core=0 aff_rc=%d",
             (unsigned)sceKernelGetThreadId(), mainAffRc);
        std::string flags = "--no-concurrent-marking --no-concurrent-sweeping "
                            "--no-parallel-marking --no-parallel-compaction "
                            "--no-parallel-pointer-update --no-parallel-weak-ref-clearing "
                            "--parallel-scavenge "
                            "--expose-gc --no-memory-reducer "
                            "--no-flush-bytecode --flush-baseline-code --bytecode-old-age=3 "
                            "--max-opt=3 --max-semi-space-size=2 "
                            "--no-always-sparkplug "
                            "--no-maglev-build-code-on-background "
                            "--maglev-inline-api-calls "
                            "--invocation-count-for-feedback-allocation=4 "
                            "--invocation-count-for-maglev=60 --invocation-count-for-maglev-osr=30 "
                            "--invocation-count-for-turbofan=400 "
                            "--minimum-invocations-after-ic-update=120 "
                            "--max-inlined-bytecode-size-cumulative=1380 "
                            "--max-valid-polymorphic-map-count=6 "
                            "--no-baseline-batch-compilation "
                            // V8's own CHECK failures call abort() (reported
                            // to the launcher) instead of trapping the CPU.
                            "--no-hard-abort --no-freeze-flags-after-init" + g_flags;
        g_platform = v8::platform::NewDefaultPlatform(2);
#else
        std::string flags = "--expose-gc --no-freeze-flags-after-init" + g_flags;
        g_platform = v8::platform::NewDefaultPlatform();
#endif
        v8::V8::SetFlagsFromString(flags.c_str());
        v8::V8::InitializePlatform(compilePlatform());
        v8::V8::Initialize();
        logf("[v8] V8 %s, flags:%s", v8::V8::GetVersion(), flags.c_str());
        // Two runs can only be compared when this line shows what differs.
        logf("[v8] our switches:%s", g_ourFlags.empty() ? " none" : g_ourFlags.c_str());
    }
    JSRuntime *rt = new JSRuntime;
    rt->allocator = new HrpgArrayBufferAllocator();
    v8::Isolate::CreateParams params;
    params.array_buffer_allocator = rt->allocator;
#if defined(__vita__) || defined(VITA)
    // Inside the V8 data region (v8_vita_data_bytes, 136 MB in vita_main.cpp).
    params.constraints.set_code_range_size_in_bytes(kCodeRangeBytes);
    g_codeRangeLimit = kCodeRangeBytes;
    params.constraints.set_max_old_generation_size_in_bytes(112u << 20);
#else
    if (const char *mb = getenv("FH_HEAP_MB"))   // tests: a small script memory limit
        params.constraints.set_max_old_generation_size_in_bytes((size_t)atoi(mb) << 20);
    // Tests: a code range as small as the Vita's (V8's minimum is 3 MB).
    if (const char *mb = getenv("FH_CODE_RANGE_MB")) {
        params.constraints.set_code_range_size_in_bytes((size_t)atoi(mb) << 20);
        if (!getenv("FH_CODE_RETRY")) g_codeRangeLimit = (size_t)atoi(mb) << 20;
    }
#endif
    rt->iso = v8::Isolate::New(params);
    // GC time, for the runtime's per-frame split (JS_HrpgGcStats).
    rt->iso->AddGCPrologueCallback([](v8::Isolate *iso, v8::GCType type, v8::GCCallbackFlags) {
        g_gcStartUs = shimNowUs();
        g_gcStartType = (int)type;
        letHeapGrow(type == v8::kGCTypeMarkSweepCompact || type == v8::kGCTypeScavenge);
        if (type == v8::kGCTypeIncrementalMarking ||
            (type == v8::kGCTypeMarkSweepCompact && !g_marking)) chooseCodeTrial(iso);
        if (type == v8::kGCTypeIncrementalMarking) {
            g_marking = true;
            g_markStartUs = g_gcStartUs;
        }
        if (type == v8::kGCTypeIncrementalMarking || type == v8::kGCTypeMarkSweepCompact) g_startWaits = false;
        if (type == v8::kGCTypeMarkSweepCompact) g_fullGcBefore = scriptMemory(iso);
    });
    rt->iso->AddGCEpilogueCallback([](v8::Isolate *iso, v8::GCType type, v8::GCCallbackFlags flags) {
        letHeapGrow(false);
        if (type == v8::kGCTypeMarkSweepCompact) {
            g_marking = false;
            g_sweepLeft = true;
            g_fullGcFreed = g_fullGcBefore - scriptMemory(iso);
            ++g_fullGcCount;
            logCodeWindow(iso);
            logMarking();
        }
        if (!g_gcStartUs) return;
        const uint64_t us = shimNowUs() - g_gcStartUs;
        g_gcStartUs = 0;
        if (type == v8::kGCTypeScavenge) { g_gcMinorUs += us; ++g_gcMinorCount; }
        else { g_gcMajorUs += us; ++g_gcMajorCount; }
        if (type == v8::kGCTypeMarkSweepCompact) g_codeNoRoom = false;
        // Long pauses only: what kind of GC it was and why (flags: 0x2 forced,
        // 0x8 synchronous weak callbacks, 0x10 all available garbage,
        // 0x20 all external memory, 0x40 idle). Types: 1 scavenge,
        // 2 minor mark-sweep, 4 mark-compact, 8 incremental marking, 16 weak callbacks.
        if (us >= 100000) {
            unsigned zoneUsed, zonePeak;
            zoneMemory(&zoneUsed, &zonePeak);
            v8::HeapStatistics h;
            iso->GetHeapStatistics(&h);
#ifdef VITA
            // The code window is small and separate: a full one shows here.
            unsigned used = 0, committed = 0, large = 0;
            for (size_t i = 0; i < iso->NumberOfHeapSpaces(); ++i) {
                v8::HeapSpaceStatistics sp;
                if (!iso->GetHeapSpaceStatistics(&sp, i)) continue;
                if (!strcmp(sp.space_name(), "code_space")) {
                    used = sp.space_used_size() >> 10;
                    committed = sp.space_size() >> 10;
                } else if (!strcmp(sp.space_name(), "code_large_object_space")) {
                    large = sp.space_size() >> 10;
                }
            }
            logf("[v8-gc-why] started_for=%d finished_for=%d code_used=%uKB code_committed=%uKB "
                 "code_large=%uKB code_range=%uKB v8_data=%uMB",
                 g_gcReason, g_gcFinishReason, used, committed, large, kCodeRangeBytes >> 10,
                 (unsigned)(v8_vita_data_live_bytes() >> 20));
#endif
            logf("[v8-gc] pause_ms=%.1f type=%d/%d flags=0x%x used=%.1fMB total=%.1fMB external=%.1fMB zone=%uKB zone_peak=%uKB",
                 us / 1000.0, g_gcStartType, (int)type, (unsigned)flags,
                 h.used_heap_size() / 1048576.0, h.total_heap_size() / 1048576.0,
                 h.external_memory() / 1048576.0,
                 zoneUsed * 32, zonePeak * 32);
        }
    });
    g_iso = rt->iso;
    g_rt = rt;
    g_iso->Enter();
    g_iso->SetMicrotasksPolicy(v8::MicrotasksPolicy::kExplicit);
    g_iso->SetFatalErrorHandler(onFatal);
    g_iso->SetOOMErrorHandler(onOOM);
    if (!hardScriptLimit()) {
        g_iso->AddNearHeapLimitCallback(onNearLimit, nullptr);
        g_iso->AutomaticallyRestoreInitialHeapLimit(0.5);
    }
    g_iso->AddMessageListener(onMessage);
    g_atoms.emplace_back();   // atom 0 = JS_ATOM_NULL
#if defined(__vita__) || defined(VITA)
    if (vita_mem::ux0DataMayExist("ux0:/data/v8runtime_native_prof.flag")) {
        if (FILE *pf = fopen("ux0:/data/v8runtime_native_prof.flag", "rb")) {
            fclose(pf);
            g_nativeProf = true;
        }
    }
#else
    g_nativeProf = getenv("V8SHIM_NATIVE_PROF") != nullptr;
#endif
    if (g_nativeProf) logf("[native] native-call profile on");
    return rt;
}

void JS_FreeRuntime(JSRuntime *rt)
{
    if (!rt) return;
    for (KeyEntry &e : g_keys) {
        e.key.Reset();
        e.ptr = nullptr;
    }
    g_atoms.clear();
    g_atomIds.clear();
    for (auto &kv : g_fns) kv.second->ext.Reset();
    for (ClassRec &cr : g_classes) {
        JS_FreeValue(nullptr, cr.proto);
        cr.proto = JS_NULL;
    }
    rt->iso->Exit();
    rt->iso->Dispose();
    delete rt->allocator;
    g_iso = nullptr;
    g_rt = nullptr;
    delete rt;
}

void JS_SetMemoryLimit(JSRuntime *, size_t) {}     // V8: set by the isolate constraints
void JS_SetMaxStackSize(JSRuntime *, size_t) {}    // V8: --stack-size

void JS_HrpgGcStats(uint64_t *minorUs, uint32_t *minorCount,
                    uint64_t *majorUs, uint32_t *majorCount) {
    *minorUs = g_gcMinorUs; *minorCount = g_gcMinorCount;
    *majorUs = g_gcMajorUs; *majorCount = g_gcMajorCount;
}

void JS_HrpgFinalizerStats(uint64_t *us, uint32_t *count)
{
    *us = g_finalUs;
    *count = g_finalCount;
}

int JS_V8_StackSummary(char *buf, int len)
{
    // Up to 5 innermost JS frames as "fn@file:line < ..." (empty outside JS).
    if (!g_iso || len <= 0) return 0;
    buf[0] = 0;
    v8::HandleScope hs(g_iso);
    Local<v8::StackTrace> st = v8::StackTrace::CurrentStackTrace(g_iso, 5);
    int n = 0;
    for (int i = 0; i < st->GetFrameCount() && n < len - 1; i++) {
        Local<v8::StackFrame> f = st->GetFrame(g_iso, i);
        v8::String::Utf8Value fn(g_iso, f->GetFunctionName());
        v8::String::Utf8Value file(g_iso, f->GetScriptName());
        const char *base = *file ? strrchr(*file, '/') : nullptr;
        n += snprintf(buf + n, len - n, "%s%s@%s:%d", i ? " < " : "",
                      *fn && **fn ? *fn : "?", base ? base + 1 : (*file ? *file : "?"),
                      f->GetLineNumber());
        if (n >= len) { n = len - 1; break; }
    }
    return n;
}

// The code cache. On the PC only for tests, in the folder FH_CODE_CACHE.
#if defined(__vita__) || defined(VITA)
static const char kCodeCacheDir[] = "ux0:/data/hardrpg/v8cache";
#else
static const char *const kCodeCacheDir = getenv("FH_CODE_CACHE");
#endif
// ux0:/data/v8runtime_no_code_cache.flag turns the code cache off.
// Evaluated lazily after preloadUx0DataIndex() so process init avoids a FAT32 scan.
static bool codeCacheOff() {
#if !defined(__vita__) && !defined(VITA)
    return !kCodeCacheDir;
#else
    static int off = -1;
    if (off < 0) {
        if (!vita_mem::ux0DataMayExist("ux0:/data/v8runtime_no_code_cache.flag")) {
            off = 0;
        } else {
            FILE *f = fopen("ux0:/data/v8runtime_no_code_cache.flag", "rb");
            if (f) fclose(f);
            off = f != nullptr ? 1 : 0;
        }
    }
    return off == 1;
#endif
}
static void makeCacheDir() {
#if defined(__vita__) || defined(VITA)
    mkdir("ux0:/data/hardrpg", 0777);
#endif
    mkdir(kCodeCacheDir, 0777);
}
// On the Vita: beside the audio and picture workers, never on the game's core.
static void onCacheCore(int priority) {
#if defined(__vita__) || defined(VITA)
    sceKernelChangeThreadCpuAffinityMask(0, SCE_KERNEL_CPU_MASK_USER_2);
    sceKernelChangeThreadPriority(0, priority);
#else
    (void)priority;
#endif
}
#if !defined(__vita__) && !defined(VITA)
// The few Vita file calls the cache uses.
typedef int SceUID;
typedef unsigned SceSize;
typedef off_t SceOff;
enum { SCE_O_RDONLY = O_RDONLY, SCE_O_WRONLY = O_WRONLY, SCE_O_CREAT = O_CREAT, SCE_O_TRUNC = O_TRUNC,
       SCE_SEEK_SET = SEEK_SET, SCE_SEEK_END = SEEK_END };
static int sceIoOpen(const char *p, int f, int m) { return open(p, f, m); }
static int sceIoClose(int fd) { return close(fd); }
static int sceIoWrite(int fd, const void *p, unsigned n) { return (int)write(fd, p, n); }
static int sceIoRead(int fd, void *p, unsigned n) { return (int)read(fd, p, n); }
static off_t sceIoLseek(int fd, off_t o, int w) { return lseek(fd, o, w); }
#endif

using V8PackKey = code_pack::Key;
using V8PackKeyHash = code_pack::KeyHash;
using V8PackSpan = code_pack::Span;

static bool g_packActive = false;
static bool g_packDirty = false;
static std::string g_packPath;
static std::vector<uint8_t> g_packBuf;
static code_pack::Index g_packIndex, g_packUsed;  // used: by a script of this start
static std::unordered_map<V8PackKey, std::vector<uint8_t>, V8PackKeyHash> g_packNew;
static uint32_t g_packHits = 0;
static uint32_t g_packMisses = 0;
static uint32_t g_packRejected = 0;

// Async pack preload state (overlaps SD read with vglInit/shader setup on Core 2).
static pthread_t g_packPreloadThread{};
static bool g_packPreloadRunning = false;
static std::string g_packPreloadPath;
static std::vector<uint8_t> g_packPreloadBuf;
static std::unordered_map<V8PackKey, V8PackSpan, V8PackKeyHash> g_packPreloadIndex;
static bool g_packPreloadFound = false;
static uint64_t g_packPreloadReadUs = 0;

// Deferred contiguous pack flush state (written on Core 2 after Scene_Boot).
static std::string g_packFlushPath;
static std::vector<uint8_t> g_packFlushBuf;
static pthread_t g_packFlushThread{};
static bool g_packFlushRunning = false;

static void writeAllSce(SceUID fd, const uint8_t *p, size_t n, bool &ok) {
    size_t sent = 0;
    while (sent < n) {
        const size_t chunk = std::min<size_t>(n - sent, 4u * 1024u * 1024u);
        const int w = sceIoWrite(fd, p + sent, (SceSize)chunk);
        if (w <= 0) { ok = false; return; }
        sent += (size_t)w;
    }
}

static bool loadPackFromDisk(const char *path, std::vector<uint8_t> &outBuf, code_pack::Index &outIdx) {
    outBuf.clear();
    outIdx.clear();
    SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
    if (fd < 0) return false;
    const SceOff sz = sceIoLseek(fd, 0, SCE_SEEK_END);
    if (sz >= (SceOff)code_pack::kHeader && sz <= (SceOff)code_pack::kMaxRead) {
        sceIoLseek(fd, 0, SCE_SEEK_SET);
        outBuf.resize((size_t)sz);
        size_t got = 0;
        while (got < (size_t)sz) {
            const size_t chunk = std::min<size_t>((size_t)sz - got, 4u * 1024u * 1024u);
            const int r = sceIoRead(fd, outBuf.data() + got, (SceSize)chunk);
            if (r <= 0) break;
            got += (size_t)r;
        }
        unsigned damaged = 0;
        outIdx = code_pack::parse(outBuf.data(), got, damaged);
        if (damaged) logf("[v8-pack] %u damaged entries left out", damaged);
        if (outIdx.empty()) std::vector<uint8_t>().swap(outBuf);
    }
    sceIoClose(fd);
    return true;
}

static void *packPreloadWorker(void *) {
    onCacheCore(176);
    const uint64_t t0 = shimNowUs();
    g_packPreloadFound = loadPackFromDisk(g_packPreloadPath.c_str(),
                                          g_packPreloadBuf, g_packPreloadIndex);
    g_packPreloadReadUs = shimNowUs() - t0;
    return nullptr;
}

void JS_V8_PreloadCodeCachePackAsync(const char *packKey) {
    if (g_packPreloadRunning || codeCacheOff() || !packKey || !packKey[0]) return;
    char path[180];
    snprintf(path, sizeof path, "%s/pack-%s.bin", kCodeCacheDir, packKey);
    g_packPreloadPath = path;
    g_packPreloadFound = false;
    g_packPreloadReadUs = 0;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64 * 1024);
    if (pthread_create(&g_packPreloadThread, &attr, packPreloadWorker, nullptr) == 0) {
        g_packPreloadRunning = true;
    } else {
        g_packPreloadPath.clear();
    }
    pthread_attr_destroy(&attr);
}

static void *packFlushWorker(void *) {
    onCacheCore(182);
    const uint64_t t0 = shimNowUs();
    bool ok = false;
    const size_t totalBytes = g_packFlushBuf.size();
    if (!g_packFlushPath.empty() && totalBytes > 0) {
        makeCacheDir();
        std::string tmp = g_packFlushPath + ".tmp";
        SceUID fd = sceIoOpen(tmp.c_str(), SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
        if (fd >= 0) {
            ok = true;
            writeAllSce(fd, g_packFlushBuf.data(), totalBytes, ok);
            sceIoClose(fd);
            if (ok) {
                remove(g_packFlushPath.c_str());
                if (rename(tmp.c_str(), g_packFlushPath.c_str()) != 0) {
                    remove(tmp.c_str());
                    ok = false;
                }
            } else {
                remove(tmp.c_str());
            }
        }
    }
    const uint64_t t1 = shimNowUs();
    logf("[v8-pack] bg-flush wrote=%uKB ms=%.1f ok=%d",
         (unsigned)(totalBytes >> 10), (t1 - t0) / 1000.0, ok ? 1 : 0);
    std::vector<uint8_t>().swap(g_packFlushBuf);
    g_packFlushPath.clear();
    return nullptr;
}

void JS_V8_TriggerPendingCodeCacheFlush(void) {
    if (g_packFlushRunning || g_packFlushBuf.empty() || g_packFlushPath.empty()) return;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64 * 1024);
    if (pthread_create(&g_packFlushThread, &attr, packFlushWorker, nullptr) == 0) {
        g_packFlushRunning = true;
    } else {
        // Fallback: write inline if thread creation fails.
        packFlushWorker(nullptr);
    }
    pthread_attr_destroy(&attr);
}

void JS_V8_WaitPendingCodeCacheFlush(void) {
    if (!g_packFlushRunning && !g_packFlushBuf.empty()) {
        JS_V8_TriggerPendingCodeCacheFlush();
    }
    if (g_packFlushRunning) {
        pthread_join(g_packFlushThread, nullptr);
        g_packFlushRunning = false;
    }
}

void JS_V8_BeginCodeCachePack(const char *packKey) {
    JS_V8_WaitPendingCodeCacheFlush();
    g_packActive = false;
    g_packDirty = false;
    g_packHits = g_packMisses = g_packRejected = 0;
    g_packBuf.clear();
    g_packIndex.clear();
    g_packUsed.clear();
    g_packNew.clear();
    if (codeCacheOff() || !packKey || !packKey[0]) {
        if (g_packPreloadRunning) {
            pthread_join(g_packPreloadThread, nullptr);
            g_packPreloadRunning = false;
            std::vector<uint8_t>().swap(g_packPreloadBuf);
            std::unordered_map<V8PackKey, V8PackSpan, V8PackKeyHash>().swap(g_packPreloadIndex);
            g_packPreloadPath.clear();
        }
        return;
    }

    char path[180];
    snprintf(path, sizeof path, "%s/pack-%s.bin", kCodeCacheDir, packKey);
    g_packPath = path;
    g_packActive = true;

    const uint64_t tWait0 = shimNowUs();
    if (g_packPreloadRunning) {
        pthread_join(g_packPreloadThread, nullptr);
        g_packPreloadRunning = false;
        if (g_packPreloadPath == g_packPath) {
            const uint64_t waitUs = shimNowUs() - tWait0;
            g_packBuf.swap(g_packPreloadBuf);
            g_packIndex.swap(g_packPreloadIndex);
            g_packPreloadPath.clear();
            if (!g_packPreloadFound) {
                logf("[v8-pack] miss (new pack, preloaded wait_ms=%.1f) %s",
                     waitUs / 1000.0, path);
            } else {
                logf("[v8-pack] loaded %s entries=%u size=%uKB read_ms=%.1f wait_ms=%.1f",
                     path, (unsigned)g_packIndex.size(), (unsigned)(g_packBuf.size() >> 10),
                     g_packPreloadReadUs / 1000.0, waitUs / 1000.0);
            }
            return;
        }
        std::vector<uint8_t>().swap(g_packPreloadBuf);
        std::unordered_map<V8PackKey, V8PackSpan, V8PackKeyHash>().swap(g_packPreloadIndex);
        g_packPreloadPath.clear();
    }

    const uint64_t t0 = shimNowUs();
    if (!loadPackFromDisk(path, g_packBuf, g_packIndex)) {
        logf("[v8-pack] miss (new pack) %s", path);
        return;
    }
    const uint64_t t1 = shimNowUs();
    logf("[v8-pack] loaded %s entries=%u size=%uKB read_ms=%.1f",
         path, (unsigned)g_packIndex.size(), (unsigned)(g_packBuf.size() >> 10),
         (t1 - t0) / 1000.0);
}

void JS_V8_EndCodeCachePack(void) {
    if (!g_packActive) return;
    const uint64_t t0 = shimNowUs();
    size_t queuedBytes = 0;
    if (g_packDirty && !g_packPath.empty()) {
        // One contiguous buffer in RAM (~5 ms); the SD write waits for Core 2
        // after Scene_Boot completes (zero cold-boot stall + 1-3 big writes).
        try {
            g_packFlushBuf = code_pack::build(g_packIndex, g_packBuf, g_packNew);
            // Too large with what older versions of the scripts left behind.
            if (g_packFlushBuf.empty()) g_packFlushBuf = code_pack::build(g_packUsed, g_packBuf, g_packNew);
            g_packFlushPath = g_packFlushBuf.empty() ? std::string() : g_packPath;
            queuedBytes = g_packFlushBuf.size();
        } catch (...) {
            g_packFlushPath.clear();
            std::vector<uint8_t>().swap(g_packFlushBuf);
        }
    }
    const uint64_t t1 = shimNowUs();
    if (g_scriptTextBefore)
        logf("[v8] script text %uKB -> %uKB, outside the script heap, in %.0f ms",
             (unsigned)(g_scriptTextBefore >> 10), (unsigned)(g_scriptTextAfter >> 10), g_scriptTextMs);
    if (g_noteTags.functions || noteTagsOff())
        logf("[note-tags] %s: functions=%u notes=%u tests=%u", noteTagsOff() ? "off" : "on",
             g_noteTags.functions, g_noteTags.splits, g_noteTags.matches);
    logf("[v8-pack] end hits=%u misses=%u rejected=%u queued=%uKB flush_ms=%.1f",
         g_packHits, g_packMisses, g_packRejected,
         (unsigned)(queuedBytes >> 10), (t1 - t0) / 1000.0);
    std::vector<uint8_t>().swap(g_packBuf);
    code_pack::Index().swap(g_packIndex);
    code_pack::Index().swap(g_packUsed);
    std::unordered_map<V8PackKey, std::vector<uint8_t>, V8PackKeyHash>().swap(g_packNew);
    g_packPath.clear();
    g_packActive = false;
    g_packDirty = false;
}

static uint64_t g_pumpBudgetUs = 4000;   // V8 task time per frame (JS_V8_SetPumpBudgetUs)
static uint32_t g_pumpSaturated = 0;     // frames whose V8 tasks used the whole budget

uint32_t JS_V8_PumpSaturatedCount()
{
    return g_pumpSaturated;
}

void JS_V8_SetPumpBudgetUs(uint64_t us)
{
    g_pumpBudgetUs = us;
}

void JS_V8_FlushReleases(void) { flushReleases(); }

bool JS_V8_MarkingInSteps(void) { return g_marking; }

uint32_t JS_V8_FullGcCount(int64_t *freedBytes)
{
    if (freedBytes) *freedBytes = g_fullGcFreed;
    return g_fullGcCount;
}

void JS_V8_ScriptMemory(int64_t *now, int64_t *afterLast)
{
    *now = g_iso ? scriptMemory(g_iso) : 0;
    *afterLast = g_fullGcCount ? g_fullGcBefore - g_fullGcFreed : 0;
}

int JS_V8_PumpTasksNow(uint64_t budgetUs)
{
    if (!g_iso || !g_platform) return 0;
    const uint64_t start = shimNowUs();
    int ran = 0;
    while (shimNowUs() - start < budgetUs &&
           v8::platform::PumpMessageLoop(g_platform.get(), g_iso)) ++ran;
    return ran;
}

static void startMarking();

int JS_V8_SweepSome(uint64_t frameUs)
{
    // Marking may only start once every page of the last full collection is
    // swept. Without sweeper threads V8 did that all at once, at the start of
    // the next marking: 0.6 s in Karryn's Prison. Now each frame sweeps a page
    // or two (about 2 ms each), slow frames more, near-full frames only some.
    if (!g_sweepLeft || !g_sweepSome || g_marking || !g_heap || !hrpg_v8_sweep_pages) return 0;
    // With the next collection waiting it is quicker about it.
    static unsigned busy = 0;
    if (!g_startWaits && frameUs >= 8000 && frameUs < 20000 && ++busy % 3) return 0;
    const uint64_t budget = g_startWaits ? std::min<uint64_t>(std::max<uint64_t>(frameUs / 6, 2000), 15000)
                                         : std::min<uint64_t>(frameUs / 16, 15000);
    const uint64_t start = shimNowUs();
    int swept = 0;
    do {
        if (!hrpg_v8_sweep_pages(g_heap, 1)) {
            g_sweepLeft = false;
            break;
        }
        ++swept;
    } while (shimNowUs() - start < budget);
    g_sweepUs += shimNowUs() - start;
    if (!g_sweepLeft && g_startWaits) startMarking();
    return swept;
}

uint32_t JS_V8_LookupRefills(void) { return &hrpg_v8_stub_sets ? hrpg_v8_stub_sets : 0; }

// --hrpg-slow-stacks: a thread asks V8 every 100 ms of a slow frame where the
// script is. V8 answers at the next loop or function start, so a late answer
// means the time went into one native or engine call.
static std::atomic<uint64_t> g_frameStartUs{0};
static void slowStackAnswer(v8::Isolate *, void *asked)
{
    char stack[600];
    const uint64_t now = shimNowUs(), frame = g_frameStartUs.load();
    if (!JS_V8_StackSummary(stack, sizeof(stack))) stack[0] = 0;
    logf("[slow-stack] %u ms into the frame, answered after %u ms, lookups refilled %u: %s",
         (unsigned)((now - frame) / 1000), (unsigned)((now - (uint64_t)(uintptr_t)asked * 1000) / 1000),
         JS_V8_LookupRefills(), stack);
}
static void slowStackThread()
{
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const uint64_t frame = g_frameStartUs.load(), now = shimNowUs();
        if (frame && now > frame + 300000)
            g_iso->RequestInterrupt(slowStackAnswer, (void *)(uintptr_t)(now / 1000));
    }
}
// A frame starts: how long V8 may mark in it while the script allocates. V8
// does 5 ms at every 64 KB, without end: 32 ms in each frame of Snowman's
// Miracle (13.7 instead of 34 frames a second) and 0.45 s in the frames that
// build a battle in Karryn's Prison. The steps between frames take a sixth of
// the frame anyway; here it is as much again. No limit when memory is short or
// when marking took 30 s: then it has to end.
void JS_V8_MarkingShare(uint64_t lastFrameUs, bool memoryShort)
{
    if (!&hrpg_v8_alloc_mark_left_us) return;
    const uint64_t now = shimNowUs();
    // What the frame that just ended had of it, for the log.
    static uint64_t before = 0;
    const uint64_t took = hrpg_v8_mark_us[1] - before;
    before = hrpg_v8_mark_us[1];
    if (took) {
        auto &f = g_markFrames[hrpg_v8_alloc_mark_left_us < 0 || lastFrameUs >= 2000000];
        f.us += took;
        ++f.frames;
        f.longestUs = std::max(f.longestUs, took);
    }
    if (g_markInScript || memoryShort || (g_marking && now - g_markStartUs > 30000000)) {
        hrpg_v8_alloc_mark_left_us = -1;
        return;
    }
    hrpg_v8_alloc_mark_left_us = (int)std::min<uint64_t>(std::max<uint64_t>(lastFrameUs / 6, 3000), 15000);
    hrpg_v8_alloc_mark_until_us = (int64_t)now + 2000000;
}

void JS_V8_FrameStarts(void)
{
    if (!g_slowStacks || !g_iso) return;
    if (!g_frameStartUs.exchange(shimNowUs())) std::thread(slowStackThread).detach();
}

// v8::internal::Heap::StartIncrementalMarking(flags, reason, callback flags, collector)
// and FinalizeIncrementalMarkingAtomically(reason). The flags are one byte.
extern "C" void _ZN2v88internal4Heap23StartIncrementalMarkingENS_4base5FlagsINS0_6GCFlagEhhEENS0_23GarbageCollectionReasonENS_15GCCallbackFlagsENS0_16GarbageCollectorE(
    void *heap, uint8_t flags, int reason, int callbackFlags, int collector);
extern "C" void _ZN2v88internal4Heap36FinalizeIncrementalMarkingAtomicallyENS0_23GarbageCollectionReasonE(
    void *heap, int reason);
// v8::internal::EmbedderStackStateScope: tells V8, while it lives, that no
// JavaScript is running below. V8 takes "maybe" otherwise and then never
// compacts compiled code, so the code window stays full of half-empty pages.
extern "C" void _ZN2v88internal23EmbedderStackStateScopeC1EPNS0_4HeapENS0_24EmbedderStackStateOriginEN5cppgc18EmbedderStackStateE(
    void *scope, void *heap, int origin, int state);
extern "C" void _ZN2v88internal23EmbedderStackStateScopeD1Ev(void *scope);
namespace {
struct NoJsBelow {
    alignas(8) char scope[48];   // Heap*, state, optional origin: 16 or 24 bytes
    explicit NoJsBelow(void *heap) {
        _ZN2v88internal23EmbedderStackStateScopeC1EPNS0_4HeapENS0_24EmbedderStackStateOriginEN5cppgc18EmbedderStackStateE(
            scope, heap, 1 /* explicit */, 1 /* no heap pointers */);
    }
    ~NoJsBelow() { _ZN2v88internal23EmbedderStackStateScopeD1Ev(scope); }
};
constexpr int kReasonFinalizeViaTask = 9, kReasonMemoryPressure = 16;
}

static bool jsRunning()
{
    v8::HandleScope hs(g_iso);
    return v8::StackTrace::CurrentStackTrace(g_iso, 1)->GetFrameCount() != 0;
}

static void startMarking()
{
    g_startWaits = false;
    if (g_marking) return;
    const uint64_t start = shimNowUs();
    _ZN2v88internal4Heap23StartIncrementalMarkingENS_4base5FlagsINS0_6GCFlagEhhEENS0_23GarbageCollectionReasonENS_15GCCallbackFlagsENS0_16GarbageCollectorE(
        g_heap, 0, kReasonMemoryPressure, 0, 1 /* mark-compact */);
    g_startUs += shimNowUs() - start;
}

int JS_V8_TakeLimitWarning(void)
{
    const bool asks = g_limitAsks;
    g_limitAsks = false;
    return asks;
}

void JS_V8_StartIncrementalGc(JSContext *)
{
    // Starts incremental marking if none is running; V8 then marks in small
    // steps (allocation and the pumped task queue) instead of one long pause.
    // V8's own request for this (moderate memory pressure) also asks for the
    // smallest heap, which moves up to 12 MB per space inside the final pause.
    // (Compiled code of a finished scene is still dropped either way: see
    // tests/test_v8_gc_keeps_code.cpp.)
    // V8 stops the program when asked for one with this test switch on.
    if (!g_iso || g_flags.find("--no-incremental-marking") != std::string::npos) return;
    if (!g_heap || g_oldGc) {
        g_iso->MemoryPressureNotification(v8::MemoryPressureLevel::kModerate);
    } else if (g_sweepLeft && g_sweepSome && !g_oldSteps && &hrpg_v8_sweep_pages) {
        // V8 would sweep what the last collection left all at once first: 0.2
        // to 0.5 s in Karryn's Prison when one follows soon after another.
        // JS_V8_SweepSome does that over the next frames, then starts this one.
        g_startWaits = true;
    } else {
        startMarking();
    }
}

void JS_V8_CompileStats(uint32_t *count, uint64_t *compileUs, uint64_t *optimizeUs)
{
    *count = compiledLazy();
    *compileUs = &hrpg_v8_lazy_us ? hrpg_v8_lazy_us : 0;
    *optimizeUs = &hrpg_v8_optimize_us ? hrpg_v8_optimize_us : 0;
}

bool JS_V8_OldSteps(void) { return g_oldSteps; }
bool JS_V8_ShortRest(void) { return g_shortRest; }
bool JS_V8_OldSceneStop(void) { return g_oldSceneStop; }
bool JS_V8_EarlyCleanups(void) { return g_earlyCleanups; }
bool JS_V8_TurbofanCanWait(void) { return g_turnsHold; }
void JS_V8_TurbofanWaits(bool loading)
{
    if (!g_turnsHold) return;
    static turbofan_turns::HoldRule rule;
    static uint32_t busy = 0;
    const uint64_t ms = shimNowUs() / 1000;
    static uint64_t since = ms;
    const bool hold = rule.next(loading, ms);
    if (hold == g_turns->held()) return;
    g_turns->hold(hold);
    const uint32_t now = g_turns->busyMs();
    logf("[v8-turbofan] %s after %llu ms, at work for %u ms of those%s", hold ? "waits" : "goes on",
         (unsigned long long)(ms - since), now - busy, g_turns->found() ? "" : " (its job was not found)");
    since = ms;
    busy = now;
}
void JS_V8_SetHeapGrowth(int percent) { g_growPercent = percent; }

void JS_V8_TaskTimes(uint64_t *tasksUs, uint64_t *sweepUs, uint64_t *startUs)
{
    *tasksUs = g_taskUs;
    *sweepUs = g_sweepUs;
    *startUs = g_startUs;
}

bool JS_V8_FinishIncrementalGc(void)
{
    if (!g_iso || !g_heap || !g_marking || jsRunning()) return false;
    NoJsBelow scope(g_heap);
    v8::HandleScope hs(g_iso);
    _ZN2v88internal4Heap36FinalizeIncrementalMarkingAtomicallyENS0_23GarbageCollectionReasonE(
        g_heap, kReasonFinalizeViaTask);
    return !g_marking;
}

void JS_RunGC(JSRuntime *rt)
{
    // A forced full GC runs the finalizers before it returns, as QuickJS does.
    rt->iso->RequestGarbageCollectionForTesting(v8::Isolate::kFullGarbageCollection);
}

void JS_V8_RunGcBetweenFrames(JSRuntime *rt)
{
    if (g_oldGc || jsRunning()) { JS_RunGC(rt); return; }
    rt->iso->RequestGarbageCollectionForTesting(v8::Isolate::kFullGarbageCollection,
                                                v8::StackState::kNoHeapPointers);
}

void JS_ComputeMemoryUsage(JSRuntime *rt, JSMemoryUsage *s)
{
    memset(s, 0, sizeof *s);
    v8::HeapStatistics h;
    rt->iso->GetHeapStatistics(&h);
    s->malloc_size = (int64_t)(h.total_heap_size() + h.malloced_memory() + h.external_memory());
    s->malloc_limit = (int64_t)h.heap_size_limit();
    s->memory_used_size = (int64_t)(h.used_heap_size() + h.malloced_memory());
    s->obj_count = (int64_t)g_liveSlots;
}

JSContext *JS_NewContext(JSRuntime *rt)
{
    if (g_ctx) return nullptr;   // one context per isolate
    v8::HandleScope hs(rt->iso);
    JSContext *ctx = new JSContext;
    ctx->rt = rt;
    Local<v8::Context> c = v8::Context::New(rt->iso);
    ctx->context.Reset(rt->iso, c);
    c->Enter();
    Local<v8::ObjectTemplate> t = v8::ObjectTemplate::New(rt->iso);
    t->SetInternalFieldCount(1);
    ctx->classTemplate.Reset(rt->iso, t);
    rt->ctx = ctx;
    g_ctx = ctx;
    return ctx;
}

void JS_FreeContext(JSContext *ctx)
{
    if (!ctx) return;
    {
        v8::HandleScope hs(g_iso);
        ctxLocal(ctx)->Exit();
    }
    if (ctx->hasPending) JS_FreeValue(ctx, ctx->pending);
    ctx->promiseHelper.Reset();
    ctx->classTemplate.Reset();
    ctx->context.Reset();
    if (g_ctx == ctx) g_ctx = nullptr;
    if (ctx->rt->ctx == ctx) ctx->rt->ctx = nullptr;
    delete ctx;
}

JSRuntime *JS_GetRuntime(JSContext *ctx) { return ctx->rt; }
void JS_SetContextOpaque(JSContext *ctx, void *opaque) { ctx->opaque = opaque; }
void *JS_GetContextOpaque(JSContext *ctx) { return ctx->opaque; }

void JS_SetHostPromiseRejectionTracker(JSRuntime *rt, JSHostPromiseRejectionTracker *cb, void *opaque)
{
    rt->tracker = cb;
    rt->trackerOpaque = opaque;
    rt->iso->SetPromiseRejectCallback(cb ? onPromiseReject : nullptr);
}

int JS_ExecutePendingJob(JSRuntime *rt, JSContext **pctx)
{
    if (pctx) *pctx = rt->ctx;
    flushReleases();
    // V8's own tasks (incremental GC marking, memory reducer) get a few ms per
    // frame. Incremental marking posts its next step as soon as one finishes,
    // so draining the queue ran a whole marking pass (~2.8 s on the Vita) in
    // one frame; the rest now waits for the next frames.
    // The runtime raises the budget during long loading frames
    // (JS_V8_SetPumpBudgetUs) so a marking pass can finish while a scene loads.
    // How much one compile took at once: each new high of 2 MB or more.
    static unsigned zoneLogged = 0;
    unsigned zoneUsed, zonePeak;
    zoneMemory(&zoneUsed, &zonePeak);
    if (zonePeak >= zoneLogged + 64) {
        logf("[v8-zone] compiler memory: %u KB now, %u KB at most", zoneUsed * 32, zonePeak * 32);
        zoneLogged = zonePeak;
    }
    // The code window filled up: collect once in small steps, which drops the
    // compiled code of functions that have not run lately (--flush-baseline-code).
    static unsigned refusedSeen = 0;
    static uint64_t lastCodeGcUs = 0;
    static unsigned heldAt = 0;
    if (g_codeHolders && hrpg_v8_code_holders && g_heap && !g_marking && heldAt != g_fullGcCount) {
        heldAt = g_fullGcCount;
        unsigned h[16] = {};
        hrpg_v8_code_holders(g_heap, h);
        static const char *const who[7] = {"other", "function", "function+link", "link only", "loop link",
                                           "deoptimized on a function", "deoptimized, rest"};
        char line[400];
        int n = 0;
        for (int k = 0; k < 7; ++k)
            n += snprintf(line + n, sizeof(line) - n, "%s %u KB (%u), ", who[k], h[k] >> 10, h[8 + k]);
        logf("[v8-held] %sfunctions %u, without vector %u", line, h[7], h[15]);
    }
    const unsigned refused = g_codeRefused.load();
    const bool full = refused != refusedSeen;
    if ((full || codeWindowFilling()) && (!lastCodeGcUs || shimNowUs() - lastCodeGcUs > codeWaitUs(20))) {
        if (!full) logf("[v8-code] window filling up, collecting in steps");
        else logf("[v8-code] window full: %u functions refused (%u KB), collecting in steps; %u may compile again",
             refused - refusedSeen, g_codeRefusedBytes.exchange(0) >> 10, g_codeBansSkipped);
        refusedSeen = refused;
        lastCodeGcUs = shimNowUs();
        JS_V8_StartIncrementalGc(rt->ctx);   // pctx may be null
    }
    if (g_pumpBudgetUs > 0) {
        const uint64_t pumpStart = shimNowUs();
        while (v8::platform::PumpMessageLoop(g_platform.get(), rt->iso)) {
            if (shimNowUs() - pumpStart >= g_pumpBudgetUs) { ++g_pumpSaturated; break; }
        }
        g_taskUs += shimNowUs() - pumpStart;
    }
    rt->iso->PerformMicrotaskCheckpoint();
    if (g_nativeProf) dumpNativeProfile();
    return 0;   // the checkpoint drains everything queued
}

// ==== classes ================================================================================================

JSClassID JS_NewClassID(JSClassID *pclass_id)
{
    if (*pclass_id == 0) *pclass_id = ++g_lastClassId;
    return *pclass_id;
}

JSClassID JS_GetClassID(JSValue v)
{
    ObjRec *rec = objRec(v);
    return rec ? rec->id : JS_INVALID_CLASS_ID;
}

int JS_NewClass(JSRuntime *, JSClassID class_id, const JSClassDef *def)
{
    ClassRec &cr = classRec(class_id);
    if (cr.registered) return -1;
    cr.registered = true;
    cr.name = def && def->class_name ? def->class_name : "";
    cr.finalizer = def ? def->finalizer : nullptr;
    return 0;
}

int JS_IsRegisteredClass(JSRuntime *, JSClassID class_id)
{
    return class_id < g_classes.size() && g_classes[class_id].registered;
}

void JS_SetClassProto(JSContext *ctx, JSClassID class_id, JSValue obj)
{
    ClassRec &cr = classRec(class_id);
    JS_FreeValue(ctx, cr.proto);
    cr.proto = obj;
}

JSValue JS_GetClassProto(JSContext *ctx, JSClassID class_id)
{
    if (class_id >= g_classes.size()) return JS_NULL;
    return JS_DupValue(ctx, g_classes[class_id].proto);
}

JSValue JS_NewObjectClass(JSContext *ctx, int class_id)
{
    ENTER(ctx);
    JSValue proto = (size_t)class_id < g_classes.size() ? g_classes[class_id].proto : JS_NULL;
    const bool hasProto = JS_IsObject(proto);
    return newClassObject(ctx, c, (JSClassID)class_id, hasProto ? toLocal(proto) : Local<Value>(), hasProto);
}

JSValue JS_NewObjectProtoClass(JSContext *ctx, JSValueConst proto, JSClassID class_id)
{
    ENTER(ctx);
    return newClassObject(ctx, c, class_id, toLocal(proto), true);
}

void JS_SetOpaque(JSValue obj, void *opaque)
{
    ObjRec *rec = objRec(obj);
    if (rec) rec->opaque = opaque;
}

void *JS_GetOpaque(JSValueConst obj, JSClassID class_id)
{
    ObjRec *rec = objRec(obj);
    return rec && rec->id == class_id ? rec->opaque : nullptr;
}

// ==== objects, properties =====================================================================================

JSValue JS_NewObject(JSContext *ctx)
{
    PROF_COUNT(kCntNew);
    ENTER(ctx);
    return fromOwned(v8::Object::New(iso));
}

JSValue JS_NewArray(JSContext *ctx)
{
    ENTER(ctx);
    return fromOwned(v8::Array::New(iso));
}

JSValue JS_NewError(JSContext *ctx)
{
    ENTER(ctx);
    return fromOwned(v8::Exception::Error(v8::String::Empty(iso)));
}

JSValue JS_GetGlobalObject(JSContext *ctx)
{
    ENTER(ctx);
    return fromOwned(c->Global());
}

JSAtom JS_NewAtom(JSContext *, const char *str)
{
    auto it = g_atomIds.find(str);
    if (it != g_atomIds.end()) return it->second;
    v8::HandleScope hs(g_iso);
    Local<v8::String> s =
        v8::String::NewFromUtf8(g_iso, str, v8::NewStringType::kInternalized).ToLocalChecked();
    JSAtom a = (JSAtom)g_atoms.size();
    g_atoms.emplace_back(g_iso, s);
    g_atomIds.emplace(str, a);
    return a;
}

void JS_FreeAtom(JSContext *, JSAtom) {}

static JSValue getKey(JSContext *ctx, Local<v8::Context> c, JSValueConst this_obj, Local<Value> k, const char *what)
{
    PROF_COUNT(kCntGet);
    Local<v8::Object> o;
    if (!objectOf(ctx, c, this_obj, &o, what)) return JS_EXCEPTION;
    v8::TryCatch tc(g_iso);
    Local<Value> r;
    if (!o->Get(c, k).ToLocal(&r)) return caught(ctx, tc);
    return fromOwned(r);
}

static int setKey(JSContext *ctx, Local<v8::Context> c, JSValueConst this_obj, Local<Value> k, JSValue val,
                  const char *what)
{
    PROF_COUNT(kCntSet);
    Local<Value> v = toLocal(val);
    JS_FreeValue(ctx, val);
    Local<v8::Object> o;
    if (!objectOf(ctx, c, this_obj, &o, what)) return -1;
    v8::TryCatch tc(g_iso);
    if (o->Set(c, k, v).IsNothing()) {
        caught(ctx, tc);
        return -1;
    }
    return 1;
}

JSValue JS_GetProperty(JSContext *ctx, JSValueConst this_obj, JSAtom prop)
{
    ENTER(ctx);
    return getKey(ctx, c, this_obj, atomKey(prop), "?");
}

JSValue JS_GetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop)
{
    ENTER(ctx);
    return getKey(ctx, c, this_obj, key(prop), prop);
}

JSValue JS_GetPropertyUint32(JSContext *ctx, JSValueConst this_obj, uint32_t idx)
{
    ENTER(ctx);
    Local<v8::Object> o;
    if (!objectOf(ctx, c, this_obj, &o, "<index>")) return JS_EXCEPTION;
    v8::TryCatch tc(iso);
    Local<Value> r;
    if (!o->Get(c, idx).ToLocal(&r)) return caught(ctx, tc);
    return fromOwned(r);
}

int JS_SetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop, JSValue val)
{
    ENTER(ctx);
    return setKey(ctx, c, this_obj, key(prop), val, prop);
}

int JS_SetPropertyUint32(JSContext *ctx, JSValueConst this_obj, uint32_t idx, JSValue val)
{
    ENTER(ctx);
    Local<Value> v = toLocal(val);
    JS_FreeValue(ctx, val);
    Local<v8::Object> o;
    if (!objectOf(ctx, c, this_obj, &o, "<index>")) return -1;
    v8::TryCatch tc(iso);
    if (o->Set(c, idx, v).IsNothing()) {
        caught(ctx, tc);
        return -1;
    }
    return 1;
}

static int defineValue(JSContext *ctx, Local<v8::Context> c, JSValueConst this_obj, Local<v8::Name> k,
                       JSValue val, int flags)
{
    Local<Value> v = toLocal(val);
    JS_FreeValue(ctx, val);
    Local<v8::Object> o;
    if (!objectOf(ctx, c, this_obj, &o, "<define>")) return -1;
    v8::TryCatch tc(g_iso);
    v8::Maybe<bool> ok = o->DefineOwnProperty(c, k, v, attrs(flags, false));
    if (ok.IsNothing()) {
        caught(ctx, tc);
        return -1;
    }
    return ok.FromJust() ? 1 : 0;
}

int JS_DefinePropertyValue(JSContext *ctx, JSValueConst this_obj, JSAtom prop, JSValue val, int flags)
{
    ENTER(ctx);
    return defineValue(ctx, c, this_obj, atomKey(prop), val, flags);
}

int JS_DefinePropertyValueStr(JSContext *ctx, JSValueConst this_obj, const char *prop, JSValue val, int flags)
{
    ENTER(ctx);
    return defineValue(ctx, c, this_obj, key(prop), val, flags);
}

int JS_DefinePropertyGetSet(JSContext *ctx, JSValueConst this_obj, JSAtom prop, JSValue getter,
                            JSValue setter, int flags)
{
    ENTER(ctx);
    Local<Value> g = toLocal(getter), s = toLocal(setter);
    JS_FreeValue(ctx, getter);
    JS_FreeValue(ctx, setter);
    Local<v8::Object> o;
    if (!objectOf(ctx, c, this_obj, &o, "<accessor>")) return -1;
    o->SetAccessorProperty(atomKey(prop), g->IsFunction() ? g.As<v8::Function>() : Local<v8::Function>(),
                           s->IsFunction() ? s.As<v8::Function>() : Local<v8::Function>(), attrs(flags, true));
    return 1;
}

static int defineList(JSContext *ctx, Local<v8::Context> c, Local<v8::Object> o, const JSCFunctionListEntry *tab,
                      int len)
{
    for (int i = 0; i < len; ++i) {
        const JSCFunctionListEntry &e = tab[i];
        Local<v8::String> k = key(e.name);
        Local<Value> v;
        switch (e.def_type) {
        case JS_DEF_CFUNC: {
            Local<v8::Function> f = newFunction(ctx, c, e.u.func.cfunc, e.name, e.u.func.length,
                                                e.u.func.cproto, e.magic);
            if (f.IsEmpty()) return -1;
            v = f;
            break;
        }
        case JS_DEF_CGETSET:
        case JS_DEF_CGETSET_MAGIC: {
            const bool magic = e.def_type == JS_DEF_CGETSET_MAGIC;
            Local<v8::Function> g, s;
            if (e.u.getset.get.generic)
                g = newFunction(ctx, c, e.u.getset.get, e.name, 0,
                                magic ? JS_CFUNC_getter_magic : JS_CFUNC_getter, e.magic);
            if (e.u.getset.set.generic)
                s = newFunction(ctx, c, e.u.getset.set, e.name, 1,
                                magic ? JS_CFUNC_setter_magic : JS_CFUNC_setter, e.magic);
            o->SetAccessorProperty(k, g, s, attrs(e.prop_flags, true));
            continue;
        }
        case JS_DEF_PROP_STRING:
            v = v8::String::NewFromUtf8(g_iso, e.u.str).ToLocalChecked();
            break;
        case JS_DEF_PROP_INT32: v = v8::Integer::New(g_iso, e.u.i32); break;
        case JS_DEF_PROP_INT64: v = v8::Number::New(g_iso, (double)e.u.i64); break;
        case JS_DEF_PROP_DOUBLE: v = v8::Number::New(g_iso, e.u.f64); break;
        case JS_DEF_PROP_UNDEFINED: v = v8::Undefined(g_iso); break;
        case JS_DEF_PROP_BOOL: v = v8::Boolean::New(g_iso, e.u.i32 != 0); break;
        case JS_DEF_OBJECT: {
            Local<v8::Object> sub = v8::Object::New(g_iso);
            if (defineList(ctx, c, sub, e.u.prop_list.tab, e.u.prop_list.len) < 0) return -1;
            v = sub;
            break;
        }
        default:
            logf("[v8] JS_SetPropertyFunctionList: unsupported entry %s (type %d)", e.name, e.def_type);
            abort();
        }
        v8::TryCatch tc(g_iso);
        if (o->DefineOwnProperty(c, k, v, attrs(e.prop_flags, false)).IsNothing()) {
            caught(ctx, tc);
            return -1;
        }
    }
    return 0;
}

int JS_SetPropertyFunctionList(JSContext *ctx, JSValueConst obj, const JSCFunctionListEntry *tab, int len)
{
    ENTER(ctx);
    Local<v8::Object> o;
    if (!objectOf(ctx, c, obj, &o, "<function list>")) return -1;
    return defineList(ctx, c, o, tab, len);
}

int JS_SetConstructor(JSContext *ctx, JSValueConst func_obj, JSValueConst proto)
{
    ENTER(ctx);
    Local<Value> f = toLocal(func_obj), p = toLocal(proto);
    if (!f->IsObject() || !p->IsObject()) return -1;
    v8::TryCatch tc(iso);
    if (f.As<v8::Object>()->Set(c, key("prototype"), p).IsNothing() ||
        p.As<v8::Object>()->DefineOwnProperty(c, key("constructor"), f, v8::DontEnum).IsNothing()) {
        caught(ctx, tc);
        return -1;
    }
    return 0;
}

JS_BOOL JS_StrictEq(JSContext *ctx, JSValueConst a, JSValueConst b)
{
    const bool an = JS_IsNumber(a), bn = JS_IsNumber(b);
    if (an || bn) {
        if (!(an && bn)) return 0;
        double x = a.tag == JS_TAG_INT ? a.u.int32 : a.u.float64;
        double y = b.tag == JS_TAG_INT ? b.u.int32 : b.u.float64;
        return x == y;
    }
    const bool ah = a.tag == JS_TAG_V8_REF || a.tag == JS_TAG_V8_LOCAL;
    const bool bh = b.tag == JS_TAG_V8_REF || b.tag == JS_TAG_V8_LOCAL;
    if (!ah || !bh) {
        if (ah != bh) return 0;
        if (a.tag != b.tag) return (a.tag == JS_TAG_UNDEFINED || a.tag == JS_TAG_UNINITIALIZED) &&
                                   (b.tag == JS_TAG_UNDEFINED || b.tag == JS_TAG_UNINITIALIZED);
        return a.tag != JS_TAG_BOOL || a.u.int32 == b.u.int32;
    }
    ENTER(ctx);
    return toLocal(a)->StrictEquals(toLocal(b));
}

// ==== functions, calls ============================================================================================

JSValue JS_NewCFunction2(JSContext *ctx, JSCFunction *func, const char *name, int length, JSCFunctionEnum cproto,
                         int magic)
{
    ENTER(ctx);
    JSCFunctionType ft;
    ft.generic = func;
    Local<v8::Function> f = newFunction(ctx, c, ft, name, length, cproto, magic);
    if (f.IsEmpty()) return JS_ThrowOutOfMemory(ctx);
    return fromOwned(f);
}

JSValue JS_Call(JSContext *ctx, JSValueConst func_obj, JSValueConst this_obj, int argc, JSValueConst *argv)
{
    PROF_COUNT(kCntCall);
    ENTER(ctx);
    Local<Value> f = toLocal(func_obj);
    if (!f->IsFunction()) return throwMsg(ctx, kTypeError, "not a function");
    LocalArgs args(argc, argv);
    v8::TryCatch tc(iso);
    Local<Value> r;
    if (!f.As<v8::Function>()->Call(c, toLocal(this_obj), argc, args.p).ToLocal(&r)) return caught(ctx, tc);
    return fromOwned(r);
}

JSValue JS_CallConstructor(JSContext *ctx, JSValueConst func_obj, int argc, JSValueConst *argv)
{
    ENTER(ctx);
    Local<Value> f = toLocal(func_obj);
    if (!f->IsFunction()) return throwMsg(ctx, kTypeError, "not a constructor");
    LocalArgs args(argc, argv);
    v8::TryCatch tc(iso);
    Local<v8::Object> r;
    if (!f.As<v8::Function>()->NewInstance(c, argc, args.p).ToLocal(&r)) return caught(ctx, tc);
    return fromOwned(r);
}

namespace {
class ExtOneByte : public v8::String::ExternalOneByteStringResource {
public:
    ExtOneByte(char *d, size_t n) : d_(d), n_(n) {}
    const char *data() const override { return d_; }
    size_t length() const override { return n_; }
    void Dispose() override { free(d_); delete this; }
private:
    char *d_; size_t n_;
};

// ux0:/data/runtime_note_tags_off.txt (PC: FH_NOTE_TAGS_OFF) leaves the loops
// over note tags as the plugins have them.
bool noteTagsOff()
{
    static int off = -1;
    if (off < 0) {
#if defined(__vita__) || defined(VITA)
        FILE *f = vita_mem::ux0DataMayExist("ux0:/data/runtime_note_tags_off.txt")
                      ? fopen("ux0:/data/runtime_note_tags_off.txt", "rb") : nullptr;
        if (f) fclose(f);
        off = f != nullptr;
#else
        off = getenv("FH_NOTE_TAGS_OFF") != nullptr;
#endif
    }
    return off == 1;
}

// __hrpgNoteLines has to be there before a changed script runs.
bool noteTagsHelper(v8::Isolate *iso, Local<v8::Context> c)
{
    Local<v8::String> name = v8::String::NewFromUtf8Literal(iso, "__hrpgNoteLines");
    if (c->Global()->HasOwnProperty(c, name).FromMaybe(false)) return true;
    v8::TryCatch tc(iso);
    Local<v8::String> src;
    Local<v8::Script> script;
    return v8::String::NewFromUtf8(iso, note_tags::kHelper).ToLocal(&src) &&
           v8::Script::Compile(c, src).ToLocal(&script) && !script->Run(c).IsEmpty();
}

// Text of a game script as V8 keeps it for the rest of the session: smaller
// (script_compact.h) and in C memory instead of the script heap. Empty when
// the original has to be used.
// `changed` tells whether its loops over note tags were made quicker.
Local<v8::String> compactScript(v8::Isolate *iso, Local<v8::Context> c, const char *input, size_t len,
                                const char *filename, bool &changed)
{
    changed = false;
    if (!filename || filename[0] == '<') return {};
    const bool notes = !noteTagsOff() && note_tags::worthALook(input, len);
    if (len < 4096 && !notes) return {};
    struct Clock {
        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        ~Clock() { g_scriptTextMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); }
    } clock;
    std::string text;
    std::vector<script_compact::Span> spans;
    const bool shorter = script_compact::compact(input, len, text, notes ? &spans : nullptr);
    if (notes && !text.empty()) {
        std::string quick;
        note_tags::Stats st;
        if (note_tags::Rewriter(text, spans).run(quick, &st) && noteTagsHelper(iso, c)) {
            changed = true;
            text.swap(quick);
            g_noteTags.functions += st.functions;
            g_noteTags.splits += st.splits;
            g_noteTags.matches += st.matches;
        }
    }
    if (!shorter && !changed) return {};
    const size_t before = script_compact::Compactor::originalBytes(input, len);
    char *d = (char *)malloc(text.size());
    if (!d) return {};
    memcpy(d, text.data(), text.size());
    const size_t n = text.size();
    std::string().swap(text);
    ExtOneByte *r = new (std::nothrow) ExtOneByte(d, n);
    if (!r) { free(d); return {}; }
    Local<v8::String> out;
    if (!v8::String::NewExternalOneByte(iso, r).ToLocal(&out)) { r->Dispose(); return {}; }
    g_scriptTextBefore += before;
    g_scriptTextAfter += n;
    return out;
}
}  // namespace

JSValue JS_Eval(JSContext *ctx, const char *input, size_t input_len, const char *filename, int)
{
    ENTER(ctx);
    v8::TryCatch tc(iso);
    bool noteTagsChanged = false;
    Local<v8::String> src = compactScript(iso, c, input, input_len, filename, noteTagsChanged);
    if (src.IsEmpty() &&
        !v8::String::NewFromUtf8(iso, input, v8::NewStringType::kNormal, (int)input_len).ToLocal(&src))
        return throwMsg(ctx, kRangeError, "script source too large");
    Local<v8::String> name;
    if (!v8::String::NewFromUtf8(iso, filename ? filename : "<eval>").ToLocal(&name))
        name = v8::String::Empty(iso);
    v8::ScriptOrigin origin(name);
    Local<v8::Script> script;
    Local<Value> r;
    // Code cache for game scripts: when a per-game .v8pack is loaded, serve
    // every script >= 4 KB directly from RAM (zero SD opens) and flush new
    // bytecode entries once at end of bootGame. Outside bootGame, keep the
    // legacy per-file >= 16 KB cache fallback.
    const size_t minCacheBytes = g_packActive ? 4096u : 16384u;
    if (filename && input_len >= minCacheBytes && !codeCacheOff()) {
        const uint64_t t0 = shimNowUs();
        // Fast 32-bit-word dual-lane hash (avoids slow 64-bit byte-by-byte FNV on 32-bit ARM).
        uint32_t h1 = 0x811c9dc5u ^ (uint32_t)input_len;
        uint32_t h2 = 0x9e3779b9u ^ (uint32_t)(input_len >> 3);
        const uint8_t *hp = reinterpret_cast<const uint8_t *>(input);
        size_t hi = 0;
        while (hi + 8 <= input_len) {
            uint32_t w0, w1;
            memcpy(&w0, hp + hi, 4);
            memcpy(&w1, hp + hi + 4, 4);
            h1 ^= w0; h1 *= 0x01000193u; h1 ^= (h1 >> 13);
            h2 ^= w1; h2 *= 0x85ebca6bu; h2 ^= (h2 >> 15);
            hi += 8;
        }
        while (hi < input_len) {
            h1 ^= hp[hi++];
            h1 *= 0x01000193u;
        }
        h1 ^= h2 >> 7;
        h2 ^= h1 >> 11;
        // V8 itself only compares the length of the text.
        const uint64_t h = (((uint64_t)h1 << 32) | (uint64_t)h2) ^ (noteTagsChanged ? 0x6e6f746554616731ULL : 0);
        const V8PackKey pk{h, (uint32_t)input_len};

        v8::ScriptCompiler::CachedData *cached = nullptr;
        char path[160] = {0};
        if (g_packActive) {
            auto itNew = g_packNew.find(pk);
            if (itNew != g_packNew.end() && !itNew->second.empty()) {
                uint8_t *buf = new (std::nothrow) uint8_t[itNew->second.size()];
                if (buf) {
                    memcpy(buf, itNew->second.data(), itNew->second.size());
                    cached = new v8::ScriptCompiler::CachedData(
                        buf, (int)itNew->second.size(), v8::ScriptCompiler::CachedData::BufferOwned);
                }
            } else {
                auto it = g_packIndex.find(pk);
                if (it != g_packIndex.end() &&
                    it->second.offset + it->second.size <= g_packBuf.size() &&
                    it->second.size > 0) {
                    g_packUsed[pk] = it->second;
                    uint8_t *buf = new (std::nothrow) uint8_t[it->second.size];
                    if (buf) {
                        memcpy(buf, g_packBuf.data() + it->second.offset, it->second.size);
                        cached = new v8::ScriptCompiler::CachedData(
                            buf, (int)it->second.size, v8::ScriptCompiler::CachedData::BufferOwned);
                    }
                }
            }
        } else {
            snprintf(path, sizeof path, "%s/%016llx-%u.bin", kCodeCacheDir,
                     (unsigned long long)h, (unsigned)input_len);
            SceUID cfd = sceIoOpen(path, SCE_O_RDONLY, 0);
            if (cfd >= 0) {
                const SceOff n = sceIoLseek(cfd, 0, SCE_SEEK_END);
                if (n > 0 && n < 64 * 1024 * 1024) {
                    sceIoLseek(cfd, 0, SCE_SEEK_SET);
                    uint8_t *buf = new (std::nothrow) uint8_t[(size_t)n];
                    if (buf) {
                        size_t got = 0;
                        while (got < (size_t)n) {
                            const size_t chunk = std::min<size_t>((size_t)n - got, 4u * 1024u * 1024u);
                            const int r = sceIoRead(cfd, buf + got, (SceSize)chunk);
                            if (r <= 0) break;
                            got += (size_t)r;
                        }
                        if (got == (size_t)n) {
                            cached = new v8::ScriptCompiler::CachedData(
                                buf, (int)n, v8::ScriptCompiler::CachedData::BufferOwned);
                        } else {
                            delete[] buf;
                        }
                    }
                }
                sceIoClose(cfd);
            }
        }
        const bool hadCache = cached != nullptr;
        v8::ScriptCompiler::Source source(src, origin, cached);   // takes ownership
        const uint64_t t1 = shimNowUs();
        if (!v8::ScriptCompiler::Compile(c, &source, hadCache
                ? v8::ScriptCompiler::kConsumeCodeCache
                : v8::ScriptCompiler::kNoCompileOptions).ToLocal(&script))
            return caught(ctx, tc);
        const bool rejected = hadCache && source.GetCachedData()->rejected;
        const uint64_t t2 = shimNowUs();
        if (!script->Run(c).ToLocal(&r)) return caught(ctx, tc);
        const uint64_t t3 = shimNowUs();
        const char *what = hadCache ? (rejected ? "rejected" : "hit") : "miss";
        if (g_packActive) {
            if (hadCache && !rejected) ++g_packHits;
            else if (rejected) ++g_packRejected;
            else ++g_packMisses;
        }
        if (!hadCache || rejected) {
            // After the run, so functions the script ran are in the cache too.
            v8::ScriptCompiler::CachedData *out =
                v8::ScriptCompiler::CreateCodeCache(script->GetUnboundScript());
            if (out && out->length > 0) {
                if (g_packActive) {
                    std::vector<uint8_t> blob(out->data, out->data + out->length);
                    g_packNew[pk] = std::move(blob);
                    g_packDirty = true;
                } else {
                    makeCacheDir();
                    char tmp[170];
                    snprintf(tmp, sizeof tmp, "%s.tmp", path);
                    SceUID wfd = sceIoOpen(tmp, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
                    if (wfd >= 0) {
                        bool ok = true;
                        writeAllSce(wfd, out->data, (size_t)out->length, ok);
                        sceIoClose(wfd);
                        remove(path);
                        if (!ok || rename(tmp, path) != 0) remove(tmp);
                    }
                }
            }
            delete out;
        }
        if (t3 - t0 >= 20000)
            logf("[v8-cache] %s %s src=%uKB read_ms=%.1f compile_ms=%.1f run_ms=%.1f",
                 what, filename, (unsigned)(input_len >> 10), (t1 - t0) / 1000.0,
                 (t2 - t1) / 1000.0, (t3 - t2) / 1000.0);
        return fromOwned(r);
    }
    if (!v8::Script::Compile(c, src, &origin).ToLocal(&script) || !script->Run(c).ToLocal(&r))
        return caught(ctx, tc);
    return fromOwned(r);
}

JSValue JS_ParseJSON(JSContext *ctx, const char *buf, size_t buf_len, const char *)
{
    ENTER(ctx);
    v8::TryCatch tc(iso);
    Local<v8::String> s;
    if (!v8::String::NewFromUtf8(iso, buf, v8::NewStringType::kNormal, (int)buf_len).ToLocal(&s))
        return throwMsg(ctx, kRangeError, "JSON text too large");
    Local<Value> r;
    if (!v8::JSON::Parse(c, s).ToLocal(&r)) return caught(ctx, tc);
    return fromOwned(r);
}

JSValue JS_NewPromiseCapability(JSContext *ctx, JSValue *resolving_funcs)
{
    ENTER(ctx);
    v8::TryCatch tc(iso);
    if (ctx->promiseHelper.IsEmpty()) {
        Local<v8::String> src = v8::String::NewFromUtf8Literal(
            iso, "(function(){var a,b;var p=new Promise(function(x,y){a=x;b=y;});return [p,a,b];})");
        Local<v8::Script> s;
        Local<Value> f;
        if (!v8::Script::Compile(c, src).ToLocal(&s) || !s->Run(c).ToLocal(&f)) return caught(ctx, tc);
        ctx->promiseHelper.Reset(iso, f.As<v8::Function>());
    }
    Local<Value> arr;
    if (!Local<v8::Function>::New(iso, ctx->promiseHelper)->Call(c, v8::Undefined(iso), 0, nullptr).ToLocal(&arr))
        return caught(ctx, tc);
    Local<v8::Array> a = arr.As<v8::Array>();
    Local<Value> p, res, rej;
    if (!a->Get(c, 0).ToLocal(&p) || !a->Get(c, 1).ToLocal(&res) || !a->Get(c, 2).ToLocal(&rej))
        return caught(ctx, tc);
    resolving_funcs[0] = fromOwned(res);
    resolving_funcs[1] = fromOwned(rej);
    return fromOwned(p);
}

// ==== conversions, strings ============================================================================================

int JS_ToBool(JSContext *ctx, JSValueConst v)
{
    switch (v.tag) {
    case JS_TAG_INT:
    case JS_TAG_BOOL: return v.u.int32 != 0;
    case JS_TAG_FLOAT64: return v.u.float64 != 0 && !isnan(v.u.float64);
    case JS_TAG_V8_REF:
    case JS_TAG_V8_LOCAL: {
        ENTER(ctx);
        return toLocal(v)->BooleanValue(iso);
    }
    default: return 0;
    }
}

int JS_ToInt32(JSContext *ctx, int32_t *pres, JSValueConst v)
{
    switch (v.tag) {
    case JS_TAG_INT:
    case JS_TAG_BOOL: *pres = v.u.int32; return 0;
    case JS_TAG_FLOAT64: *pres = doubleToInt32(v.u.float64); return 0;
    case JS_TAG_V8_REF:
    case JS_TAG_V8_LOCAL: {
        ENTER(ctx);
        v8::TryCatch tc(iso);
        v8::Maybe<int32_t> r = toLocal(v)->Int32Value(c);
        if (r.IsNothing()) {
            *pres = 0;
            caught(ctx, tc);
            return -1;
        }
        *pres = r.FromJust();
        return 0;
    }
    default: *pres = 0; return 0;
    }
}

int JS_ToFloat64(JSContext *ctx, double *pres, JSValueConst v)
{
    switch (v.tag) {
    case JS_TAG_INT:
    case JS_TAG_BOOL: *pres = v.u.int32; return 0;
    case JS_TAG_FLOAT64: *pres = v.u.float64; return 0;
    case JS_TAG_NULL: *pres = 0; return 0;
    case JS_TAG_V8_REF:
    case JS_TAG_V8_LOCAL: {
        PROF_COUNT(kCntConv);
        ENTER(ctx);
        v8::TryCatch tc(iso);
        v8::Maybe<double> r = toLocal(v)->NumberValue(c);
        if (r.IsNothing()) {
            *pres = NAN;
            caught(ctx, tc);
            return -1;
        }
        *pres = r.FromJust();
        return 0;
    }
    default: *pres = NAN; return 0;
    }
}

const char *JS_ToCStringLen2(JSContext *ctx, size_t *plen, JSValueConst v, JS_BOOL)
{
    PROF_COUNT(kCntStr);
    ENTER(ctx);
    Local<Value> l = toLocal(v);
    Local<v8::String> s;
    if (l->IsString()) {
        s = l.As<v8::String>();
    } else {
        v8::TryCatch tc(iso);
        if (!l->ToString(c).ToLocal(&s)) {
            caught(ctx, tc);
            if (plen) *plen = 0;
            return nullptr;
        }
    }
    const int n = s->Utf8Length(iso);
    char *buf = (char *)malloc((size_t)n + 1);
    if (!buf) {
        JS_ThrowOutOfMemory(ctx);
        if (plen) *plen = 0;
        return nullptr;
    }
    s->WriteUtf8(iso, buf, n, nullptr, v8::String::NO_NULL_TERMINATION | v8::String::REPLACE_INVALID_UTF8);
    buf[n] = 0;
    if (plen) *plen = (size_t)n;
    return buf;
}

void JS_FreeCString(JSContext *, const char *ptr) { free((void *)ptr); }

bool JS_V8_HasLoneSurrogate(JSContext *ctx, JSValueConst v)
{
    ENTER(ctx);
    Local<Value> l = toLocal(v);
    if (!l->IsString()) return false;
    Local<v8::String> s = l.As<v8::String>();
    if (s->IsOneByte()) return false;
    const int len = s->Length();
    if (len <= 0) return false;
    std::vector<uint16_t> buf((size_t)len);
    s->Write(iso, buf.data(), 0, len, v8::String::NO_NULL_TERMINATION);
    for (int i = 0; i < len; ++i) {
        const uint16_t u = buf[(size_t)i];
        if (u >= 0xD800u && u <= 0xDBFFu) {
            if (i + 1 < len && buf[(size_t)i + 1] >= 0xDC00u && buf[(size_t)i + 1] <= 0xDFFFu) {
                ++i;
            } else {
                return true;
            }
        } else if (u >= 0xDC00u && u <= 0xDFFFu) {
            return true;
        }
    }
    return false;
}

namespace {
// Text kept in C memory: V8 frees it when the string dies, and it does not
// count against the JS heap limit.
class ExtTwoByte : public v8::String::ExternalStringResource {
public:
    ExtTwoByte(uint16_t *d, size_t n) : d_(d), n_(n) {}
    const uint16_t *data() const override { return d_; }
    size_t length() const override { return n_; }
    void Dispose() override { free(d_); delete this; }
private:
    uint16_t *d_; size_t n_;
};

constexpr uint32_t kBadUtf8 = 0xFFFFFFFFu;
// One UTF-8 code point at s[i], or kBadUtf8 for invalid input.
inline uint32_t utf8Next(const uint8_t *s, size_t n, size_t &i)
{
    const uint8_t c = s[i];
    if (c < 0x80) { ++i; return c; }
    const int k = c >= 0xF0 && c <= 0xF4 ? 3 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : -1;
    if (k < 0 || i + (size_t)k >= n) return kBadUtf8;
    uint32_t cp = c & (k == 1 ? 0x1F : k == 2 ? 0x0F : 0x07);
    for (int j = 1; j <= k; ++j) {
        const uint8_t b = s[i + j];
        if ((b & 0xC0) != 0x80) return kBadUtf8;
        cp = (cp << 6) | (b & 0x3F);
    }
    static const uint32_t kMin[4] = {0, 0x80, 0x800, 0x10000};
    if (cp < kMin[k] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return kBadUtf8;
    i += (size_t)k + 1;
    return cp;
}
}  // namespace

namespace {
// Returns JS_UNDEFINED when the text cannot be kept in C memory.
JSValue tryExternalStringUtf8(JSContext *ctx, const char *str, size_t len)
{
    const uint8_t *s = reinterpret_cast<const uint8_t *>(str);
    if (len == 0 || len > 0x1fffffe8) return JS_UNDEFINED;
    // Fast path for pure ASCII (Troops.json 12.5MB, CommonEvents.json 5.75MB):
    // 8-byte word high-bit check + single memcpy instead of two byte-by-byte UTF-8 passes.
    bool pureAscii = true;
    size_t k = 0;
    while (k + 8 <= len) {
        uint64_t w;
        memcpy(&w, s + k, 8);
        if (w & 0x8080808080808080ULL) { pureAscii = false; break; }
        k += 8;
    }
    if (pureAscii) {
        while (k < len) {
            if (s[k] & 0x80) { pureAscii = false; break; }
            ++k;
        }
    }
    if (pureAscii) {
        ENTER(ctx);
        char *d = (char *)malloc(len);
        if (!d) return JS_UNDEFINED;
        memcpy(d, s, len);
        ExtOneByte *r = new (std::nothrow) ExtOneByte(d, len);
        if (!r) { free(d); return JS_UNDEFINED; }
        Local<v8::String> out;
        if (!v8::String::NewExternalOneByte(iso, r).ToLocal(&out)) { r->Dispose(); return JS_UNDEFINED; }
        return fromOwned(out);
    }
    // Resume from offset k (bytes [0, k) are already verified pure ASCII).
    // Fast-forward 8-byte ASCII runs inside both the length/latin1 scan and
    // the decode pass so big mostly-ASCII JSONs (Troops.json 12.5MB) avoid
    // byte-by-byte UTF-8 overhead.
    size_t units = k;
    bool latin1 = true;
    for (size_t i = k; i < len;) {
        if (s[i] < 0x80) {
            while (i + 8 <= len) {
                uint64_t w;
                memcpy(&w, s + i, 8);
                if (w & 0x8080808080808080ULL) break;
                i += 8;
                units += 8;
            }
            while (i < len && s[i] < 0x80) { ++i; ++units; }
            continue;
        }
        const uint32_t cp = utf8Next(s, len, i);
        // Invalid UTF-8: V8's own decoder decides the replacement characters.
        if (cp == kBadUtf8) return JS_UNDEFINED;
        if (cp > 0xFF) latin1 = false;
        units += cp > 0xFFFF ? 2 : 1;
    }
    if (units == 0 || units > 0x1fffffe8) return JS_UNDEFINED;
    ENTER(ctx);
    Local<v8::String> out;
    if (latin1) {
        char *d = (char *)malloc(units);
        if (!d) return JS_UNDEFINED;
        if (k > 0) memcpy(d, s, k);
        size_t o = k;
        for (size_t i = k; i < len;) {
            if (s[i] < 0x80) {
                const size_t start = i;
                while (i + 8 <= len) {
                    uint64_t w;
                    memcpy(&w, s + i, 8);
                    if (w & 0x8080808080808080ULL) break;
                    i += 8;
                }
                while (i < len && s[i] < 0x80) ++i;
                const size_t run = i - start;
                memcpy(d + o, s + start, run);
                o += run;
                continue;
            }
            d[o++] = (char)utf8Next(s, len, i);
        }
        ExtOneByte *r = new (std::nothrow) ExtOneByte(d, units);
        if (!r) { free(d); return JS_UNDEFINED; }
        if (!v8::String::NewExternalOneByte(iso, r).ToLocal(&out)) { r->Dispose(); return JS_UNDEFINED; }
    } else {
        uint16_t *d = (uint16_t *)malloc(units * sizeof(uint16_t));
        if (!d) return JS_UNDEFINED;
        size_t o = 0;
        for (; o + 8 <= k; o += 8) {
            d[o + 0] = s[o + 0]; d[o + 1] = s[o + 1]; d[o + 2] = s[o + 2]; d[o + 3] = s[o + 3];
            d[o + 4] = s[o + 4]; d[o + 5] = s[o + 5]; d[o + 6] = s[o + 6]; d[o + 7] = s[o + 7];
        }
        for (; o < k; ++o) d[o] = s[o];
        for (size_t i = k; i < len;) {
            if (s[i] < 0x80) {
                while (i + 8 <= len) {
                    uint64_t w;
                    memcpy(&w, s + i, 8);
                    if (w & 0x8080808080808080ULL) break;
                    d[o + 0] = s[i + 0]; d[o + 1] = s[i + 1]; d[o + 2] = s[i + 2]; d[o + 3] = s[i + 3];
                    d[o + 4] = s[i + 4]; d[o + 5] = s[i + 5]; d[o + 6] = s[i + 6]; d[o + 7] = s[i + 7];
                    i += 8;
                    o += 8;
                }
                while (i < len && s[i] < 0x80) d[o++] = s[i++];
                continue;
            }
            const uint32_t cp = utf8Next(s, len, i);
            if (cp > 0xFFFF) {
                d[o++] = (uint16_t)(0xD800 + ((cp - 0x10000) >> 10));
                d[o++] = (uint16_t)(0xDC00 + ((cp - 0x10000) & 0x3FF));
            } else {
                d[o++] = (uint16_t)cp;
            }
        }
        ExtTwoByte *r = new (std::nothrow) ExtTwoByte(d, units);
        if (!r) { free(d); return JS_UNDEFINED; }
        if (!v8::String::NewExternalTwoByte(iso, r).ToLocal(&out)) { r->Dispose(); return JS_UNDEFINED; }
    }
    return fromOwned(out);
}
}  // namespace

// A string whose characters live in C memory (outside the JS heap limit);
// copies it into the JS heap when that is not possible.
JSValue JS_V8_NewExternalStringUtf8(JSContext *ctx, const char *str, size_t len)
{
    JSValue v = tryExternalStringUtf8(ctx, str, len);
    if (!JS_IsUndefined(v)) return v;
    return JS_NewStringLen(ctx, str, len);
}

// The same, but leaves the choice to the caller: JS_UNDEFINED means the
// text did not fit in C memory and the caller should pick a cheaper form
// rather than a multi-MB V8 heap string.
JSValue JS_V8_NewExternalStringUtf8Try(JSContext *ctx, const char *str, size_t len)
{
    const uint8_t *s = reinterpret_cast<const uint8_t *>(str);
    if (len == 0 || len > 0x1fffffe8) return JS_UNDEFINED;
    return tryExternalStringUtf8(ctx, str, len);
}

JSValue JS_NewStringLen(JSContext *ctx, const char *str1, size_t len1)
{
    ENTER(ctx);
    Local<v8::String> s;
    if (len1 > 0x1fffffe8 ||
        !v8::String::NewFromUtf8(iso, str1, v8::NewStringType::kNormal, (int)len1).ToLocal(&s))
        return throwMsg(ctx, kRangeError, "string too long");
    return fromOwned(s);
}

// ==== exceptions ===============================================================================================================

JSValue JS_Throw(JSContext *ctx, JSValue obj)
{
    setPending(ctx, obj);
    return JS_EXCEPTION;
}

JSValue JS_GetException(JSContext *ctx)
{
    if (!ctx->hasPending) return JS_UNINITIALIZED;
    JSValue v = ctx->pending;
    ctx->pending = JS_UNINITIALIZED;
    ctx->hasPending = false;
    return v;
}

JS_BOOL JS_HasException(JSContext *ctx) { return ctx->hasPending; }

JSValue JS_ThrowTypeError(JSContext *ctx, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    JSValue r = throwV(ctx, kTypeError, fmt, ap);
    va_end(ap);
    return r;
}

JSValue JS_ThrowRangeError(JSContext *ctx, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    JSValue r = throwV(ctx, kRangeError, fmt, ap);
    va_end(ap);
    return r;
}

JSValue JS_ThrowInternalError(JSContext *ctx, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    JSValue r = throwV(ctx, kError, fmt, ap);
    va_end(ap);
    return r;
}

JSValue JS_ThrowOutOfMemory(JSContext *ctx) { return throwMsg(ctx, kRangeError, "out of memory"); }

// ==== binary data =================================================================================================================

JSValue JS_NewArrayBuffer(JSContext *ctx, uint8_t *buf, size_t len, JSFreeArrayBufferDataFunc *free_func,
                          void *opaque, JS_BOOL)
{
    ENTER(ctx);
    std::unique_ptr<v8::BackingStore> bs =
        v8::ArrayBuffer::NewBackingStore(buf, len, freeOwnedBacking, new ArrayBufferOwner{free_func, opaque});
    return fromOwned(v8::ArrayBuffer::New(iso, std::move(bs)));
}

JSValue JS_NewArrayBufferCopy(JSContext *ctx, const uint8_t *buf, size_t len)
{
    // Allocate via global operator new(nothrow): on Vita, allocations >= 256 KB
    // go straight to the zero-fragmentation kernel MMU pool (vita_mem) with
    // cache reclaim, and failure throws a recoverable JS OOM exception.
    void *p = ::operator new(len ? len : 1, std::nothrow);
    if (!p) return JS_ThrowOutOfMemory(ctx);
    if (len) memcpy(p, buf, len);
    ENTER(ctx);
    std::unique_ptr<v8::BackingStore> bs = v8::ArrayBuffer::NewBackingStore(p, len, freeMallocBacking, nullptr);
    return fromOwned(v8::ArrayBuffer::New(iso, std::move(bs)));
}

uint8_t *JS_GetArrayBuffer(JSContext *ctx, size_t *psize, JSValueConst obj)
{
    ENTER(ctx);
    Local<Value> l = toLocal(obj);
    if (!l->IsArrayBuffer()) {
        *psize = 0;
        throwMsg(ctx, kTypeError, "not an ArrayBuffer");
        return nullptr;
    }
    Local<v8::ArrayBuffer> ab = l.As<v8::ArrayBuffer>();
    *psize = ab->ByteLength();
    void *d = ab->Data();
    return d ? (uint8_t *)d : g_emptyBuffer;
}

JSValue JS_GetTypedArrayBuffer(JSContext *ctx, JSValueConst obj, size_t *pbyte_offset, size_t *pbyte_length,
                               size_t *pbytes_per_element)
{
    ENTER(ctx);
    Local<Value> l = toLocal(obj);
    if (!l->IsTypedArray()) return throwMsg(ctx, kTypeError, "not a TypedArray");
    Local<v8::TypedArray> ta = l.As<v8::TypedArray>();
    if (pbyte_offset) *pbyte_offset = ta->ByteOffset();
    if (pbyte_length) *pbyte_length = ta->ByteLength();
    if (pbytes_per_element) {
        size_t bpe = 1;
        if (l->IsInt16Array() || l->IsUint16Array()) bpe = 2;
        else if (l->IsInt32Array() || l->IsUint32Array() || l->IsFloat32Array()) bpe = 4;
        else if (l->IsFloat64Array() || l->IsBigInt64Array() || l->IsBigUint64Array()) bpe = 8;
        *pbytes_per_element = bpe;
    }
    return fromOwned(ta->Buffer());
}

JSValue JS_NewTypedArray(JSContext *ctx, int argc, JSValueConst *argv, JSTypedArrayEnum array_type)
{
    ENTER(ctx);
    v8::TryCatch tc(iso);
    Local<Value> ctor;
    if (!c->Global()->Get(c, key(typedArrayCtor(array_type))).ToLocal(&ctor) || !ctor->IsFunction())
        return tc.HasCaught() ? caught(ctx, tc) : throwMsg(ctx, kTypeError, "typed array type missing");
    LocalArgs args(argc, argv);
    Local<v8::Object> r;
    if (!ctor.As<v8::Function>()->NewInstance(c, argc, args.p).ToLocal(&r)) return caught(ctx, tc);
    return fromOwned(r);
}

// ---- Direct-V8 internal bridge (v8_fast_bridge.h) ---------------------------
namespace v8bridge {

v8::Isolate *isolate() { return g_iso; }

v8::Local<v8::Context> context(JSContext *ctx) {
    return Local<v8::Context>::New(g_iso, ctx->context);
}

v8::Local<v8::Value> toLocal(JSValueConst v) {
    return ::toLocal(v);
}

void *getOpaque(v8::Local<v8::Object> obj, JSClassID class_id) {
    if (obj.IsEmpty() || obj->InternalFieldCount() < 1) return nullptr;
    ObjRec *rec = (ObjRec *)obj->GetAlignedPointerFromInternalField(0);
    return (rec && rec->magic == kObjMagic && rec->id == class_id) ? rec->opaque : nullptr;
}

v8::Local<v8::Object> newClassObject(JSContext *ctx, JSClassID class_id, void *opaque) {
    Local<v8::Context> c = Local<v8::Context>::New(g_iso, ctx->context);
    Local<v8::ObjectTemplate> t = Local<v8::ObjectTemplate>::New(g_iso, ctx->classTemplate);
    Local<v8::Object> o;
    if (!t->NewInstance(c).ToLocal(&o)) return Local<v8::Object>();
    ObjRec *rec = new ObjRec;
    rec->id = class_id;
    rec->opaque = opaque;
    o->SetAlignedPointerInInternalField(0, rec);
    rec->weak.Reset(g_iso, o);
    rec->weak.SetWeak(rec, finalizeFirstPass, v8::WeakCallbackType::kParameter);
    JSValue proto = (size_t)class_id < g_classes.size() ? g_classes[class_id].proto : JS_NULL;
    if (JS_IsObject(proto)) {
        (void)o->SetPrototype(c, ::toLocal(proto));
    }
    return o;
}

} // namespace v8bridge

// v8::internal::LocalHeap::PerformCollectionAndAllocateAgain(size, type, origin,
// alignment), linked with --wrap: V8 found no room for an allocation outside the
// interpreter's own path. For compiled code (type 2, kCode) it would run two or
// three full collections, 4 s each on the Vita, one set per function, and the
// code window stays full in between. The code is only a faster version of a
// function that already runs, so refuse it (V8 allows a null result here) and
// let JS_ExecutePendingJob start one collection in small steps instead.
#define HRPG_RETRY(prefix) prefix##_ZN2v88internal9LocalHeap33PerformCollectionAndAllocateAgainEiNS0_14AllocationTypeENS0_16AllocationOriginENS0_19AllocationAlignmentE
extern "C" void *HRPG_RETRY(__real_)(void *heap, int size, int type, int origin, int alignment) __attribute__((weak));
extern "C" void *HRPG_RETRY(__wrap_)(void *heap, int size, int type, int origin, int alignment)
{
#ifndef VITA
    // Tests: V8's own way, to compare.
    static const bool v8Way = getenv("FH_CODE_RETRY") != nullptr;
    if (v8Way) return HRPG_RETRY(__real_)(heap, size, type, origin, alignment);
#endif
    if ((type & 0xFF) == 2) {
        g_codeRefused.fetch_add(1);
        g_codeRefusedBytes.fetch_add((unsigned)size);
        return nullptr;
    }
    return HRPG_RETRY(__real_)(heap, size, type, origin, alignment);
}

// v8::internal::SharedFunctionInfo::DisableOptimization(isolate, reason): after a
// compile that ended without code V8 never compiles that function again, and it
// drops to its slowest form until the game is closed. That is right for code that
// cannot be built, but here the code window was only full for a moment. Leave the
// function alone, so V8 compiles it again once the collection has made room.
// BailoutReason::kCodeGenerationFailed is 3 in V8 12.4.
#define HRPG_NOOPT(prefix) prefix##_ZN2v88internal18SharedFunctionInfo19DisableOptimizationEPNS0_7IsolateENS0_13BailoutReasonE
extern "C" void HRPG_NOOPT(__real_)(void *shared, void *isolate, uint8_t reason) __attribute__((weak));
extern "C" void HRPG_NOOPT(__wrap_)(void *shared, void *isolate, uint8_t reason)
{
#ifndef VITA
    // Tests: V8's own way, to compare.
    static const bool v8Way = getenv("FH_CODE_BAN") != nullptr;
#else
    constexpr bool v8Way = false;
#endif
    if (!v8Way && reason == 3 && g_codeRefused.load()) { ++g_codeBansSkipped; return; }
    HRPG_NOOPT(__real_)(shared, isolate, reason);
}

// The last megabyte of the code range is for code V8 cannot do without: on the
// main thread some code (regular expressions, for one) must fit or V8 ends the
// program with an out-of-memory abort. Compiled functions stop short of it. A
// collection may use it too, to move code while it compacts.
constexpr size_t kCodeReserveBytes = 1u << 20;

static bool codeWindowNearlyFull()
{
    return g_codeRangeLimit && g_codeHeap &&
        _ZN2v88internal4Heap25CommittedMemoryExecutableEv(g_codeHeap) + (256u << 10) + kCodeReserveBytes
            > g_codeRangeLimit;
}

static bool codePageAllowed(void *space, size_t bytes)
{
    if (g_codeMustFit.load() || g_gcStartUs || !g_codeRangeLimit) return true;
    // v8::internal::BaseSpace: vtable, then heap_.
    void *heap = ((void **)space)[1];
    g_codeHeap = heap;
    return _ZN2v88internal4Heap25CommittedMemoryExecutableEv(heap) + bytes + kCodeReserveBytes
        <= g_codeRangeLimit;
}

// v8::internal::HeapAllocator::AllocateRawWithRetryOrFailSlowPath(size, type, origin, alignment)
#define HRPG_MUSTFIT(prefix) prefix##_ZN2v88internal13HeapAllocator34AllocateRawWithRetryOrFailSlowPathEiNS0_14AllocationTypeENS0_16AllocationOriginENS0_19AllocationAlignmentE
extern "C" void *HRPG_MUSTFIT(__real_)(void *alloc, int size, int type, int origin, int alignment) __attribute__((weak));
extern "C" void *HRPG_MUSTFIT(__wrap_)(void *alloc, int size, int type, int origin, int alignment)
{
    if ((type & 0xFF) != 2) return HRPG_MUSTFIT(__real_)(alloc, size, type, origin, alignment);
    // It tries once more before it collects, now with the reserve open. (V8 also
    // comes here for an ordinary heap-limit collection, with room in the window.)
    if (codeWindowNearlyFull()) {
        g_codeRefused.fetch_add(1);
        g_codeNoRoom = true;
    }
    g_codeMustFit.fetch_add(1);
    void *r = HRPG_MUSTFIT(__real_)(alloc, size, type, origin, alignment);
    g_codeMustFit.fetch_sub(1);
    return r;
}

// v8::internal::JSRegExp::TierUpTick() and MarkTierUpForNextExec(): V8 runs a new
// regular expression as bytecode first and compiles it when it is used again. That
// compiled code must fit, so with no room left the expression stays bytecode; it
// is asked again at its next use. Main thread only.
static bool regExpStaysBytecode()
{
    if (!g_codeRangeLimit) return false;
    return g_codeNoRoom || (g_codeHeap &&
        _ZN2v88internal4Heap25CommittedMemoryExecutableEv(g_codeHeap) + kCodeReserveBytes > g_codeRangeLimit);
}
#define HRPG_TICK(prefix) prefix##_ZN2v88internal8JSRegExp10TierUpTickEv
#define HRPG_MARKTIER(prefix) prefix##_ZN2v88internal8JSRegExp21MarkTierUpForNextExecEv
extern "C" void HRPG_TICK(__real_)(void *re) __attribute__((weak));
extern "C" void HRPG_TICK(__wrap_)(void *re) { if (!regExpStaysBytecode()) HRPG_TICK(__real_)(re); }
extern "C" void HRPG_MARKTIER(__real_)(void *re) __attribute__((weak));
extern "C" void HRPG_MARKTIER(__wrap_)(void *re) { if (!regExpStaysBytecode()) HRPG_MARKTIER(__real_)(re); }

// v8::internal::MemoryAllocator::AllocatePage(mode, space, executable)
#define HRPG_PAGE(prefix) prefix##_ZN2v88internal15MemoryAllocator12AllocatePageENS1_14AllocationModeEPNS0_5SpaceENS0_13ExecutabilityE
extern "C" void *HRPG_PAGE(__real_)(void *alloc, int mode, void *space, int executable) __attribute__((weak));
extern "C" void *HRPG_PAGE(__wrap_)(void *alloc, int mode, void *space, int executable)
{
    if (!g_heap && space) g_heap = ((void **)space)[1];   // BaseSpace: vtable, then heap_
    if (executable && !codePageAllowed(space, 256u << 10)) return nullptr;
    return HRPG_PAGE(__real_)(alloc, mode, space, executable);
}

// v8::internal::MemoryAllocator::AllocateLargePage(space, size, executable)
#ifdef VITA
#define HRPG_LARGE(prefix) prefix##_ZN2v88internal15MemoryAllocator17AllocateLargePageEPNS0_16LargeObjectSpaceEjNS0_13ExecutabilityE
#else
#define HRPG_LARGE(prefix) prefix##_ZN2v88internal15MemoryAllocator17AllocateLargePageEPNS0_16LargeObjectSpaceEmNS0_13ExecutabilityE
#endif
extern "C" void *HRPG_LARGE(__real_)(void *alloc, void *space, size_t size, int executable) __attribute__((weak));
extern "C" void *HRPG_LARGE(__wrap_)(void *alloc, void *space, size_t size, int executable)
{
    if (executable && !codePageAllowed(space, size + (8u << 10))) return nullptr;
    return HRPG_LARGE(__real_)(alloc, space, size, executable);
}

// Working memory of V8's compilers ("zones"). One large function can take tens of
// megabytes for a moment, in 32 KB pieces from the 88 MB newlib heap, and V8 ends
// the program when a piece cannot be had. The pieces come from 1 MB blocks of
// kernel memory instead, returned when empty; newlib serves small ones, and
// everything when kernel memory is short.
constexpr size_t kZonePiece = 32u << 10, kZoneBlock = 1u << 20;
constexpr unsigned kZonePieces = kZoneBlock / kZonePiece, kZoneBlocks = 64;
std::mutex g_zoneMutex;
struct ZoneBlock { char *base; uint32_t used; } g_zoneBlocks[kZoneBlocks];
unsigned g_zoneUsed = 0, g_zonePeak = 0;   // pieces

#ifdef VITA
static void *zoneBlockAlloc(bool lastTry)
{
    // Leaves room for pictures and sound unless newlib has already failed.
    if (!lastTry && vita_mem::kernelUserHeadroomBytes() < (8u << 20)) return nullptr;
    return vita_mem::allocLarge(kZoneBlock);
}
static void zoneBlockFree(void *p) { vita_mem::freeIfLarge(p); }
#else
static void *zoneBlockAlloc(bool) { return malloc(kZoneBlock); }
static void zoneBlockFree(void *p) { free(p); }
#endif

static void *zonePieceAlloc(bool lastTry)
{
    std::lock_guard<std::mutex> lock(g_zoneMutex);
    ZoneBlock *empty = nullptr, *pick = nullptr;
    for (ZoneBlock &b : g_zoneBlocks) {
        if (!b.base) { if (!empty) empty = &b; }
        else if (b.used != ~0u) { pick = &b; break; }
    }
    if (!pick) {
        if (!empty || !(empty->base = (char *)zoneBlockAlloc(lastTry))) return nullptr;
        empty->used = 0;
        pick = empty;
    }
    const unsigned i = (unsigned)__builtin_ctz(~pick->used);
    pick->used |= 1u << i;
    if (++g_zoneUsed > g_zonePeak) g_zonePeak = g_zoneUsed;
    return pick->base + i * kZonePiece;
}

static void zoneMemory(unsigned *used, unsigned *peak)
{
    std::lock_guard<std::mutex> lock(g_zoneMutex);
    *used = g_zoneUsed;
    *peak = g_zonePeak;
}

static bool zonePieceFree(void *p)
{
    std::lock_guard<std::mutex> lock(g_zoneMutex);
    ZoneBlock *owner = nullptr;
    bool spare = false;   // another block that is already empty: one is kept
    for (ZoneBlock &b : g_zoneBlocks) {
        if (!b.base) continue;
        if ((char *)p >= b.base && (char *)p < b.base + kZoneBlock) owner = &b;
        else if (!b.used) spare = true;
    }
    if (!owner) return false;
    owner->used &= ~(1u << (((char *)p - owner->base) / kZonePiece));
    --g_zoneUsed;
    if (!owner->used && spare) { zoneBlockFree(owner->base); owner->base = nullptr; }
    return true;
}

// v8::internal::AccountingAllocator::AllocateSegment(size, compress) and
// ReturnSegment(segment, compress). Segment: zone, next, total size.
#ifdef VITA
#define HRPG_SEG(prefix) prefix##_ZN2v88internal19AccountingAllocator15AllocateSegmentEjb
#else
#define HRPG_SEG(prefix) prefix##_ZN2v88internal19AccountingAllocator15AllocateSegmentEmb
#endif
#define HRPG_SEGFREE(prefix) prefix##_ZN2v88internal19AccountingAllocator13ReturnSegmentEPNS0_7SegmentEb
extern "C" void *HRPG_SEG(__real_)(void *self, size_t bytes, bool compress) __attribute__((weak));
extern "C" void HRPG_SEGFREE(__real_)(void *self, void *segment, bool compress) __attribute__((weak));
#ifdef VITA
extern "C" size_t hrpg_last_help(const char *what, size_t bytes);
static bool zoneRefused() { return false; }
#else
// Tests: refuses this many attempts, and helps.
extern "C" { int hrpg_test_zone_refusals = 0; unsigned hrpg_test_zone_helps = 0; }
static bool zoneRefused() { return hrpg_test_zone_refusals > 0 && hrpg_test_zone_refusals--; }
static size_t hrpg_last_help(const char *, size_t bytes)
{
    if (getenv("FH_NO_LAST_HELP")) return 0;
    ++hrpg_test_zone_helps;
    hrpg_test_zone_refusals = 0;
    return bytes;
}
#endif
extern "C" void *HRPG_SEG(__wrap_)(void *self, size_t bytes, bool compress)
{
    const bool piece = bytes > kZonePiece / 2 && bytes <= kZonePiece;
    void *p = piece && !zoneRefused() ? zonePieceAlloc(false) : nullptr;
    // Refused everywhere: V8 ends the program, so picture copies go first.
    for (int help = 0; !p; ++help) {
        const bool refused = zoneRefused();
        if (!refused && (p = HRPG_SEG(__real_)(self, bytes, compress))) return p;
        if (!refused && bytes <= kZonePiece && (p = zonePieceAlloc(true))) break;
        if (help || !hrpg_last_help("a compiler block", std::max(bytes, kZoneBlock))) return nullptr;
    }
    ((void **)p)[0] = ((void **)p)[1] = nullptr;
    ((size_t *)p)[2] = kZonePiece;
    return p;
}
extern "C" void HRPG_SEGFREE(__wrap_)(void *self, void *segment, bool compress)
{
    if (!zonePieceFree(segment)) HRPG_SEGFREE(__real_)(self, segment, compress);
}

// Linked with --wrap. When memory for a script's buffer (new ArrayBuffer, typed
// arrays) is refused, V8 runs four full collections and then throws a RangeError;
// a script that asks again every frame stood still for 4.7 s on each. So copies of
// pictures go first; V8 collects a second time only if the first found something,
// and after a refusal in spite of it, later ones wait as gc_rules.h says.
// Off: ux0:/data/runtime_repeat_full_gc.flag (PC: FH_REPEAT_FULL_GC).
#if UINTPTR_MAX == UINT32_MAX
#define HRPG_BUFFER(prefix) prefix##_ZN2v88internal4Heap28AllocateExternalBackingStoreERKSt8functionIFPvjEEj
#else
#define HRPG_BUFFER(prefix) prefix##_ZN2v88internal4Heap28AllocateExternalBackingStoreERKSt8functionIFPvmEEm
#endif
using BufferAlloc = std::function<void *(size_t)>;
extern "C" void *HRPG_BUFFER(__real_)(void *heap, const BufferAlloc &allocate, size_t bytes) __attribute__((weak));
#ifdef VITA
extern "C" size_t hrpg_drop_copies(size_t bytes);
static bool repeatsFullGc() {
    static const char kFlag[] = "ux0:/data/runtime_repeat_full_gc.flag";
    if (!vita_mem::ux0DataMayExist(kFlag)) return false;
    FILE *f = fopen(kFlag, "rb");
    if (f) fclose(f);
    return f != nullptr;
}
#else
static size_t hrpg_drop_copies(size_t) { return 0; }
static bool repeatsFullGc() { return getenv("FH_REPEAT_FULL_GC") != nullptr; }
#endif
extern "C" void *HRPG_BUFFER(__wrap_)(void *heap, const BufferAlloc &allocate, size_t bytes)
{
    static const bool repeats = repeatsFullGc();
    if (repeats) return HRPG_BUFFER(__real_)(heap, allocate, bytes);
    using namespace gc_rules;
    static Rules rules;
    static unsigned refusals = 0, collections = 0, inVain = 0;
    static char enough;   // told to V8 instead of "refused": it stops collecting
    const uint32_t before = g_fullGcCount;
    int64_t freed = 0;
    int tries = 0;
    bool waits = false;
    const auto ask = [&](size_t n) -> void * {
        ++tries;
        if (void *p = allocate(n)) return p;
        if (tries == 1) {
            if (hrpg_drop_copies(n)) if (void *p = allocate(n)) return p;
            Memory m;
            m.script = (size_t)std::max<int64_t>(scriptMemory(g_iso), 0);
            // The game may let something go and ask again at once.
            waits = inVain >= 2 && !rules.mayStop(Why::ReserveGone, m, shimNowUs(), 0);
            return waits ? &enough : nullptr;
        }
        if (g_fullGcCount != before) freed = g_fullGcFreed;
        // V8 gives the buffers it found back on another thread: a moment for that.
        if (tries == 2 && g_fullGcCount != before)
            for (int wait = 0; wait < 20; ++wait) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                if (void *p = allocate(n)) return p;
            }
        return tries == 2 && freed >= (int64_t)MB ? nullptr : &enough;
    };
    void *p = HRPG_BUFFER(__real_)(heap, ask, bytes);
    if (p == &enough) p = nullptr;
    const unsigned ran = g_fullGcCount - before;
    if (tries > 1) {
        Rules::Found f;
        f.why = Why::ReserveGone;
        f.stillOut = !p;
        f.scriptNow = (size_t)std::max<int64_t>(scriptMemory(g_iso), 0);
        rules.stopped(shimNowUs(), 0, p ? 6 * MB : 0, f);
        collections += ran;
        inVain = p ? 0 : inVain + 1;
    }
    if (!p && (++refusals <= 16 || refusals % 64 == 0))
        logf("[v8] a script's buffer of %u KB was refused, n=%u: %u full collections%s (%u so far)",
             (unsigned)(bytes >> 10), refusals, ran, waits ? ", the last ones did not help" : "", collections);
    return p;
}

#ifdef VITA
// Linked with --wrap. V8's heap tracer is told why each collection starts, and
// why one that was marking step by step is finished: kept for the log line of a
// long pause.
#define HRPG_START(prefix) prefix##_ZN2v88internal8GCTracer10StartCycleENS0_16GarbageCollectorENS0_23GarbageCollectionReasonEPKcNS1_11MarkingTypeE
#define HRPG_UPDATE(prefix) prefix##_ZN2v88internal8GCTracer18UpdateCurrentEventENS0_23GarbageCollectionReasonEPKc
extern "C" void HRPG_START(__real_)(void *tracer, int collector, int reason, const char *why, int marking);
extern "C" void HRPG_START(__wrap_)(void *tracer, int collector, int reason, const char *why, int marking)
{
    // Small collections run while a big one marks in steps: keep its reason.
    if (collector == 1 /* mark-compact */) {
        g_gcReason = reason;
        g_gcFinishReason = -1;
    }
    HRPG_START(__real_)(tracer, collector, reason, why, marking);
}
extern "C" void HRPG_UPDATE(__real_)(void *tracer, int reason, const char *why);
extern "C" void HRPG_UPDATE(__wrap_)(void *tracer, int reason, const char *why)
{
    g_gcFinishReason = reason;
    HRPG_UPDATE(__real_)(tracer, reason, why);
}

// --trace-gc and friends print to stdout: put the lines in the log, in pieces
// it can take. (A trace file on the card reads as empty while the game runs.)
extern "C" int __wrap__ZN2v84base2OS6VPrintEPKcSt9__va_list(const char *format, va_list args)
{
    static std::mutex mutex;
    static char text[6144];
    std::lock_guard<std::mutex> lock(mutex);
    const int n = vsnprintf(text, sizeof(text), format, args);
    for (char *p = text; *p;) {
        const size_t line = strcspn(p, "\n");
        const size_t part = std::min<size_t>(line, 900);
        if (part) logf("[v8-out] %.*s", (int)part, p);
        p += part;
        if (*p == '\n') ++p;
    }
    return n;
}
extern "C" int __wrap__ZN2v84base2OS5PrintEPKcz(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    const int n = __wrap__ZN2v84base2OS6VPrintEPKcSt9__va_list(format, args);
    va_end(args);
    return n;
}

// V8 says why it gives up on stderr, which goes nowhere on the Vita: log it.
extern "C" void __wrap__ZN2v84base2OS11VPrintErrorEPKcSt9__va_list(const char *format, va_list args)
{
    char text[512];
    vsnprintf(text, sizeof(text), format, args);
    if (strspn(text, "#\n ") != strlen(text)) logf("[v8-error] %s", text);
}
extern "C" void __wrap__ZN2v84base2OS10PrintErrorEPKcz(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    __wrap__ZN2v84base2OS11VPrintErrorEPKcSt9__va_list(format, args);
    va_end(args);
}
#endif
