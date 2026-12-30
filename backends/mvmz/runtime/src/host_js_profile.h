#pragma once
#include "quickjs.h"
// PC tool only (FH_JSPROF=N): samples the running script about every 10,000
// calls and loop turns (V8 build: every 0.2 ms), and prints the most sampled
// functions every N frames.
// The scripts are not wrapped, so their fast paths behave as usual.
namespace host_js_profile {
void install(JSRuntime *rt, JSContext *ctx);
void frame(unsigned frameNo, unsigned every);
// FH_HEAPSNAP=N:file: every N frames, everything alive and what holds it (Chrome's .heapsnapshot).
void heapSnapshot(const char *path);
void allocations(unsigned frameNo, unsigned every);   // FH_JSALLOC=N (V8 build): bytes allocated a frame, by function
}
