#pragma once
/* Keeps very large constant hash literals compressed in memory (issue 134).
 *
 * Some games define tens of megabytes of dialogue or action tables as Ruby
 * hash literals in Scripts.rvdata2 (e.g. Monster Girl Quest Paradox's 51 MB
 * and 22 MB tables, Vitamin Quest 2ND's 737 KB action table). Evaluating them
 * into live Ruby Hashes takes 2-3x their source size in Ruby slots and C heap.
 *
 * When a large script matches the conservative literal-hash grammar (module /
 * class / constant hash literal / optional trailing code, no interpolation, no
 * frozen_string_literal, no control-flow keywords), this packs the literal
 * entries into zlib-compressed blocks backed by Vita kernel memblocks (malloc
 * on PC) and exposes them through HardRPGPackedHash < Hash:
 *
 * - 2-level tables ({ actor_id => { skill_id => { ... } } }): the outer Hash
 *   is an ordinary Ruby Hash whose >= 4 KB inner hash literals are each a
 *   permanent HardRPGPackedHash (so aliasing like T[a] = T[b] keeps exact
 *   identity without unpacking).
 * - 1-level tables ({ key => val, ... }): the constant itself is a multi-block
 *   HardRPGPackedHash (~32 KB compressed chunks).
 *
 * Each compressed block carries a compact adaptive Bloom filter over canonical
 * pure-literal keys (Integer, Symbol, String, Integer..Integer Range, and
 * Integer/splat-Range Arrays). Lookups for absent keys reject in O(1) with
 * zero decompression and zero Ruby allocations; mutations go into a compact C
 * overlay without unpacking the compressed base entries.
 *
 * Needs only Ruby and zlib, so tests/packed-hash.rb can test it on a PC. */
#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <ruby.h>
#include <ruby/encoding.h>
#include <zlib.h>

namespace PackedHash {

typedef void *(*PageAlloc)(size_t bytes, intptr_t *handle);
typedef void (*PageFree)(void *page, intptr_t handle);

static const size_t MinConstantBytes = 128 * 1024;
static const size_t MinNestedHashBytes = 4 * 1024;
static const size_t TargetBlockRawBytes = 32 * 1024;
static const size_t SlabBytes = 1024 * 1024; /* 1 MiB slabs to conserve Vita memblock UIDs */
static const int CompressLevel = 1;          /* fast on 444 MHz ARM, ~3-7x compression */

enum KeyKind : uint8_t {
    K_OPAQUE = 0,
    K_INT = 1,
    K_SYM = 2,
    K_STR = 3,
    K_INT_RANGE = 4,
    K_INT_ARR = 5,
    K_NIL = 6,
    K_BOOL = 7
};

enum BaseState : uint8_t {
    BASE_LIVE = 0,
    BASE_IN_OVERLAY = 1,
    BASE_DELETED = 2
};

/* ---------------- Canonical 64-bit hashing (source <-> Ruby VALUE) ---------------- */

static inline uint64_t fnvInit() { return 14695981039346656037ULL; }
static inline uint64_t fnvByte(uint64_t h, uint8_t b) { return (h ^ b) * 1099511628211ULL; }
static inline uint64_t fnvU64(uint64_t h, uint64_t v) {
    for (int i = 0; i < 8; ++i)
        h = fnvByte(h, uint8_t((v >> (i * 8)) & 0xff));
    return h;
}
static inline uint64_t fnvBytes(uint64_t h, const char *p, size_t n) {
    for (size_t i = 0; i < n; ++i)
        h = fnvByte(h, uint8_t(p[i]));
    return h;
}
static inline uint64_t mix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

static inline uint64_t hashInt(int64_t v) {
    return mix64(fnvU64(fnvByte(fnvInit(), K_INT), uint64_t(v)));
}
static inline uint64_t hashSym(const char *p, size_t n) {
    return mix64(fnvBytes(fnvU64(fnvByte(fnvInit(), K_SYM), uint64_t(n)), p, n));
}
static inline uint64_t hashStr(const char *p, size_t n) {
    return mix64(fnvBytes(fnvU64(fnvByte(fnvInit(), K_STR), uint64_t(n)), p, n));
}
static inline uint64_t hashRange(int64_t a, int64_t b, bool excl) {
    uint64_t h = fnvByte(fnvInit(), K_INT_RANGE);
    h = fnvU64(h, uint64_t(a));
    h = fnvU64(h, uint64_t(b));
    h = fnvByte(h, excl ? 1 : 0);
    return mix64(h);
}
static inline uint64_t hashNil() { return mix64(fnvByte(fnvInit(), K_NIL)); }
static inline uint64_t hashBool(bool b) { return mix64(fnvByte(fnvByte(fnvInit(), K_BOOL), b ? 1 : 0)); }

/* ---------------- Compressed block store + LRU decompression cache ---------------- */

struct CompressedBlock {
    uint8_t *data = nullptr;
    uint32_t compLen = 0;
    uint32_t rawLen = 0;
};

struct PackedStore;

struct DecompCache {
    static const size_t MaxEntries = 12;
    static const size_t MaxBytes = 1024 * 1024;
    struct Entry {
        const PackedStore *store = nullptr;
        uint32_t blockId = 0;
        std::vector<uint8_t> raw;
    };
    std::vector<Entry> entries;
    size_t totalBytes = 0;

    void invalidateStore(const PackedStore *store) {
        for (size_t i = entries.size(); i > 0; --i) {
            if (entries[i - 1].store == store) {
                totalBytes -= entries[i - 1].raw.size();
                entries.erase(entries.begin() + (i - 1));
            }
        }
    }
    void clear() {
        entries.clear();
        totalBytes = 0;
    }
    const std::vector<uint8_t> *find(const PackedStore *store, uint32_t blockId) {
        for (size_t i = entries.size(); i > 0; --i) {
            if (entries[i - 1].store == store && entries[i - 1].blockId == blockId) {
                if (i != entries.size()) {
                    Entry e = std::move(entries[i - 1]);
                    entries.erase(entries.begin() + (i - 1));
                    entries.push_back(std::move(e));
                }
                return &entries.back().raw;
            }
        }
        return nullptr;
    }
    const std::vector<uint8_t> *insert(const PackedStore *store, uint32_t blockId, std::vector<uint8_t> &&raw) {
        const size_t sz = raw.size();
        while (!entries.empty() && (entries.size() >= MaxEntries || totalBytes + sz > MaxBytes)) {
            totalBytes -= entries.front().raw.size();
            entries.erase(entries.begin());
        }
        totalBytes += sz;
        entries.push_back(Entry{store, blockId, std::move(raw)});
        return &entries.back().raw;
    }
};

static DecompCache gDecompCache;
static PageAlloc gPageAlloc = nullptr;
static PageFree gPageFree = nullptr;
static z_stream gPhInflate = {};
static bool gPhInflateReady = false;

struct PackedStore {
    struct Slab {
        uint8_t *base = nullptr;
        size_t size = 0;
        size_t used = 0;
        intptr_t handle = 0;
    };
    std::vector<Slab> slabs;
    std::vector<CompressedBlock> blocks;
    std::vector<uint8_t> compScratch;
    z_stream defStream = {};
    bool defReady = false;
    size_t totalRawBytes = 0;
    size_t totalCompBytes = 0;

    ~PackedStore() {
        finishPacking();
        gDecompCache.invalidateStore(this);
        for (Slab &sl : slabs) {
            if (sl.base) {
                if (gPageFree)
                    gPageFree(sl.base, sl.handle);
                else
                    std::free(sl.base);
            }
        }
    }

    void finishPacking() {
        if (defReady) {
            deflateEnd(&defStream);
            defReady = false;
        }
        std::vector<uint8_t>().swap(compScratch);
    }

    uint8_t *allocBytes(size_t bytes) {
        if (!slabs.empty() && slabs.back().size - slabs.back().used >= bytes) {
            uint8_t *p = slabs.back().base + slabs.back().used;
            slabs.back().used += bytes;
            return p;
        }
        const size_t slabSize = std::max(SlabBytes, (bytes + 4095u) & ~size_t(4095u));
        Slab sl;
        sl.size = slabSize;
        sl.base = static_cast<uint8_t *>(gPageAlloc ? gPageAlloc(slabSize, &sl.handle) : std::malloc(slabSize));
        if (!sl.base)
            return nullptr;
        sl.used = bytes;
        slabs.push_back(sl);
        return sl.base;
    }

    bool addBlock(const uint8_t *raw, size_t rawLen, uint32_t *outId) {
        const uLongf bound = compressBound(uLong(rawLen));
        if (compScratch.size() < size_t(bound))
            compScratch.resize(size_t(bound));
        if (!defReady) {
            if (deflateInit(&defStream, CompressLevel) != Z_OK)
                return false;
            defReady = true;
        } else if (deflateReset(&defStream) != Z_OK) {
            return false;
        }
        defStream.next_in = const_cast<Bytef *>(raw);
        defStream.avail_in = uInt(rawLen);
        defStream.next_out = compScratch.data();
        defStream.avail_out = uInt(bound);
        if (deflate(&defStream, Z_FINISH) != Z_STREAM_END)
            return false;
        const size_t compLen = size_t(defStream.total_out);
        uint8_t *dst = allocBytes(compLen);
        if (!dst)
            return false;
        std::memcpy(dst, compScratch.data(), compLen);
        *outId = uint32_t(blocks.size());
        blocks.push_back(CompressedBlock{dst, uint32_t(compLen), uint32_t(rawLen)});
        totalRawBytes += rawLen;
        totalCompBytes += compLen;
        return true;
    }

