// process.argv[0] leads plugins to the folders next to www, as on Windows, and
// the Steam stand-in has what OrangeGreenworks calls while it loads.
// Argument: a work folder.
#include "dom_shim.h"
#include "host_fs.h"
#include "jsbridge.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>

int main(int, char **argv) {
    const std::string game = std::string(argv[1]) + "/Some game 100";
    for (const std::string &d : {std::string(argv[1]), game, game + "/www", game + "/scenario"})
        mkdir(d.c_str(), 0755);
    if (FILE *f = fopen((game + "/scenario/001.sl").c_str(), "wb")) {
        fputs("text", f);
        fclose(f);
    }
    host::hostimpl::setGameRoot(game + "/www");
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    dom::Window win;
    win.gameRoot = game + "/www";
    jsbridge::install(ctx, &win);
    // The way TS_Decode.js finds its dialogue files.
    static const char kScript[] = R"JS((function() {
        var parts = process.argv[0].split('\\');
        var dir = process.argv[0].substring(0, process.argv[0].length - parts[parts.length - 1].length) + 'scenario/';
        return parts[parts.length - 1] === 'Game.exe' && process.argv[1] === 'index.html' &&
            require('fs').readFileSync(decodeURIComponent(dir) + '001.sl', 'utf-8') === 'text' &&
            typeof require('./greenworks').getAuthSessionTicket === 'function';
    })())JS";
    JSValue v = JS_Eval(ctx, kScript, strlen(kScript), "argv-test", JS_EVAL_TYPE_GLOBAL);
    const bool ok = !JS_IsException(v) && JS_ToBool(ctx, v) == 1;
    puts(ok ? "process.argv checks passed" : "process.argv checks FAILED");
    fflush(stdout);
    _Exit(ok ? 0 : 1);
}
