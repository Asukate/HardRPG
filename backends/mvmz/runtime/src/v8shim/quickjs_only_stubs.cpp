// V8 build: stand-ins for the QuickJS-only speed and memory work.
//
// lazy_json keeps large RPG Maker MV/MZ JSON subtrees and dictionaries out of
// the V8 heap until first use:
//   - File-backed XHR JSON (>= 64 KB): event command arrays under any key
//     (>= 256 B), Animations "frames" (>= 512 B), Tilesets "flags" (>= 4 KB),
//     and large top-level JSON dictionary objects (>= 128 KB, >= 16 keys) via
//     a transparent per-key Proxy.
//   - Direct JSON.parse(str) (>= 64 KB, e.g. encrypted .KEL/.PLUTO data):
//     same slice/dictionary deferral backed by zlib-compressed C memory outside
//     the V8 heap (hard 8 MB compressed budget).
//
// Off-switches:
//   ux0:/data/runtime_eager_json.flag       (PC: FH_EAGER_JSON)      - disable all lazy JSON
//   ux0:/data/runtime_basic_lazy_json.flag  (PC: FH_BASIC_LAZY_JSON) - narrow XHR "list"-only mode
//   ux0:/data/runtime_map_lists_on_card.flag (PC: FH_MAP_LISTS_ON_CARD) - don't keep map slices in RAM
#include "lazy_json.h"
#include "event_list_cache.h"
#include "event_command_json.h"
#include "host_iface.h"

#if defined(VITA) || defined(__vita__)
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include "../vita_mem.h"
#endif
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <zlib.h>
#include "mv_natives.h"

namespace lazy_json {
namespace {
LogFn g_log = nullptr;
bool g_enabled = true;
Stats g_stats;

constexpr size_t kBasicMinText = 256 * 1024;
constexpr size_t kBasicMinList = 1024;
constexpr size_t kMinText = 64 * 1024;
constexpr size_t kMinList = 256;
constexpr size_t kMinFrames = 512;
constexpr size_t kMinFlags = 4096;
constexpr size_t kMinDictText = 128 * 1024;
constexpr size_t kMinDictKeys = 64;
constexpr size_t kMapLists = 3u << 20;
constexpr size_t kMemStoreBudget = 8u << 20;

EventListCache troops, common;
MapLists maps;                        // the game's thread

bool keepMapLists() {
#if defined(VITA) || defined(__vita__)
    static const bool on = !host::fileExists("ux0:/data/runtime_map_lists_on_card.flag");
#else
    static const bool on = std::getenv("FH_MAP_LISTS_ON_CARD") == nullptr;
#endif
    return on;
}

bool basicLazyJson() {
#if defined(VITA) || defined(__vita__)
    static const bool basic = host::fileExists("ux0:/data/runtime_basic_lazy_json.flag");
#else
    static const bool basic = std::getenv("FH_BASIC_LAZY_JSON") != nullptr;
#endif
    return basic;
}

bool isMap(const char *file) {        // Map001.json
    if (std::strncmp(file, "Map", 3) != 0) return false;
    const char *c = file + 3;
    while (*c >= '0' && *c <= '9') ++c;
    return c != file + 3 && std::strcmp(c, ".json") == 0;
}

inline size_t skipWs(const char *s, size_t i, size_t n) {
    while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
    return i;
}
using command_json::skipString;
using command_json::skipValue;

// ---- JSON string unescaper (for top-level dictionary keys) ------------------
static int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static void appendUtf8(std::string &out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back((char)cp);
    } else if (cp < 0x800) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        out.push_back((char)(0xF0 | (cp >> 18)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    }
}
static bool decodeJsonString(const char *s, size_t start, size_t end, std::string &out) {
    if (end < start + 2 || s[start] != '"' || s[end - 1] != '"') return false;
    const char *p = s + start + 1;
    const size_t len = end - start - 2;
    for (size_t i = 0; i < len; ++i) {
        if ((uint8_t)p[i] < 0x20u) return false;
    }
    if (std::memchr(p, '\\', len) == nullptr) {
        out.assign(p, len);
        return true;
    }
    out.clear();
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        const char c = p[i];
        if (c != '\\') { out.push_back(c); continue; }
        if (++i >= len) return false;
        switch (p[i]) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                if (i + 4 >= len) return false;
                uint32_t u = 0;
                for (int k = 1; k <= 4; ++k) {
                    int h = hexVal(p[i + k]);
                    if (h < 0) return false;
                    u = (u << 4) | (uint32_t)h;
                }
                i += 4;
                if (u >= 0xD800 && u <= 0xDBFF) {
                    if (i + 6 >= len || p[i + 1] != '\\' || p[i + 2] != 'u') return false;
                    uint32_t u2 = 0;
                    for (int k = 3; k <= 6; ++k) {
                        int h = hexVal(p[i + k]);
                        if (h < 0) return false;
                        u2 = (u2 << 4) | (uint32_t)h;
                    }
                    if (u2 < 0xDC00 || u2 > 0xDFFF) return false;
                    u = 0x10000 + (((u - 0xD800) << 10) | (u2 - 0xDC00));
                    i += 6;
                } else if (u >= 0xDC00 && u <= 0xDFFF) {
                    // Unpaired low surrogate: fall back to native V8 JSON.parse.
                    return false;
                }
                appendUtf8(out, u);
                break;
            }
            default: return false;
        }
    }
    return true;
}

// Strict RFC-8259 JSON value validator (bounded depth, zero allocations) so
// malformed JSON always falls back to native JSON.parse and throws SyntaxError.
static bool validateJsonString(const char *s, size_t &i, size_t n) {
    if (i >= n || s[i] != '"') return false;
    ++i;
    while (i < n) {
        const uint8_t c = (uint8_t)s[i++];
        if (c == '"') return true;
        if (c < 0x20u) return false;
        if (c == '\\') {
            if (i >= n) return false;
            const char e = s[i++];
            switch (e) {
                case '"': case '\\': case '/': case 'b':
                case 'f': case 'n': case 'r': case 't':
                    break;
                case 'u':
                    if (i + 4 > n) return false;
                    for (int k = 0; k < 4; ++k) {
                        if (hexVal(s[i + k]) < 0) return false;
                    }
                    i += 4;
                    break;
                default:
                    return false;
            }
        }
    }
    return false;
}

static bool validateJsonValue(const char *s, size_t &i, size_t n, int depth) {
    if (depth > 128) return false;
    i = skipWs(s, i, n);
    if (i >= n) return false;
    const char c = s[i];
    if (c == '"') return validateJsonString(s, i, n);
    if (c == '{') {
        ++i;
        i = skipWs(s, i, n);
        if (i < n && s[i] == '}') { ++i; return true; }
        for (;;) {
            if (!validateJsonString(s, i, n)) return false;
            i = skipWs(s, i, n);
            if (i >= n || s[i] != ':') return false;
            ++i;
            if (!validateJsonValue(s, i, n, depth + 1)) return false;
            i = skipWs(s, i, n);
            if (i >= n) return false;
            if (s[i] == '}') { ++i; return true; }
            if (s[i] != ',') return false;
            ++i;
            i = skipWs(s, i, n);
        }
    }
    if (c == '[') {
        ++i;
        i = skipWs(s, i, n);
        if (i < n && s[i] == ']') { ++i; return true; }
        for (;;) {
            if (!validateJsonValue(s, i, n, depth + 1)) return false;
            i = skipWs(s, i, n);
            if (i >= n) return false;
            if (s[i] == ']') { ++i; return true; }
            if (s[i] != ',') return false;
            ++i;
        }
    }
    if (c == 't') {
        if (i + 4 <= n && std::memcmp(s + i, "true", 4) == 0) { i += 4; return true; }
        return false;
    }
    if (c == 'f') {
        if (i + 5 <= n && std::memcmp(s + i, "false", 5) == 0) { i += 5; return true; }
        return false;
    }
    if (c == 'n') {
        if (i + 4 <= n && std::memcmp(s + i, "null", 4) == 0) { i += 4; return true; }
        return false;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        if (s[i] == '-') ++i;
        if (i >= n) return false;
        if (s[i] == '0') {
            ++i;
        } else if (s[i] >= '1' && s[i] <= '9') {
            while (i < n && s[i] >= '0' && s[i] <= '9') ++i;
        } else {
            return false;
        }
        if (i < n && s[i] == '.') {
            ++i;
            if (i >= n || s[i] < '0' || s[i] > '9') return false;
            while (i < n && s[i] >= '0' && s[i] <= '9') ++i;
        }
        if (i < n && (s[i] == 'e' || s[i] == 'E')) {
            ++i;
            if (i < n && (s[i] == '+' || s[i] == '-')) ++i;
            if (i >= n || s[i] < '0' || s[i] > '9') return false;
            while (i < n && s[i] >= '0' && s[i] <= '9') ++i;
        }
        return true;
    }
    return false;
}