    const std::vector<uint8_t> *decompress(uint32_t blockId) const {
        if (blockId >= blocks.size())
            return nullptr;
        if (const std::vector<uint8_t> *hit = gDecompCache.find(this, blockId))
            return hit;
        const CompressedBlock &blk = blocks[blockId];
        std::vector<uint8_t> raw(blk.rawLen);
        if (!gPhInflateReady) {
            if (inflateInit(&gPhInflate) != Z_OK)
                return nullptr;
            gPhInflateReady = true;
        } else if (inflateReset(&gPhInflate) != Z_OK) {
            return nullptr;
        }
        gPhInflate.next_in = blk.data;
        gPhInflate.avail_in = blk.compLen;
        gPhInflate.next_out = raw.data();
        gPhInflate.avail_out = blk.rawLen;
        if (inflate(&gPhInflate, Z_FINISH) != Z_STREAM_END || gPhInflate.total_out != blk.rawLen)
            return nullptr;
        return gDecompCache.insert(this, blockId, std::move(raw));
    }
};

/* Binary header at the start of every decompressed block:
 *   uint32_t numEntries
 *   uint32_t endOff  (byte offset of end of last value)
 *   BlockEntryHeader entries[numEntries]  (12 bytes each: keyHash32, keyOff, valOff)
 *   uint8_t keyKinds[numEntries]          (1 byte each, compresses tightly)
 *   [key0][val0][key1][val1]...           (contiguous UTF-8 source slices) */
struct BlockEntryHeader {
    uint32_t keyHash32;
    uint32_t keyOff;
    uint32_t valOff;
};

static inline uint32_t blockNumEntries(const std::vector<uint8_t> &raw) {
    if (raw.size() < 8)
        return 0;
    uint32_t n = 0;
    std::memcpy(&n, raw.data(), 4);
    return n;
}
static inline uint32_t blockEndOff(const std::vector<uint8_t> &raw) {
    uint32_t e = 0;
    std::memcpy(&e, raw.data() + 4, 4);
    return e;
}
static inline const BlockEntryHeader *blockHeaders(const std::vector<uint8_t> &raw) {
    return reinterpret_cast<const BlockEntryHeader *>(raw.data() + 8);
}
static inline const uint8_t *blockKeyKinds(const std::vector<uint8_t> &raw, uint32_t n) {
    return raw.data() + 8 + size_t(n) * sizeof(BlockEntryHeader);
}
static inline void blockEntrySlices(const std::vector<uint8_t> &raw, uint32_t n, uint32_t j,
                                    uint32_t &kOff, uint32_t &kLen, uint32_t &vOff, uint32_t &vLen) {
    const BlockEntryHeader *hdrs = blockHeaders(raw);
    kOff = hdrs[j].keyOff;
    vOff = hdrs[j].valOff;
    const uint32_t nextOff = (j + 1 < n) ? hdrs[j + 1].keyOff : blockEndOff(raw);
    kLen = vOff - kOff;
    vLen = nextOff - vOff;
}

/* ---------------- Pure-C literal key parser & matcher ---------------- */

static inline bool isIdentChar(char c) {
    return std::isalnum((unsigned char)c) || c == '_' || (c & 0x80);
}
static inline void skipWsAndComments(const char *s, size_t n, size_t &i) {
    while (i < n) {
        const char c = s[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            ++i;
        } else if (c == '#') {
            while (i < n && s[i] != '\n')
                ++i;
        } else {
            break;
        }
    }
}

static bool parseIntLiteral(const char *s, size_t n, size_t &i, int64_t &out) {
    skipWsAndComments(s, n, i);
    if (i >= n)
        return false;
    bool neg = false;
    if (s[i] == '-') {
        neg = true;
        ++i;
    } else if (s[i] == '+') {
        ++i;
    }
    if (i >= n || !std::isdigit((unsigned char)s[i]))
        return false;
    /* Reject octal/hex/binary leading-0 forms like 0x10 / 077 / 0b10 for simplicity (except plain "0") */
    if (s[i] == '0' && i + 1 < n && (std::isalnum((unsigned char)s[i + 1]) || s[i + 1] == '_'))
        return false;
    uint64_t val = 0;
    bool prevUnderscore = false;
    while (i < n) {
        const char c = s[i];
        if (std::isdigit((unsigned char)c)) {
            if (val > 400000000ULL) /* keep comfortably within 32-bit Fixnum [-2^30, 2^30-1] */
                return false;
            val = val * 10 + uint64_t(c - '0');
            prevUnderscore = false;
            ++i;
        } else if (c == '_' && !prevUnderscore && i + 1 < n && std::isdigit((unsigned char)s[i + 1])) {
            prevUnderscore = true;
            ++i;
        } else {
            break;
        }
    }
    /* Reject float literal like 1.5 (but allow 1..5 range!) */
    if (i < n && s[i] == '.' && (i + 1 >= n || s[i + 1] != '.'))
        return false;
    if (i < n && (isIdentChar(s[i])))
        return false;
    int64_t signedVal = neg ? -int64_t(val) : int64_t(val);
    if (signedVal < -(1LL << 30) || signedVal >= (1LL << 30))
        return false;
    out = signedVal;
    return true;
}

static bool decodePlainString(const char *s, size_t n, size_t &i, std::string &out) {
    skipWsAndComments(s, n, i);
    if (i >= n || (s[i] != '"' && s[i] != '\''))
        return false;
    const char q = s[i++];
    out.clear();
    while (i < n) {
        const char c = s[i++];
        if (c == q)
            return true;
        if (q == '\'') {
            if (c == '\\' && i < n && (s[i] == '\\' || s[i] == '\''))
                out.push_back(s[i++]);
            else
                out.push_back(c);
            continue;
        }
        /* Double-quoted string */
        if (c == '#' && i < n && (s[i] == '{' || s[i] == '$' || s[i] == '@'))
            return false;
        if (c == '\\') {
            if (i >= n)
                return false;
            const char e = s[i++];
            switch (e) {
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'f': out.push_back('\f'); break;
            case 'v': out.push_back('\v'); break;
            case 'a': out.push_back('\a'); break;
            case 'b': out.push_back('\b'); break;
            case 'e': out.push_back('\x1b'); break;
            case 's': out.push_back(' '); break;
            case '\\': out.push_back('\\'); break;
            case '"': out.push_back('"'); break;
            case '\'': out.push_back('\''); break;
            case '#': out.push_back('#'); break;
            case '\n': break; /* line continuation */
            default:
                /* Octal, \x, \u, \c, \M, or unknown escape: fall back to Ruby eval for 100% fidelity */
                return false;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

static bool parseLiteralKey(const char *s, size_t n, KeyKind &kind, uint64_t &hashOut) {
    size_t i = 0;
    skipWsAndComments(s, n, i);
    if (i >= n)
        return false;

    /* nil / true / false */
    if (n - i >= 3 && !std::memcmp(s + i, "nil", 3) && (i + 3 == n || !isIdentChar(s[i + 3]))) {
        size_t j = i + 3;
        skipWsAndComments(s, n, j);
        if (j == n) { kind = K_NIL; hashOut = hashNil(); return true; }
    }
    if (n - i >= 4 && !std::memcmp(s + i, "true", 4) && (i + 4 == n || !isIdentChar(s[i + 4]))) {
        size_t j = i + 4;
        skipWsAndComments(s, n, j);
        if (j == n) { kind = K_BOOL; hashOut = hashBool(true); return true; }
    }
    if (n - i >= 5 && !std::memcmp(s + i, "false", 5) && (i + 5 == n || !isIdentChar(s[i + 5]))) {
        size_t j = i + 5;
        skipWsAndComments(s, n, j);
        if (j == n) { kind = K_BOOL; hashOut = hashBool(false); return true; }
    }

    /* Symbol :ident or Ruby 1.9 label ident (stored with leading ':' during scan) */
    if (s[i] == ':') {
        size_t start = i + 1;
        if (start < n && (std::isalpha((unsigned char)s[start]) || s[start] == '_' || (s[start] & 0x80))) {
            size_t j = start + 1;
            while (j < n && isIdentChar(s[j]))
                ++j;
            if (j < n && (s[j] == '?' || s[j] == '!'))
                ++j;
            size_t endSym = j;
            skipWsAndComments(s, n, j);
            if (j == n) {
                kind = K_SYM;
                hashOut = hashSym(s + start, endSym - start);
                return true;
            }
        }
        return false;
    }

    /* String "..." or '...' */
    if (s[i] == '"' || s[i] == '\'') {
        std::string decoded;
        size_t j = i;
        if (decodePlainString(s, n, j, decoded)) {
            skipWsAndComments(s, n, j);
            if (j == n) {
                kind = K_STR;
                hashOut = hashStr(decoded.data(), decoded.size());
                return true;
            }
        }
        return false;
    }

    /* Array of integers, integer ranges, and *n / *a..b / *a...b splats */
    if (s[i] == '[') {
        size_t j = i + 1;
        uint64_t h = fnvByte(fnvInit(), K_INT_ARR);
        size_t count = 0;
        for (;;) {
            skipWsAndComments(s, n, j);
            if (j >= n)
                return false;
            if (s[j] == ']') {
                ++j;
                skipWsAndComments(s, n, j);
                if (j != n)
                    return false;
                kind = K_INT_ARR;
                hashOut = mix64(fnvU64(h, uint64_t(count)));
                return true;
            }
            bool splat = false;
            if (s[j] == '*') {
                splat = true;
                ++j;
            }
            int64_t a = 0;
            if (!parseIntLiteral(s, n, j, a))
                return false;
            skipWsAndComments(s, n, j);
            if (j + 1 < n && s[j] == '.' && s[j + 1] == '.') {
                j += 2;
                bool excl = false;
                if (j < n && s[j] == '.') {
                    excl = true;
                    ++j;
                }
                int64_t b = 0;
                if (!parseIntLiteral(s, n, j, b))
                    return false;
                if (splat) {
                    int64_t last = excl ? b - 1 : b;
                    if (last >= a) {
                        if (uint64_t(last - a + 1) > 65536ULL || count + size_t(last - a + 1) > 65536ULL)
                            return false;
                        for (int64_t v = a; v <= last; ++v) {
                            h = fnvU64(fnvByte(h, 1), uint64_t(v));
                            ++count;
                        }
                    }
                } else {
                    if (count >= 65536ULL)
                        return false;
                    h = fnvByte(fnvU64(fnvU64(fnvByte(h, 2), uint64_t(a)), uint64_t(b)), excl ? 1 : 0);
                    ++count;
                }
            } else {
                /* Plain integer or `*int` (splatting an integer yields that integer in Ruby) */
                if (count >= 65536ULL)
                    return false;
                h = fnvU64(fnvByte(h, 1), uint64_t(a));
                ++count;
            }
            skipWsAndComments(s, n, j);
            if (j < n && s[j] == ',') {
                ++j;
                continue;
            }
            if (j < n && s[j] == ']')
                continue;
            return false;
        }
    }

    /* Integer or Integer..Integer Range */
    {
        size_t j = i;
        int64_t a = 0;
        if (parseIntLiteral(s, n, j, a)) {
            skipWsAndComments(s, n, j);
            if (j == n) {
                kind = K_INT;
                hashOut = hashInt(a);
                return true;
            }
            if (j + 1 < n && s[j] == '.' && s[j + 1] == '.') {
                j += 2;
                bool excl = false;
                if (j < n && s[j] == '.') {
                    excl = true;
                    ++j;
                }
                int64_t b = 0;
                if (parseIntLiteral(s, n, j, b)) {
                    skipWsAndComments(s, n, j);
                    if (j == n) {
                        kind = K_INT_RANGE;
                        hashOut = hashRange(a, b, excl);
                        return true;
                    }
                }
            }
        }
    }

    return false;
}

static bool hashRubyKey(VALUE key, KeyKind &kind, uint64_t &hashOut) {
    if (FIXNUM_P(key)) {
        kind = K_INT;
        hashOut = hashInt(int64_t(FIX2LONG(key)));
        return true;
    }
    if (SYMBOL_P(key)) {
        VALUE name = rb_id2str(SYM2ID(key));
        kind = K_SYM;
        hashOut = hashSym(RSTRING_PTR(name), size_t(RSTRING_LEN(name)));
        return true;
    }
    if (NIL_P(key)) {
        kind = K_NIL;
        hashOut = hashNil();
        return true;
    }
    if (key == Qtrue || key == Qfalse) {
        kind = K_BOOL;
        hashOut = hashBool(key == Qtrue);
        return true;
    }
    if (RB_TYPE_P(key, T_STRING)) {
        kind = K_STR;
        hashOut = hashStr(RSTRING_PTR(key), size_t(RSTRING_LEN(key)));
        return true;
    }
    if (RB_TYPE_P(key, T_ARRAY)) {
        const long len = RARRAY_LEN(key);
        if (len > 65536)
            return false;
        uint64_t h = fnvByte(fnvInit(), K_INT_ARR);
        const VALUE *ptr = RARRAY_CONST_PTR(key);
        for (long i = 0; i < len; ++i) {
            if (FIXNUM_P(ptr[i])) {
                h = fnvU64(fnvByte(h, 1), uint64_t(int64_t(FIX2LONG(ptr[i]))));
            } else if (rb_obj_class(ptr[i]) == rb_cRange) {
                VALUE beg = rb_funcall(ptr[i], rb_intern("begin"), 0);
                VALUE end = rb_funcall(ptr[i], rb_intern("end"), 0);
                if (!FIXNUM_P(beg) || !FIXNUM_P(end))
                    return false;
                bool excl = RTEST(rb_funcall(ptr[i], rb_intern("exclude_end?"), 0));
                h = fnvByte(fnvU64(fnvU64(fnvByte(h, 2), uint64_t(int64_t(FIX2LONG(beg)))),
                                   uint64_t(int64_t(FIX2LONG(end)))), excl ? 1 : 0);
            } else {
                return false;
            }
        }
        kind = K_INT_ARR;
        hashOut = mix64(fnvU64(h, uint64_t(len)));
        return true;
    }
    if (rb_obj_class(key) == rb_cRange) {
        VALUE beg = rb_funcall(key, rb_intern("begin"), 0);
        VALUE end = rb_funcall(key, rb_intern("end"), 0);
        if (FIXNUM_P(beg) && FIXNUM_P(end)) {
            bool excl = RTEST(rb_funcall(key, rb_intern("exclude_end?"), 0));
            kind = K_INT_RANGE;
            hashOut = hashRange(int64_t(FIX2LONG(beg)), int64_t(FIX2LONG(end)), excl);
            return true;
        }
    }
    return false;
}

/* Exact zero-alloc key equality check against source slice for pure literal keys */
static bool matchLiteralKeySource(VALUE key, KeyKind kind, const char *s, size_t n) {
    size_t i = 0;
    skipWsAndComments(s, n, i);
    switch (kind) {
    case K_NIL:
        return NIL_P(key);
    case K_BOOL:
        return (s[i] == 't') ? (key == Qtrue) : (key == Qfalse);
    case K_INT: {
        if (!FIXNUM_P(key))
            return false;
        int64_t v = 0;
        return parseIntLiteral(s, n, i, v) && int64_t(FIX2LONG(key)) == v;
    }
    case K_SYM: {
        if (!SYMBOL_P(key) || i >= n || s[i] != ':')
            return false;
        size_t start = i + 1;
        size_t j = start;
        while (j < n && (isIdentChar(s[j]) || s[j] == '?' || s[j] == '!'))
            ++j;
        VALUE name = rb_id2str(SYM2ID(key));
        return size_t(RSTRING_LEN(name)) == j - start && !std::memcmp(RSTRING_PTR(name), s + start, j - start);
    }
    case K_STR: {
        if (!RB_TYPE_P(key, T_STRING))
            return false;
        std::string decoded;
        if (!decodePlainString(s, n, i, decoded))
            return false;
        if (size_t(RSTRING_LEN(key)) != decoded.size() ||
            std::memcmp(RSTRING_PTR(key), decoded.data(), decoded.size()) != 0)
            return false;
        /* Match Ruby String#eql? encoding rules: UTF-8 literal vs key */
        const int keyEnc = rb_enc_get_index(key);
        if (keyEnc == rb_utf8_encindex())
            return true;
        /* ASCII-only strings are eql? across any ASCII-compatible encoding */
        bool ascii = true;
        for (unsigned char c : decoded) {
            if (c >= 0x80) { ascii = false; break; }
        }
        if (ascii && rb_enc_asciicompat(rb_enc_from_index(keyEnc)))
            return true;
        VALUE lit = rb_utf8_str_new(decoded.data(), long(decoded.size()));
        bool eq = RTEST(rb_eql(key, lit));
        RB_GC_GUARD(lit);
        return eq;
    }
    case K_INT_RANGE: {
        if (rb_obj_class(key) != rb_cRange)
            return false;
        int64_t a = 0, b = 0;
        if (!parseIntLiteral(s, n, i, a))
            return false;
        skipWsAndComments(s, n, i);
        if (i + 1 >= n || s[i] != '.' || s[i + 1] != '.')
            return false;
        i += 2;
        bool excl = false;
        if (i < n && s[i] == '.') { excl = true; ++i; }
        if (!parseIntLiteral(s, n, i, b))
            return false;
        VALUE beg = rb_funcall(key, rb_intern("begin"), 0);
        VALUE end = rb_funcall(key, rb_intern("end"), 0);
        bool kexcl = RTEST(rb_funcall(key, rb_intern("exclude_end?"), 0));
        return FIXNUM_P(beg) && FIXNUM_P(end) &&
               int64_t(FIX2LONG(beg)) == a && int64_t(FIX2LONG(end)) == b && kexcl == excl;
    }
    case K_INT_ARR: {
        if (!RB_TYPE_P(key, T_ARRAY) || i >= n || s[i] != '[')
            return false;
        const long len = RARRAY_LEN(key);
        const VALUE *ptr = RARRAY_CONST_PTR(key);
        long idx = 0;
        ++i;
        for (;;) {
            skipWsAndComments(s, n, i);
            if (i >= n)
                return false;
            if (s[i] == ']')
                return idx == len;
            bool splat = false;
            if (s[i] == '*') {
                splat = true;
                ++i;
            }
            int64_t a = 0;
            if (!parseIntLiteral(s, n, i, a))
                return false;
            skipWsAndComments(s, n, i);
            if (i + 1 < n && s[i] == '.' && s[i + 1] == '.') {
                i += 2;
                bool excl = false;
                if (i < n && s[i] == '.') { excl = true; ++i; }
                int64_t b = 0;
                if (!parseIntLiteral(s, n, i, b))
                    return false;
                if (splat) {
                    int64_t last = excl ? b - 1 : b;
                    for (int64_t v = a; v <= last; ++v) {
                        if (idx >= len || !FIXNUM_P(ptr[idx]) || int64_t(FIX2LONG(ptr[idx])) != v)
                            return false;
                        ++idx;
                    }
                } else {
                    if (idx >= len || rb_obj_class(ptr[idx]) != rb_cRange)
                        return false;
                    VALUE beg = rb_funcall(ptr[idx], rb_intern("begin"), 0);
                    VALUE end = rb_funcall(ptr[idx], rb_intern("end"), 0);
                    bool kexcl = RTEST(rb_funcall(ptr[idx], rb_intern("exclude_end?"), 0));
                    if (!FIXNUM_P(beg) || !FIXNUM_P(end) ||
                        int64_t(FIX2LONG(beg)) != a || int64_t(FIX2LONG(end)) != b || kexcl != excl)
                        return false;
                    ++idx;
                }
            } else {
                if (idx >= len || !FIXNUM_P(ptr[idx]) || int64_t(FIX2LONG(ptr[idx])) != a)
                    return false;
                ++idx;
            }
            skipWsAndComments(s, n, i);
            if (i < n && s[i] == ',')
                ++i;
        }
    }
    default:
        return false;
    }
}

/* ---------------- Fast Pure-C Literal Evaluator (with Ruby eval fallback) ---------------- */

struct FastLitParser {
    const char *s;
    size_t n;
    size_t i = 0;

    VALUE parseExpr(int depth = 0) {
        if (depth > 32)
            return Qundef;
        skipWsAndComments(s, n, i);
        if (i >= n)
            return Qundef;
        const char c = s[i];

        if (c == '"' || c == '\'') {
            std::string decoded;
            if (!decodePlainString(s, n, i, decoded))
                return Qundef;
            return rb_utf8_str_new(decoded.data(), long(decoded.size()));
        }
        if (c == ':') {
            size_t start = i + 1;
            if (start >= n || !(std::isalpha((unsigned char)s[start]) || s[start] == '_' || (s[start] & 0x80)))
                return Qundef;
            size_t j = start + 1;
            while (j < n && isIdentChar(s[j]))
                ++j;
            if (j < n && (s[j] == '?' || s[j] == '!'))
                ++j;
            i = j;
            return ID2SYM(rb_intern3(s + start, long(j - start), rb_utf8_encoding()));
        }
        if (c == '[') {
            ++i;
            VALUE ary = rb_ary_new();
            for (;;) {
                skipWsAndComments(s, n, i);
                if (i >= n) return Qundef;
                if (s[i] == ']') { ++i; return ary; }
                if (s[i] == '*') {
                    ++i;
                    VALUE elem = parseExpr(depth + 1);
                    if (elem == Qundef)
                        return Qundef;
                    if (FIXNUM_P(elem)) {
                        rb_ary_push(ary, elem);
                    } else if (rb_obj_class(elem) == rb_cRange) {
                        VALUE beg = rb_funcall(elem, rb_intern("begin"), 0);
                        VALUE end = rb_funcall(elem, rb_intern("end"), 0);
                        if (!FIXNUM_P(beg) || !FIXNUM_P(end))
                            return Qundef;
                        bool excl = RTEST(rb_funcall(elem, rb_intern("exclude_end?"), 0));
                        long a = FIX2LONG(beg), b = FIX2LONG(end) - (excl ? 1 : 0);
                        if (b >= a && (b - a) > 65536)
                            return Qundef;
                        for (long v = a; v <= b; ++v)
                            rb_ary_push(ary, LONG2FIX(v));
                    } else {
                        return Qundef;
                    }
                    RB_GC_GUARD(elem);
                } else {
                    VALUE elem = parseExpr(depth + 1);
                    if (elem == Qundef) return Qundef;
                    rb_ary_push(ary, elem);
                    RB_GC_GUARD(elem);
                }
                skipWsAndComments(s, n, i);
                if (i < n && s[i] == ',') { ++i; continue; }
                if (i < n && s[i] == ']') continue;
                return Qundef;
            }
        }
        if (c == '{') {
            ++i;
            VALUE h = rb_hash_new();
            for (;;) {
                skipWsAndComments(s, n, i);
                if (i >= n) return Qundef;
                if (s[i] == '}') { ++i; return h; }
                VALUE k = Qundef;
                /* Check Ruby 1.9 label syntax: ident: (not ::) */
                if (std::isalpha((unsigned char)s[i]) || s[i] == '_' || (s[i] & 0x80)) {
                    size_t j = i + 1;
                    while (j < n && isIdentChar(s[j]))
                        ++j;
                    if (j < n && s[j] == ':' && (j + 1 >= n || s[j + 1] != ':')) {
                        k = ID2SYM(rb_intern3(s + i, long(j - i), rb_utf8_encoding()));
                        i = j + 1;
                    }
                }
                if (k == Qundef) {
                    k = parseExpr(depth + 1);
                    if (k == Qundef) return Qundef;
                    skipWsAndComments(s, n, i);
                    if (i + 1 >= n || s[i] != '=' || s[i + 1] != '>')
                        return Qundef;
                    i += 2;
                }
                VALUE v = parseExpr(depth + 1);
                if (v == Qundef) return Qundef;
                rb_hash_aset(h, k, v);
                RB_GC_GUARD(k);
                RB_GC_GUARD(v);
                skipWsAndComments(s, n, i);
                if (i < n && s[i] == ',') { ++i; continue; }
                if (i < n && s[i] == '}') continue;
                return Qundef;
            }
        }
        /* nil / true / false */
        if (n - i >= 3 && !std::memcmp(s + i, "nil", 3) && (i + 3 == n || !isIdentChar(s[i + 3]))) {
            i += 3;
            return Qnil;
        }
        if (n - i >= 4 && !std::memcmp(s + i, "true", 4) && (i + 4 == n || !isIdentChar(s[i + 4]))) {
            i += 4;
            return Qtrue;
        }
        if (n - i >= 5 && !std::memcmp(s + i, "false", 5) && (i + 5 == n || !isIdentChar(s[i + 5]))) {
            i += 5;
            return Qfalse;
        }
        /* Integer or Range */
        {
            size_t saved = i;
            int64_t a = 0;
            if (parseIntLiteral(s, n, i, a)) {
                size_t afterA = i;
                skipWsAndComments(s, n, i);
                if (i + 1 < n && s[i] == '.' && s[i + 1] == '.') {
                    i += 2;
                    bool excl = false;
                    if (i < n && s[i] == '.') { excl = true; ++i; }
                    int64_t b = 0;
                    if (!parseIntLiteral(s, n, i, b))
                        return Qundef;
                    return rb_range_new(LONG2FIX(long(a)), LONG2FIX(long(b)), excl ? 1 : 0);
                }
                i = afterA;
                return LONG2FIX(long(a));
            }
            i = saved;
        }
        return Qundef;
    }
};

static VALUE evalSourceExpr(const char *s, size_t n, VALUE evalScope, bool freezeIfString = false) {
    FastLitParser p{s, n, 0};
    VALUE v = p.parseExpr(0);
    if (v != Qundef) {
        skipWsAndComments(s, n, p.i);
        if (p.i == n) {
            if (freezeIfString && RB_TYPE_P(v, T_STRING) && !RB_OBJ_FROZEN(v))
                v = rb_str_new_frozen(v);
            return v;
        }
    }
    /* Fallback to exact Ruby evaluation in the defining module/class scope */
    VALUE code = rb_utf8_str_new("(", 1);
    rb_str_cat(code, s, long(n));
    rb_str_cat(code, "\n)", 2);
    VALUE target = (!NIL_P(evalScope) && (RB_TYPE_P(evalScope, T_MODULE) || RB_TYPE_P(evalScope, T_CLASS)))
                       ? evalScope
                       : rb_cObject;
    VALUE res = rb_funcall(target, rb_intern("module_eval"), 1, code);
    RB_GC_GUARD(code);
    if (freezeIfString && RB_TYPE_P(res, T_STRING) && !RB_OBJ_FROZEN(res))
        res = rb_str_new_frozen(res);
    return res;
}

/* ---------------- Bloom filter helper ---------------- */

static inline uint16_t chooseBloomMask(uint32_t entryCount) {
    /* ~16 bits per entry -> ~0.3% FP with 5 probes; clamped to [64..4096] bits (8..512 bytes) */
    uint32_t bits = 64;
    while (bits < 4096 && bits < entryCount * 16)
        bits <<= 1;
    return uint16_t(bits - 1);
}
static inline void bloomAdd(std::vector<uint8_t> &bloom, uint16_t mask, uint64_t h) {
    uint32_t h1 = uint32_t(h);
    uint32_t h2 = uint32_t(h >> 32) | 1u;
    for (int k = 0; k < 5; ++k) {
        uint32_t bit = (h1 + uint32_t(k) * h2) & mask;
        bloom[bit >> 3] |= uint8_t(1u << (bit & 7));
    }
}
static inline bool bloomMayContain(const std::vector<uint8_t> &bloom, uint16_t mask, uint64_t h) {
    if (bloom.empty())
        return true;
    uint32_t h1 = uint32_t(h);
    uint32_t h2 = uint32_t(h >> 32) | 1u;
    for (int k = 0; k < 5; ++k) {
        uint32_t bit = (h1 + uint32_t(k) * h2) & mask;
        if (!(bloom[bit >> 3] & uint8_t(1u << (bit & 7))))
            return false;
    }
    return true;
}

/* ---------------- PackedHashData (stored in hidden T_DATA ivar) ---------------- */

struct BlockMeta {
    uint32_t blockId = 0;
    uint32_t startEntry = 0;
    uint32_t entryCount = 0;
    uint16_t bloomMask = 0;
    std::vector<uint8_t> bloom;
};

struct OverlayEntry {
    VALUE key;
    VALUE val;
    uint32_t rbHash;
    int32_t baseIdx; /* >= 0: overrides/caches base entry i; -1: new key; -2: deleted tombstone */
};

struct PackedHashData {
    std::shared_ptr<PackedStore> store;
    std::vector<BlockMeta> blocks;
    uint32_t baseCount = 0;
    uint32_t deletedBaseCount = 0;
    uint32_t liveOverlayNew = 0; /* count of overlay entries with baseIdx == -1 */
    VALUE evalScope = Qnil;
    bool materialized = false;

    /* 2 bits per base entry (0=LIVE, 1=IN_OVERLAY, 2=DELETED); lazily allocated */
    std::vector<uint8_t> baseState;
    /* Compact insertion-ordered overlay + open-addressed lookup table */
    std::vector<OverlayEntry> overlay;
    std::vector<int32_t> buckets; /* indices into overlay, -1 = empty, -2 = deleted bucket */
    uint32_t bucketUsed = 0;

    uint8_t getBaseState(uint32_t idx) const {
        if (baseState.empty())
            return BASE_LIVE;
        return (baseState[idx >> 2] >> ((idx & 3) * 2)) & 3u;
    }
    void setBaseState(uint32_t idx, uint8_t st) {
        if (baseState.empty())
            baseState.assign((baseCount + 3) >> 2, 0);
        const size_t byteIdx = idx >> 2;
        const unsigned shift = (idx & 3) * 2;
        baseState[byteIdx] = uint8_t((baseState[byteIdx] & ~(3u << shift)) | ((st & 3u) << shift));
    }

    size_t liveSize() const {
        return size_t(baseCount - deletedBaseCount) + size_t(liveOverlayNew);
    }

    void rehashBuckets(size_t minCap) {
        size_t cap = 8;
        while (cap < minCap)
            cap <<= 1;
        buckets.assign(cap, -1);
        bucketUsed = 0;
        const size_t mask = cap - 1;
        for (size_t i = 0; i < overlay.size(); ++i) {
            if (overlay[i].baseIdx == -2)
                continue;
            size_t slot = overlay[i].rbHash & mask;
            while (buckets[slot] != -1)
                slot = (slot + 1) & mask;
            buckets[slot] = int32_t(i);
            ++bucketUsed;
        }
    }

    /* Returns index into overlay or -1. Safe against Ruby re-entrancy via rb_eql. */
    int32_t findOverlay(VALUE key, uint32_t h) const {
        if (buckets.empty())
            return -1;
        const size_t mask = buckets.size() - 1;
        size_t slot = h & mask;
        for (;;) {
            const int32_t idx = buckets[slot];
            if (idx == -1)
                return -1;
            if (idx >= 0 && overlay[size_t(idx)].baseIdx != -2 && overlay[size_t(idx)].rbHash == h) {
                VALUE k = overlay[size_t(idx)].key;
                if (k == key || RTEST(rb_eql(k, key)))
                    return idx;
            }
            slot = (slot + 1) & mask;
        }
    }

    int32_t findOverlayByBaseIdx(uint32_t baseIdx) const {
        for (size_t i = 0; i < overlay.size(); ++i) {
            if (overlay[i].baseIdx == int32_t(baseIdx))
                return int32_t(i);
        }
        return -1;
    }

    void insertOverlay(VALUE key, VALUE val, uint32_t h, int32_t baseIdx) {
        if (buckets.empty() || (bucketUsed + 1) * 3 >= buckets.size() * 2)
            rehashBuckets(std::max<size_t>(8, overlay.size() * 2 + 4));
        const int32_t newIdx = int32_t(overlay.size());
        overlay.push_back(OverlayEntry{key, val, h, baseIdx});
        const size_t mask = buckets.size() - 1;
        size_t slot = h & mask;
        while (buckets[slot] >= 0)
            slot = (slot + 1) & mask;
        if (buckets[slot] == -1)
            ++bucketUsed;
        buckets[slot] = newIdx;
        if (baseIdx == -1)
            ++liveOverlayNew;
    }

    bool removeOverlayAt(int32_t ovIdx) {
        OverlayEntry &e = overlay[size_t(ovIdx)];
        if (e.baseIdx == -2)
            return false;
        const uint32_t h = e.rbHash;
        if (e.baseIdx == -1)
            --liveOverlayNew;
        e.baseIdx = -2;
        e.key = Qnil;
        e.val = Qnil;
        if (!buckets.empty()) {
            const size_t mask = buckets.size() - 1;
            size_t slot = h & mask;
            for (;;) {
                if (buckets[slot] == -1)
                    break;
                if (buckets[slot] == ovIdx) {
                    buckets[slot] = -2;
                    break;
                }
                slot = (slot + 1) & mask;
            }
        }
        return true;
    }

    void clearAll() {
        store.reset();
        blocks.clear();
        baseCount = 0;
        deletedBaseCount = 0;
        liveOverlayNew = 0;
        baseState.clear();
        overlay.clear();
        buckets.clear();
        bucketUsed = 0;
    }
};

static void packedDataMark(void *p) {
    PackedHashData *d = static_cast<PackedHashData *>(p);
    if (!d)
        return;
    if (!NIL_P(d->evalScope))
        rb_gc_mark(d->evalScope);
    for (const OverlayEntry &e : d->overlay) {
        if (e.baseIdx != -2) {
            rb_gc_mark(e.key);
            rb_gc_mark(e.val);
        }
    }
}
static void packedDataFree(void *p) {
    delete static_cast<PackedHashData *>(p);
}
static size_t packedDataMemsize(const void *p) {
    const PackedHashData *d = static_cast<const PackedHashData *>(p);
    return d ? sizeof(PackedHashData) + d->overlay.capacity() * sizeof(OverlayEntry) + d->buckets.capacity() * sizeof(int32_t) : 0;
}

static const rb_data_type_t packedDataType = {
    "HardRPG::PackedHashData",
    {packedDataMark, packedDataFree, packedDataMemsize, 0, {}},
    0, 0, 0 /* NOT WB_PROTECTED: GC marks overlay safely on every cycle */
};

static VALUE cPackedHash = Qnil;
static ID idPackedIvar = 0;
static bool hashRhsHooksInstalled = false;

static inline PackedHashData *getData(VALUE self) {
    VALUE box = rb_attr_get(self, idPackedIvar);
    if (NIL_P(box))
        return nullptr;
    PackedHashData *d = nullptr;
    TypedData_Get_Struct(box, PackedHashData, &packedDataType, d);
    return d;
}

static inline uint32_t rubyKeyHash32(VALUE key) {
    VALUE h = rb_hash(key);
    return uint32_t(FIX2ULONG(h));
}

/* Searches compressed base blocks for `key`. Returns global baseIdx >= 0 or -1.
 * If found, sets outBlockIdx and outLocalIdx. Zero allocations for standard key misses! */
static int32_t findInBase(const PackedHashData *d, VALUE key, size_t *outBlockIdx = nullptr, uint32_t *outLocalIdx = nullptr) {
    if (!d->store || d->blocks.empty())
        return -1;
    KeyKind kind = K_OPAQUE;
    uint64_t kh = 0;
    const bool standardKey = hashRubyKey(key, kind, kh);

    for (size_t b = 0; b < d->blocks.size(); ++b) {
        const BlockMeta &bm = d->blocks[b];
        if (standardKey && !bloomMayContain(bm.bloom, bm.bloomMask, kh))
            continue;
        const std::vector<uint8_t> *raw = d->store->decompress(bm.blockId);
        if (!raw)
            rb_raise(rb_eRuntimeError, "compressed hash block is damaged");
        const uint32_t n = blockNumEntries(*raw);
        const BlockEntryHeader *hdrs = blockHeaders(*raw);
        const uint8_t *kinds = blockKeyKinds(*raw, n);
        const char *basePtr = reinterpret_cast<const char *>(raw->data());
        const uint32_t kh32 = uint32_t(kh);
        for (uint32_t j = 0; j < n; ++j) {
            const uint32_t gidx = bm.startEntry + j;
            if (d->getBaseState(gidx) != BASE_LIVE)
                continue;
            const BlockEntryHeader &eh = hdrs[j];
            if (standardKey) {
                if (eh.keyHash32 != kh32 || kinds[j] != kind)
                    continue;
                uint32_t kOff, kLen, vOff, vLen;
                blockEntrySlices(*raw, n, j, kOff, kLen, vOff, vLen);
                if (matchLiteralKeySource(key, kind, basePtr + kOff, kLen)) {
                    if (outBlockIdx) *outBlockIdx = b;
                    if (outLocalIdx) *outLocalIdx = j;
                    return int32_t(gidx);
                }
            } else {
                /* Non-standard key (e.g., custom #eql? object): evaluate base key and call rb_eql */
                uint32_t kOff, kLen, vOff, vLen;
                blockEntrySlices(*raw, n, j, kOff, kLen, vOff, vLen);
                VALUE bk = evalSourceExpr(basePtr + kOff, kLen, d->evalScope, true);
                bool eq = RTEST(rb_eql(key, bk));
                RB_GC_GUARD(bk);
                if (eq) {
                    if (outBlockIdx) *outBlockIdx = b;
                    if (outLocalIdx) *outLocalIdx = j;
                    return int32_t(gidx);
                }
                /* Re-fetch raw pointer in case rb_eql triggered decompression cache eviction */
                raw = d->store->decompress(bm.blockId);
                hdrs = blockHeaders(*raw);
                kinds = blockKeyKinds(*raw, n);
                basePtr = reinterpret_cast<const char *>(raw->data());
            }
        }
    }
    return -1;
}

/* Evaluates base entry (blockIdx, localIdx), caches it in overlay, and returns its value. */
static VALUE materializeBaseEntry(PackedHashData *d, size_t blockIdx, uint32_t localIdx, uint32_t gidx) {
    const BlockMeta &bm = d->blocks[blockIdx];
    const std::vector<uint8_t> *raw = d->store->decompress(bm.blockId);
    if (!raw)
        rb_raise(rb_eRuntimeError, "compressed hash block is damaged");
    uint32_t kOff, kLen, vOff, vLen;
    blockEntrySlices(*raw, blockNumEntries(*raw), localIdx, kOff, kLen, vOff, vLen);
    /* Copy slices out of DecompCache before calling Ruby eval (which could touch other PackedHashes!) */
    std::string kSrc(reinterpret_cast<const char *>(raw->data() + kOff), kLen);
    std::string vSrc(reinterpret_cast<const char *>(raw->data() + vOff), vLen);
    VALUE k = evalSourceExpr(kSrc.data(), kSrc.size(), d->evalScope, true);
    VALUE v = evalSourceExpr(vSrc.data(), vSrc.size(), d->evalScope, false);
    const uint32_t h = rubyKeyHash32(k);
    /* Guard against re-entrancy that might already have inserted or deleted gidx */
    if (d->getBaseState(gidx) == BASE_LIVE) {
        d->setBaseState(gidx, BASE_IN_OVERLAY);
        d->insertOverlay(k, v, h, int32_t(gidx));
    }
    RB_GC_GUARD(k);
    RB_GC_GUARD(v);
    return v;
}

/* Builds a fresh plain Ruby Hash containing all live entries in exact insertion order. */
static VALUE toPlainHash(VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized) {
        VALUE h = rb_hash_new();
        VALUE dup = rb_hash_dup(self);
        rb_hash_update_by(h, dup, nullptr);
        RB_GC_GUARD(dup);
        return h;
    }
    VALUE out = rb_hash_new();
    std::unordered_map<uint32_t, size_t> baseToOv;
    if (!d->baseState.empty()) {
        baseToOv.reserve(d->overlay.size());
        for (size_t i = 0; i < d->overlay.size(); ++i)
            if (d->overlay[i].baseIdx >= 0)
                baseToOv[uint32_t(d->overlay[i].baseIdx)] = i;
    }
    /* 1. Base entries in original order */
    for (size_t b = 0; b < d->blocks.size(); ++b) {
        const uint32_t n = d->blocks[b].entryCount;
        const uint32_t start = d->blocks[b].startEntry;
        for (uint32_t j = 0; j < n; ++j) {
            const uint32_t gidx = start + j;
            const uint8_t st = d->getBaseState(gidx);
            if (st == BASE_DELETED)
                continue;
            if (st == BASE_IN_OVERLAY) {
                auto it = baseToOv.find(gidx);
                if (it != baseToOv.end())
                    rb_hash_aset(out, d->overlay[it->second].key, d->overlay[it->second].val);
            } else {
                const std::vector<uint8_t> *raw = d->store->decompress(d->blocks[b].blockId);
                if (!raw)
                    rb_raise(rb_eRuntimeError, "compressed hash block is damaged");
                uint32_t kOff, kLen, vOff, vLen;
                blockEntrySlices(*raw, n, j, kOff, kLen, vOff, vLen);
                std::string kSrc(reinterpret_cast<const char *>(raw->data() + kOff), kLen);
                std::string vSrc(reinterpret_cast<const char *>(raw->data() + vOff), vLen);
                VALUE k = evalSourceExpr(kSrc.data(), kSrc.size(), d->evalScope, true);
                VALUE v = evalSourceExpr(vSrc.data(), vSrc.size(), d->evalScope, false);
                rb_hash_aset(out, k, v);
                RB_GC_GUARD(k);
                RB_GC_GUARD(v);
            }
        }
    }
    /* 2. Overlay-only entries in insertion order */
    for (size_t i = 0; i < d->overlay.size(); ++i) {
        if (d->overlay[i].baseIdx == -1)
            rb_hash_aset(out, d->overlay[i].key, d->overlay[i].val);
    }
    VALUE dp = rb_funcall(self, rb_intern("default_proc"), 0);
    if (!NIL_P(dp)) {
        rb_funcall(out, rb_intern("default_proc="), 1, dp);
    } else {
        VALUE def = rb_funcall(self, rb_intern("default"), 0);
        if (!NIL_P(def))
            rb_hash_set_ifnone(out, def);
    }
    RB_GC_GUARD(out);
    return out;
}

/* Materializes an unfrozen PackedHash in-place into its real RHash storage. */
static void materializeInPlace(VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return;
    rb_check_frozen(self);
    std::unordered_map<uint32_t, size_t> baseToOv;
    if (!d->baseState.empty()) {
        baseToOv.reserve(d->overlay.size());
        for (size_t i = 0; i < d->overlay.size(); ++i)
            if (d->overlay[i].baseIdx >= 0)
                baseToOv[uint32_t(d->overlay[i].baseIdx)] = i;
    }
    /* Populate underlying RHash via rb_hash_aset in exact insertion order */
    for (size_t b = 0; b < d->blocks.size(); ++b) {
        const uint32_t n = d->blocks[b].entryCount;
        const uint32_t start = d->blocks[b].startEntry;
        for (uint32_t j = 0; j < n; ++j) {
            const uint32_t gidx = start + j;
            const uint8_t st = d->getBaseState(gidx);
            if (st == BASE_DELETED)
                continue;
            if (st == BASE_IN_OVERLAY) {
                auto it = baseToOv.find(gidx);
                if (it != baseToOv.end())
                    rb_hash_aset(self, d->overlay[it->second].key, d->overlay[it->second].val);
            } else {
                const std::vector<uint8_t> *raw = d->store->decompress(d->blocks[b].blockId);
                if (!raw)
                    rb_raise(rb_eRuntimeError, "compressed hash block is damaged");
                uint32_t kOff, kLen, vOff, vLen;
                blockEntrySlices(*raw, n, j, kOff, kLen, vOff, vLen);
                std::string kSrc(reinterpret_cast<const char *>(raw->data() + kOff), kLen);
                std::string vSrc(reinterpret_cast<const char *>(raw->data() + vOff), vLen);
                VALUE k = evalSourceExpr(kSrc.data(), kSrc.size(), d->evalScope, true);
                VALUE v = evalSourceExpr(vSrc.data(), vSrc.size(), d->evalScope, false);
                rb_hash_aset(self, k, v);
                RB_GC_GUARD(k);
                RB_GC_GUARD(v);
            }
        }
    }
    for (size_t i = 0; i < d->overlay.size(); ++i) {
        if (d->overlay[i].baseIdx == -1)
            rb_hash_aset(self, d->overlay[i].key, d->overlay[i].val);
    }
    d->clearAll();
    d->materialized = true;
}

/* ---------------- Ruby Hash methods on HardRPGPackedHash ---------------- */

static VALUE phSize(VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(0, nullptr);
    return SIZET2NUM(d->liveSize());
}

static VALUE phEmptyP(VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(0, nullptr);
    return d->liveSize() == 0 ? Qtrue : Qfalse;
}

static VALUE phAref(VALUE self, VALUE key) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_hash_aref(self, key);
    const uint32_t h = rubyKeyHash32(key);
    int32_t ov = d->findOverlay(key, h);
    if (ov >= 0)
        return d->overlay[size_t(ov)].val;
    size_t b = 0;
    uint32_t j = 0;
    int32_t gidx = findInBase(d, key, &b, &j);
    if (gidx >= 0)
        return materializeBaseEntry(d, b, j, uint32_t(gidx));
    /* Missing key: invoke Hash#default(key) (handles default and default_proc safely from any C caller!) */
    return rb_funcall(self, rb_intern("default"), 1, key);
}

static VALUE phKeyP(VALUE self, VALUE key) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(1, &key);
    const uint32_t h = rubyKeyHash32(key);
    if (d->findOverlay(key, h) >= 0)
        return Qtrue;
    return findInBase(d, key) >= 0 ? Qtrue : Qfalse;
}

static VALUE phAset(VALUE self, VALUE key, VALUE val) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized) {
        VALUE args[2] = {key, val};
        return rb_call_super(2, args);
    }
    rb_check_frozen(self);
    if (RB_TYPE_P(key, T_STRING) && !RB_OBJ_FROZEN(key))
        key = rb_str_new_frozen(key);
    const uint32_t h = rubyKeyHash32(key);
    int32_t ov = d->findOverlay(key, h);
    if (ov >= 0) {
        d->overlay[size_t(ov)].val = val;
        return val;
    }
    int32_t gidx = findInBase(d, key);
    if (gidx >= 0) {
        d->setBaseState(uint32_t(gidx), BASE_IN_OVERLAY);
        d->insertOverlay(key, val, h, gidx);
    } else {
        d->insertOverlay(key, val, h, -1);
    }
    RB_GC_GUARD(key);
    return val;
}

