// A fallback font without the characters of a text is not loaded at all: its
// character table says so. The font that has them is loaded once. Usage: test [game.ttf big-fallback fallback-with-Thai]
#include "canvas2d.h"
#include "dom_shim.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <unistd.h>

// The canvas log goes to stderr on the PC.
static int countLoads(std::FILE *log, const std::string &font) {
    std::fflush(stderr);
    std::rewind(log);
    char line[1024];
    int n = 0;
    while (std::fgets(line, sizeof line, log))
        n += std::strstr(line, "fallback loaded") && std::strstr(line, font.c_str());
    return n;
}

int main(int argc, char **argv) {
    const std::string game = argc > 3 ? argv[1] : "/usr/share/fonts/noto/NotoSans-Regular.ttf";
    const std::string big = argc > 3 ? argv[2] : "/usr/share/fonts/noto-cjk/NotoSansCJK-Light.ttc";
    const std::string thai = argc > 3 ? argv[3] : "/usr/share/fonts/noto/NotoSansThai-Regular.ttf";
    for (const std::string &p : {game, big, thai}) {
        FILE *f = std::fopen(p.c_str(), "rb");
        if (!f) { std::printf("skipped: no %s\n", p.c_str()); return 0; }
        std::fclose(f);
    }
    canvas2d::init();
    std::FILE *log = std::tmpfile();
    if (!log || dup2(fileno(log), fileno(stderr)) < 0) return 2;
    canvas2d::loadFont("GameFont", game);
    canvas2d::addFallbackFont(big);
    canvas2d::addFallbackFont(thai);
    dom::Canvas c;
    canvas2d::createCanvas(&c, 640, 48);
    c.state.font = "24px GameFont";
    c.state.fillA = 255;
    std::string text;
    for (int cp = 0xE01; cp < 0xE1F; ++cp) {
        text += (char)(0xE0 | (cp >> 12));
        text += (char)(0x80 | ((cp >> 6) & 0x3F));
        text += (char)(0x80 | (cp & 0x3F));
    }
    const auto t0 = std::chrono::steady_clock::now();
    canvas2d::fillText(&c, text, 0, 32, -1);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const int loads = countLoads(log, big), loadsThai = countLoads(log, thai);
    size_t lit = 0;
    for (const auto &p : c.pixels) lit += p.a > 0;
    // A character no font has loads none of them, however often it is drawn.
    for (int i = 0; i < 5; ++i) canvas2d::fillText(&c, "\xF4\x8F\xBF\xBD", 0, 32, -1);
    const bool none = countLoads(log, big) == loads && countLoads(log, thai) == loadsThai;
    // One that only the big font has still loads it.
    canvas2d::clearRect(&c, 0, 0, 640, 48);
    canvas2d::fillText(&c, "\xE6\xBC\xA2", 0, 32, -1);   // U+6F22
    size_t kanji = 0;
    for (const auto &p : c.pixels) kanji += p.a > 0;
    const bool late = countLoads(log, big) == 1 && kanji > 50;
    std::printf("30 characters: big font read %d time(s), %.1f ms, %zu pixels drawn\n", loads, ms, lit);
    canvas2d::freeCanvas(&c);
    std::printf("Thai font %d, unknown character loads nothing: %d, kanji found: %d\n", loadsThai, none, late);
    return loads == 0 && loadsThai == 1 && lit > 1000 && none && late ? 0 : 1;
}