// ---- Compressed C-memory stores (outside V8 heap) ---------------------------
struct ZSlice {
    uint32_t rawLen = 0;
    bool compressed = false;
    std::vector<uint8_t> bytes;
};

struct MemSliceStore {
    std::vector<ZSlice> slices;
    size_t memBytes = 0;
};

struct DictEntry {
    uint32_t keyOff = 0, keyLen = 0;
    uint32_t valOff = 0, valLen = 0;   // file byte range when file-backed, else slice index in memSlices
};

struct DictStore {
    std::string path;          // non-empty if file-backed
    size_t fileSize = 0;
    size_t bom = 0;
    std::string keyBlob;
    std::vector<DictEntry> entries;
    std::vector<ZSlice> memSlices;   // used only when path is empty (in-memory JSON.parse dict)
    size_t memBytes = 0;
    uint32_t refs = 0;
    bool sentinelIssued = false;
    bool indexBuilt = false;
    std::unordered_map<std::string, uint32_t> byKey;

    void ensureIndex() {
        if (indexBuilt) return;
        indexBuilt = true;
        byKey.reserve(entries.size());
        for (uint32_t i = 0; i < (uint32_t)entries.size(); ++i) {
            const DictEntry &e = entries[i];
            byKey.emplace(std::string(keyBlob.data() + e.keyOff, e.keyLen), i);
        }
    }
};

std::vector<std::unique_ptr<MemSliceStore>> g_memStores;
std::vector<std::unique_ptr<DictStore>> g_dictStores;
size_t g_memStoreTotal = 0;
uint32_t g_dictNonce = 0x5A3Cu;

static bool compressZSlice(const char *src, size_t len, ZSlice &out, size_t budgetLeft) {
    out.rawLen = (uint32_t)len;
    if (len < 96) {
        if (len > budgetLeft) return false;
        out.compressed = false;
        out.bytes.assign(reinterpret_cast<const uint8_t *>(src),
                         reinterpret_cast<const uint8_t *>(src) + len);
        return true;
    }
    uLongf bound = compressBound((uLong)len);
    std::vector<uint8_t> tmp(bound);
    if (compress2(tmp.data(), &bound, reinterpret_cast<const Bytef *>(src),
                  (uLong)len, Z_BEST_SPEED) != Z_OK)
        return false;
    if (bound >= len) {
        if (len > budgetLeft) return false;
        out.compressed = false;
        out.bytes.assign(reinterpret_cast<const uint8_t *>(src),
                         reinterpret_cast<const uint8_t *>(src) + len);
        return true;
    }
    if (bound > budgetLeft) return false;
    out.compressed = true;
    out.bytes.assign(tmp.begin(), tmp.begin() + bound);
    return true;
}

static bool inflateZSlice(const ZSlice &z, std::string &out) {
    if (!z.compressed) {
        out.assign(reinterpret_cast<const char *>(z.bytes.data()), z.bytes.size());
        return true;
    }
    out.resize(z.rawLen);
    uLongf got = z.rawLen;
    return uncompress(reinterpret_cast<Bytef *>(&out[0]), &got,
                      z.bytes.data(), (uLong)z.bytes.size()) == Z_OK && got == z.rawLen;
}

// ---- Shared positioned file/cache reader ------------------------------------
static bool readFileRange(const char *path, size_t off, size_t len, std::string &buf) {
    if (troops.read(path, off, len, buf) ||
        common.read(path, off, len, buf) ||
        maps.read(path, off, len, buf))
        return true;
    buf.resize(len);
    const int packed = host::readPackedPart(path, off, len, &buf[0]);
    if (packed == 1) return true;
    if (packed == 0) return false;
#if defined(VITA) || defined(__vita__)
    static SceUID fd = -1;
    static std::string openPath;
    bool ok = false;
    for (int attempt = 0; attempt < 2 && !ok; ++attempt) {
        if (fd < 0 || openPath != path) {
            if (fd >= 0) sceIoClose(fd);
            fd = sceIoOpen(path, SCE_O_RDONLY, 0);
            openPath = fd >= 0 ? path : "";
        }
        int rc = fd;
        size_t done = 0;
        while (fd >= 0 && done < buf.size()) {
            rc = sceIoPread(fd, &buf[done], (SceSize)(buf.size() - done), (SceOff)off + done);
            if (rc <= 0) break;
            done += (size_t)rc;
        }
        ok = done == buf.size();
        if (!ok) {
            if (fd >= 0) sceIoClose(fd);
            fd = -1;
            if (g_log) {
                char line[320];
                std::snprintf(line, sizeof(line), "[lazy-json] read attempt=%d rc=%08x bytes=%u/%u %s @%u\n",
                              attempt + 1, (unsigned)rc, (unsigned)done, (unsigned)buf.size(),
                              path, (unsigned)off);
                g_log(line);
            }
        }
    }
    return ok;
#else
    static FILE *f = nullptr;
    static std::string openPath;
    if (!f || openPath != path) {
        if (f) std::fclose(f);
        f = std::fopen(path, "rb");
        openPath = f ? path : "";
    }
    if (!f || std::fseek(f, (long)off, SEEK_SET) != 0) return false;
    return std::fread(&buf[0], 1, buf.size(), f) == buf.size();
#endif
}

// ---- Top-level dictionary scanner -------------------------------------------
// Matches large plain JSON objects {"k1": v1, "k2": v2, ...} (>= 128 KB, >= 16
// keys) that are not RPG Maker map headers. Records exact byte offsets from
// raw byte 0 (after skipping optional UTF-8 BOM).
static bool scanTopLevelDict(const char *s, size_t n, std::string &keyBlob,
                             std::vector<DictEntry> &entries) {
    if (n < kMinDictText) return false;
    size_t i = 0;
    if (n >= 3 && (uint8_t)s[0] == 0xEF && (uint8_t)s[1] == 0xBB && (uint8_t)s[2] == 0xBF)
        i = 3;
    i = skipWs(s, i, n);
    if (i >= n || s[i] != '{') return false;
    ++i;
    keyBlob.clear();
    entries.clear();
    std::unordered_map<std::string, uint32_t> seen;
    std::string key;
    for (;;) {
        i = skipWs(s, i, n);
        if (i >= n) return false;
        if (s[i] == '}') {
            i = skipWs(s, i + 1, n);
            if (i != n) return false;
            break;
        }
        if (!entries.empty()) {
            if (s[i] != ',') return false;
            i = skipWs(s, i + 1, n);
            if (i >= n) return false;
        }
        if (s[i] != '"') return false;
        const size_t kEnd = skipString(s, i, n);
        if (kEnd >= n) return false;
        if (!decodeJsonString(s, i, kEnd, key)) return false;
        // Never wrap RPG Maker Map or System objects as lazy dicts.
        if (key == "events" || key == "tilesetId" || key == "autoplayBgm" ||
            key == "gameTitle" || key == "switches") return false;
        i = skipWs(s, kEnd, n);
        if (i >= n || s[i] != ':') return false;
        const size_t vStart = skipWs(s, i + 1, n);
        if (vStart >= n) return false;
        size_t vEnd = vStart;
        if (!validateJsonValue(s, vEnd, n, 1)) return false;
        auto it = seen.find(key);
        if (it != seen.end()) {
            // Valid JSON duplicate key: last value wins, original key order kept.
            entries[it->second].valOff = (uint32_t)vStart;
            entries[it->second].valLen = (uint32_t)(vEnd - vStart);
        } else {
            DictEntry e;
            e.keyOff = (uint32_t)keyBlob.size();
            e.keyLen = (uint32_t)key.size();
            e.valOff = (uint32_t)vStart;
            e.valLen = (uint32_t)(vEnd - vStart);
            keyBlob.append(key);
            seen.emplace(key, (uint32_t)entries.size());
            entries.push_back(e);
        }
        i = vEnd;
    }
    return entries.size() >= kMinDictKeys;
}