static VALUE phFetch(int argc, VALUE *argv, VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(argc, argv);
    VALUE key = Qnil, ifnone = Qnil;
    const int n = rb_scan_args(argc, argv, "11", &key, &ifnone);
    const uint32_t h = rubyKeyHash32(key);
    int32_t ov = d->findOverlay(key, h);
    if (ov >= 0)
        return d->overlay[size_t(ov)].val;
    size_t b = 0;
    uint32_t j = 0;
    int32_t gidx = findInBase(d, key, &b, &j);
    if (gidx >= 0)
        return materializeBaseEntry(d, b, j, uint32_t(gidx));
    if (rb_block_given_p())
        return rb_yield(key);
    if (n == 2)
        return ifnone;
    return rb_call_super(argc, argv); /* raises exact Ruby KeyError with receiver/key */
}

static VALUE phDelete(VALUE self, VALUE key) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(1, &key);
    rb_check_frozen(self);
    const uint32_t h = rubyKeyHash32(key);
    int32_t ov = d->findOverlay(key, h);
    if (ov >= 0) {
        VALUE oldVal = d->overlay[size_t(ov)].val;
        int32_t bidx = d->overlay[size_t(ov)].baseIdx;
        d->removeOverlayAt(ov);
        if (bidx >= 0) {
            d->setBaseState(uint32_t(bidx), BASE_DELETED);
            ++d->deletedBaseCount;
        }
        return oldVal;
    }
    size_t b = 0;
    uint32_t j = 0;
    int32_t gidx = findInBase(d, key, &b, &j);
    if (gidx >= 0) {
        /* Evaluate the deleted entry's value to return it, without adding it to overlay */
        const std::vector<uint8_t> *raw = d->store->decompress(d->blocks[b].blockId);
        if (!raw)
            rb_raise(rb_eRuntimeError, "compressed hash block is damaged");
        uint32_t kOff, kLen, vOff, vLen;
        blockEntrySlices(*raw, blockNumEntries(*raw), j, kOff, kLen, vOff, vLen);
        std::string vSrc(reinterpret_cast<const char *>(raw->data() + vOff), vLen);
        d->setBaseState(uint32_t(gidx), BASE_DELETED);
        ++d->deletedBaseCount;
        return evalSourceExpr(vSrc.data(), vSrc.size(), d->evalScope, false);
    }
    if (rb_block_given_p())
        return rb_yield(key);
    return Qnil;
}

