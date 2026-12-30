// Our V8 changes that shorten pauses (../v8/v8-12.4.254.21-vita.patch):
//  sweep   pages of a full collection are swept a few at a time, so the next
//          marking starts at once
//  early   a collection asked for before that is done waits for it
//  queue   small collections during marking update the marking queue without
//          reading every object in it
//  lookup  the shared property lookup table holds a big game's lookups
// Each runs a script that changes objects all the time and must get the same
// answer as with the change switched off (second argument "off").
#include "quickjs.h"
#include "v8_start_steps.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>

static double msSince(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

static bool run(JSContext *ctx, const char *src, double *out = nullptr) {
    JSValue v = JS_Eval(ctx, src, std::strlen(src), "t.js", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) return false;
    if (out) JS_ToFloat64(ctx, out, v);
    JS_FreeValue(ctx, v);
    return true;
}

// A linked, changing set of objects: `work` replaces a part of it.
static const char *kObjects =
    "var keep=[],seed=1;function rnd(n){seed=(seed*1103515245+12345)%2147483648;return seed%n}"
    "function node(i){return {id:i,box:[i,i+1],text:'n'+i,next:null}}"
    "for(var i=0;i<200000;i++)keep.push(node(i));"
    "for(i=0;i<200000;i++)keep[i].next=keep[rnd(200000)];"
    "function work(n){for(var k=0;k<n;k++){var o=node(k+seed%1000);o.next=keep[rnd(200000)];"
    "o.next.box=[o.id,k];keep[rnd(200000)]=o}}"
    "function sum(){var s=0;for(var k=0;k<keep.length;k++){var o=keep[k];"
    "s=(s*31+o.id+o.box[0]*3+o.box[1]+o.text.length+o.next.id*7+o.next.box[1])%1000000007}return s}";

int main(int argc, char **argv) {
    const std::string way = argc > 1 ? argv[1] : "";
    const bool off = argc > 2 && !std::strcmp(argv[2], "off");
    JS_V8_SetFlags("--no-concurrent-marking --no-concurrent-sweeping --no-parallel-marking "
                   "--max-semi-space-size=2");
    if (off) JS_V8_SetFlags("--hrpg-sweep-at-once --hrpg-old-steps --hrpg-slow-queue --hrpg-small-lookup");
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    double answer = 0;
    if (way == "sweep") {
        if (!run(ctx, kObjects)) return 1;
        for (int round = 0; round < 4; ++round) {
            JS_RunGC(rt);
            int pages = 0, frames = 0;
            for (; frames < 5000; ++frames) {
                const int n = JS_V8_SweepSome(5000);
                if (!n) break;
                pages += n;
                if (!run(ctx, "work(400)")) return 2;
            }
            if (off ? pages != 0 : pages < 20 || frames < 5) {
                printf("swept %d pages in %d frames\n", pages, frames);
                return 3;
            }
            const auto t = std::chrono::steady_clock::now();
            JS_V8_StartIncrementalGc(ctx);
            const double ms = msSince(t);
            if (!JS_V8_MarkingInSteps()) return 4;
            printf("%d pages in %d frames, marking started in %.2f ms\n", pages, frames, ms);
            while (JS_V8_MarkingInSteps()) {
                if (JS_V8_SweepSome(5000)) return 5;   // never while it marks
                JS_V8_PumpTasksNow(1000);
                if (!run(ctx, "work(400)")) return 6;
            }
        }
        // The number of steps depends on timing, so check the objects themselves.
        double bad = 1;
        if (!run(ctx, "keep.filter(function(o){return o.box.length!==2||o.text.charAt(0)!=='n'"
                      "||!(o.next.id>=0)||typeof o.id!=='number'}).length", &bad) || bad) return 7;
    } else if (way == "early") {
        // A collection asked for right after another: "off" sweeps all of the
        // first one's pages at once, otherwise that is spread and it starts later.
        if (!run(ctx, kObjects)) return 1;
        for (int round = 0; round < 4; ++round) {
            JS_RunGC(rt);
            const auto t = std::chrono::steady_clock::now();
            JS_V8_StartIncrementalGc(ctx);
            const double first = msSince(t);
            if (JS_V8_MarkingInSteps() != off) return 2;
            double worst = 0;
            int frames = 0;
            for (; !JS_V8_MarkingInSteps() && frames < 5000; ++frames) {
                JS_V8_StartIncrementalGc(ctx);     // asking again changes nothing
                const auto f = std::chrono::steady_clock::now();
                JS_V8_SweepSome(12000);
                worst = std::max(worst, msSince(f));
                if (!run(ctx, "work(400)")) return 3;
            }
            if (!JS_V8_MarkingInSteps()) return 4;
            printf("asked %.2f ms, started after %d frames, longest sweep %.2f ms\n", first, frames, worst);
            if (!off && round == 1) {
                // A full one in between answers the request.
                JS_V8_FinishIncrementalGc();
                JS_V8_StartIncrementalGc(ctx);
                JS_RunGC(rt);
                while (JS_V8_SweepSome(12000)) {}
                if (JS_V8_MarkingInSteps()) return 5;
            } else if (!JS_V8_FinishIncrementalGc()) return 6;
        }
        double bad = 1;
        if (!run(ctx, "keep.filter(function(o){return o.box.length!==2||!(o.next.id>=0)}).length", &bad) || bad) return 7;
    } else if (way == "queue") {
        if (!run(ctx, kObjects)) return 1;
        uint64_t us0, us1, major;
        uint32_t n0, n1, majorN;
        for (int round = 0; round < 3; ++round) {
            startSteps(ctx);
            if (!JS_V8_MarkingInSteps()) return 2;
            JS_V8_PumpTasksNow(3000);              // fills the queue
            JS_HrpgGcStats(&us0, &n0, &major, &majorN);
            if (!run(ctx, "work(60000)")) return 3;
            JS_HrpgGcStats(&us1, &n1, &major, &majorN);
            printf("%u small collections, %.2f ms each\n", n1 - n0, (us1 - us0) / 1000.0 / (n1 - n0));
            if (n1 - n0 < 5) return 4;
            JS_V8_FinishIncrementalGc();
        }
        if (!run(ctx, "sum()", &answer)) return 5;
        printf("answer %.0f\n", answer);
        if (answer != 778584218) return 6;
    } else if (way == "lookup") {
        // 600 object layouts, 12 properties, read at the same few places.
        const char *src =
            "var objs=[];for(var i=0;i<600;i++){var o={};o['p'+i]=i;for(var k=0;k<12;k++)o['k'+k]=i*k;objs.push(o)}"
            "function f(o){return o.k0+o.k1+o.k2+o.k3+o.k4+o.k5+o.k6+o.k7+o.k8+o.k9+o.k10+o.k11}"
            "function g(){var s=0;for(var i=0;i<600;i++){objs[i].k3=i;s+=f(objs[i])}return s}"
            "for(i=0;i<30;i++)g();";
        if (!run(ctx, src)) return 1;
        const uint32_t before = JS_V8_LookupRefills();
        if (!run(ctx, "var t=0;for(i=0;i<20;i++)t+=g();t", &answer)) return 2;
        const uint32_t misses = JS_V8_LookupRefills() - before;
        printf("answer %.0f, %u misses in 144000 lookups\n", answer, misses);
        double check = 0;
        for (int i = 0; i < 600; ++i)
            for (int k = 0; k < 12; ++k) check += k == 3 ? i : i * k;
        if (answer != check * 20) return 4;
        if (off ? misses < 20000 : misses > 60000) return 5;
    } else {
        return 99;
    }
    puts("ok");
    return 0;
}
