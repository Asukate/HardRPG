// Changed loops over note tags give what the plugin's own loop gives.
#include "quickjs.h"
#include <cstdio>
#include <cstdlib>
#include <string>

static JSContext *ctx;
static std::string run(const std::string &s, const char *name) {
    JSValue v = JS_Eval(ctx, s.data(), s.size(), name, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) v = JS_GetException(ctx);
    const char *t = JS_ToCString(ctx, v);
    const std::string r = t ? t : "?";
    if (t) JS_FreeCString(ctx, t);
    JS_FreeValue(ctx, v);
    return r;
}

int main() {
    ctx = JS_NewContext(JS_NewRuntime());
    // Tags of many shapes, notes made of parts of them, with line ends of all kinds.
    static const char *const tags[] = {"<(?:MY TAG)>", "<\\\\/(?:MY TAG)>", "<(?:CUSTOM|SET)[ ](.*)[ ](?:EVAL)>", "<(.*) RATE:[ ](\\\\d+)>",
                                       "<(?:HP|MAX HP):[ ]([\\\\+\\\\-]\\\\d+)>", "[ ]*<x>", "(.*):[ ](.*)", "<ab|cd", "<[ ]?y", "a<\\\\/b>", "<\\xC9t>"};
    std::string body, decl;
    int k = 0;
    for (const char *t : tags) {
        std::string re;
        for (const char *p = t; *p; ++p) { if (*p == '\\' && p[1] == '\\') ++p; re += *p; }
        decl += "var note" + std::to_string(k) + " = /" + re + "/i;\n";
        body += std::string(k ? " else " : "") + "if (line.match(note" + std::to_string(k) + ")) { out.push(" + std::to_string(k) +
                " + RegExp.$1 + '|' + RegExp.$2); }";
        ++k;
    }
    const std::string f = "function(group) {\n" + decl +
        "var out = [];\nfor (var n = 0; n < group.length; n++) {\nvar obj = group[n];\n"
        "var notedata = obj.note.split(/[\\r\\n]+/);\nout.push(RegExp.$1 + RegExp.lastMatch);\n"
        "for (var i = 0; i < notedata.length; i++) {\nvar line = notedata[i];\n" + body + " else { out.push(line); }\n}\n}\nreturn out;\n};\n" +
        "//" + std::string(5000, ' ') + "\n";
    run("var quick = " + f, "a.js");
    run("var plain = " + f, "<own>");  // engine scripts keep their text
    int bad = 0;
    auto check = [&](const char *what, const std::string &got, const std::string &want) {
        if (got != want) { std::printf("FAIL %s: %s\n", what, got.c_str()); ++bad; }
    };
    check("changed", run("[quick,plain].map(function(f){return String(f).indexOf('__hrpgNoteLines(')>=0}).join()", "<t>"), "true,false");
    check("same results", run(
        "(function(){var p=['<','<<','MY TAG','my tag>','</MY TAG>','<my TAG>','<custom ','<SET a EVAL>',' eval>','<x>','<X','x>','<cd','ab','<ab',"
        "'<hp: +5>','<Max HP: -12>','<fire rate: 50>','key: value','\\n','\\r\\n','\\n\\n','\\r',' ','','<\\u00c9t>','<\\u00e9T>','a</b>','A</B>','< y','<y',"
        "'\\u65e5','<\\u65e5 rate: 5>','<\\u017fet a eval>','if (a < my) b','>','/'],r=1,seen=0;"
        "function next(n){r=(r*1103515245+12345)&0x7fffffff;return (r>>8)%n;}"
        "for(var t=0;t<4000;t++){var g=[];for(var n=0;n<3;n++){var s='';for(var j=next(14);j>0;j--)s+=p[next(p.length)];g.push({note:s});}"
        "g.push(g[next(3)]);'x'.match(/(x)/);var a=plain(g);'x'.match(/(x)/);var b=quick(g);seen+=a.length;"
        "if(JSON.stringify(a)!==JSON.stringify(b))return JSON.stringify([g,a,b]);}"
        "return seen>40000?'same':'too few '+seen;})()", "<t>"), "same");
    check("no note", run("(function(){var r=[plain,quick].map(function(f){try{f([{}]);return 'no error';}catch(e){return String(e);}});"
                         "return r[0]===r[1]&&r[0]!=='no error'?'same':r.join();})()", "<t>"), "same");
    check("not listed", run("Object.keys(globalThis).indexOf('__hrpgNoteLines')", "<t>"), "-1");
    if (!bad) std::puts("note_tags_v8 ok");
    return bad;
}