static VALUE phClear(VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(0, nullptr);
    rb_check_frozen(self);
    d->clearAll();
    d->materialized = true;
    return rb_call_super(0, nullptr);
}

static VALUE phKeys(VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(0, nullptr);
    VALUE ary = rb_ary_new_capa(long(d->liveSize()));
    std::unordered_map<uint32_t, size_t> baseToOv;
    if (!d->baseState.empty()) {
        baseToOv.reserve(d->overlay.size());
        for (size_t i = 0; i < d->overlay.size(); ++i)
            if (d->overlay[i].baseIdx >= 0)
                baseToOv[uint32_t(d->overlay[i].baseIdx)] = i;
    }
    /* 1. Base keys in original order (never evaluates values!) */
    for (size_t b = 0; b < d->blocks.size(); ++b) {
        const uint32_t n = d->blocks[b].entryCount;
        const uint32_t start = d->blocks[b].startEntry;
        for (uint32_t j = 0; j < n; ++j) {
            const uint32_t gidx = start + j;
            const uint8_t st = d->getBaseState(gidx);
            if (st == BASE_DELETED)
                continue;
            if (st == BASE_IN_OVERLAY) {
                auto it = baseToOv.find(gidx);
                if (it != baseToOv.end())
                    rb_ary_push(ary, d->overlay[it->second].key);
            } else {
                const std::vector<uint8_t> *raw = d->store->decompress(d->blocks[b].blockId);
                if (!raw)
                    rb_raise(rb_eRuntimeError, "compressed hash block is damaged");
                uint32_t kOff, kLen, vOff, vLen;
                blockEntrySlices(*raw, n, j, kOff, kLen, vOff, vLen);
                std::string kSrc(reinterpret_cast<const char *>(raw->data() + kOff), kLen);
                VALUE k = evalSourceExpr(kSrc.data(), kSrc.size(), d->evalScope, true);
                rb_ary_push(ary, k);
                RB_GC_GUARD(k);
            }
        }
    }
    /* 2. Overlay-only keys in insertion order */
    for (size_t i = 0; i < d->overlay.size(); ++i) {
        if (d->overlay[i].baseIdx == -1)
            rb_ary_push(ary, d->overlay[i].key);
    }
    RB_GC_GUARD(ary);
    return ary;
}

