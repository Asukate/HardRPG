// A read of a game archive that fails or comes up short is done once more, and is an error when that
// fails too: garbage must not pass for the file. By hand:
//   c++ -std=c++17 -Isrc -Isrc/util -Isrc/crypto tests/archive-short-read.cpp -lphysfs && ./a.out
#include "../src/crypto/rgssad.cpp"
#include <cassert>
#include <cstdio>
static std::vector<uint8_t> file;
static int calls, failFrom = -1, failCount;   // the reads and seeks that go wrong
struct Mem { uint64_t at = 0; };
static bool broken() { const int n = calls++; return failFrom >= 0 && n >= failFrom && n < failFrom + failCount; }
static PHYSFS_Io *make();
static PHYSFS_sint64 rd(PHYSFS_Io *io, void *to, PHYSFS_uint64 n) {
    Mem *m = (Mem *)io->opaque;
    n = std::min<uint64_t>(n, file.size() - m->at);
    if (broken()) { n /= 2; memset(to, 0xAA, n); m->at += n; return n ? (PHYSFS_sint64)n : -1; }
    memcpy(to, file.data() + m->at, n); m->at += n; return n;
}
static int sk(PHYSFS_Io *io, PHYSFS_uint64 at) { if (at > file.size() || broken()) return 0; ((Mem *)io->opaque)->at = at; return 1; }
static PHYSFS_sint64 tl(PHYSFS_Io *io) { return ((Mem *)io->opaque)->at; }
static PHYSFS_sint64 ln(PHYSFS_Io *) { return file.size(); }
static PHYSFS_Io *dp(PHYSFS_Io *) { return make(); }
static void ds(PHYSFS_Io *io) { delete (Mem *)io->opaque; delete io; }
static PHYSFS_Io *make() { return new PHYSFS_Io{0, new Mem, rd, nullptr, sk, tl, ln, dp, nullptr, ds}; }
static uint32_t key = 0xDEADCAFE;
static uint32_t step() { const uint32_t k = key; key = key * 7 + 3; return k; }
static void u32(uint32_t v) { v ^= step(); for (int i = 0; i < 4; ++i) file.push_back(v >> 8 * i); }
int main(int, char **argv) {
    std::vector<std::vector<uint8_t>> want;
    for (char c : std::string("RGSSAD")) file.push_back(c);
    file.push_back(0); file.push_back(1);
    for (int f = 0; f < 3; ++f) {
        const std::string name = "Data\\f" + std::to_string(f);
        want.emplace_back(1000 * f * f + 7 + f);
        for (size_t i = 0; i < want[f].size(); ++i) want[f][i] = i * 31 + f;
        u32(name.size());
        for (char c : name) file.push_back(c ^ (step() & 255));
        u32(want[f].size());
        uint32_t k = key;
        for (size_t i = 0; i < want[f].size(); ++i) { file.push_back(want[f][i] ^ (k >> 8 * (i % 4))); if (i % 4 == 3) k = k * 7 + 3; }
    }
    PHYSFS_init(argv[0]); PHYSFS_registerArchiver(&RGSS1_Archiver);
    assert(PHYSFS_mountIo(make(), "Game.rgssad", nullptr, 1));
    int tried = 0, refused = 0;
    for (int f = 0; f < 3; ++f) for (int buffer : {0, 512}) for (int count : {0, 1, 1000}) for (int from = 0; from < 40; ++from) {
        PHYSFS_File *h = PHYSFS_openRead(("Data/f" + std::to_string(f)).c_str());
        assert(h);
        if (buffer) PHYSFS_setBuffer(h, buffer);
        calls = 0; failFrom = count ? from : -1; failCount = count;
        std::vector<uint8_t> got(want[f].size() + 9);
        size_t at = 0;
        PHYSFS_sint64 n = 1;
        for (size_t piece = 1; at < got.size() && (n = PHYSFS_readBytes(h, got.data() + at, std::min(got.size() - at, piece))) > 0; piece = piece % 700 + 3) at += n;
        assert(!memcmp(got.data(), want[f].data(), std::min(at, want[f].size())));   // whatever is given is right
        if (count < 2) assert(at == want[f].size());                                  // one failure is not noticed
        else if (at < want[f].size()) ++refused;
        failFrom = -1; PHYSFS_close(h); ++tried;
    }
    assert(refused > 50);
    /* An archive that was cut off gives what it has of its last file, and then nothing. */
    const size_t whole = file.size();
    for (size_t cut = 1; cut < 70; ++cut) for (int buffer : {0, 512, 65536}) {
        file.resize(whole - cut);
        PHYSFS_File *h = PHYSFS_openRead("Data/f2");
        if (buffer) PHYSFS_setBuffer(h, buffer);
        std::vector<uint8_t> got(want[2].size());
        const PHYSFS_sint64 n = PHYSFS_readBytes(h, got.data(), got.size());
        assert(n == (PHYSFS_sint64)(got.size() - cut) && !memcmp(got.data(), want[2].data(), n));
        PHYSFS_close(h);
    }
    printf("archive reads: %d tried, %d refused, none wrong\n", tried, refused);
}
