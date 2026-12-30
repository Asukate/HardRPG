#pragma once
// Starts a collection in steps the way the frame loop does: what the last one
// left is swept first, a few pages per frame.
#include "quickjs.h"
static inline void startSteps(JSContext *ctx) {
    JS_V8_StartIncrementalGc(ctx);
    for (int frame = 0; !JS_V8_MarkingInSteps() && frame < 10000; ++frame) JS_V8_SweepSome(12000);
}