static VALUE phEnumSize(VALUE self, VALUE, VALUE) {
    return phSize(self);
}

static VALUE phEachKey(VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(0, nullptr);
    RETURN_SIZED_ENUMERATOR(self, 0, 0, phEnumSize);
    VALUE keys = phKeys(self);
    const long len = RARRAY_LEN(keys);
    for (long i = 0; i < len; ++i)
        rb_yield(rb_ary_entry(keys, i));
    RB_GC_GUARD(keys);
    return self;
}

static VALUE phEachPair(VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(0, nullptr);
    RETURN_SIZED_ENUMERATOR(self, 0, 0, phEnumSize);
    /* Snapshot key list so mutations inside the block cannot invalidate C vectors */
    VALUE keys = phKeys(self);
    const long len = RARRAY_LEN(keys);
    for (long i = 0; i < len; ++i) {
        VALUE k = rb_ary_entry(keys, i);
        VALUE v = phAref(self, k);
        rb_yield(rb_assoc_new(k, v));
        RB_GC_GUARD(k);
        RB_GC_GUARD(v);
    }
    RB_GC_GUARD(keys);
    return self;
}

static VALUE phEachValue(VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(0, nullptr);
    RETURN_SIZED_ENUMERATOR(self, 0, 0, phEnumSize);
    VALUE keys = phKeys(self);
    const long len = RARRAY_LEN(keys);
    for (long i = 0; i < len; ++i) {
        VALUE k = rb_ary_entry(keys, i);
        VALUE v = phAref(self, k);
        rb_yield(v);
        RB_GC_GUARD(k);
        RB_GC_GUARD(v);
    }
    RB_GC_GUARD(keys);
    return self;
}

static VALUE phValues(VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(0, nullptr);
    VALUE keys = phKeys(self);
    const long len = RARRAY_LEN(keys);
    VALUE vals = rb_ary_new_capa(len);
    for (long i = 0; i < len; ++i)
        rb_ary_push(vals, phAref(self, rb_ary_entry(keys, i)));
    RB_GC_GUARD(keys);
    RB_GC_GUARD(vals);
    return vals;
}

static VALUE phValuesAt(int argc, VALUE *argv, VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(argc, argv);
    VALUE ary = rb_ary_new_capa(argc);
    for (int i = 0; i < argc; ++i)
        rb_ary_push(ary, phAref(self, argv[i]));
    RB_GC_GUARD(ary);
    return ary;
}

static VALUE phAssoc(VALUE self, VALUE key) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(1, &key);
    const uint32_t h = rubyKeyHash32(key);
    int32_t ov = d->findOverlay(key, h);
    if (ov >= 0)
        return rb_assoc_new(d->overlay[size_t(ov)].key, d->overlay[size_t(ov)].val);
    size_t b = 0;
    uint32_t j = 0;
    int32_t gidx = findInBase(d, key, &b, &j);
    if (gidx >= 0) {
        VALUE v = materializeBaseEntry(d, b, j, uint32_t(gidx));
        int32_t ov2 = d->findOverlayByBaseIdx(uint32_t(gidx));
        VALUE k = ov2 >= 0 ? d->overlay[size_t(ov2)].key : key;
        return rb_assoc_new(k, v);
    }
    return Qnil;
}

static VALUE phDig(int argc, VALUE *argv, VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(argc, argv);
    if (argc < 1)
        rb_raise(rb_eArgError, "wrong number of arguments (given 0, expected 1+)");
    VALUE v = phAref(self, argv[0]);
    if (argc == 1 || NIL_P(v))
        return v;
    return rb_funcallv(v, rb_intern("dig"), argc - 1, argv + 1);
}

static VALUE phToA(VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(0, nullptr);
    VALUE keys = phKeys(self);
    const long len = RARRAY_LEN(keys);
    VALUE out = rb_ary_new_capa(len);
    for (long i = 0; i < len; ++i) {
        VALUE k = rb_ary_entry(keys, i);
        VALUE v = phAref(self, k);
        rb_ary_push(out, rb_assoc_new(k, v));
    }
    RB_GC_GUARD(keys);
    RB_GC_GUARD(out);
    return out;
}

static VALUE phToH(VALUE self) {
    PackedHashData *d = getData(self);
    if (rb_block_given_p()) {
        VALUE plain = toPlainHash(self);
        VALUE blk = rb_block_proc();
        return rb_funcall_with_block(plain, rb_intern("to_h"), 0, nullptr, blk);
    }
    if (!d || d->materialized)
        return rb_call_super(0, nullptr);
    return toPlainHash(self);
}

static VALUE phEqualImpl(VALUE self, VALUE other, bool isEql) {
    if (self == other)
        return Qtrue;
    if (!rb_obj_is_kind_of(other, rb_cHash)) {
        if (isEql)
            return Qfalse;
        if (!rb_respond_to(other, rb_intern("to_hash")))
            return Qfalse;
        return rb_funcall(other, rb_intern("=="), 1, self);
    }
    VALUE szA = phSize(self);
    VALUE szB = rb_funcall(other, rb_intern("size"), 0);
    if (szA != szB)
        return Qfalse;
    VALUE keys = phKeys(self);
    const long len = RARRAY_LEN(keys);
    const ID idKeyP = rb_intern("key?");
    const ID idAref = rb_intern("[]");
    const ID idEq = isEql ? rb_intern("eql?") : rb_intern("==");
    for (long i = 0; i < len; ++i) {
        VALUE k = rb_ary_entry(keys, i);
        if (!RTEST(rb_funcall(other, idKeyP, 1, k))) {
            RB_GC_GUARD(keys);
            return Qfalse;
        }
        VALUE va = phAref(self, k);
        VALUE vb = rb_funcall(other, idAref, 1, k);
        if (!RTEST(rb_funcall(va, idEq, 1, vb))) {
            RB_GC_GUARD(keys);
            return Qfalse;
        }
    }
    RB_GC_GUARD(keys);
    return Qtrue;
}