// ---- Deferrable JSON array-property scanner ---------------------------------
// Cuts:
//   - "list": [{"code": ...}]         -> marker \u0001LZ<idx> / \u0001LN<idx>
//   - "<anyKey>": [{"code": ...}]     -> marker \u0001LC<idx> (generalized mode)
//   - "frames": [[...]] (>= 512 B)    -> marker \u0001LA<idx> (generalized mode)
//   - "flags": [0..9...] (>= 4096 B)  -> marker \u0001LA<idx> (generalized mode)
// Always strips leading UTF-8 BOM from `cut` while recording exact raw byte
// offsets from byte 0 in `offs` (pairs of offset, length).
static bool scanSlices(const char *s, size_t n, bool basic,
                       std::string &cut, std::vector<double> &offs) {
    const size_t minText = basic ? kBasicMinText : kMinText;
    const size_t minList = basic ? kBasicMinList : kMinList;
    if (!s || n < minText) return false;
    size_t bom = 0;
    if (n >= 3 && (uint8_t)s[0] == 0xEF && (uint8_t)s[1] == 0xBB && (uint8_t)s[2] == 0xBF)
        bom = 3;
    if (n - bom < minText) return false;

    cut.clear();
    offs.clear();
    size_t last = bom, i = bom;
    while (i < n) {
        if (s[i] != '"') { ++i; continue; }
        const size_t keyEnd = skipString(s, i, n);
        const size_t keyLen = keyEnd - i;
        const bool isList = keyLen == 6 && std::memcmp(s + i, "\"list\"", 6) == 0;
        const bool isFrames = !basic && keyLen == 8 && std::memcmp(s + i, "\"frames\"", 8) == 0;
        const bool isFlags = !basic && keyLen == 7 && std::memcmp(s + i, "\"flags\"", 7) == 0;
        const bool isData = !basic && keyLen == 6 && std::memcmp(s + i, "\"data\"", 6) == 0;
        if (basic && !isList) { i = keyEnd; continue; }
        size_t k = skipWs(s, keyEnd, n);
        if (k >= n || s[k] != ':') { i = keyEnd; continue; }
        const size_t v = skipWs(s, k + 1, n);
        if (v >= n || s[v] != '[') { i = keyEnd; continue; }
        size_t w = skipWs(s, v + 1, n);
        if (w >= n) { i = keyEnd; continue; }

        char tag = 0;
        size_t minSlice = minList;
        if (s[w] == '{') {
            // Event command array: [{"code":<num>,"indent":... (excludes traits/effects {"code":...,"dataId":...})
            size_t w2 = skipWs(s, w + 1, n);
            if (w2 + 6 <= n && std::memcmp(s + w2, "\"code\"", 6) == 0) {
                size_t w3 = skipWs(s, w2 + 6, n);
                if (w3 < n && s[w3] == ':') {
                    w3 = skipWs(s, w3 + 1, n);
                    while (w3 < n && ((s[w3] >= '0' && s[w3] <= '9') || s[w3] == '-')) ++w3;
                    w3 = skipWs(s, w3, n);
                    if (w3 < n && s[w3] == ',') {
                        w3 = skipWs(s, w3 + 1, n);
                        if (w3 + 8 <= n && std::memcmp(s + w3, "\"indent\"", 8) == 0) {
                            tag = isList ? 'L' : 'C';
                            minSlice = minList;
                        }
                    }
                }
            }
        } else if (isFrames && s[w] == '[') {
            tag = 'A';
            minSlice = kMinFrames;
        } else if ((isFlags || isData) && ((s[w] >= '0' && s[w] <= '9') || s[w] == '-')) {
            tag = 'A';
            minSlice = kMinFlags;
        }
        if (!tag) { i = keyEnd; continue; }

        size_t e = v;
        if (!validateJsonValue(s, e, n, 1)) return false;
        if (e > n || e - v < minSlice || s[e - 1] != ']') { i = keyEnd; continue; }

        if (cut.empty()) cut.reserve(n / 8);
        cut.append(s + last, v - last);
        char marker[32];
        const unsigned idx = (unsigned)(offs.size() / 2);
        if (tag == 'L') {
            const bool may = std::search(s + v, s + e, "108", "108" + 3) != s + e;
            std::snprintf(marker, sizeof(marker), "\"\\u0001L%c%u\"", may ? 'Z' : 'N', idx);
        } else {
            std::snprintf(marker, sizeof(marker), "\"\\u0001L%c%u\"", tag, idx);
        }
        cut.append(marker);
        offs.push_back((double)v);
        offs.push_back((double)(e - v));
        last = i = e;
    }
    if (offs.empty()) return false;
    cut.append(s + last, n - last);
    return true;
}

// ---- JS native helpers ------------------------------------------------------

static JSValue parseCommandOrJson(JSContext *ctx, std::string &buf, int argc, JSValueConst *argv, int modeArg) {
    if (argc > modeArg && JS_IsNumber(argv[modeArg])) {
        std::string texts;
        if (!command_json::commentTexts(buf.data(), buf.size(), texts)) return JS_NULL;
        return JS_ParseJSON(ctx, texts.data(), texts.size(), "<lazy list>");
    }
    if (argc > modeArg && JS_IsBool(argv[modeArg]) && JS_ToBool(ctx, argv[modeArg])) {
        std::string compact;
        try {
            if (command_json::compactCommands(buf.data(), buf.size(), compact))
                buf.swap(compact);
        } catch (const std::bad_alloc &) {
        }
    }
    return JS_ParseJSON(ctx, buf.data(), buf.size(), "<lazy slice>");
}

// __hrpgLazyJsonRead(path, offset, length, mode): parse one file-backed slice.
JSValue jsRead(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv) {
    if (argc < 3) return JS_ThrowTypeError(ctx, "lazy list: bad arguments");
    const char *path = JS_ToCString(ctx, argv[0]);
    if (!path) return JS_EXCEPTION;
    double off = 0, len = 0;
    JS_ToFloat64(ctx, &off, argv[1]);
    JS_ToFloat64(ctx, &len, argv[2]);
    if (!(off >= 0 && off <= 0x7fffffff && len > 0 && len <= 0x7fffffff - off)) {
        JS_FreeCString(ctx, path);
        return JS_ThrowTypeError(ctx, "lazy list: invalid range");
    }
    std::string buf;
    const bool ok = readFileRange(path, (size_t)off, (size_t)len, buf);
    if (!ok) {
        JSValue e = JS_ThrowTypeError(ctx, "lazy list: read failed %s @%.0f", path, off);
        JS_FreeCString(ctx, path);
        return e;
    }
    JS_FreeCString(ctx, path);
    ++g_stats.materialized;
    return parseCommandOrJson(ctx, buf, argc, argv, 3);
}

// __hrpgLazyJsonReadMem(storeId, sliceIdx, mode): parse one compressed C-memory slice.
JSValue jsReadMem(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv) {
    if (argc < 2) return JS_ThrowTypeError(ctx, "lazy mem: bad arguments");
    uint32_t storeId = 0, sliceIdx = 0;
    if (JS_ToUint32(ctx, &storeId, argv[0]) < 0 || JS_ToUint32(ctx, &sliceIdx, argv[1]) < 0)
        return JS_EXCEPTION;
    if (storeId >= g_memStores.size() || !g_memStores[storeId] ||
        sliceIdx >= g_memStores[storeId]->slices.size())
        return JS_ThrowRangeError(ctx, "lazy mem: invalid slice");
    std::string buf;
    if (!inflateZSlice(g_memStores[storeId]->slices[sliceIdx], buf))
        return JS_ThrowInternalError(ctx, "lazy mem: inflate failed");
    ++g_stats.materialized;
    return parseCommandOrJson(ctx, buf, argc, argv, 2);
}

