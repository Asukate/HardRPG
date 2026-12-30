#include "host_js_profile.h"
#ifdef QUICKJS_ON_V8
#include <v8-profiler.h>
#include <v8.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {
JSContext *g_ctx = nullptr;
JSValue g_stackFn;
bool g_busy = false;
unsigned g_samples = 0;
std::map<std::string, unsigned> g_self, g_all;

#ifdef QUICKJS_ON_V8
// V8's own sampler: time, not calls, and compiled code runs as compiled.
v8::CpuProfiler *g_prof = nullptr;
v8::Local<v8::String> profName(v8::Isolate *iso) { return v8::String::NewFromUtf8Literal(iso, "hostJsProfile"); }
void start() {
    v8::Isolate *iso = v8::Isolate::GetCurrent();
    v8::HandleScope hs(iso);
    if (!g_prof) { g_prof = v8::CpuProfiler::New(iso); g_prof->SetSamplingInterval(200); }
    g_prof->StartProfiling(profName(iso), v8::kLeafNodeLineNumbers);
}

// FH_JSALLOC=N: every N frames, which script allocates how much. Objects that a
// clean-up already removed are counted too, so this is garbage made, not memory held.
constexpr uint64_t kAllocStep = 1024;
std::map<std::string, double> g_allocSelf, g_allocAll;
double g_allocBytes = 0;
std::string str(v8::Isolate *iso, v8::Local<v8::String> s) { v8::String::Utf8Value u(iso, s); return *u ? *u : ""; }
void allocStart(v8::Isolate *iso) {
    iso->GetHeapProfiler()->StartSamplingHeapProfiler(kAllocStep, 40,
        v8::HeapProfiler::SamplingFlags(v8::HeapProfiler::kSamplingIncludeObjectsCollectedByMajorGC |
                                        v8::HeapProfiler::kSamplingIncludeObjectsCollectedByMinorGC));
}
void allocWalk(v8::Isolate *iso, const v8::AllocationProfile::Node *n, std::vector<std::string> &path, FILE *stacks) {
    std::string url = str(iso, n->script_name), fn = str(iso, n->name);
    url = url.substr(url.rfind('/') == std::string::npos ? 0 : url.rfind('/') + 1);
    path.push_back((fn.empty() ? "<anonymous>" : fn) + " (" + url + ":" + std::to_string(n->line_number) + ")");
    double bytes = 0;
    for (const auto &a : n->allocations) bytes += (double)a.size * a.count;   // V8 has scaled the counts already
    if (bytes > 0) {
        g_allocBytes += bytes;
        g_allocSelf[path.back()] += bytes;
        for (const auto &f : std::set<std::string>(path.begin(), path.end())) g_allocAll[f] += bytes;
        if (stacks) {
            for (const auto &f : path) fprintf(stacks, "%s;", f.c_str());
            fprintf(stacks, " %.0f\n", bytes);
            for (const auto &a : n->allocations) fprintf(stacks, "  size=%zu count=%u\n", a.size, a.count);
        }
    }
    for (const auto *c : n->children) allocWalk(iso, c, path, stacks);
    path.pop_back();
}
void allocReport(unsigned frameNo, unsigned every) {
    v8::Isolate *iso = v8::Isolate::GetCurrent();
    v8::HandleScope hs(iso);
    std::unique_ptr<v8::AllocationProfile> p(iso->GetHeapProfiler()->GetAllocationProfile());
    if (p) {
        FILE *stacks = nullptr;
        if (const char *f = getenv("FH_JSALLOC_STACKS")) stacks = fopen((std::string(f) + "." + std::to_string(frameNo)).c_str(), "w");
        std::vector<std::string> path;
        allocWalk(iso, p->GetRootNode(), path, stacks);
        if (stacks) fclose(stacks);
        printf("[jsalloc] frame=%u bytes_a_frame=%.0f\n", frameNo, g_allocBytes / every);
        auto top = [&](const char *t, const std::map<std::string, double> &m, size_t n) {
            std::vector<std::pair<std::string, double>> v(m.begin(), m.end());
            std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
            for (size_t i = 0; i < v.size() && i < n; ++i)
                printf("[jsalloc]  %-4s %8.0f %5.1f%%  %s\n", t, v[i].second / every, 100 * v[i].second / g_allocBytes, v[i].first.c_str());
        };
        top("self", g_allocSelf, 40);
        top("all", g_allocAll, 60);
        fflush(stdout);
    }
    g_allocSelf.clear(); g_allocAll.clear(); g_allocBytes = 0;
    iso->GetHeapProfiler()->StopSamplingHeapProfiler();
    allocStart(iso);
}
struct FileStream : v8::OutputStream {
    FILE *f;
    int GetChunkSize() override { return 1 << 20; }
    void EndOfStream() override {}
    WriteResult WriteAsciiChunk(char *d, int n) override { return fwrite(d, 1, n, f) == (size_t)n ? kContinue : kAbort; }
};
void snapshot(const char *path) {
    v8::Isolate *iso = v8::Isolate::GetCurrent();
    v8::HandleScope hs(iso);
    const v8::HeapSnapshot *snap = iso->GetHeapProfiler()->TakeHeapSnapshot();
    FileStream out;
    out.f = fopen(path, "wb");
    if (out.f) { snap->Serialize(&out, v8::HeapSnapshot::kJSON); fclose(out.f); }
    printf("[heapsnap] %s\n", path);
    fflush(stdout);
    const_cast<v8::HeapSnapshot *>(snap)->Delete();
}
void walk(const v8::CpuProfileNode *n, std::vector<std::string> &path) {
    const char *url = n->GetScriptResourceNameStr(), *slash = strrchr(url, '/');
    std::string name = std::string(*n->GetFunctionNameStr() ? n->GetFunctionNameStr() : "<anonymous>") + " (" +
                       (slash ? slash + 1 : url) + ":" + std::to_string(n->GetLineNumber()) + ")";
    if (!*url && !path.empty()) name += " < " + path.back();   // native code: V8 may show another function's name
    if (n->GetHitCount() && strcmp(n->GetFunctionNameStr(), "(idle)") && strcmp(n->GetFunctionNameStr(), "(program)")) {
        g_samples += n->GetHitCount();
        g_self[name] += n->GetHitCount();
        std::set<std::string> seen(path.begin(), path.end());
        seen.insert(name);
        for (const auto &f : seen) g_all[f] += n->GetHitCount();
        // FH_JSPROF_STACKS=file: whole call stacks ("a;b;c samples"), for a call tree
        static FILE *stacks = getenv("FH_JSPROF_STACKS") ? fopen(getenv("FH_JSPROF_STACKS"), "w") : nullptr;
        if (stacks) {
            for (const auto &f : path) fprintf(stacks, "%s;", f.c_str());
            fprintf(stacks, "%s %u\n", name.c_str(), n->GetHitCount());
        }
    }
    path.push_back(name);
    for (int i = 0; i < n->GetChildrenCount(); ++i) walk(n->GetChild(i), path);
    path.pop_back();
}
void collect() {
    v8::Isolate *iso = v8::Isolate::GetCurrent();
    v8::HandleScope hs(iso);
    v8::CpuProfile *p = g_prof->StopProfiling(profName(iso));
    if (!p) return;
    std::vector<std::string> path;
    walk(p->GetTopDownRoot(), path);
    p->Delete();
}
#endif

