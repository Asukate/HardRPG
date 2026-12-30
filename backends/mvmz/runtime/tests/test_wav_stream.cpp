// PCM WAV under .ogg/.rpgmvo names. Arguments: game root, then relative tracks;
// each has the expected 16-bit stereo samples beside it as <track>.raw.
#include "host_fs.h"
#include "wav_reader.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static std::vector<int16_t> all(WavReader &w) {
    std::vector<int16_t> out;
    int16_t block[2 * 1000];
    while (int n = w.read(block, 1000)) out.insert(out.end(), block, block + 2 * n);
    return out;
}

int main(int argc, char **argv) {
    host::hostimpl::setGameRoot(argv[1]);
    for (int i = 2; i < argc; ++i) {
        std::vector<int16_t> want;
        FILE *f = fopen((std::string(argv[1]) + "/" + argv[i] + ".raw").c_str(), "rb");
        assert(f);
        fseek(f, 0, SEEK_END); want.resize(ftell(f) / 2); rewind(f);
        assert(fread(want.data(), 2, want.size(), f) == want.size());
        fclose(f);
        auto same = [&](const std::vector<int16_t> &got, size_t from) {
            assert(got.size() == want.size() - from);
            for (size_t k = 0; k < got.size(); ++k)
                assert(std::abs(got[k] - want[k + from]) <= 1);   // rounding of the reference
        };
        for (size_t limit : {size_t(16), size_t(64) << 20}) {     // from the card, from memory
            host::VorbisOpen bg;
            assert(bg.capture(argv[i]));
            bg.open(limit);
            assert(bg.ready() && bg.wav && !bg.decoder && bg.memory.empty() == (limit == 16));
            assert(bg.wav->frames() * 2 == want.size());
            same(all(*bg.wav), 0);
            assert(bg.wav->seek(777));
            same(all(*bg.wav), 777 * 2);
            assert(!bg.wav->seek(bg.wav->frames() + 1));
        }
        printf("ok %s: %zu frames\n", argv[i], want.size() / 2);
    }
    const uint8_t bad[44] = "RIFF\x24\0\0\0WAVEfmt \xff\xff\xff\xff";
    assert(!WavReader::openMemory(bad, sizeof(bad)));
    assert(!WavReader::openMemory(bad, 12) && !WavReader::openMemory(nullptr, 0));
}