// __hrpgLazyJsonPrepareMem(text): scan a direct JSON.parse(str) string (>= 64 KB)
// into compressed C-memory slices or a compressed lazy dictionary.
// Returns:
//   null                      -> nothing deferred, use plain JSON.parse
//   [cutStr, storeId, count]  -> slice-deferred JSON (marker \u0001L[ZNCA]<idx>)
//   [dictId]                  -> whole-object lazy dictionary Proxy
JSValue jsPrepareMem(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv) {
    if (!g_enabled || basicLazyJson() || argc < 1 || !JS_IsString(argv[0])) return JS_NULL;
    if (g_memStoreTotal >= kMemStoreBudget) return JS_NULL;
    // Never pass strings with unpaired UTF-16 surrogates through UTF-8 conversion.
    if (JS_V8_HasLoneSurrogate(ctx, argv[0])) return JS_NULL;
    size_t len = 0;
    const char *text = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!text) return JS_NULL;
    if (len < kMinText) {
        JS_FreeCString(ctx, text);
        return JS_NULL;
    }
    // Skip RPG Maker JsonEx save files (JsonEx._decode immediately walks every
    // key to restore prototypes and circular refs, so deferring only wastes work).
    {
        const size_t head = std::min<size_t>(len, 512);
        const std::string_view sv(text, head);
        if (sv.find("\"@c\":") != std::string_view::npos ||
            sv.find("\"@\":\"") != std::string_view::npos) {
            JS_FreeCString(ctx, text);
            return JS_NULL;
        }
    }

    // 1. Try slice deferral first (PreloadedMaps, CommonEvents, Troops, Animations, Tilesets)
    std::string cut;
    std::vector<double> offs;
    if (scanSlices(text, len, false, cut, offs)) {
        const size_t count = offs.size() / 2;
        std::unique_ptr<MemSliceStore> store(new (std::nothrow) MemSliceStore());
        bool ok = store != nullptr;
        size_t added = 0;
        if (ok) {
            store->slices.resize(count);
            for (size_t i = 0; i < count; ++i) {
                const size_t off = (size_t)offs[2 * i];
                const size_t slen = (size_t)offs[2 * i + 1];
                const size_t left = g_memStoreTotal + added < kMemStoreBudget
                    ? kMemStoreBudget - (g_memStoreTotal + added) : 0;
                if (!compressZSlice(text + off, slen, store->slices[i], left)) {
                    ok = false;
                    break;
                }
                added += store->slices[i].bytes.size() + sizeof(ZSlice);
            }
        }
        JS_FreeCString(ctx, text);
        if (!ok) return JS_NULL;
        store->memBytes = added;
        const uint32_t storeId = (uint32_t)g_memStores.size();
        g_memStores.push_back(std::move(store));
        g_memStoreTotal += added;
        ++g_stats.parses;
        g_stats.deferred += (uint32_t)count;
        g_stats.rawBytes += (uint64_t)(len - cut.size());
        g_stats.packedBytes += (uint64_t)added;
        if (g_log) {
            char line[256];
            std::snprintf(line, sizeof(line),
                          "[lazy-json] mem-parse slices=%u text=%uKB kept=%uKB packed=%uKB (total=%uKB)\n",
                          (unsigned)count, (unsigned)(len >> 10), (unsigned)(cut.size() >> 10),
                          (unsigned)(added >> 10), (unsigned)(g_memStoreTotal >> 10));
            g_log(line);
        }
        JSValue res = JS_NewArray(ctx);
        JS_SetPropertyUint32(ctx, res, 0, JS_NewStringLen(ctx, cut.data(), cut.size()));
        JS_SetPropertyUint32(ctx, res, 1, JS_NewUint32(ctx, storeId));
        JS_SetPropertyUint32(ctx, res, 2, JS_NewUint32(ctx, (uint32_t)count));
        return res;
    }

    // 2. Try top-level dictionary deferral for large in-memory JSON dicts (>= 128 KB)
    std::string keyBlob;
    std::vector<DictEntry> entries;
    if (len >= kMinDictText && scanTopLevelDict(text, len, keyBlob, entries)) {
        std::unique_ptr<DictStore> ds(new (std::nothrow) DictStore());
        bool ok = ds != nullptr;
        size_t added = keyBlob.size() + entries.size() * sizeof(DictEntry);
        if (ok && g_memStoreTotal + added < kMemStoreBudget) {
            ds->keyBlob = std::move(keyBlob);
            ds->entries = std::move(entries);
            ds->memSlices.resize(ds->entries.size());
            for (size_t i = 0; i < ds->entries.size(); ++i) {
                const size_t off = ds->entries[i].valOff;
                const size_t vlen = ds->entries[i].valLen;
                const size_t left = g_memStoreTotal + added < kMemStoreBudget
                    ? kMemStoreBudget - (g_memStoreTotal + added) : 0;
                if (!compressZSlice(text + off, vlen, ds->memSlices[i], left)) {
                    ok = false;
                    break;
                }
                ds->entries[i].valOff = (uint32_t)i;
                added += ds->memSlices[i].bytes.size() + sizeof(ZSlice);
            }
        } else {
            ok = false;
        }
        JS_FreeCString(ctx, text);
        if (!ok) return JS_NULL;
        ds->memBytes = added;
        const uint32_t dictId = (uint32_t)g_dictStores.size();
        const uint32_t nKeys = (uint32_t)ds->entries.size();
        g_dictStores.push_back(std::move(ds));
        g_memStoreTotal += added;
        ++g_stats.parses;
        g_stats.deferred += nKeys;
        g_stats.rawBytes += (uint64_t)len;
        g_stats.packedBytes += (uint64_t)added;
        if (g_log) {
            char line[256];
            std::snprintf(line, sizeof(line),
                          "[lazy-json] mem-dict keys=%u text=%uKB packed=%uKB (total=%uKB)\n",
                          nKeys, (unsigned)(len >> 10), (unsigned)(added >> 10),
                          (unsigned)(g_memStoreTotal >> 10));
            g_log(line);
        }
        JSValue res = JS_NewArray(ctx);
        JS_SetPropertyUint32(ctx, res, 0, JS_NewUint32(ctx, dictId));
        return res;
    }

    JS_FreeCString(ctx, text);
    return JS_NULL;
}

// __hrpgLazyDictHas(dictId, key) -> bool
JSValue jsDictHas(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv) {
    if (argc < 2) return JS_FALSE;
    uint32_t dictId = 0;
    if (JS_ToUint32(ctx, &dictId, argv[0]) < 0 || dictId >= g_dictStores.size() || !g_dictStores[dictId])
        return JS_FALSE;
    size_t klen = 0;
    const char *ks = JS_ToCStringLen(ctx, &klen, argv[1]);
    if (!ks) return JS_FALSE;
    DictStore &ds = *g_dictStores[dictId];
    ds.ensureIndex();
    const bool found = ds.byKey.find(std::string(ks, klen)) != ds.byKey.end();
    JS_FreeCString(ctx, ks);
    return JS_NewBool(ctx, found);
}

// __hrpgLazyDictGet(dictId, key) -> parsed JSON value or undefined (via 2-elem [true, val] / undefined)
// Returns JS_UNDEFINED when key is absent; returns JSON string slice when present
// (caller parses with original JSON.parse so arbitrary JSON values including `undefined` never collide).
JSValue jsDictGet(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv) {
    if (argc < 2) return JS_UNDEFINED;
    uint32_t dictId = 0;
    if (JS_ToUint32(ctx, &dictId, argv[0]) < 0 || dictId >= g_dictStores.size() || !g_dictStores[dictId])
        return JS_UNDEFINED;
    size_t klen = 0;
    const char *ks = JS_ToCStringLen(ctx, &klen, argv[1]);
    if (!ks) return JS_UNDEFINED;
    DictStore &ds = *g_dictStores[dictId];
    ds.ensureIndex();
    auto it = ds.byKey.find(std::string(ks, klen));
    JS_FreeCString(ctx, ks);
    if (it == ds.byKey.end()) return JS_UNDEFINED;
    const DictEntry &e = ds.entries[it->second];
    std::string buf;
    bool ok = false;
    if (!ds.path.empty()) {
        ok = readFileRange(ds.path.c_str(), e.valOff, e.valLen, buf);
    } else if (e.valOff < ds.memSlices.size()) {
        ok = inflateZSlice(ds.memSlices[e.valOff], buf);
    }
    if (!ok) return JS_ThrowTypeError(ctx, "lazy dict: read failed");
    ++g_stats.materialized;
    return JS_NewStringLen(ctx, buf.data(), buf.size());
}

