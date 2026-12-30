#pragma once
// Room for an object's properties, for classes a game makes many of.
//
// V8 sizes a new object by the `this.x =` lines it finds in the constructor.
// RPG Maker's constructors have none (`this.initialize.apply(this, arguments)`),
// so every property went to a separate list that grows by three at a time and is
// copied each time: about 6 KB thrown away per map event with a few plugins, and
// one more step for each read. An assignment that never runs counts as well.
// V8 cuts the room to what the first eight objects used.
//
// Only constructors with exactly the engine's text change, on their own line,
// so line numbers stay. Object contents and property order stay as they are.
#include <cstring>
#include <string>
#include <utility>

namespace object_room {

inline bool isEngineFile(const std::string &path) {
    const size_t slash = path.find_last_of("/\\");
    const std::string name = path.substr(slash == std::string::npos ? 0 : slash + 1);
    return name == "rpg_core.js" || name == "rpg_objects.js" || name == "rpg_sprites.js" ||
           name == "rmmz_core.js" || name == "rmmz_objects.js" || name == "rmmz_sprites.js";
}

// How many constructors got room.
inline int add(std::string &text) {
    static const std::pair<const char *, int> kClasses[] = {
        {"Game_Event", 250}, {"Game_Follower", 250}, {"Game_Player", 250}, {"Game_Actor", 250}, {"Game_Enemy", 250},
        {"Sprite", 100}, {"Sprite_Base", 100}, {"Sprite_Character", 120}, {"Sprite_Picture", 100}, {"Sprite_Animation", 100},
        {"Sprite_Enemy", 160}, {"Sprite_Actor", 160}, {"TilingSprite", 80}, {"Bitmap", 50}, {"Game_Interpreter", 40},
    };
    static const char *const kBodies[] = {"this.initialize.apply(this, arguments);", "this.initialize(...arguments);"};
    int done = 0;
    for (const auto &c : kClasses) {
        const std::string head = std::string("function ") + c.first + "() {";
        const size_t at = text.find(head);
        if (at == std::string::npos || (at && text[at - 1] != '\n') || text.find(head, at + 1) != std::string::npos) continue;
        size_t p = at + head.size();
        while (p < text.size() && std::strchr(" \t\r\n", text[p])) ++p;
        for (const char *body : kBodies) {
            const size_t n = std::strlen(body);
            if (text.compare(p, n, body)) continue;
            size_t end = p + n;
            while (end < text.size() && std::strchr(" \t\r\n", text[end])) ++end;
            if (end >= text.size() || text[end] != '}') break;
            std::string room = " if(0)";
            for (int i = 0; i < c.second; ++i) room += "this.a=";
            text.insert(p + n, room + "0;");
            ++done;
            break;
        }
    }
    return done;
}

} // namespace object_room
