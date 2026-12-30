// MV 1.0-1.2 save to "/save/": the folder next to www. Argument: a work folder.
#include "host_fs.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>

int main(int, char **argv) {
    const std::string game = std::string(argv[1]) + "/Old game";
    mkdir(argv[1], 0755); mkdir(game.c_str(), 0755); mkdir((game + "/www").c_str(), 0755);
    remove((game + "/save/file1.rpgsave").c_str());
    host::hostimpl::setGameRoot(game + "/www");
    assert(host::resolvePath("/save/file1.rpgsave") == game + "/save/file1.rpgsave");
    assert(!host::fileExists("/save/file1.rpgsave"));
    assert(host::mkdirs("/save/"));
    assert(host::fileExists("/save/"));
    assert(host::writeFile("/save/file1.rpgsave", (const uint8_t *)"abc", 3));
    FILE *f = fopen((game + "/save/file1.rpgsave").c_str(), "rb");
    char got[4] = {};
    assert(f && fread(got, 1, 4, f) == 3 && !strcmp(got, "abc"));
    fclose(f);
    assert(host::fileExists("/save/file1.rpgsave"));
    assert(host::removeFile("/save/file1.rpgsave") && !host::fileExists("/save/file1.rpgsave"));

    // Relative and other absolute paths are as before, and so is a game without www.
    assert(host::resolvePath("save/file1.rpgsave") == game + "/www/save/file1.rpgsave");
    assert(host::resolvePath("/savegame/x") == "/savegame/x");
    assert(host::resolvePath("/home/me/save/x") == "/home/me/save/x");
    assert(host::resolvePath("ux0:/data/g/www/save/x") == "ux0:/data/g/www/save/x");
    host::hostimpl::setGameRoot(game);
    assert(host::resolvePath("/save/x") == game + "/save/x");
    puts("old MV save path checks passed");
}