// __hrpgLazyDictKeys(dictId) -> Array of all key strings in original JSON order
JSValue jsDictKeys(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv) {
    if (argc < 1) return JS_NewArray(ctx);
    uint32_t dictId = 0;
    if (JS_ToUint32(ctx, &dictId, argv[0]) < 0 || dictId >= g_dictStores.size() || !g_dictStores[dictId])
        return JS_NewArray(ctx);
    const DictStore &ds = *g_dictStores[dictId];
    JSValue arr = JS_NewArray(ctx);
    for (uint32_t i = 0; i < (uint32_t)ds.entries.size(); ++i) {
        const DictEntry &e = ds.entries[i];
        JS_SetPropertyUint32(ctx, arr, i, JS_NewStringLen(ctx, ds.keyBlob.data() + e.keyOff, e.keyLen));
    }
    return arr;
}

// __hrpgLazyDictCount(dictId) -> number of keys (-1 if invalid/freed)
JSValue jsDictCount(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv) {
    if (argc < 1) return JS_NewInt32(ctx, -1);
    uint32_t dictId = 0;
    if (JS_ToUint32(ctx, &dictId, argv[0]) < 0 || dictId >= g_dictStores.size() || !g_dictStores[dictId])
        return JS_NewInt32(ctx, -1);
    return JS_NewInt32(ctx, (int32_t)g_dictStores[dictId]->entries.size());
}

// __hrpgLazyDictRetain(dictId) / __hrpgLazyDictRelease(dictId)
JSValue jsDictRetain(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv) {
    uint32_t dictId = 0;
    if (argc >= 1 && JS_ToUint32(ctx, &dictId, argv[0]) == 0 &&
        dictId < g_dictStores.size() && g_dictStores[dictId]) {
        ++g_dictStores[dictId]->refs;
    }
    return JS_UNDEFINED;
}
JSValue jsDictRelease(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv) {
    uint32_t dictId = 0;
    if (argc >= 1 && JS_ToUint32(ctx, &dictId, argv[0]) == 0 &&
        dictId < g_dictStores.size() && g_dictStores[dictId]) {
        DictStore &ds = *g_dictStores[dictId];
        if (ds.refs > 0) --ds.refs;
        if (ds.refs == 0 && !ds.sentinelIssued) {
            if (g_memStoreTotal >= ds.memBytes) g_memStoreTotal -= ds.memBytes;
            else g_memStoreTotal = 0;
            g_dictStores[dictId].reset();
        }
    }
    return JS_UNDEFINED;
}

// __hrpgLazyJsonFreeMem(storeId): free a MemSliceStore once all getters are gone/GC'd.
JSValue jsFreeMem(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv) {
    uint32_t storeId = 0;
    if (argc >= 1 && JS_ToUint32(ctx, &storeId, argv[0]) == 0 &&
        storeId < g_memStores.size() && g_memStores[storeId]) {
        const size_t bytes = g_memStores[storeId]->memBytes;
        if (g_memStoreTotal >= bytes) g_memStoreTotal -= bytes;
        else g_memStoreTotal = 0;
        g_memStores[storeId].reset();
    }
    return JS_UNDEFINED;
}

// __hrpgLazyDictLoadAll(dictId): bulk-parse the whole dict in one file read (or
// inflate all in-memory slices) so full-iteration plugins match plain JSON.parse.
JSValue jsDictLoadAll(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv) {
    uint32_t dictId = 0;
    if (argc < 1 || JS_ToUint32(ctx, &dictId, argv[0]) < 0 ||
        dictId >= g_dictStores.size() || !g_dictStores[dictId])
        return JS_NULL;
    const DictStore &ds = *g_dictStores[dictId];
    if (!ds.path.empty()) {
        std::string buf;
        const size_t bodyOff = ds.bom;
        const size_t bodyLen = ds.fileSize > bodyOff ? ds.fileSize - bodyOff : 0;
        if (bodyLen == 0 || !readFileRange(ds.path.c_str(), bodyOff, bodyLen, buf))
            return JS_NULL;
        JSValue obj = JS_ParseJSON(ctx, buf.data(), buf.size(), "<lazy dict bulk>");
        if (JS_IsException(obj)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return JS_NULL;
        }
        return obj;
    }
    JSValue arr = JS_NewArray(ctx);
    if (JS_IsException(arr)) return JS_NULL;
    std::string buf;
    for (uint32_t i = 0; i < (uint32_t)ds.entries.size(); ++i) {
        const DictEntry &e = ds.entries[i];
        if (e.valOff >= ds.memSlices.size() || !inflateZSlice(ds.memSlices[e.valOff], buf)) {
            JS_FreeValue(ctx, arr);
            return JS_NULL;
        }
        JSValue val = JS_ParseJSON(ctx, buf.data(), buf.size(), "<lazy dict bulk mem>");
        if (JS_IsException(val)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            JS_FreeValue(ctx, arr);
            return JS_NULL;
        }
        JS_SetPropertyUint32(ctx, arr, i, val);
    }
    return arr;
}

