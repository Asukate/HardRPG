// The script list of an MV index.html: page order, inline blocks, scripts
// behind main.js, and what is left out.
#include "mv_page_scripts.h"
#include <cstdio>
static int bad = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++bad; } } while (0)
int main() {
    using V = std::vector<std::string>;
    MvPageScripts p = mvPageScripts(
        "<script src=\"js/libs/pixi-v7.js\"></script>\n"
        "<!-- <script src=\"js/old.js\"></script> -->\n"
        "<script>var a = 1;</script><script type=\"text/plain\">no</script>\n"
        "<script src='https://example.com/x.js'></script>\n"
        "<script src=\"./js/rpg_core.js\"></script>\n"
        "<script src=\"js/plugins.js\"></script>\n"
        "<script src=\"js/main.js\"></script>\n"
        "<script src=\"js/late.js\"></script><script>b();</script>");
    CHECK((p.before == V{"js/libs/pixi-v7.js", std::string("\x01") + "0", "js/rpg_core.js"}));
    CHECK((p.after == V{"js/late.js", std::string("\x01") + "1"}));
    CHECK((p.inlineBodies == V{"var a = 1;", "b();"}));
    // No page, or one without scripts: the standard list.
    p = mvPageScripts("");
    CHECK(p.before.size() == 12 && p.before.front() == "js/libs/pixi.js");
    CHECK(p.after.empty());
    if (!bad) std::printf("ok\n");
    return bad != 0;
}
