// Room for properties goes only into the engine's own constructors.
#undef NDEBUG
#include "../src/object_room.h"
#include <cassert>
#include <cstdio>
#include <algorithm>
int main() {
    using namespace object_room;
    assert(isEngineFile("js/rpg_objects.js") && isEngineFile("ux0:/x/js/rmmz_sprites.js"));
    assert(!isEngineFile("js/plugins/rpg_objects2.js") && !isEngineFile("js/rpg_windows.js"));
    const std::string mv = "x\nfunction Game_Event() {\r\n    this.initialize.apply(this, arguments);\r\n}\r\ny\n";
    std::string t = mv;
    assert(add(t) == 1);
    assert(std::count(t.begin(), t.end(), '\n') == std::count(mv.begin(), mv.end(), '\n'));
    const size_t a = t.find(" if(0)"), b = t.find("0;", a) + 2;
    std::string back = t;
    back.erase(a, b - a);
    assert(back == mv);
    std::string mz = "function Sprite() {\n    this.initialize(...arguments);\n}\n";
    assert(add(mz) == 1);
    for (const char *other : {"function Game_Event() {\n    this.initialize.apply(this, arguments);\n    more();\n}\n",
                              "  function Game_Event() {\n    this.initialize.apply(this, arguments);\n}\n",
                              "function Game_EventX() {\n    this.initialize.apply(this, arguments);\n}\n", "function Game_Event() {", ""}) {
        std::string s = other;
        assert(add(s) == 0 && s == other);
    }
    std::string twice = mv + mv;
    assert(add(twice) == 0);
    puts("ok");
}
