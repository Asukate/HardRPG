// Compiled scripts kept on the card: every intact entry is found again, and no
// damaged one is ever handed out.
#include "code_pack.h"
#include <cstdio>
using namespace code_pack;
static int bad = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++bad; } } while (0)

int main() {
    Blobs in;
    uint32_t r = 7;
    for (uint32_t i = 0; i < 12; ++i) {
        std::vector<uint8_t> b(i ? 37 * i + i % 5 : 0);
        for (auto &x : b) x = (uint8_t)((r = r * 1103515245u + 12345u) >> 16);
        in[{0x123456789abcdefULL * (i + 1), 1000 + i}] = b;
    }
    const std::vector<uint8_t> file = build({}, {}, in);
    unsigned damaged = 1;
    Index idx = parse(file.data(), file.size(), damaged);
    CHECK(damaged == 0 && idx.size() == in.size());
    auto intact = [&](const std::vector<uint8_t> &f, const Index &x) {
        for (const auto &kv : x) {
            const auto it = in.find(kv.first);
            if (it == in.end() || it->second != std::vector<uint8_t>(f.begin() + kv.second.offset, f.begin() + kv.second.offset + kv.second.size)) return false;
        }
        return true;
    };
    CHECK(intact(file, idx));
    // Cut off anywhere.
    for (size_t n = 0; n < file.size(); ++n) {
        const std::vector<uint8_t> f(file.begin(), file.begin() + n);
        const Index x = parse(f.data(), n, damaged);
        CHECK(intact(f, x) && x.size() < in.size());
        CHECK(n < kHeader || x.size() + damaged == in.size());
    }
    // One wrong bit anywhere: the entry it is in goes, or everything behind it.
    for (size_t i = 0; i < file.size() * 8; ++i) {
        std::vector<uint8_t> f = file;
        f[i / 8] ^= (uint8_t)(1 << i % 8);
        CHECK(intact(f, parse(f.data(), f.size(), damaged)));
    }
    // Zeroed sectors, as after a power cut.
    for (size_t from = 0; from < file.size(); from += 64) {
        std::vector<uint8_t> f = file;
        for (size_t i = from; i < f.size() && i < from + 512; ++i) f[i] = 0;
        CHECK(intact(f, parse(f.data(), f.size(), damaged)));
    }
    // New entries replace old ones, the others stay.
    Blobs fresh;
    const Key first = in.begin()->first;
    fresh[first] = {1, 2, 3};
    fresh[{5, 5}] = {4};
    in[first] = fresh[first];
    in[{5, 5}] = fresh[{5, 5}];
    const std::vector<uint8_t> next = build(idx, file, fresh);
    idx = parse(next.data(), next.size(), damaged);
    CHECK(damaged == 0 && idx.size() == 13 && intact(next, idx));
    // Files of an older version and files that are too large are not used.
    std::vector<uint8_t> old = file;
    old[4] = 1;
    CHECK(parse(old.data(), old.size(), damaged).empty());
    fresh[{6, 6}].resize(kMaxWrite);
    CHECK(build({}, {}, fresh).empty());
    if (!bad) std::puts("code_pack ok");
    return bad != 0;
}