int sample(JSRuntime *, void *) {
    if (g_busy) return 0;
    g_busy = true;
    JSValue s = JS_Call(g_ctx, g_stackFn, JS_UNDEFINED, 0, nullptr);
    if (const char *text = JS_ToCString(g_ctx, s)) {
        std::set<std::string> seen;
        int depth = 0;
        for (const char *p = text; *p;) {
            const char *end = strchr(p, '\n');
            std::string line(p, end ? end - p : strlen(p));
            p = end ? end + 1 : p + line.size();
            const size_t at = line.find("at ");
            if (at == std::string::npos || line.find("hostJsProfile") != std::string::npos) continue;
            line = line.substr(at + 3);
            const size_t open = line.find('('), slash = line.rfind('/');
            if (open != std::string::npos && slash != std::string::npos && slash > open)
                line = line.substr(0, open + 1) + line.substr(slash + 1);
            if (depth++ == 0) ++g_self[line];
            if (seen.insert(line).second) ++g_all[line];
        }
        ++g_samples;
        JS_FreeCString(g_ctx, text);
    }
    JS_FreeValue(g_ctx, s);
    g_busy = false;
    return 0;
}

void top(const char *title, const std::map<std::string, unsigned> &m, size_t n) {
    std::vector<std::pair<std::string, unsigned>> v(m.begin(), m.end());
    std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
    for (size_t i = 0; i < v.size() && i < n; ++i)
        printf("[jsprof]  %-4s %5.1f%%  %s\n", title, 100.0 * v[i].second / g_samples, v[i].first.c_str());
}
} // namespace

namespace host_js_profile {
void install(JSRuntime *rt, JSContext *ctx) {
    g_ctx = ctx;
    const char *src = "(function hostJsProfile() { return new Error().stack; })";
    g_stackFn = JS_Eval(ctx, src, strlen(src), "hostJsProfile", JS_EVAL_TYPE_GLOBAL);
    JSValue err = JS_Eval(ctx, "Error.stackTraceLimit = 40", 26, "hostJsProfile", JS_EVAL_TYPE_GLOBAL);
    JS_FreeValue(ctx, err);
#ifdef QUICKJS_ON_V8
    start();
#else
    JS_SetInterruptHandler(rt, sample, nullptr);
#endif
}
void allocations(unsigned frameNo, unsigned every) {
#ifdef QUICKJS_ON_V8
    if (!every) return;
    if (!frameNo) { allocStart(v8::Isolate::GetCurrent()); return; }
    if (frameNo % every == 0) allocReport(frameNo, every);
#endif
}
void frame(unsigned frameNo, unsigned every) {
    if (!every || !frameNo || frameNo % every) return;
#ifdef QUICKJS_ON_V8
    collect();
    start();
#endif
    if (!g_samples) return;
    printf("[jsprof] frame=%u samples=%u (%.1f a frame)\n", frameNo, g_samples, (double)g_samples / every);
    top("self", g_self, 60);
    top("all", g_all, 90);
    g_self.clear(); g_all.clear(); g_samples = 0;
    fflush(stdout);
}
void heapSnapshot(const char *path) {
#ifdef QUICKJS_ON_V8
    snapshot(path);
#else
    (void)path;
#endif
}
} // namespace host_js_profile
