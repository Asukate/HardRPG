// src/mkxp_player.h: tells the text sizing of a game's own player from its program file.
#include "../src/mkxp_player.h"
#include <cstdlib>
static std::string make(const std::string &rdata)
{
    std::string d(5 * 1024 * 1024, '\0');
    auto put32 = [&](size_t at, uint32_t v) { for (int i = 0; i < 4; ++i) d[at + i] = char(v >> 8 * i); };
    d[0] = 'M'; d[1] = 'Z'; put32(0x3c, 0x80);
    memcpy(&d[0x80], "PE\0\0", 4); d[0x86] = 2; d[0x94] = char(240);
    const size_t table = 0x80 + 24 + 240;
    memcpy(&d[table], ".text\0\0\0", 8); put32(table + 16, 4096); put32(table + 20, 8192);
    memcpy(&d[table + 40], ".rdata\0\0", 8); put32(table + 56, 1024 * 1024); put32(table + 60, 1024 * 1024);
    memcpy(&d[1024 * 1024 + 65536 - 9], rdata.data(), rdata.size()); // across two reads
    return d;
}
static int failures = 0;
static void check(const char *what, const std::string &data, int want)
{
    const char *p = "mkxp-player-test.exe";
    FILE *f = fopen(p, "wb"); fwrite(data.data(), 1, data.size(), f); fclose(f);
    const int got = MkxpPlayer::detect(p);
    remove(p);
    if (got != want) ++failures;
    printf("%s: %s\n", got == want ? "ok" : "FAIL", what);
}
int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i) printf("%d %s\n", MkxpPlayer::detect(argv[i]), argv[i]);
    check("a player without the 2.4 settings", make(std::string("mkxp-z\0customScript", 19)), MkxpPlayer::Old);
    check("a 2.4 player", make(std::string("fontHeightReporting\0mkxp-z", 26)), MkxpPlayer::New);
    check("another large program", make("nothing"), MkxpPlayer::None);
    check("RPG Maker's own small player", make("mkxp-z").substr(0, 90000), MkxpPlayer::None);
    check("a cut-off file", "MZ", MkxpPlayer::None);
    if (MkxpPlayer::detect("no such file") != MkxpPlayer::None) ++failures;
    printf("failures=%d\n", failures);
    return failures != 0;
}
