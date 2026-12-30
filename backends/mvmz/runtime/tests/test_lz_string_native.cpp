// LZString Base64 of RPG Maker MV saves: known texts from lz-string.js, round
// trips, and files cut short (which must end, not run on for ever).
#include "../src/lz_string_native.h"
#include <cstdio>
#include <random>

static int failed = 0;
static void check(bool ok, const char *what) {
    if (!ok) { std::printf("FAILED: %s\n", what); failed++; }
}
static std::string pack(const std::string &s) { return lz_native::compressToBase64(s.data(), s.size()); }
static bool unpack(const std::string &s, std::string &out) { return lz_native::decompressFromBase64(s.data(), s.size(), out); }

int main() {
    check(pack("") == "QAA=", "same as lz-string.js");
    check(pack("a") == "IZA=", "same as lz-string.js");
    check(pack("aaaaaaaaaaaaaaaa") == "IY1/EA==", "same as lz-string.js");
    check(pack("{\"gold\":120,\"gold2\":120,\"items\":{\"1\":1,\"2\":1}}") == "N4Ig5g9gNgJiBcBGATABgDTmjZCUZAEsAXAUwFsBnBURPTXJAXyaAA==", "same as lz-string.js");
    check(pack("日本語日本語 ok") == "qemhpzR5UaYAQPYNZAA=", "same as lz-string.js");
    std::mt19937 rnd(7);
    for (int i = 0; i < 3000; i++) {
        std::string s, out;
        const int len = (int)(rnd() % (i % 100 == 0 ? 60000 : 400)), kinds = 1 + (int)(rnd() % 60);
        for (int j = 0; j < len; j++) {
            const int k = (int)(rnd() % kinds);
            if (k < 50) s += (char)(32 + k);
            else if (k < 56) { s += "\xE3\x81"; s += (char)(0x80 + rnd() % 60); }
            else { s += "\xF0\x9F\x98"; s += (char)(0x80 + rnd() % 60); }
        }
        const std::string packed = pack(s);
        check(unpack(packed, out) && out == s, "round trip");
        if (packed.size() > 8 && s.size() > 8)
            check(!unpack(packed.substr(0, packed.size() / 2), out) || s.compare(0, out.size(), out) == 0, "cut short");
    }
    if (!failed) std::printf("LZString checks passed\n");
    return failed != 0;
}
