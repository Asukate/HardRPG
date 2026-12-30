#pragma once
// The file that keeps V8's compiled game scripts between two starts
// (ux0:/data/hardrpg/v8cache/pack-<game>.bin).
//
// A script's entry is found by a hash of its text and its length. V8 itself
// checks its version, its flags and the length of the text, but not whether the
// bytes are intact, so each entry has a check sum: a damaged entry is left out
// and its script compiled again, a file that was cut off gives the entries
// before the cut.
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace code_pack {

struct Key {
    uint64_t hash;
    uint32_t len;
    bool operator==(const Key &o) const { return hash == o.hash && len == o.len; }
};
struct KeyHash {
    size_t operator()(const Key &k) const { return (size_t)(k.hash ^ ((uint64_t)k.len * 0x9e3779b97f4a7c15ULL)); }
};
struct Span { uint32_t offset, size; };
using Index = std::unordered_map<Key, Span, KeyHash>;
using Blobs = std::unordered_map<Key, std::vector<uint8_t>, KeyHash>;

constexpr uint32_t kVersion = 2;                         // 1 had no check sums
constexpr size_t kHeader = 16, kEntry = 20;              // "V8PK" version count 0; hash length size sum
constexpr size_t kMaxRead = 32u << 20, kMaxWrite = 24u << 20, kMaxEntries = 4096;

// Over the entry's key and its bytes.
inline uint32_t sum(const Key &k, const uint8_t *p, size_t n) {
    uint32_t a = 0x811c9dc5u ^ (uint32_t)k.hash ^ (uint32_t)n, b = 0x9e3779b9u ^ (uint32_t)(k.hash >> 32) ^ k.len;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint32_t x, y;
        std::memcpy(&x, p + i, 4);
        std::memcpy(&y, p + i + 4, 4);
        a = (a ^ x) * 0x01000193u; a = a << 13 | a >> 19;
        b = (b ^ y) * 0x85ebca6bu; b = b << 15 | b >> 17;
    }
    for (; i < n; ++i) { a = (a ^ p[i]) * 0x01000193u; a = a << 13 | a >> 19; }
    a ^= b * 0xc2b2ae35u;
    return a ^ a >> 16;
}

// The intact entries of a file; `damaged` counts the others.
inline Index parse(const uint8_t *p, size_t n, unsigned &damaged) {
    Index out;
    damaged = 0;
    uint32_t ver, count;
    if (n < kHeader || std::memcmp(p, "V8PK", 4) != 0) return out;
    std::memcpy(&ver, p + 4, 4);
    std::memcpy(&count, p + 8, 4);
    if (ver != kVersion || count > kMaxEntries) return out;
    out.reserve(count);
    size_t pos = kHeader;
    for (uint32_t i = 0; i < count; ++i) {
        Key k;
        uint32_t size, want;
        if (n - pos < kEntry) { damaged += count - i; break; }
        std::memcpy(&k.hash, p + pos, 8);
        std::memcpy(&k.len, p + pos + 8, 4);
        std::memcpy(&size, p + pos + 12, 4);
        std::memcpy(&want, p + pos + 16, 4);
        pos += kEntry;
        if (size > n - pos) { damaged += count - i; break; }
        if (sum(k, p + pos, size) == want) out[k] = {(uint32_t)pos, size};
        else ++damaged;
        pos += size;
    }
    return out;
}

// The entries of `old` (parts of `oldBytes`) and `fresh` as a file; empty when
// that is too much to keep.
inline std::vector<uint8_t> build(const Index &old, const std::vector<uint8_t> &oldBytes, const Blobs &fresh) {
    size_t total = kHeader;
    uint32_t count = 0;
    auto each = [&](auto &&use) {
        for (const auto &kv : old)
            if (!fresh.count(kv.first) && (size_t)kv.second.offset + kv.second.size <= oldBytes.size())
                use(kv.first, oldBytes.data() + kv.second.offset, kv.second.size);
        for (const auto &kv : fresh) use(kv.first, kv.second.data(), (uint32_t)kv.second.size());
    };
    each([&](const Key &, const uint8_t *, uint32_t n) { total += kEntry + n; ++count; });
    if (total > kMaxWrite || count > kMaxEntries) return {};
    std::vector<uint8_t> out(total);
    std::memcpy(out.data(), "V8PK", 4);
    std::memcpy(out.data() + 4, &kVersion, 4);
    std::memcpy(out.data() + 8, &count, 4);
    size_t pos = kHeader;
    each([&](const Key &k, const uint8_t *p, uint32_t n) {
        const uint32_t s = sum(k, p, n);
        std::memcpy(out.data() + pos, &k.hash, 8);
        std::memcpy(out.data() + pos + 8, &k.len, 4);
        std::memcpy(out.data() + pos + 12, &n, 4);
        std::memcpy(out.data() + pos + 16, &s, 4);
        pos += kEntry;
        if (n) std::memcpy(out.data() + pos, p, n);
        pos += n;
    });
    return out;
}

}  // namespace code_pack