const char kJs[] = R"JS(
(function (g) {
  var parse = JSON.parse,
      readRaw = g.__hrpgLazyJsonRead,
      readMemRaw = g.__hrpgLazyJsonReadMem,
      prepMem = g.__hrpgLazyJsonPrepareMem,
      freeMem = g.__hrpgLazyJsonFreeMem,
      dictHas = g.__hrpgLazyDictHas,
      dictGet = g.__hrpgLazyDictGet,
      dictKeys = g.__hrpgLazyDictKeys,
      dictCount = g.__hrpgLazyDictCount,
      dictRetain = g.__hrpgLazyDictRetain,
      dictRelease = g.__hrpgLazyDictRelease,
      dictLoadAll = g.__hrpgLazyDictLoadAll,
      dictPrefix = g.__hrpgLazyDictPrefix || '',
      hasOwn = Object.prototype.hasOwnProperty,
      pending = [];

  var memReg = typeof FinalizationRegistry === 'function'
    ? new FinalizationRegistry(function (id) { if (freeMem) freeMem(id); }) : null;
  var dictReg = typeof FinalizationRegistry === 'function'
    ? new FinalizationRegistry(function (id) { if (dictRelease) dictRelease(id); }) : null;

  function isArrayIndex(k) {
    if (typeof k !== 'string' || k.length === 0) return false;
    var c0 = k.charCodeAt(0);
    if (c0 < 48 || c0 > 57) return false;
    if (c0 === 48 && k.length > 1) return false;
    var n = k >>> 0;
    return n !== 4294967295 && String(n) === k;
  }

  function rebuildCommands(rows) {
    if (rows && typeof rows[0] === 'number') {
      var size = rows.length / 3;
      for (var i = 0, j = 0; i < size; i++, j += 3) {
        rows[i] = { code: rows[j], indent: rows[j + 1], parameters: rows[j + 2] };
      }
      rows.length = size;
    }
    return rows;
  }

  function readFile(path, off, len, isCmd) {
    var r = readRaw(path, off, len, !!isCmd);
    return isCmd ? rebuildCommands(r) : r;
  }
  function readMem(storeId, idx, isCmd) {
    var r = readMemRaw(storeId, idx, !!isCmd);
    return isCmd ? rebuildCommands(r) : r;
  }

  g.__hrpgLazyJsonRegister = function (full, cut, path, offs, size, dictId, bom) {
    pending.push({ full: full, cut: cut, path: path, offs: offs, size: size, dictId: dictId, bom: bom || 0 });
    if (pending.length > 48) pending.shift();
  };

  function plain(o, key, v) {
    Object.defineProperty(o, key, { value: v, writable: true, enumerable: true, configurable: true });
  }
  function tryPlain(o, key, v) {
    var d = Object.getOwnPropertyDescriptor(o, key);
    if (d && d.configurable) {
      plain(o, key, v);
    } else if (!d && Object.isExtensible(o)) {
      plain(o, key, v);
    }
  }
  function setList(v) { plain(this, 'list', v); }
  function makeSetter(key) { return function (v) { plain(this, key, v); }; }

  var commentsOnly = false;
  function lazyFile(o, key, path, off, len, kind) {
    var isList = (key === 'list' && (kind === 90 || kind === 78)); // 'Z' or 'N'
    var isCmd = (kind === 90 || kind === 78 || kind === 67);       // 'Z', 'N', 'C'
    var cached, hasCached = false;
    var get = isList
      ? function () {
          if (commentsOnly) return readRaw(path, off, len, 2);
          if (hasCached) return cached;
          var v = readFile(path, off, len, true);
          cached = v; hasCached = true;
          tryPlain(this, 'list', v);
          return v;
        }
      : function () {
          if (hasCached) return cached;
          var v = readFile(path, off, len, isCmd);
          cached = v; hasCached = true;
          tryPlain(this, key, v);
          return v;
        };
    if (isList && kind === 78) get.noComments = true;
    Object.defineProperty(o, key, {
      enumerable: true, configurable: true,
      set: isList ? setList : makeSetter(key),
      get: get
    });
  }

  function lazyMem(o, key, storeId, idx, kind, tok) {
    var isList = (key === 'list' && (kind === 90 || kind === 78));
    var isCmd = (kind === 90 || kind === 78 || kind === 67);
    var cached, hasCached = false;
    var hold = tok;
    var get = isList
      ? function () {
          if (commentsOnly) return readMemRaw(storeId, idx, 2);
          if (hasCached) return cached;
          var v = readMem(storeId, idx, true);
          cached = v; hasCached = true; hold = null;
          tryPlain(this, 'list', v);
          return v;
        }
      : function () {
          if (hasCached) return cached;
          var v = readMem(storeId, idx, isCmd);
          cached = v; hasCached = true; hold = null;
          tryPlain(this, key, v);
          return v;
        };
    if (isList && kind === 78) get.noComments = true;
    Object.defineProperty(o, key, {
      enumerable: true, configurable: true,
      set: isList ? setList : makeSetter(key),
      get: get
    });
  }

  // Track lazy JSON dictionary Proxies so runtime scanners (e.g. scene bitmap
  // release) don't enumerate and materialize untouched JSON tables.
  var lazyDicts = typeof WeakSet === 'function' ? new WeakSet() : null;
  g.__hrpgIsLazyDict = function (o) { return !!(lazyDicts && o && typeof o === 'object' && lazyDicts.has(o)); };

  // Transparent per-key lazy Proxy for large JSON dictionaries.
  function makeLazyDict(dictId) {
    var target = {};
    var dead = Object.create(null);
    var keysCache = null;
    var fullyLoaded = false;
    var matCount = 0;
    var burstCount = 0;
    var burstStart = 0;
    var totalKeys = dictCount ? dictCount(dictId) : 0;

    if (dictRetain) dictRetain(dictId);

    function releaseStore() {
      if (fullyLoaded) return;
      fullyLoaded = true;
      if (dictReg) dictReg.unregister(px);
      if (dictRelease) dictRelease(dictId);
    }

    function materializeAll() {
      if (fullyLoaded) return;
      var ks = keysCache || (keysCache = dictKeys(dictId));
      var all = dictLoadAll ? dictLoadAll(dictId) : null;
      if (all && typeof all === 'object') {
        var isArr = Array.isArray(all);
        for (var i = 0; i < ks.length; i++) {
          var k = ks[i];
          if (!dead[k] && !hasOwn.call(target, k) && (isArr || hasOwn.call(all, k))) {
            Object.defineProperty(target, k, {
              value: isArr ? all[i] : all[k], writable: true, enumerable: true, configurable: true
            });
          }
        }
        releaseStore();
        return;
      }
      // Fallback per-key materialization if bulk read failed.
      for (var j = 0; j < ks.length; j++) {
        var k2 = ks[j];
        if (!dead[k2] && !hasOwn.call(target, k2)) {
          var raw = dictGet(dictId, k2);
          if (raw !== undefined) {
            Object.defineProperty(target, k2, {
              value: parse(raw), writable: true, enumerable: true, configurable: true
            });
          }
        }
      }
      releaseStore();
    }

    function ensureKey(k) {
      if (typeof k !== 'string' || fullyLoaded) return;
      if (hasOwn.call(target, k) || dead[k]) return;
      if (!dictHas(dictId, k)) return;
      // Detect tight full-table iteration (e.g. a plugin scanning every entry
      // at boot) and switch to one bulk read + parse instead of thousands of
      // per-key reads.
      var now = Date.now();
      if (now - burstStart > 50) { burstStart = now; burstCount = 0; }
      burstCount++;
      if ((burstCount >= 48 || (totalKeys > 0 && matCount >= 32 && matCount * 4 >= totalKeys)) &&
          Object.isExtensible(target)) {
        materializeAll();
        return;
      }
      var raw = dictGet(dictId, k);
      if (raw !== undefined) {
        var val = parse(raw);
        Object.defineProperty(target, k, {
          value: val, writable: true, enumerable: true, configurable: true
        });
        matCount++;
        if (totalKeys > 0 && matCount >= totalKeys) releaseStore();
      }
    }

    var px = new Proxy(target, {
      get: function (t, p, r) {
        if (typeof p === 'string' && !hasOwn.call(t, p) && !fullyLoaded && !dead[p]) {
          ensureKey(p);
        }
        return Reflect.get(t, p, r);
      },
      has: function (t, p) {
        if (typeof p === 'string') {
          if (hasOwn.call(t, p)) return true;
          if (!fullyLoaded && !dead[p] && dictHas(dictId, p)) return true;
        }
        return Reflect.has(t, p);
      },
      set: function (t, p, v, r) {
        if (typeof p === 'string' && r === px && !hasOwn.call(t, p) &&
            !fullyLoaded && !dead[p] && dictHas(dictId, p)) {
          // Overwriting an existing own property (including "__proto__") must
          // define an own data property without invoking prototype setters.
          return Reflect.defineProperty(t, p, {
            value: v, writable: true, enumerable: true, configurable: true
          });
        }
        return Reflect.set(t, p, v, r);
      },
      defineProperty: function (t, p, d) {
        return Reflect.defineProperty(t, p, d);
      },
      deleteProperty: function (t, p) {
        if (typeof p === 'string') dead[p] = 1;
        return Reflect.deleteProperty(t, p);
      },
      getOwnPropertyDescriptor: function (t, p) {
        if (typeof p === 'string' && !hasOwn.call(t, p) && !fullyLoaded && !dead[p] && dictHas(dictId, p)) {
          // Non-materializing descriptor so hasOwnProperty / Object.keys / for..in
          // do not read or parse values unless actually read.
          return {
            configurable: true,
            enumerable: true,
            get: function () { ensureKey(p); return t[p]; },
            set: function (v) {
              Object.defineProperty(t, p, { value: v, writable: true, enumerable: true, configurable: true });
            }
          };
        }
        return Reflect.getOwnPropertyDescriptor(t, p);
      },
      preventExtensions: function (t) {
        materializeAll();
        return Reflect.preventExtensions(t);
      },
      ownKeys: function (t) {
        var ks = keysCache || (fullyLoaded ? [] : (keysCache = dictKeys(dictId)));
        var idx = [], str = [], sym = [], seen = Object.create(null);
        for (var i = 0; i < ks.length; i++) {
          var k = ks[i];
          if (dead[k]) continue;
          seen[k] = 1;
          if (isArrayIndex(k)) idx.push(k);
          else str.push(k);
        }
        var tk = Reflect.ownKeys(t);
        for (var j = 0; j < tk.length; j++) {
          var k2 = tk[j];
          if (typeof k2 !== 'string') {
            sym.push(k2);
          } else if (!seen[k2]) {
            seen[k2] = 1;
            if (isArrayIndex(k2)) idx.push(k2);
            else str.push(k2);
          }
        }
        if (idx.length > 1) idx.sort(function (a, b) { return (+a) - (+b); });
        return idx.concat(str, sym);
      }
    });
    if (dictReg) dictReg.register(px, dictId, px);
    if (lazyDicts) lazyDicts.add(px);
    return px;
  }

  // True only for a list that is still deferred and has no comment command.
  g.__hrpgListNoComments = function (o) {
    var d = Object.getOwnPropertyDescriptor(o, 'list');
    return !!(d && d.set === setList && d.get.noComments);
  };
  g.__hrpgListComments = function (o) {
    var d = o && Object.getOwnPropertyDescriptor(o, 'list');
    if (!d || !d.get || d.set !== setList) return null;
    commentsOnly = true;
    try { return d.get.call(o); } finally { commentsOnly = false; }
  };

  function marked(v) { return typeof v === 'string' && v.charCodeAt(0) === 1 && v.charCodeAt(1) === 76; }
  function attachOneFile(o, key, v, e) {
    var x = +v.slice(3);
    lazyFile(o, key, e.path, e.offs[2 * x], e.offs[2 * x + 1], v.charCodeAt(2));
  }
  function attachOneMem(o, key, v, ctx) {
    var x = +v.slice(3);
    lazyMem(o, key, ctx.id, x, v.charCodeAt(2), ctx.tok);
  }

  function attachKnown(o, expected, attachFn, ctxArg) {
    var rows = Array.isArray(o) ? o : o && o.events, found = [];
    if (!Array.isArray(rows)) return 0;
    if (!Array.isArray(o) && o && marked(o.data)) found.push([o, 'data']);
    for (var i = 0; i < rows.length; i++) {
      var row = rows[i];
      if (!row) continue;
      if (marked(row.list)) found.push([row, 'list']);
      if (marked(row.frames)) found.push([row, 'frames']);
      if (marked(row.flags)) found.push([row, 'flags']);
      var pages = row.pages;
      if (Array.isArray(pages)) {
        for (var j = 0; j < pages.length; j++) {
          if (pages[j] && marked(pages[j].list)) found.push([pages[j], 'list']);
        }
      }
    }
    if (found.length !== expected) return 0;
    for (i = 0; i < found.length; i++) attachFn(found[i][0], found[i][1], found[i][0][found[i][1]], ctxArg);
    return found.length;
  }

  function attachAny(o, attachFn, ctxArg, depth) {
    var n = 0;
    if (Array.isArray(o)) {
      for (var i = 0; i < o.length; i++) {
        var a = o[i];
        if (a !== null && typeof a === 'object' && depth < 64) n += attachAny(a, attachFn, ctxArg, depth + 1);
      }
      return n;
    }
    for (var k in o) {
      var v = o[k];
      if (marked(v)) {
        attachFn(o, k, v, ctxArg);
        n++;
      } else if (v !== null && typeof v === 'object' && depth < 64) {
        n += attachAny(v, attachFn, ctxArg, depth + 1);
      }
    }
    return n;
  }

  var again, times = 0;
  function parseSame(self, args, t) {
    var was = again, count = times;
    times = t === again ? times + 1 : 1;
    again = t;
    try {
      if (times > 16) throw new RangeError('Maximum call stack size exceeded');
      return parse.apply(self, args);
    } finally { again = was; times = count; }
  }

  JSON.parse = function (t, reviver) {
    if (typeof reviver === 'function' && (t === null || typeof t === 'number' || typeof t === 'boolean'))
      return parseSame(this, arguments, t);
    if (typeof t === 'string' && reviver === undefined) {
      // Per-session file-backed dict sentinel works even after pending[] shifts past 48.
      if (dictPrefix && t.length < 64 && t.indexOf(dictPrefix) === 0 && t.charCodeAt(t.length - 1) === 125) {
        var sid = +t.slice(dictPrefix.length, t.length - 1);
        if (sid >= 0 && dictCount && dictCount(sid) >= 0) {
          return makeLazyDict(sid);
        }
      }
      for (var i = 0; i < pending.length; i++) {
        var e = pending[i];
        if (e.cut === t || e.full === t) {
          // Drop full-text entries on first parse so multi-MB external strings
          // are never pinned in pending[].
          if (e.full === t) {
            pending.splice(i, 1);
          }
          if (e.dictId >= 0) {
            console.log('[lazy-json] dict ' + e.path + ' text=' + (e.size >> 10) + 'KB');
            return makeLazyDict(e.dictId);
          }
          var expected = e.offs.length / 2;
          var o = parse(e.cut);
          var n = attachKnown(o, expected, attachOneFile, e) || attachAny(o, attachOneFile, e, 0);
          if (n === expected) {
            console.log('[lazy-json] ' + e.path + ' lists=' + n + ' text=' + (e.size >> 10) + 'KB kept=' + (e.cut.length >> 10) + 'KB');
            return o;
          }
          return readRaw(e.path, e.bom, e.size, false);
        }
      }
      // Direct JSON.parse(str) path (non-XHR, e.g. decrypted .KEL files).
      if (t.length >= 65536 && prepMem) {
        var mp = prepMem(t);
        if (mp) {
          if (mp.length === 1) return makeLazyDict(mp[0]);
          var mo = parse(mp[0]);
          var mctx = { id: mp[1], tok: {} };
          var mn = attachKnown(mo, mp[2], attachOneMem, mctx) || attachAny(mo, attachOneMem, mctx, 0);
          if (mn === mp[2]) {
            if (memReg) memReg.register(mctx.tok, mp[1]);
            return mo;
          }
          if (freeMem) freeMem(mp[1]);
        }
      }
    }
    return parse.apply(this, arguments);
  };
})(globalThis);
)JS";
} // namespace