static VALUE phEqual(VALUE self, VALUE other) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized) {
        if (rb_obj_is_kind_of(other, cPackedHash))
            return phEqualImpl(other, self, false);
        return rb_call_super(1, &other);
    }
    return phEqualImpl(self, other, false);
}

static VALUE phEqlP(VALUE self, VALUE other) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized) {
        if (rb_obj_is_kind_of(other, cPackedHash))
            return phEqualImpl(other, self, true);
        return rb_call_super(1, &other);
    }
    return phEqualImpl(self, other, true);
}

static VALUE phHashCode(VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(0, nullptr);
    VALUE plain = toPlainHash(self);
    VALUE h = rb_funcall(plain, rb_intern("hash"), 0);
    RB_GC_GUARD(plain);
    return h;
}

static VALUE phInspect(VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super(0, nullptr);
    VALUE plain = toPlainHash(self);
    VALUE s = rb_funcall(plain, rb_intern("inspect"), 0);
    RB_GC_GUARD(plain);
    return s;
}

static VALUE phUpdate(int argc, VALUE *argv, VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized) {
        /* If any arg is a PackedHash, pass its plain hash */
        std::vector<VALUE> args(argv, argv + argc);
        for (int i = 0; i < argc; ++i)
            if (rb_obj_is_kind_of(args[i], cPackedHash))
                args[i] = toPlainHash(args[i]);
        return rb_call_super(argc, args.data());
    }
    rb_check_frozen(self);
    const bool hasBlk = rb_block_given_p();
    for (int i = 0; i < argc; ++i) {
        VALUE other = rb_convert_type(argv[i], T_HASH, "Hash", "to_hash");
        VALUE okeys = rb_funcall(other, rb_intern("keys"), 0);
        const long len = RARRAY_LEN(okeys);
        for (long j = 0; j < len; ++j) {
            VALUE k = rb_ary_entry(okeys, j);
            VALUE nv = rb_funcall(other, rb_intern("[]"), 1, k);
            if (hasBlk && RTEST(phKeyP(self, k))) {
                VALUE ov = phAref(self, k);
                VALUE yargs[3] = {k, ov, nv};
                nv = rb_yield_values2(3, yargs);
            }
            phAset(self, k, nv);
        }
        RB_GC_GUARD(okeys);
    }
    return self;
}

static VALUE phMerge(int argc, VALUE *argv, VALUE self) {
    VALUE copy = rb_funcall(self, rb_intern("dup"), 0);
    if (rb_block_given_p()) {
        VALUE blk = rb_block_proc();
        return rb_funcall_with_block(copy, rb_intern("update"), argc, argv, blk);
    }
    return phUpdate(argc, argv, copy);
}

static VALUE phInitializeCopy(VALUE self, VALUE orig) {
    rb_call_super(1, &orig);
    PackedHashData *src = getData(orig);
    if (!src || src->materialized) {
        rb_ivar_set(self, idPackedIvar, Qnil);
        return self;
    }
    PackedHashData *dst = new PackedHashData;
    dst->store = src->store;
    dst->blocks = src->blocks;
    dst->baseCount = src->baseCount;
    dst->deletedBaseCount = src->deletedBaseCount;
    dst->liveOverlayNew = src->liveOverlayNew;
    dst->evalScope = src->evalScope;
    dst->materialized = false;
    dst->baseState = src->baseState;
    dst->overlay = src->overlay;
    dst->buckets = src->buckets;
    dst->bucketUsed = src->bucketUsed;
    VALUE box = TypedData_Wrap_Struct(rb_cObject, &packedDataType, dst);
    rb_ivar_set(self, idPackedIvar, box);
    RB_GC_GUARD(box);
    return self;
}

static VALUE phReplace(VALUE self, VALUE other) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized) {
        if (rb_obj_is_kind_of(other, cPackedHash))
            other = toPlainHash(other);
        return rb_call_super(1, &other);
    }
    rb_check_frozen(self);
    if (self == other)
        return self;
    VALUE converted = rb_convert_type(other, T_HASH, "Hash", "to_hash");
    if (rb_obj_is_kind_of(converted, cPackedHash))
        converted = toPlainHash(converted);
    d->clearAll();
    d->materialized = true;
    return rb_call_super(1, &converted);
}

static VALUE phMarshalDump(VALUE self) {
    VALUE dp = rb_funcall(self, rb_intern("default_proc"), 0);
    if (!NIL_P(dp))
        rb_raise(rb_eTypeError, "can't dump hash with default proc");
    VALUE plain = toPlainHash(self);
    VALUE def = rb_funcall(self, rb_intern("default"), 0);
    VALUE cbi = rb_funcall(self, rb_intern("compare_by_identity?"), 0);
    VALUE out = rb_ary_new_from_args(3, plain, def, cbi);
    RB_GC_GUARD(plain);
    return out;
}

static VALUE phMarshalLoad(VALUE self, VALUE data) {
    VALUE plain = rb_ary_entry(data, 0);
    VALUE def = rb_ary_entry(data, 1);
    VALUE cbi = rb_ary_entry(data, 2);
    rb_ivar_set(self, idPackedIvar, Qnil);
    if (RTEST(cbi))
        rb_funcall(self, rb_intern("compare_by_identity"), 0);
    if (!NIL_P(def))
        rb_hash_set_ifnone(self, def);
    rb_hash_update_by(self, plain, nullptr);
    return self;
}

/* Fallback for every other Hash method (invert, shift, select, compact, etc.) */
static bool isMutatingHashMethod(ID mid) {
    const char *name = rb_id2name(mid);
    if (!name)
        return false;
    const size_t len = std::strlen(name);
    if (len > 0 && name[len - 1] == '!')
        return true;
    return !std::strcmp(name, "shift") || !std::strcmp(name, "delete_if") ||
           !std::strcmp(name, "keep_if") || !std::strcmp(name, "rehash") ||
           !std::strcmp(name, "compare_by_identity");
}

static VALUE phFallback(int argc, VALUE *argv, VALUE self) {
    PackedHashData *d = getData(self);
    if (!d || d->materialized)
        return rb_call_super_kw(argc, argv, rb_keyword_given_p());
    const ID mid = rb_frame_this_func();
    if (RB_OBJ_FROZEN(self)) {
        if (isMutatingHashMethod(mid))
            rb_check_frozen(self);
        VALUE tmp = toPlainHash(self);
        if (rb_block_given_p()) {
            VALUE blk = rb_block_proc();
            return rb_funcall_with_block_kw(tmp, mid, argc, argv, blk, rb_keyword_given_p());
        }
        return rb_funcallv_kw(tmp, mid, argc, argv, rb_keyword_given_p());
    }
    materializeInPlace(self);
    return rb_call_super_kw(argc, argv, rb_keyword_given_p());
}

/* ---------------- Lazy Hash RHS interop (installed only if a PackedHash is created) ---------------- */

static VALUE hashRhsEq(VALUE self, VALUE other) {
    if (rb_obj_is_kind_of(other, cPackedHash)) {
        PackedHashData *d = getData(other);
        if (d && !d->materialized)
            return phEqualImpl(other, self, false);
    }
    return rb_call_super(1, &other);
}
static VALUE hashRhsEql(VALUE self, VALUE other) {
    if (rb_obj_is_kind_of(other, cPackedHash)) {
        PackedHashData *d = getData(other);
        if (d && !d->materialized)
            return phEqualImpl(other, self, true);
    }
    return rb_call_super(1, &other);
}
static VALUE hashRhsArgConvert(int argc, VALUE *argv, VALUE self) {
    bool anyPacked = false;
    for (int i = 0; i < argc; ++i) {
        if (rb_obj_is_kind_of(argv[i], cPackedHash)) {
            PackedHashData *d = getData(argv[i]);
            if (d && !d->materialized) {
                anyPacked = true;
                break;
            }
        }
    }
    if (!anyPacked)
        return rb_call_super_kw(argc, argv, rb_keyword_given_p());
    std::vector<VALUE> args(argv, argv + argc);
    for (int i = 0; i < argc; ++i) {
        if (rb_obj_is_kind_of(args[i], cPackedHash)) {
            PackedHashData *d = getData(args[i]);
            if (d && !d->materialized)
                args[i] = toPlainHash(args[i]);
        }
    }
    return rb_call_super_kw(argc, args.data(), rb_keyword_given_p());
}

static void ensureHashRhsHooks() {
    if (hashRhsHooksInstalled)
        return;
    hashRhsHooksInstalled = true;
    VALUE mod = rb_module_new();
    rb_define_method(mod, "==", RUBY_METHOD_FUNC(hashRhsEq), 1);
    rb_define_method(mod, "eql?", RUBY_METHOD_FUNC(hashRhsEql), 1);
    static const char *const rhsMethods[] = {"update", "merge!", "merge", "replace", "<", "<=", ">", ">="};
    for (const char *m : rhsMethods)
        rb_define_method(mod, m, RUBY_METHOD_FUNC(hashRhsArgConvert), -1);
    rb_prepend_module(rb_cHash, mod);
}

static void initClass() {
    if (!NIL_P(cPackedHash))
        return;
    idPackedIvar = rb_intern("__hrpg_packed");
    rb_gc_register_address(&cPackedHash);
    cPackedHash = rb_define_class("HardRPGPackedHash", rb_cHash);

    /* Explicit fast/compressed methods */
    static const char *const handled[] = {
        "[]", "[]=", "store", "fetch", "key?", "has_key?", "include?", "member?",
        "size", "length", "empty?", "keys", "each_key", "each", "each_pair", "each_value",
        "values", "values_at", "assoc", "dig", "delete", "clear", "to_a", "to_h",
        "==", "eql?", "hash", "inspect", "to_s", "update", "merge!", "merge",
        "replace", "initialize_copy", "marshal_dump", "marshal_load",
        /* Methods that safely operate on the real underlying RHash without materializing */
        "default", "default=", "default_proc", "default_proc=", "compare_by_identity?",
        "to_hash", "initialize", "freeze", "dup", "clone"
    };

    /* Install auto-materialize fallback for EVERY other Hash instance method */
    VALUE falseArg = Qfalse;
    VALUE methods = rb_funcallv(rb_cHash, rb_intern("public_instance_methods"), 1, &falseArg);
    for (long i = 0; i < RARRAY_LEN(methods); ++i) {
        VALUE sym = rb_ary_entry(methods, i);
        const char *name = rb_id2name(SYM2ID(sym));
        bool skip = false;
        for (const char *h : handled) {
            if (!std::strcmp(h, name)) { skip = true; break; }
        }
        if (!skip)
            rb_define_method_id(cPackedHash, SYM2ID(sym), RUBY_METHOD_FUNC(phFallback), -1);
    }

    rb_define_method(cPackedHash, "[]", RUBY_METHOD_FUNC(phAref), 1);
    rb_define_method(cPackedHash, "[]=", RUBY_METHOD_FUNC(phAset), 2);
    rb_define_method(cPackedHash, "store", RUBY_METHOD_FUNC(phAset), 2);
    rb_define_method(cPackedHash, "fetch", RUBY_METHOD_FUNC(phFetch), -1);
    rb_define_method(cPackedHash, "key?", RUBY_METHOD_FUNC(phKeyP), 1);
    rb_define_method(cPackedHash, "has_key?", RUBY_METHOD_FUNC(phKeyP), 1);
    rb_define_method(cPackedHash, "include?", RUBY_METHOD_FUNC(phKeyP), 1);
    rb_define_method(cPackedHash, "member?", RUBY_METHOD_FUNC(phKeyP), 1);
    rb_define_method(cPackedHash, "size", RUBY_METHOD_FUNC(phSize), 0);
    rb_define_method(cPackedHash, "length", RUBY_METHOD_FUNC(phSize), 0);
    rb_define_method(cPackedHash, "empty?", RUBY_METHOD_FUNC(phEmptyP), 0);
    rb_define_method(cPackedHash, "keys", RUBY_METHOD_FUNC(phKeys), 0);
    rb_define_method(cPackedHash, "each_key", RUBY_METHOD_FUNC(phEachKey), 0);
    rb_define_method(cPackedHash, "each", RUBY_METHOD_FUNC(phEachPair), 0);
    rb_define_method(cPackedHash, "each_pair", RUBY_METHOD_FUNC(phEachPair), 0);
    rb_define_method(cPackedHash, "each_value", RUBY_METHOD_FUNC(phEachValue), 0);
    rb_define_method(cPackedHash, "values", RUBY_METHOD_FUNC(phValues), 0);
    rb_define_method(cPackedHash, "values_at", RUBY_METHOD_FUNC(phValuesAt), -1);
    rb_define_method(cPackedHash, "assoc", RUBY_METHOD_FUNC(phAssoc), 1);
    rb_define_method(cPackedHash, "dig", RUBY_METHOD_FUNC(phDig), -1);
    rb_define_method(cPackedHash, "delete", RUBY_METHOD_FUNC(phDelete), 1);
    rb_define_method(cPackedHash, "clear", RUBY_METHOD_FUNC(phClear), 0);
    rb_define_method(cPackedHash, "to_a", RUBY_METHOD_FUNC(phToA), 0);
    rb_define_method(cPackedHash, "to_h", RUBY_METHOD_FUNC(phToH), 0);
    rb_define_method(cPackedHash, "==", RUBY_METHOD_FUNC(phEqual), 1);
    rb_define_method(cPackedHash, "eql?", RUBY_METHOD_FUNC(phEqlP), 1);
    rb_define_method(cPackedHash, "hash", RUBY_METHOD_FUNC(phHashCode), 0);
    rb_define_method(cPackedHash, "inspect", RUBY_METHOD_FUNC(phInspect), 0);
    rb_define_method(cPackedHash, "to_s", RUBY_METHOD_FUNC(phInspect), 0);
    rb_define_method(cPackedHash, "update", RUBY_METHOD_FUNC(phUpdate), -1);
    rb_define_method(cPackedHash, "merge!", RUBY_METHOD_FUNC(phUpdate), -1);
    rb_define_method(cPackedHash, "merge", RUBY_METHOD_FUNC(phMerge), -1);
    rb_define_method(cPackedHash, "replace", RUBY_METHOD_FUNC(phReplace), 1);
    rb_define_method(cPackedHash, "initialize_copy", RUBY_METHOD_FUNC(phInitializeCopy), 1);
    rb_define_method(cPackedHash, "marshal_dump", RUBY_METHOD_FUNC(phMarshalDump), 0);
    rb_define_method(cPackedHash, "marshal_load", RUBY_METHOD_FUNC(phMarshalLoad), 1);
}

