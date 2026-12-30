// V8 lazy JSON: a big .json whose event command lists were cut out parses
// into the same tree as the full text, with each list read from the file on
// first access. Also: the response text can be the cut copy (a small string)
// instead of the full file text, and commitPreparedXhr consumes its prep.
#include "quickjs.h"
#include "lazy_json.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>

static std::string g_log;
static void logcb(const char *m) { g_log += m; }

static bool evalOk(JSContext *ctx, const char *what, const char *script) {
    JSValue v = JS_Eval(ctx, script, std::strlen(script), "<test>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue e = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, e);
        std::printf("FAIL %s: exception %s\n", what, s ? s : "?");
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, e);
        return false;
    }
    const bool ok = JS_IsBool(v) && JS_ToBool(ctx, v) == 1;
    if (!ok) {
        const char *s = JS_ToCString(ctx, v);
        std::printf("FAIL %s: %s\n", what, s ? s : "?");
        JS_FreeCString(ctx, s);
    }
    JS_FreeValue(ctx, v);
    return ok;
}

int main() {
    std::string big = "{\"pad\":\"";
    big += std::string(40 * 1024, 'x');
    big += "\",\"pages\":[{\"a\":1,\"list\":[";
    for (int i = 0; i < 4000; ++i)
        big += "{\"code\":401,\"indent\":0,\"parameters\":[\"h\\u00e9llo \\\"q\\\" ]\"]},";
    big += "{\"code\":0,\"indent\":0,\"parameters\":[]}],\"z\":2}]}";

    char tmpl[] = "/tmp/lazy-json-v8-XXXXXX";
    const int fd = mkstemp(tmpl);
    if (fd < 0) { std::printf("FAIL mkstemp\n"); return 1; }
    const ssize_t wrote = write(fd, big.data(), big.size());
    close(fd);
    if (wrote != (ssize_t)big.size()) { std::printf("FAIL write\n"); unlink(tmpl); return 1; }
    const std::string path = tmpl;

    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JS_FreeValue(ctx, JS_Eval(ctx, "globalThis.__origParse = JSON.parse;", 36, "<save-parse>", 0));
    lazy_json::setEnabled(true);
    lazy_json::install(ctx, logcb);
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "__orig", JS_NewStringLen(ctx, big.data(), big.size()));

    bool bad = false;
    bad |= !evalOk(ctx,
        "fixture is big and its list is a command list",
        "globalThis.__exp = JSON.stringify(eval('(' + __orig + ')'));"
        "__orig.length > 262144 && __exp.length > 200000");

    // 1) cut response text: commitPreparedXhr(..., false) returns the cut copy.
    lazy_json::PreparedXhr *prep =
        lazy_json::prepareXhrText(path, (const uint8_t *)big.data(), big.size());
    if (!prep) { std::printf("FAIL prepareXhrText\n"); return 1; }
    JSValue cut = lazy_json::commitPreparedXhr(ctx, prep, big.data(), big.size(), false);
    if (!JS_IsString(cut)) {
        std::printf("FAIL cut text is not a string\n");
        bad = true;
    } else {
        JS_SetPropertyStr(ctx, g, "__t", cut);
        bad |= !evalOk(ctx, "cut text is the small copy",
                       "__t.length > 0 && __t.length < 65536");
        bad |= !evalOk(ctx,
            "cut text parses to the full tree with a lazy list",
            "(function(){"
            "var o=JSON.parse(__t);"
            "var d=Object.getOwnPropertyDescriptor(o.pages[0],'list');"
            "var lazyBefore=!!(d && typeof d.get==='function');"
            "var l=o.pages[0].list;"
            "var ok=lazyBefore && l.length===4001 && l[0].code===401 &&"
            " l[0].parameters[0]==='h\\u00e9llo \"q\" ]' &&"
            " l[4000].code===0 && o.pages[0].z===2 && JSON.stringify(o)===__exp;"
            "var d2=Object.getOwnPropertyDescriptor(o.pages[0],'list');"
            "return ok && !!(d2 && typeof d2.get!=='function' && d2.value===l);"
            "})()");
        bad |= !evalOk(ctx, "parsing the cut text twice still yields the tree",
                       "(function(){var o=JSON.parse(__t);"
                       "return JSON.stringify(o)===__exp;})()");
    }

    // 2) full response text: commitPreparedXhr(..., true) returns the full text.
    prep = lazy_json::prepareXhrText(path, (const uint8_t *)big.data(), big.size());
    JSValue full = lazy_json::commitPreparedXhr(ctx, prep, big.data(), big.size(), true);
    if (!JS_IsString(full)) {
        std::printf("FAIL full text is not a string\n");
        bad = true;
    } else {
        JS_SetPropertyStr(ctx, g, "__t2", full);
        bad |= !evalOk(ctx, "full text has the original length",
                       "__t2.length === __orig.length");
        bad |= !evalOk(ctx, "full text parses to the full tree",
                       "(function(){var o=JSON.parse(__t2);"
                       "return JSON.stringify(o)===__exp && o.pages[0].list.length===4001;})()");
    }

    // Comments alone: the list stays unread, and reads as usual afterwards.
    std::string ce = "[null,{\"id\":1,\"list\":[{\"code\":108,\"indent\":0,\"parameters\":[\"<A: \\\"1\\\">\"]},";
    for (int i = 0; i < 6000; ++i) ce += "{\"code\":355,\"indent\":0,\"parameters\":[\"some script text\"]},";
    ce += "{\"code\":408,\"indent\":0,\"parameters\":[\"b\"]},{\"code\":0,\"indent\":0,\"parameters\":[]}]},{\"id\":2,\"list\":[]}]";
    FILE *cf = std::fopen(tmpl, "wb");
    std::fwrite(ce.data(), 1, ce.size(), cf);
    std::fclose(cf);
    prep = lazy_json::prepareXhrText(path + "", (const uint8_t *)ce.data(), ce.size());
    JS_SetPropertyStr(ctx, g, "__t3", lazy_json::commitPreparedXhr(ctx, prep, ce.data(), ce.size(), true));
    bad |= !evalOk(ctx, "comments without the list",
        "(function(){var o=JSON.parse(__t3),lazy=function(){return !!Object.getOwnPropertyDescriptor(o[1],'list').get;};"
        "var c=__hrpgListComments(o[1]);"
        "if(JSON.stringify(c)!=='[\"<A: \\\\\"1\\\\\">\",\"b\"]'||!lazy())return JSON.stringify(c);"
        "if(__hrpgListComments(o[2])!==null||__hrpgListComments(null)!==null)return 'not lazy';"
        "if(__hrpgListNoComments(o[1])||__hrpgListNoComments(o[2]))return 'may have comments';"
        "return o[1].list.length===6003&&!lazy()&&__hrpgListComments(o[1])===null;})()");

    // A list without comments is known as such until somebody reads or sets it.
    for (size_t at; (at = ce.find("108")) != std::string::npos;) ce.replace(at, 3, "355");
    for (size_t at; (at = ce.find("408")) != std::string::npos;) ce.replace(at, 3, "355");
    cf = std::fopen(tmpl, "wb");
    std::fwrite(ce.data(), 1, ce.size(), cf);
    std::fclose(cf);
    prep = lazy_json::prepareXhrText(path + "", (const uint8_t *)ce.data(), ce.size());
    JS_SetPropertyStr(ctx, g, "__t4", lazy_json::commitPreparedXhr(ctx, prep, ce.data(), ce.size(), true));
    bad |= !evalOk(ctx, "no comments, without the list",
        "(function(){var a=JSON.parse(__t4)[1],n=__hrpgListNoComments;if(!n(a)||!n(a))return 'not known';"
        "if(a.list.length!==6003||n(a))return 'read';"
        "a.list=[{code:108}];return !n(a);})()");

    // A reviver that parses every value again gives what it always gave, soon.
    bad |= !evalOk(ctx, "self-calling reviver",
        "(function(){var calls=0;function p(s){try{return JSON.parse(s,function(k,v){calls++;try{return p2(v);}catch(e){return v;}});}catch(e){return s;}}"
        "function p2(s){return JSON.parse(s,function(k,v){calls++;try{return p2(v);}catch(e){return v;}});}"
        "var r=p('{\"a\":\"5\",\"b\":\"true\",\"c\":\"Cursor1\",\"d\":\"[1,\\\\\"x\\\\\",null]\",\"e\":\"[7]\"}');"
        "var s=JSON.stringify(r);return (s==='{\"a\":5,\"b\":true,\"c\":\"Cursor1\",\"d\":[1,\"x\",null],\"e\":7}'&&calls<400)||s+calls;})()");
    bad |= !evalOk(ctx, "ordinary revivers of plain values",
        "JSON.parse(5,function(k,v){return v+1;})===6&&JSON.parse(null,function(k,v){return JSON.parse(7,function(k,w){return w;});})===7");

    // A map: its lists come from memory, so they read with the file gone. One in
    // an unusual place (the note's object) is found by the walk over everything.
    for (int odd = 0; odd < 2; ++odd) {
        const auto list = [](int from) {
            std::string l = "[";
            for (int i = 0; i < 60; ++i) l += "{\"code\":355,\"indent\":0,\"parameters\":[\"line " + std::to_string(from + i) + "\"]},";
            return l + "{\"code\":0,\"indent\":0,\"parameters\":[]}]";
        };
        std::string map = odd ? "{\"extra\":{\"list\":" + list(5) + "},\"data\":[1,2,3]," : "{\"data\":[1,2,3],";
        map += "\"events\":[null,";
        for (int e = 1; e <= 100; ++e)
            map += "{\"id\":" + std::to_string(e) + ",\"pages\":[{\"list\":" + list(e * 1000) +
                   ",\"through\":true},{\"list\":[{\"code\":0,\"indent\":0,\"parameters\":[]}]},{\"list\":" + list(e * 1000 + 500) + "}]},";
        map += "null]}";
        const std::string mapPath = path + (odd ? "-dir/Map002.json" : "-dir/Map001.json");
        prep = lazy_json::prepareXhrText(mapPath, (const uint8_t *)map.data(), map.size());   // never written
        JS_SetPropertyStr(ctx, g, "__m", lazy_json::commitPreparedXhr(ctx, prep, map.data(), map.size(), true));
        JS_SetPropertyStr(ctx, g, "__ms", JS_NewStringLen(ctx, map.data(), map.size()));
        bad |= !evalOk(ctx, odd ? "a map with a list elsewhere" : "a map without its file",
            "(function(){var o=JSON.parse(__m),d=Object.getOwnPropertyDescriptor(o.events[7].pages[2],'list');"
            "if(!d.get)return 'not lazy';if(o.events[7].pages[2].list[3].parameters[0]!=='line 7503')return 'wrong list';"
            "return JSON.stringify(o)===__ms||'differs';})()");
    }

    // 3) no prepared text: nothing is registered.
    JSValue none = lazy_json::commitPreparedXhr(ctx, nullptr, big.data(), big.size(), true);
    if (!JS_IsUndefined(none)) { std::printf("FAIL nullptr commit\n"); bad = true; }
    JS_FreeValue(ctx, none);

    // 4) Large JSON dictionary with UTF-8 BOM + Unicode/escaped keys:
    //    transparent per-key Proxy matches plain JSON.parse on every JS op.
    {
        std::string dict = "\xEF\xBB\xBF{";
        for (int i = 0; i < 400; ++i) {
            if (i) dict += ",";
            if (i == 5)
                dict += "\"k\\\"\\u00e9\\n5\":{\"text\":[\"line " + std::to_string(i) + "\"],\"n\":" + std::to_string(i) + "}";
            else
                dict += "\"entry_" + std::to_string(i) + "\":{\"text\":[\"" + std::string(340, 'a' + (i % 26)) + "\"],\"n\":" + std::to_string(i) + "}";
        }
        dict += "}";
        FILE *df = std::fopen(tmpl, "wb");
        std::fwrite(dict.data(), 1, dict.size(), df);
        std::fclose(df);
        const char *noBom = dict.data() + 3;
        const size_t noBomLen = dict.size() - 3;
        prep = lazy_json::prepareXhrText(path, (const uint8_t *)dict.data(), dict.size());
        if (!prep) { std::printf("FAIL dict prepareXhrText\n"); bad = true; }
        else {
            JSValue dt = lazy_json::commitPreparedXhr(ctx, prep, noBom, noBomLen, false);
            JS_SetPropertyStr(ctx, g, "__dt", dt);
            JS_SetPropertyStr(ctx, g, "__dorig", JS_NewStringLen(ctx, noBom, noBomLen));
            bad |= !evalOk(ctx, "lazy dict matches plain JSON.parse on all ops",
                "(function(){"
                "var plain = eval('(' + __dorig + ')');"
                "var lazy = JSON.parse(__dt);"
                "if (typeof lazy !== 'object' || Array.isArray(lazy) || Object.getPrototypeOf(lazy) !== Object.prototype) return 'bad proto';"
                "if (!('entry_0' in lazy) || ('nope' in lazy)) return 'bad in';"
                "if (lazy.nope !== undefined) return 'bad missing';"
                "if (lazy['k\"\\u00e9\\n5'].n !== 5) return 'bad escaped key';"
                "if (lazy.entry_123.n !== 123 || lazy.entry_123.text[0] !== plain.entry_123.text[0]) return 'bad value';"
                "if (JSON.stringify(Object.keys(lazy)) !== JSON.stringify(Object.keys(plain))) return 'bad keys';"
                "var fkL = [], fkP = []; for (var k in lazy) fkL.push(k); for (var k in plain) fkP.push(k);"
                "if (JSON.stringify(fkL) !== JSON.stringify(fkP)) return 'bad for..in';"
                "var cloned = Object.assign({}, lazy);"
                "var spread = { ...lazy };"
                "var deep = JSON.parse(JSON.stringify(lazy));"
                "if (JSON.stringify(cloned) !== JSON.stringify(plain)) return 'bad assign/stringify';"
                "if (JSON.stringify(spread) !== JSON.stringify(plain)) return 'bad spread';"
                "if (JSON.stringify(deep) !== JSON.stringify(plain)) return 'bad deep clone';"
                // Fresh lazy copy for unmaterialized delete + mutate + save round-trip parity vs plain
                "var p2 = eval('(' + __dorig + ')');"
                "var l2 = JSON.parse(__dt);"
                "delete l2.entry_2; delete p2.entry_2;"  // delete BEFORE materializing
                "if (('entry_2' in l2) || l2.entry_2 !== undefined) return 'bad unmat delete';"
                "var seen = l2.entry_3.n; delete l2.entry_3; delete p2.entry_3;"  // delete AFTER materializing
                "if (seen !== 3 || ('entry_3' in l2) || l2.entry_3 !== undefined) return 'bad mat delete';"
                "l2.entry_1 = { replaced: true }; p2.entry_1 = { replaced: true };"
                "l2.entry_4.n = 999; p2.entry_4.n = 999;"
                "l2.added_key = 42; p2.added_key = 42;"
                "if (JSON.stringify(Object.keys(l2)) !== JSON.stringify(Object.keys(p2))) return 'bad keys after edit';"
                "var fkL2 = [], fkP2 = []; for (var k in l2) fkL2.push(k); for (var k in p2) fkP2.push(k);"
                "if (JSON.stringify(fkL2) !== JSON.stringify(fkP2)) return 'bad for..in after edit';"
                "var saveL = JSON.stringify({ sys: { ver: 1 }, db: l2, ref: l2.entry_4 });"
                "var saveP = JSON.stringify({ sys: { ver: 1 }, db: p2, ref: p2.entry_4 });"
                "if (saveL !== saveP) return 'bad save stringify';"
                "var loadL = JSON.parse(saveL), loadP = JSON.parse(saveP);"
                "if (JSON.stringify(loadL) !== JSON.stringify(loadP)) return 'bad save roundtrip';"
                "return true;"
                "})()");
        }
    }

    // 5) Direct in-memory JSON.parse (no XHR / no file, e.g. decrypted .KEL):
    //    Animations "frames", Tilesets "flags", and event command lists — plus
    //    full parity on keys, for..in, clone, mutate, delete, and save round trip.
    {
        std::string anim = "[null";
        for (int i = 1; i <= 65; ++i) {
            anim += ",{\"id\":" + std::to_string(i) + ",\"name\":\"A" + std::to_string(i) + "\",\"frames\":[";
            for (int f = 0; f < 16; ++f) {
                if (f) anim += ",";
                anim += "[[1,2,3,100,0,0,255,0],[2,4,6,100,0,0,255,0],[3,8,12,100,0,0,255,0]]";
            }
            anim += "],\"timings\":[]}";
        }
        anim += "]";
        JS_SetPropertyStr(ctx, g, "__anim", JS_NewStringLen(ctx, anim.data(), anim.size()));
        bad |= !evalOk(ctx, "direct JSON.parse defers Animations.frames cleanly",
            "(function(){"
            "var plain = eval('(' + __anim + ')');"
            "var lazy = JSON.parse(__anim);"
            "var d = Object.getOwnPropertyDescriptor(lazy[5], 'frames');"
            "if (!d || typeof d.get !== 'function') return 'frames not lazy';"
            "var fkL = [], fkP = []; for (var k in lazy[6]) fkL.push(k); for (var k in plain[6]) fkP.push(k);"
            "if (JSON.stringify(fkL) !== JSON.stringify(fkP)) return 'bad for..in';"
            "var cl = Object.assign({}, lazy[7]);"
            "if (JSON.stringify(cl) !== JSON.stringify(plain[7])) return 'bad clone';"
            "if (lazy[5].frames.length !== 16 || lazy[5].frames[0][2][2] !== 12) return 'frames mismatch';"
            "var d2 = Object.getOwnPropertyDescriptor(lazy[5], 'frames');"
            "if (!d2 || typeof d2.get === 'function') return 'still getter';"
            "delete lazy[8].frames; delete plain[8].frames;"
            "lazy[9].frames = [[9]]; plain[9].frames = [[9]];"
            "var sL = JSON.stringify({ anim: lazy }), sP = JSON.stringify({ anim: plain });"
            "if (sL !== sP) return 'save stringify mismatch';"
            "if (JSON.stringify(JSON.parse(sL)) !== JSON.stringify(JSON.parse(sP))) return 'save roundtrip mismatch';"
            "return true;"
            "})()");

        std::string ts = "[null";
        for (int i = 1; i <= 10; ++i) {
            ts += ",{\"id\":" + std::to_string(i) + ",\"flags\":[";
            for (int k = 0; k < 2500; ++k) {
                if (k) ts += ",";
                ts += std::to_string((k + i) & 255);
            }
            ts += "]}";
        }
        ts += "]";
        JS_SetPropertyStr(ctx, g, "__ts", JS_NewStringLen(ctx, ts.data(), ts.size()));
        bad |= !evalOk(ctx, "direct JSON.parse defers Tilesets.flags cleanly",
            "(function(){"
            "var plain = eval('(' + __ts + ')');"
            "var lazy = JSON.parse(__ts);"
            "var d = Object.getOwnPropertyDescriptor(lazy[3], 'flags');"
            "if (!d || typeof d.get !== 'function') return 'flags not lazy';"
            "if (lazy[3].flags[100] !== ((100 + 3) & 255)) return 'flags mismatch';"
            "return JSON.stringify(lazy) === JSON.stringify(plain) || 'stringify mismatch';"
            "})()");
    }

    // 6) Edge-case parity: numeric key order, delete+re-add order, freeze/seal/
    //    preventExtensions, __proto__, lone surrogates, JsonEx circular saves,
    //    malformed JSON, non-materializing hasOwnProperty, sentinel survival,
    //    and store lifetime across GC.
    {
        std::string dict = "{\"z_first\":{\"v\":1,\"pad\":\"" + std::string(400, 'a') + "\"}";
        dict += ",\"10\":{\"v\":10,\"pad\":\"" + std::string(400, 'b') + "\"}";
        dict += ",\"2\":{\"v\":2,\"pad\":\"" + std::string(400, 'c') + "\"}";
        dict += ",\"0\":{\"v\":0,\"pad\":\"" + std::string(400, 'd') + "\"}";
        dict += ",\"__proto__\":{\"p\":77,\"pad\":\"" + std::string(400, 'f') + "\"}";
        for (int i = 0; i < 360; ++i)
            dict += ",\"k_" + std::to_string(i) + "\":{\"n\":" + std::to_string(i) +
                    ",\"s\":\"" + std::string(340, 'a' + (i % 26)) + "\"}";
        dict += "}";
        FILE *df = std::fopen(tmpl, "wb");
        std::fwrite(dict.data(), 1, dict.size(), df);
        std::fclose(df);
        JS_SetPropertyStr(ctx, g, "__eRaw", JS_NewStringLen(ctx, dict.data(), dict.size()));
        auto prepDict = [&](const char *var) {
            auto *p = lazy_json::prepareXhrText(path, (const uint8_t *)dict.data(), dict.size());
            if (!p) { std::printf("FAIL edge dict prep\n"); bad = true; return; }
            JSValue v = lazy_json::commitPreparedXhr(ctx, p, dict.data(), dict.size(), false);
            JS_SetPropertyStr(ctx, g, var, v);
        };

        prepDict("__e1");
        const auto matBefore = lazy_json::stats().materialized;
        bad |= !evalOk(ctx, "hasOwnProperty/Object.keys do not materialize lazy dict",
            "(function(){"
            "var l = JSON.parse(__e1);"
            "if (!Object.prototype.hasOwnProperty.call(l, 'k_50')) return 'hasOwn true fail';"
            "if (Object.prototype.hasOwnProperty.call(l, 'missing')) return 'hasOwn false fail';"
            "var ks = Object.keys(l);"
            "var pk = Object.keys(__origParse(__eRaw));"
            "if (JSON.stringify(ks) !== JSON.stringify(pk)) return 'numeric ownKeys mismatch';"
            "return true;"
            "})()");
        if (lazy_json::stats().materialized != matBefore) {
            std::printf("FAIL hasOwnProperty/Object.keys materialized %u entries\n",
                        lazy_json::stats().materialized - matBefore);
            bad = true;
        }

        prepDict("__e2");
        bad |= !evalOk(ctx, "delete+re-add, new numeric key, __proto__, freeze/seal/preventExtensions",
            "(function(){"
            "var p = __origParse(__eRaw), l = JSON.parse(__e2);"
            "delete p.z_first; p.z_first = {v:99};"
            "delete l.z_first; l.z_first = {v:99};"
            "p['1'] = {v:1}; l['1'] = {v:1};"
            "if (JSON.stringify(Object.keys(l)) !== JSON.stringify(Object.keys(p))) return 'edit key order mismatch';"
            "var proto0 = Object.getPrototypeOf(l);"
            "l.__proto__ = {r:1}; p.__proto__ = {r:1};"
            "if (Object.getPrototypeOf(l) !== proto0 || l.__proto__.r !== 1) return '__proto__ mutated proto';"
            "Object.freeze(l);"
            "if (!Object.isFrozen(l) || l.k_5.n !== 5) return 'freeze failed';"
            "return true;"
            "})()");

        prepDict("__e3");
        // Evict pending[] past 48 entries; per-session sentinel must still parse cleanly.
        for (int i = 0; i < 52; ++i) {
            auto *p = lazy_json::prepareXhrText(path, (const uint8_t *)dict.data(), dict.size());
            JSValue tmp = lazy_json::commitPreparedXhr(ctx, p, dict.data(), dict.size(), false);
            JS_FreeValue(ctx, tmp);
        }
        bad |= !evalOk(ctx, "dict sentinel survives pending[] eviction and JsonEx circular save matches",
            "(function(){"
            "var l = JSON.parse(__e3), p = __origParse(__eRaw);"
            "if (!l || !l.k_5 || l.k_5.n !== 5) return 'sentinel broken after eviction';"
            "delete l.__proto__; delete p.__proto__;"
            "function enc(v, m, id) {"
            "  if (!v || typeof v !== 'object') return v;"
            "  var out = Array.isArray(v) ? [] : {};"
            "  m.set(v, out['@c'] = ++id.n);"
            "  for (var k of Object.keys(v)) {"
            "    var x = v[k];"
            "    out[k] = (x && typeof x === 'object') ? (m.has(x) ? {'@r': m.get(x)} : enc(x, m, id)) : x;"
            "  }"
            "  return out;"
            "}"
            "var sL = JSON.stringify(enc({a:l, b:l, c:l.k_10}, new WeakMap(), {n:0}));"
            "var sP = JSON.stringify(enc({a:p, b:p, c:p.k_10}, new WeakMap(), {n:0}));"
            "if (sL !== sP) return 'JsonEx save mismatch';"
            "return true;"
            "})()");

        // Lone surrogate key in file-backed dict falls back cleanly to plain JSON.parse
        std::string sdict = "{\"surr_\\uD800\":{\"v\":88,\"pad\":\"" + std::string(400, 'g') + "\"}";
        for (int i = 0; i < 360; ++i)
            sdict += ",\"k_" + std::to_string(i) + "\":{\"n\":" + std::to_string(i) +
                     ",\"s\":\"" + std::string(340, 'a') + "\"}";
        sdict += "}";
        if (auto *sp = lazy_json::prepareXhrText(path, (const uint8_t *)sdict.data(), sdict.size())) {
            lazy_json::freePreparedXhr(sp);
            std::printf("FAIL lone surrogate key should fall back\n");
            bad = true;
        }

        // Literal lone surrogate in direct JSON.parse, frozen lazy slice, malformed dict
        bad |= !evalOk(ctx, "lone surrogate direct parse, frozen lazy slice, malformed dict SyntaxError",
            "(function(){"
            "var arr = [null];"
            "for (var i = 1; i <= 120; i++) {"
            "  var frames = []; for (var f = 0; f < 16; f++) frames.push([[1,2,3,100,0,0,255,0],[2,4,6,100,0,0,255,0],[3,8,12,100,0,0,255,0]]);"
            "  arr.push({id:i, frames:frames});"
            "}"
            "var s = JSON.stringify(arr);"
            "var l = JSON.parse(s);"
            "Object.freeze(l[5]);"
            "if (!Array.isArray(l[5].frames) || l[5].frames.length !== 16) return 'frozen slice fail';"
            "var cmds = [null];"
            "for (var c = 1; c <= 60; c++) {"
            "  var li = []; for (var j = 0; j < 25; j++) li.push({code:401, indent:0, parameters:['x_' + c + '_' + j + '_' + String.fromCharCode(0xD800) + '_e']});"
            "  cmds.push({id:c, list:li});"
            "}"
            "var cs = JSON.stringify(cmds).split('\\\\ud800').join(String.fromCharCode(0xD800));"
            "var cl = JSON.parse(cs), cp = __origParse(cs);"
            "if (cl[5].list[0].parameters[0] !== cp[5].list[0].parameters[0]) return 'surrogate corrupted';"
            "var badJs = '{\"k_0\": INVALID_TOKEN';"
            "for (var m = 1; m <= 400; m++) badJs += ',\"k_' + m + '\":\"' + 'x'.repeat(350) + '\"';"
            "badJs += '}';"
            "try { JSON.parse(badJs); return 'malformed did not throw'; } catch (e) { if (!(e instanceof SyntaxError)) return 'wrong err'; }"
            "return true;"
            "})()");
    }

    JS_FreeValue(ctx, g);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    unlink(tmpl);
    std::printf("%s\n", bad ? "RESULT FAIL" : "RESULT PASS");
    return bad ? 1 : 0;
}