void install(JSContext *ctx, LogFn log) {
    g_log = log;
    troops.clear();
    common.clear();
    maps.clear();
    g_memStores.clear();
    g_dictStores.clear();
    g_memStoreTotal = 0;
    g_dictNonce = (g_dictNonce * 1664525u + 1013904223u) ^ (uint32_t)(uintptr_t)ctx;
    if (!g_enabled) {
        if (log) log("[lazy-json] off (runtime_eager_json.flag)\n");
        return;
    }
    char prefix[40];
    std::snprintf(prefix, sizeof(prefix), "{\"\\u0001LD_%08x\":", (unsigned)g_dictNonce);
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "__hrpgLazyDictPrefix", JS_NewString(ctx, prefix));
    JS_SetPropertyStr(ctx, global, "__hrpgLazyJsonRead",
                      JS_NewCFunction(ctx, jsRead, "__hrpgLazyJsonRead", 4));
    JS_SetPropertyStr(ctx, global, "__hrpgLazyJsonReadMem",
                      JS_NewCFunction(ctx, jsReadMem, "__hrpgLazyJsonReadMem", 3));
    JS_SetPropertyStr(ctx, global, "__hrpgLazyJsonPrepareMem",
                      JS_NewCFunction(ctx, jsPrepareMem, "__hrpgLazyJsonPrepareMem", 1));
    JS_SetPropertyStr(ctx, global, "__hrpgLazyJsonFreeMem",
                      JS_NewCFunction(ctx, jsFreeMem, "__hrpgLazyJsonFreeMem", 1));
    JS_SetPropertyStr(ctx, global, "__hrpgLazyDictHas",
                      JS_NewCFunction(ctx, jsDictHas, "__hrpgLazyDictHas", 2));
    JS_SetPropertyStr(ctx, global, "__hrpgLazyDictGet",
                      JS_NewCFunction(ctx, jsDictGet, "__hrpgLazyDictGet", 2));
    JS_SetPropertyStr(ctx, global, "__hrpgLazyDictKeys",
                      JS_NewCFunction(ctx, jsDictKeys, "__hrpgLazyDictKeys", 1));
    JS_SetPropertyStr(ctx, global, "__hrpgLazyDictCount",
                      JS_NewCFunction(ctx, jsDictCount, "__hrpgLazyDictCount", 1));
    JS_SetPropertyStr(ctx, global, "__hrpgLazyDictRetain",
                      JS_NewCFunction(ctx, jsDictRetain, "__hrpgLazyDictRetain", 1));
    JS_SetPropertyStr(ctx, global, "__hrpgLazyDictRelease",
                      JS_NewCFunction(ctx, jsDictRelease, "__hrpgLazyDictRelease", 1));
    JS_SetPropertyStr(ctx, global, "__hrpgLazyDictLoadAll",
                      JS_NewCFunction(ctx, jsDictLoadAll, "__hrpgLazyDictLoadAll", 1));
    JS_FreeValue(ctx, global);
    JSValue r = JS_Eval(ctx, kJs, sizeof(kJs) - 1, "<lazy-json>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        if (log) log("[lazy-json] install failed\n");
    } else if (log) {
        log(basicLazyJson() ? "[lazy-json] V8 file-backed lists on (basic mode)\n"
                            : "[lazy-json] V8 generalized lazy JSON on\n");
    }
    JS_FreeValue(ctx, r);
}

struct PreparedXhr {
    std::string path;
    std::string cut;
    std::vector<double> offs;
    EventListCache cache;
    MapLists::Map map;
    std::unique_ptr<DictStore> dict;
    size_t bom = 0;
    bool hasCache = false;
    bool hasMap = false;
    bool isTroops = false;
    bool isCommon = false;
    uint64_t cacheUs = 0;
};

