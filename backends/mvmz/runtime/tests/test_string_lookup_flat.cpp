// Tests string_lookup_flat.h: source rewrite invariants + runtime equivalence on V8 and QuickJS.
#undef NDEBUG
#include "../src/string_lookup_flat.h"
#include "quickjs.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

static std::string evalStr(JSContext *ctx, const std::string &src, const char *name) {
    JSValue v = JS_Eval(ctx, src.c_str(), src.size(), name, JS_EVAL_TYPE_GLOBAL);
    assert(!JS_IsException(v));
    const char *cs = JS_ToCString(ctx, v);
    assert(cs != nullptr);
    std::string out(cs);
    JS_FreeCString(ctx, cs);
    JS_FreeValue(ctx, v);
    return out;
}

int main() {
    // 1. Variant 1: pre-IIFE alias + in-place array rotation + self-memoizing getter.
    const std::string v1 =
        "const _0xaa11=_0x1c32;\n"
        "(function(_0x99,_0x88){const _0x77=_0x1c32,_0x66=_0x99();"
        "while(!![]){if(_0x77(0x68)==='beta')break;_0x66.push(_0x66.shift());}}"
        "(_0x1b74,0x1));\n"
        "function _0x1b74(){const _0x55=['alpha','beta','gamma'];"
        "_0x1b74=function(){return _0x55;};return _0x1b74();}\n"
        "function _0x1c32(_0x21,_0x5e){const _0x1b=_0x1b74();"
        "return _0x1c32=function(_0x1c,_0x6e){_0x1c=_0x1c-0x68;"
        "let _0x5d=_0x1b[_0x1c];return _0x5d;},_0x1c32(_0x21,_0x5e);}\n"
        "[_0xaa11(0x68),_0xaa11(0x69),_0xaa11(0x6a),_0x1c32(0x68),_0x1c32(0x6a)].join(',');\n";

    std::string v1Flat = v1;
    assert(string_lookup_flat::flatten(v1Flat, "js/plugins/TestV1.js") == 1);
    assert(std::count(v1Flat.begin(), v1Flat.end(), '\n') == std::count(v1.begin(), v1.end(), '\n'));
    assert(v1Flat.find("_0x1c32=function") == std::string::npos);

    // 2. Variant 2: direct array binding.
    const std::string v2 =
        "const _0x5d5e=['one','two','three'];\n"
        "const _0xac00=_0x3a0e;\n"
        "function _0x3a0e(_0x1b,_0x58){return _0x3a0e=function(_0x5d,_0x3a){"
        "_0x5d=_0x5d-0x145;let _0x28=_0x5d5e[_0x5d];return _0x28;},_0x3a0e(_0x1b,_0x58);}\n"
        "[_0xac00(0x145),_0xac00(0x146),_0x3a0e(0x147)].join(',');\n";

    std::string v2Flat = v2;
    assert(string_lookup_flat::flatten(v2Flat, "js/plugins/TestV2.js") == 1);
    assert(std::count(v2Flat.begin(), v2Flat.end(), '\n') == std::count(v2.begin(), v2.end(), '\n'));
    assert(v2Flat.find("_0x3a0e=function") == std::string::npos);

    // 3. Negative cases must not be rewritten.
    const char *negatives[] = {
        // Non-memoizing array getter (returns fresh array each time)
        "function _0x1b74(){return ['a','b'];}\n"
        "function _0x1c32(_0x21,_0x5e){const _0x1b=_0x1b74();"
        "return _0x1c32=function(_0x1c,_0x6e){_0x1c=_0x1c-0x68;"
        "let _0x5d=_0x1b[_0x1c];return _0x5d;},_0x1c32(_0x21,_0x5e);}\n",
        // Missing direct array binding
        "function _0x3a0e(_0x1b,_0x58){return _0x3a0e=function(_0x5d,_0x3a){"
        "_0x5d=_0x5d-0x145;let _0x28=_0x5d5e[_0x5d];return _0x28;},_0x3a0e(_0x1b,_0x58);}\n",
        // Inside expression position (not statement boundary)
        "const _0x5d5e=['a'];const f=function _0x3a0e(_0x1b,_0x58){return _0x3a0e=function(_0x5d,_0x3a){"
        "_0x5d=_0x5d-0x145;let _0x28=_0x5d5e[_0x5d];return _0x28;},_0x3a0e(_0x1b,_0x58);};\n",
        // Extra decoding logic in body
        "function _0x1b74(){const _0x55=['a'];_0x1b74=function(){return _0x55;};return _0x1b74();}\n"
        "function _0x1c32(_0x21,_0x5e){const _0x1b=_0x1b74();"
        "return _0x1c32=function(_0x1c,_0x6e){_0x1c=_0x1c-0x68;"
        "let _0x5d=_0x1b[_0x1c];_0x5d=atob(_0x5d);return _0x5d;},_0x1c32(_0x21,_0x5e);}\n",
    };
    for (const char *neg : negatives) {
        std::string s = neg;
        assert(string_lookup_flat::flatten(s, "neg.js") == 0);
        assert(s == neg);
    }

    // 4. Deterministic cache slot names per key; distinct across keys.
    std::string v1Flat2 = v1;
    assert(string_lookup_flat::flatten(v1Flat2, "js/plugins/TestV1.js") == 1);
    assert(v1Flat == v1Flat2);
    std::string v1Other = v1;
    assert(string_lookup_flat::flatten(v1Other, "js/plugins/Other.js") == 1);
    assert(v1Flat != v1Other);

    // 5. Execute original and flattened code on the active JS engine (V8 or QuickJS)
    // and assert identical outputs + zero self-reassignment.
    JSRuntime *rt = JS_NewRuntime();
    assert(rt);
    {
        JSContext *c1 = JS_NewContext(rt);
        assert(c1);
        const std::string r1Orig = evalStr(c1, v1, "v1_orig.js");
        JS_FreeContext(c1);

        JSContext *c2 = JS_NewContext(rt);
        assert(c2);
        const std::string r1Flat = evalStr(c2, v1Flat, "v1_flat.js");
        assert(r1Orig == "beta,gamma,alpha,beta,alpha");
        assert(r1Flat == r1Orig);
        // Verify flattened decoder never reassigns itself on repeated alias calls.
        const std::string sameRef = evalStr(c2,
            "var _before = _0x1c32; _0xaa11(0x68); _0xaa11(0x69); String(_before === _0x1c32 && _0xaa11 === _0x1c32);",
            "v1_check.js");
        assert(sameRef == "true");
        JS_FreeContext(c2);
    }
    {
        JSContext *c1 = JS_NewContext(rt);
        assert(c1);
        const std::string r2Orig = evalStr(c1, v2, "v2_orig.js");
        JS_FreeContext(c1);

        JSContext *c2 = JS_NewContext(rt);
        assert(c2);
        const std::string r2Flat = evalStr(c2, v2Flat, "v2_flat.js");
        assert(r2Orig == "one,two,three");
        assert(r2Flat == r2Orig);
        const std::string sameRef = evalStr(c2,
            "var _before = _0x3a0e; _0xac00(0x145); String(_before === _0x3a0e && _0xac00 === _0x3a0e);",
            "v2_check.js");
        assert(sameRef == "true");
        JS_FreeContext(c2);
    }
    JS_FreeRuntime(rt);
    puts("ok");
    return 0;
}