/* ---------------- Conservative Script Scanner & Packer ---------------- */

struct EntrySpan {
    size_t keyFrom, keyTo;
    size_t valFrom, valTo;
    bool labelKey; /* true if Ruby 1.9 `ident: val` syntax (needs leading `:` in key source) */
};

struct HashScanner {
    const char *s;
    size_t n;
    size_t at = 0;
    int line = 1;

    static bool wordAt(const char *s, size_t n, size_t at, const char *w) {
        const size_t k = std::strlen(w);
        return n - at >= k && !std::memcmp(s + at, w, k) && (at + k == n || !isIdentChar(s[at + k]));
    }
    bool word(const char *w) const { return wordAt(s, n, at, w); }
    void spaces() {
        while (at < n && (s[at] == ' ' || s[at] == '\t' || s[at] == '\r'))
            ++at;
    }
    bool blank(bool lines) {
        while (at < n) {
            const char c = s[at];
            if (c == ' ' || c == '\t' || c == '\r') {
                ++at;
            } else if (c == '\n' && lines) {
                ++at;
                ++line;
            } else if (c == '#') {
                const size_t from = at;
                while (at < n && s[at] != '\n')
                    ++at;
                if (line < 4 && std::string(s + from, at - from).find("frozen_string_literal") != std::string::npos)
                    return false;
            } else if (c == '=' && (at == 0 || s[at - 1] == '\n') && n - at > 6 && !std::memcmp(s + at, "=begin", 6) &&
                       std::isspace((unsigned char)s[at + 6])) {
                for (;;) {
                    while (at < n && s[at] != '\n')
                        ++at;
                    if (at >= n)
                        return false;
                    ++at;
                    ++line;
                    if (n - at >= 4 && !std::memcmp(s + at, "=end", 4) &&
                        (at + 4 == n || std::isspace((unsigned char)s[at + 4]))) {
                        while (at < n && s[at] != '\n')
                            ++at;
                        break;
                    }
                }
            } else {
                break;
            }
        }
        return true;
    }
    bool endOfStatement() {
        if (!blank(false))
            return false;
        if (at < n && s[at] == ';') {
            ++at;
            return true;
        }
        return at >= n || s[at] == '\n';
    }
    bool constantPath() {
        for (;;) {
            if (at >= n || !std::isupper((unsigned char)s[at]))
                return false;
            while (at < n && isIdentChar(s[at]))
                ++at;
            if (n - at < 2 || s[at] != ':' || s[at + 1] != ':')
                return true;
            at += 2;
        }
    }
    bool skipQuoted(char q) {
        for (++at; at < n; ++at) {
            const char c = s[at];
            if (c == '\\') {
                ++at;
                if (at < n && s[at] == '\n')
                    ++line;
            } else if (c == q) {
                ++at;
                return true;
            } else if (c == '\n') {
                ++line;
            } else if (q == '"' && c == '#' && at + 1 < n && (s[at + 1] == '{' || s[at + 1] == '$' || s[at + 1] == '@')) {
                return false;
            }
        }
        return false;
    }
    static bool isForbiddenCodeWord(const char *w, size_t len) {
        static const char *const code[] = {"do", "if", "unless", "while", "until", "case", "begin", "def",
                                           "class", "module", "end", "lambda", "proc", "for", "__END__",
                                           "__LINE__", "return", "BEGIN", "END"};
        for (const char *k : code)
            if (std::strlen(k) == len && !std::memcmp(w, k, len))
                return true;
        return false;
    }
    /* Scans the body of a `{ ... }` hash literal (positioned right after `{`) into top-level entries. */
    bool scanHashLiteral(std::vector<EntrySpan> &entries, size_t *outEndBrace) {
        entries.clear();
        for (;;) {
            if (!blank(true) || at >= n)
                return false;
            if (s[at] == '}') {
                *outEndBrace = at++;
                return true;
            }
            const size_t keyFrom = at;
            size_t keyTo = at;
            bool labelKey = false;
            bool foundSep = false;
            int depth = 0;

            /* Scan key up to `=>` or Ruby 1.9 `ident:` at depth 0 */
            for (;;) {
                if (!blank(true) || at >= n)
                    return false;
                const char c = s[at];
                if (depth == 0 && c == '=' && at + 1 < n && s[at + 1] == '>') {
                    keyTo = at;
                    at += 2;
                    foundSep = true;
                    break;
                }
                if (depth == 0 && at == keyFrom && (std::isalpha((unsigned char)c) || c == '_' || (c & 0x80))) {
                    size_t j = at + 1;
                    while (j < n && isIdentChar(s[j]))
                        ++j;
                    if (j < n && s[j] == ':' && (j + 1 >= n || s[j + 1] != ':')) {
                        if (isForbiddenCodeWord(s + at, j - at))
                            return false;
                        keyTo = j;
                        at = j + 1;
                        labelKey = true;
                        foundSep = true;
                        break;
                    }
                }
                if (depth == 0 && (c == ',' || c == '}'))
                    return false; /* malformed entry */
                if (c == '{' || c == '[' || c == '(') { ++depth; ++at; }
                else if (c == '}' || c == ']' || c == ')') { if (--depth < 0) return false; ++at; }
                else if (c == '"' || c == '\'') { if (!skipQuoted(c)) return false; }
                else if (std::isdigit((unsigned char)c) || isIdentChar(c)) {
                    const size_t w = at;
                    while (at < n && isIdentChar(s[at])) ++at;
                    if (isForbiddenCodeWord(s + w, at - w)) return false;
                } else if (c == ':' || c == '.' || c == '-' || c == '+' || c == '*' || c == ',' || c == '=' || c == '>') {
                    ++at;
                } else {
                    return false;
                }
            }
            if (!foundSep)
                return false;

            if (!blank(true) || at >= n)
                return false;
            const size_t valFrom = at;
            size_t valTo = at;
            depth = 0;
            for (;;) {
                if (!blank(true) || at >= n)
                    return false;
                const char c = s[at];
                if (depth == 0 && (c == ',' || c == '}')) {
                    valTo = at;
                    if (c == ',')
                        ++at;
                    break;
                }
                if (c == '{' || c == '[' || c == '(') { ++depth; ++at; }
                else if (c == '}' || c == ']' || c == ')') { if (--depth < 0) return false; ++at; }
                else if (c == '"' || c == '\'') { if (!skipQuoted(c)) return false; }
                else if (std::isdigit((unsigned char)c) || isIdentChar(c)) {
                    const size_t w = at;
                    while (at < n && isIdentChar(s[at])) ++at;
                    if (isForbiddenCodeWord(s + w, at - w)) return false;
                } else if (c == ':' || c == '.' || c == '-' || c == '+' || c == '*' || c == ',' || c == '=' || c == '>') {
                    ++at;
                } else {
                    return false;
                }
            }
            /* Trim trailing whitespace from keyTo and valTo */
            while (keyTo > keyFrom && (s[keyTo - 1] == ' ' || s[keyTo - 1] == '\t' || s[keyTo - 1] == '\r' || s[keyTo - 1] == '\n'))
                --keyTo;
            while (valTo > valFrom && (s[valTo - 1] == ' ' || s[valTo - 1] == '\t' || s[valTo - 1] == '\r' || s[valTo - 1] == '\n'))
                --valTo;
            if (keyTo <= keyFrom || valTo <= valFrom)
                return false;
            entries.push_back(EntrySpan{keyFrom, keyTo, valFrom, valTo, labelKey});
        }
    }
};

/* Packs a vector of EntrySpans (all pure literal keys) into a HardRPGPackedHash.
 * Returns Qundef if any key is non-literal (opaque) or compression fails. */
static VALUE buildPackedHash(const char *s, const std::vector<EntrySpan> &rawEntries,
                             const std::shared_ptr<PackedStore> &store, VALUE evalScope,
                             size_t targetBlockBytes) {
    struct ParsedEntry {
        KeyKind kind;
        uint64_t hash;
        std::string keySrc;
        size_t valFrom;
        size_t valTo;
    };
    std::vector<ParsedEntry> entries;
    entries.reserve(rawEntries.size());
    /* Deduplicate identical literal keys (keep first position, last value — exact Ruby semantics!) */
    std::unordered_map<uint64_t, std::vector<size_t>> seen;
    seen.reserve(rawEntries.size());

    for (const EntrySpan &es : rawEntries) {
        std::string kSrc;
        if (es.labelKey) {
            kSrc.reserve(es.keyTo - es.keyFrom + 1);
            kSrc.push_back(':');
            kSrc.append(s + es.keyFrom, es.keyTo - es.keyFrom);
        } else {
            kSrc.assign(s + es.keyFrom, es.keyTo - es.keyFrom);
        }
        KeyKind kind = K_OPAQUE;
        uint64_t kh = 0;
        if (!parseLiteralKey(kSrc.data(), kSrc.size(), kind, kh))
            return Qundef; /* non-literal key: let caller evaluate normally */

        bool dup = false;
        auto it = seen.find(kh);
        if (it != seen.end()) {
            /* Check exact literal equivalence for duplicate key detection */
            VALUE kVal = evalSourceExpr(kSrc.data(), kSrc.size(), evalScope, true);
            for (size_t prevIdx : it->second) {
                if (entries[prevIdx].kind == kind &&
                    matchLiteralKeySource(kVal, kind, entries[prevIdx].keySrc.data(), entries[prevIdx].keySrc.size())) {
                    entries[prevIdx].valFrom = es.valFrom;
                    entries[prevIdx].valTo = es.valTo;
                    dup = true;
                    break;
                }
            }
            RB_GC_GUARD(kVal);
        }
        if (!dup) {
            const size_t newIdx = entries.size();
            entries.push_back(ParsedEntry{kind, kh, std::move(kSrc), es.valFrom, es.valTo});
            seen[kh].push_back(newIdx);
        }
    }

    initClass();
    ensureHashRhsHooks();

    PackedHashData *d = new PackedHashData;
    d->store = store;
    d->evalScope = evalScope;
    d->baseCount = uint32_t(entries.size());

    /* Group entries into compressed blocks (~targetBlockBytes raw each, or 1 block if targetBlockBytes == 0) */
    size_t pos = 0;
    while (pos < entries.size()) {
        size_t end = pos;
        size_t payloadBytes = 0;
        while (end < entries.size()) {
            const size_t eBytes = entries[end].keySrc.size() + (entries[end].valTo - entries[end].valFrom);
            if (targetBlockBytes > 0 && end > pos && payloadBytes + eBytes > targetBlockBytes)
                break;
            payloadBytes += eBytes;
            ++end;
        }
        const uint32_t count = uint32_t(end - pos);
        const size_t headerBytes = 8 + size_t(count) * sizeof(BlockEntryHeader) + size_t(count);
        std::vector<uint8_t> raw(headerBytes + payloadBytes);
        const uint32_t totalEnd = uint32_t(headerBytes + payloadBytes);
        std::memcpy(raw.data(), &count, 4);
        std::memcpy(raw.data() + 4, &totalEnd, 4);
        BlockEntryHeader *hdrs = reinterpret_cast<BlockEntryHeader *>(raw.data() + 8);
        uint8_t *kinds = raw.data() + 8 + size_t(count) * sizeof(BlockEntryHeader);
        size_t dataOff = headerBytes;

        BlockMeta bm;
        bm.startEntry = uint32_t(pos);
        bm.entryCount = count;
        bm.bloomMask = chooseBloomMask(count);
        bm.bloom.assign((size_t(bm.bloomMask) + 1) >> 3, 0);

        for (uint32_t j = 0; j < count; ++j) {
            const ParsedEntry &pe = entries[pos + j];
            const uint32_t kLen = uint32_t(pe.keySrc.size());
            const uint32_t vLen = uint32_t(pe.valTo - pe.valFrom);
            hdrs[j].keyHash32 = uint32_t(pe.hash);
            hdrs[j].keyOff = uint32_t(dataOff);
            std::memcpy(raw.data() + dataOff, pe.keySrc.data(), kLen);
            dataOff += kLen;
            hdrs[j].valOff = uint32_t(dataOff);
            std::memcpy(raw.data() + dataOff, s + pe.valFrom, vLen);
            dataOff += vLen;
            kinds[j] = pe.kind;
            bloomAdd(bm.bloom, bm.bloomMask, pe.hash);
        }

        if (!store->addBlock(raw.data(), raw.size(), &bm.blockId)) {
            delete d;
            return Qundef;
        }
        d->blocks.push_back(std::move(bm));
        pos = end;
    }

    VALUE obj = rb_obj_alloc(cPackedHash);
    VALUE box = TypedData_Wrap_Struct(rb_cObject, &packedDataType, d);
    rb_ivar_set(obj, idPackedIvar, box);
    RB_GC_GUARD(box);
    RB_GC_GUARD(obj);
    return obj;
}