PreparedXhr *prepareXhrText(const std::string &path, const uint8_t *data, size_t n) {
    const bool basic = basicLazyJson();
    if (!g_enabled || !data || n < (basic ? kBasicMinText : kMinText)) return nullptr;
    const char *s = reinterpret_cast<const char *>(data);
    const size_t bom = (n >= 3 && (uint8_t)s[0] == 0xEF && (uint8_t)s[1] == 0xBB && (uint8_t)s[2] == 0xBF) ? 3 : 0;

    // 1. Large top-level JSON dictionary (e.g. loc/*.json, Scenario.json)
    if (!basic && n >= kMinDictText) {
        std::string keyBlob;
        std::vector<DictEntry> entries;
        if (scanTopLevelDict(s, n, keyBlob, entries)) {
            PreparedXhr *prep = new (std::nothrow) PreparedXhr();
            if (!prep) return nullptr;
            prep->dict.reset(new (std::nothrow) DictStore());
            if (!prep->dict) { delete prep; return nullptr; }
            prep->path = path;
            prep->bom = bom;
            prep->dict->path = path;
            prep->dict->fileSize = n;
            prep->dict->bom = bom;
            prep->dict->keyBlob = std::move(keyBlob);
            prep->dict->entries = std::move(entries);
            return prep;
        }
    }

    // 2. Deferrable array slices (command lists, Animations.frames, Tilesets.flags)
    std::string cut;
    std::vector<double> offs;
    if (!scanSlices(s, n, basic, cut, offs)) return nullptr;
    // Never pin or hand out a huge marker-polluted cut string that barely shrank the file.
    if (cut.size() > 256u * 1024u && cut.size() * 4u > n * 3u) return nullptr;

    PreparedXhr *prep = new (std::nothrow) PreparedXhr();
    if (!prep) return nullptr;
    prep->path = path;
    prep->bom = bom;
    prep->cut = std::move(cut);
    prep->offs = std::move(offs);
    const size_t slash = path.find_last_of("/\\");
    const char *file = path.c_str() + (slash == std::string::npos ? 0 : slash + 1);
    prep->isTroops = (std::strcmp(file, "Troops.json") == 0);
    prep->isCommon = (std::strcmp(file, "CommonEvents.json") == 0);
    if (prep->isTroops || prep->isCommon) {
#if defined(VITA) || defined(__vita__)
        const uint64_t start = sceKernelGetProcessTimeWide();
#endif
        prep->hasCache = prep->cache.populate(
            path, data, n, prep->offs, prep->isTroops ? (1536u << 10) : (1024u << 10));
#if defined(VITA) || defined(__vita__)
        prep->cacheUs = sceKernelGetProcessTimeWide() - start;
#endif
    } else if (isMap(file) && keepMapLists()) {
#if defined(VITA) || defined(__vita__)
        const bool room = vita_mem::canAlloc((n - prep->cut.size()) + (8u << 20));
#else
        const bool room = true;
#endif
        prep->hasMap = room && MapLists::copy(prep->map, path, data, n, prep->offs, kMapLists);
    }
    return prep;
}

void freePreparedXhr(PreparedXhr *prep) {
    delete prep;
}

JSValue commitPreparedXhr(JSContext *ctx, PreparedXhr *prep, const char *data,
                          size_t n, bool allowFullText) {
    if (!prep) return JS_UNDEFINED;

    int32_t dictId = -1;
    if (prep->dict) {
        dictId = (int32_t)g_dictStores.size();
        const uint32_t nKeys = (uint32_t)prep->dict->entries.size();
        g_dictStores.push_back(std::move(prep->dict));
        char sentinel[64];
        std::snprintf(sentinel, sizeof(sentinel), "{\"\\u0001LD_%08x\":%d}", (unsigned)g_dictNonce, (int)dictId);
        prep->cut = sentinel;
        if (g_log) {
            char line[320];
            std::snprintf(line, sizeof(line), "[lazy-json] dict-prep %s keys=%u size=%uKB\n",
                          prep->path.c_str(), nKeys, (unsigned)(n >> 10));
            g_log(line);
        }
    } else if (prep->isTroops) {
        troops = std::move(prep->cache);
    } else if (prep->isCommon) {
        common = std::move(prep->cache);
    } else if (prep->hasMap) {
        maps.add(std::move(prep->map), kMapLists);
    } else {
        maps.forget(prep->path);
    }
    if (prep->hasCache && g_log) {
        const EventListCache &c = prep->isTroops ? troops : common;
        char line[320];
        std::snprintf(line, sizeof(line), "[lazy-json] stored %u/%u lists %uKB in %.1fms %s\n",
                      (unsigned)c.count(), (unsigned)(prep->offs.size() / 2),
                      (unsigned)(c.size() >> 10), prep->cacheUs / 1000.0, prep->path.c_str());
        g_log(line);
    }

    JSValue result = JS_UNDEFINED;
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue reg = JS_GetPropertyStr(ctx, global, "__hrpgLazyJsonRegister");
    if (JS_IsFunction(ctx, reg)) {
        JSValue cut = prep->cut.size() >= 256 * 1024
            ? JS_V8_NewExternalStringUtf8(ctx, prep->cut.data(), prep->cut.size())
            : JS_NewStringLen(ctx, prep->cut.data(), prep->cut.size());
        JSValue full = JS_UNDEFINED;
        if (allowFullText && data && n >= kMinText)
            full = JS_V8_NewExternalStringUtf8Try(ctx, data, n);
        if (JS_IsException(full)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            full = JS_UNDEFINED;
        }
        if (!JS_IsException(cut) && !JS_IsUndefined(cut)) {
            JSValue arr = JS_NewArray(ctx);
            for (size_t j = 0; j < prep->offs.size(); ++j)
                JS_SetPropertyUint32(ctx, arr, (uint32_t)j, JS_NewFloat64(ctx, prep->offs[j]));
            JSValue args[7] = {JS_DupValue(ctx, full), JS_DupValue(ctx, cut),
                               JS_NewString(ctx, prep->path.c_str()), arr,
                               JS_NewInt32(ctx, (int32_t)n), JS_NewInt32(ctx, dictId),
                               JS_NewInt32(ctx, (int32_t)prep->bom)};
            JSValue r = JS_Call(ctx, reg, global, 7, args);
            const bool ok = !JS_IsException(r);
            if (!ok) JS_FreeValue(ctx, JS_GetException(ctx));
            JS_FreeValue(ctx, r);
            for (JSValue &a : args) JS_FreeValue(ctx, a);
            if (ok) {
                if (dictId >= 0 && JS_IsUndefined(full) && g_dictStores[(size_t)dictId]) {
                    g_dictStores[(size_t)dictId]->sentinelIssued = true;
                }
                result = JS_DupValue(ctx, JS_IsUndefined(full) ? cut : full);
                ++g_stats.parses;
                g_stats.deferred += dictId >= 0
                    ? (uint32_t)g_dictStores[(size_t)dictId]->entries.size()
                    : (uint32_t)(prep->offs.size() / 2);
                if (g_log) {
                    char line[256];
                    std::snprintf(line, sizeof(line), "[lazy-json] %s response=%s %uKB->%uKB\n",
                                  prep->path.c_str(), JS_IsUndefined(full) ? "cut" : "full",
                                  (unsigned)(n >> 10), (unsigned)(prep->cut.size() >> 10));
                    g_log(line);
                }
            }
        } else if (JS_IsException(cut)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
        }
        JS_FreeValue(ctx, full);
        JS_FreeValue(ctx, cut);
    }
    JS_FreeValue(ctx, reg);
    JS_FreeValue(ctx, global);
    delete prep;
    return result;
}

void setEnabled(bool enabled) { g_enabled = enabled; }
Stats stats() { return g_stats; }
} // namespace lazy_json

namespace mv_natives {
void install(JSContext *, LogFn) {}
JSValue installSpriteNatives(JSContext *, JSValueConst) { return JS_UNDEFINED; }
JSValue installInterpNatives(JSContext *, JSValueConst) { return JS_UNDEFINED; }
int nativeSwitchValue(JSContext *, JSValueConst, JSValueConst) { return -1; }
int nativeVariableValue(JSContext *, JSValueConst, JSValueConst, JSValue &) { return -1; }
} // namespace mv_natives