struct Stats {
    size_t packedHashes = 0;
    size_t packedEntries = 0;
    size_t rawBytes = 0;
    size_t compBytes = 0;
};

struct ScriptTask {
    enum Kind { PACK_CONST, RAW_STMT, RAW_TAIL } kind;
    std::vector<std::string> opened;
    std::string constName;
    size_t bodyFrom = 0, bodyTo = 0; /* inside `{ ... }` for PACK_CONST, or slice for RAW_STMT / RAW_TAIL */
    int line = 1;
};

static bool scanScript(const char *s, size_t n, std::vector<ScriptTask> &tasks, size_t minConstBytes) {
    tasks.clear();
    HashScanner sc{s, n, 0, 1};
    if (n >= 3 && !std::memcmp(s, "\xEF\xBB\xBF", 3))
        sc.at = 3;
    std::vector<std::string> opened;
    size_t packedConsts = 0;

    for (;;) {
        if (!sc.blank(true))
            return false;
        if (sc.at >= n)
            return opened.empty() && packedConsts > 0;
        if (sc.word("module") || sc.word("class")) {
            const bool isMod = s[sc.at] == 'm';
            const size_t from = sc.at;
            sc.at += isMod ? 6 : 5;
            sc.spaces();
            if (!sc.constantPath())
                return false;
            sc.spaces();
            if (!isMod && sc.at < n && s[sc.at] == '<' && sc.at + 1 < n && s[sc.at + 1] != '<') {
                ++sc.at;
                sc.spaces();
                if (!sc.constantPath())
                    return false;
            }
            opened.push_back(std::string(s + from, sc.at - from));
            if (!sc.endOfStatement())
                return false;
        } else if (sc.word("end")) {
            if (opened.empty())
                return false;
            opened.pop_back();
            sc.at += 3;
            if (!sc.endOfStatement())
                return false;
        } else if (std::isupper((unsigned char)s[sc.at])) {
            const size_t savedAt = sc.at;
            const int savedLine = sc.line;
            const size_t nameAt = sc.at;
            while (sc.at < n && isIdentChar(s[sc.at]))
                ++sc.at;
            const std::string name(s + nameAt, sc.at - nameAt);
            sc.spaces();
            if (sc.at + 1 < n && s[sc.at] == '=' && s[sc.at + 1] != '=' && s[sc.at + 1] != '~' && s[sc.at + 1] != '>') {
                ++sc.at;
                if (sc.blank(true) && sc.at < n && s[sc.at] == '{') {
                    const size_t bodyFrom = ++sc.at;
                    std::vector<EntrySpan> dummy;
                    size_t endBrace = 0;
                    if (!sc.scanHashLiteral(dummy, &endBrace))
                        return false;
                    if (!sc.endOfStatement())
                        return false;
                    const size_t mAt = sc.at;
                    const int mLine = sc.line;
                    if (!sc.blank(true))
                        return false;
                    const bool chained = sc.at < n && s[sc.at] == '.';
                    sc.at = mAt;
                    sc.line = mLine;
                    if (chained)
                        return false;
                    ScriptTask t;
                    t.kind = ScriptTask::PACK_CONST;
                    t.opened = opened;
                    t.constName = name;
                    t.bodyFrom = bodyFrom;
                    t.bodyTo = endBrace;
                    t.line = savedLine;
                    tasks.push_back(std::move(t));
                    if (endBrace - bodyFrom >= minConstBytes)
                        ++packedConsts;
                    continue;
                }
                /* Simple non-hash constant assignment (`FOO = 123`) before a packed constant */
                int depth = 0;
                bool okStmt = true;
                while (sc.at < n) {
                    const char c = s[sc.at];
                    if (depth == 0 && (c == '\n' || c == ';'))
                        break;
                    if (c == '#') {
                        while (sc.at < n && s[sc.at] != '\n') ++sc.at;
                        break;
                    }
                    if (c == '{' || c == '[' || c == '(') { ++depth; ++sc.at; }
                    else if (c == '}' || c == ']' || c == ')') { if (--depth < 0) { okStmt = false; break; } ++sc.at; }
                    else if (c == '"' || c == '\'') { if (!sc.skipQuoted(c)) { okStmt = false; break; } }
                    else if (c == '\n') { ++sc.line; ++sc.at; }
                    else { ++sc.at; }
                }
                if (okStmt && depth == 0 && sc.at - savedAt <= 65536) {
                    ScriptTask t;
                    t.kind = ScriptTask::RAW_STMT;
                    t.opened = opened;
                    t.bodyFrom = savedAt;
                    t.bodyTo = sc.at;
                    t.line = savedLine;
                    tasks.push_back(std::move(t));
                    if (sc.at < n && s[sc.at] == ';') ++sc.at;
                    continue;
                }
            }
            /* Not a hash literal constant: treat remainder as tail code */
            sc.at = savedAt;
            sc.line = savedLine;
            if (packedConsts == 0 || n - sc.at > 256 * 1024)
                return false;
            ScriptTask t;
            t.kind = ScriptTask::RAW_TAIL;
            t.opened = opened;
            t.bodyFrom = sc.at;
            t.bodyTo = n;
            t.line = sc.line;
            tasks.push_back(std::move(t));
            return true;
        } else {
            if (packedConsts == 0 || n - sc.at > 256 * 1024)
                return false;
            ScriptTask t;
            t.kind = ScriptTask::RAW_TAIL;
            t.opened = opened;
            t.bodyFrom = sc.at;
            t.bodyTo = n;
            t.line = sc.line;
            tasks.push_back(std::move(t));
            return true;
        }
    }
}

static VALUE resolveScope(const std::vector<std::string> &opened) {
    if (opened.empty())
        return rb_cObject;
    std::string code;
    for (const std::string &o : opened)
        code += o + "; ";
    code += "self";
    for (size_t i = 0; i < opened.size(); ++i)
        code += "\nend";
    return rb_eval_string(code.c_str());
}

struct EvalArgs {
    const char *s;
    size_t n;
    VALUE fname;
    const std::vector<ScriptTask> *tasks;
    size_t minConstBytes;
    Stats *stats;
};

static VALUE executeTasksProtected(VALUE arg) {
    EvalArgs *ea = reinterpret_cast<EvalArgs *>(arg);
    for (const ScriptTask &t : *ea->tasks) {
        if (t.kind == ScriptTask::RAW_STMT || t.kind == ScriptTask::RAW_TAIL) {
            std::string code;
            for (const std::string &o : t.opened)
                code += o + "; ";
            VALUE str = rb_utf8_str_new(code.data(), long(code.size()));
            rb_str_cat(str, ea->s + t.bodyFrom, long(t.bodyTo - t.bodyFrom));
            if (t.kind == ScriptTask::RAW_STMT) {
                for (size_t i = 0; i < t.opened.size(); ++i)
                    rb_str_cat(str, "\nend", 4);
            }
            VALUE argv[4] = {str, ea->fname, Qnil, INT2NUM(t.line)};
            VALUE iseq = rb_funcall2(rb_path2class("RubyVM::InstructionSequence"), rb_intern("compile"), 4, argv);
            rb_str_resize(str, 0);
            rb_funcall(iseq, rb_intern("eval"), 0);
            RB_GC_GUARD(iseq);
            continue;
        }

        VALUE scope = resolveScope(t.opened);
        const size_t bodyLen = t.bodyTo - t.bodyFrom;

        /* Small constant hash inside the same file: evaluate normally */
        if (bodyLen < ea->minConstBytes) {
            VALUE val = evalSourceExpr(ea->s + t.bodyFrom - 1, bodyLen + 2, scope, false);
            rb_const_set(scope, rb_intern(t.constName.c_str()), val);
            RB_GC_GUARD(val);
            continue;
        }

        /* Scan top-level entries of this huge constant hash */
        HashScanner sc{ea->s, ea->n, t.bodyFrom, t.line};
        std::vector<EntrySpan> topEntries;
        size_t endBrace = 0;
        if (!sc.scanHashLiteral(topEntries, &endBrace))
            return Qfalse;

        /* Decide 2-level vs 1-level: check how many bytes live inside nested { ... } hash literals >= 4 KB */
        size_t nestedHashBytes = 0;
        for (const EntrySpan &es : topEntries) {
            const size_t vlen = es.valTo - es.valFrom;
            if (vlen >= MinNestedHashBytes && ea->s[es.valFrom] == '{' && ea->s[es.valTo - 1] == '}')
                nestedHashBytes += vlen;
        }

        auto store = std::make_shared<PackedStore>();
        if (nestedHashBytes * 2 >= bodyLen) {
            /* 2-level mode: ordinary outer Ruby Hash, each >= 4 KB inner hash literal is a PackedHash */
            VALUE outer = rb_hash_new();
            for (const EntrySpan &es : topEntries) {
                std::string kSrc;
                if (es.labelKey) {
                    kSrc.push_back(':');
                    kSrc.append(ea->s + es.keyFrom, es.keyTo - es.keyFrom);
                } else {
                    kSrc.assign(ea->s + es.keyFrom, es.keyTo - es.keyFrom);
                }
                VALUE k = evalSourceExpr(kSrc.data(), kSrc.size(), scope, true);
                VALUE v = Qundef;
                const size_t vlen = es.valTo - es.valFrom;
                if (vlen >= MinNestedHashBytes && ea->s[es.valFrom] == '{' && ea->s[es.valTo - 1] == '}') {
                    HashScanner innerSc{ea->s, ea->n, es.valFrom + 1, t.line};
                    std::vector<EntrySpan> innerEntries;
                    size_t innerEnd = 0;
                    if (innerSc.scanHashLiteral(innerEntries, &innerEnd) && innerEnd == es.valTo - 1) {
                        /* Single block for normal inner hashes (<= 256 KB), multi-block if huge */
                        const size_t blkTarget = vlen > 256 * 1024 ? TargetBlockRawBytes : 0;
                        v = buildPackedHash(ea->s, innerEntries, store, scope, blkTarget);
                        if (v != Qundef) {
                            ++ea->stats->packedHashes;
                            ea->stats->packedEntries += innerEntries.size();
                        }
                    }
                }
                if (v == Qundef)
                    v = evalSourceExpr(ea->s + es.valFrom, vlen, scope, false);
                rb_hash_aset(outer, k, v);
                RB_GC_GUARD(k);
                RB_GC_GUARD(v);
            }
            rb_const_set(scope, rb_intern(t.constName.c_str()), outer);
            RB_GC_GUARD(outer);
        } else {
            /* 1-level mode: the constant itself is a multi-block PackedHash (~32 KB blocks) */
            VALUE ph = buildPackedHash(ea->s, topEntries, store, scope, TargetBlockRawBytes);
            if (ph == Qundef)
                return Qfalse;
            ++ea->stats->packedHashes;
            ea->stats->packedEntries += topEntries.size();
            rb_const_set(scope, rb_intern(t.constName.c_str()), ph);
            RB_GC_GUARD(ph);
        }
        store->finishPacking();
        ea->stats->rawBytes += store->totalRawBytes;
        ea->stats->compBytes += store->totalCompBytes;
    }
    return Qtrue;
}

/* Attempts to evaluate a large literal-hash script into compressed PackedHashes.
 * Returns true if handled (or raised in `state`), false to fall back to ScriptSplit / normal eval. */
static bool evalScript(const char *s, size_t n, VALUE fname, int &state,
                       size_t minConstBytes = MinConstantBytes, Stats *outStats = nullptr) {
    std::vector<ScriptTask> tasks;
    if (!scanScript(s, n, tasks, minConstBytes))
        return false;
    Stats localStats;
    EvalArgs ea{s, n, fname, &tasks, minConstBytes, outStats ? outStats : &localStats};
    VALUE res = rb_protect(executeTasksProtected, reinterpret_cast<VALUE>(&ea), &state);
    if (state)
        return true;
    return res == Qtrue;
}

static void resetCache() {
    gDecompCache.clear();
    if (gPhInflateReady) {
        inflateEnd(&gPhInflate);
        gPhInflateReady = false;
    }
}

} /* namespace PackedHash */
