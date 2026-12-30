#pragma once
// Font files as games ship them: TrueType/OpenType as is, WOFF unpacked (the
// default fonts of RPG Maker MZ are WOFF), and the faces a stylesheet declares.
#include <zlib.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace font_file {

inline uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
inline uint32_t be16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }

// WOFF 1.0 -> the TrueType/OpenType file it wraps. False: damaged.
inline bool unpackWoff(const std::vector<uint8_t> &in, std::vector<uint8_t> &out) {
    if (in.size() < 44 || memcmp(in.data(), "wOFF", 4) != 0) return false;
    const uint32_t tables = be16(&in[12]);
    if (tables == 0 || tables > 256 || in.size() < 44 + (size_t)tables * 20) return false;
    size_t total = 12 + (size_t)tables * 16;
    for (uint32_t i = 0; i < tables; ++i) {
        const uint8_t *e = &in[44 + i * 20];
        const uint64_t offset = be32(e + 4), packed = be32(e + 8), size = be32(e + 12);
        if (packed > size || offset + packed > in.size() || size > (64u << 20)) return false;
        total += (size_t)((size + 3) & ~3ull);
        if (total > (64u << 20)) return false;
    }
    out.assign(total, 0);
    memcpy(&out[0], &in[4], 4);          // flavor
    memcpy(&out[4], &in[12], 2);         // table count
    uint32_t range = 1, selector = 0;
    while (range * 2 <= tables) { range *= 2; ++selector; }
    auto put16 = [&](size_t at, uint32_t v) { out[at] = (uint8_t)(v >> 8); out[at + 1] = (uint8_t)v; };
    auto put32 = [&](size_t at, uint32_t v) { put16(at, v >> 16); put16(at + 2, v & 0xffff); };
    put16(6, range * 16);
    put16(8, selector);
    put16(10, (tables - range) * 16);
    size_t at = 12 + (size_t)tables * 16;
    for (uint32_t i = 0; i < tables; ++i) {
        const uint8_t *e = &in[44 + i * 20];
        const uint32_t offset = be32(e + 4), packed = be32(e + 8), size = be32(e + 12);
        const size_t rec = 12 + (size_t)i * 16;
        memcpy(&out[rec], e, 4);         // tag
        memcpy(&out[rec + 4], e + 16, 4);// checksum
        put32(rec + 8, (uint32_t)at);
        put32(rec + 12, size);
        if (packed == size) {
            if (size) memcpy(&out[at], &in[offset], size);
        } else {
            uLongf got = size;
            if (uncompress(&out[at], &got, &in[offset], packed) != Z_OK || got != size) return false;
        }
        at += (size + 3) & ~(size_t)3;
    }
    return true;
}

// The file's TrueType/OpenType bytes, or empty when it is not a usable font:
// stb_truetype trusts what it is given and runs off the end of anything else.
inline std::vector<uint8_t> read(const std::string &path) {
    std::vector<uint8_t> bytes;
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return bytes;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size > 64 && size < (64 << 20)) {   // a folder opens too, with size LONG_MAX
        bytes.resize((size_t)size);
        if (fread(bytes.data(), 1, (size_t)size, f) != (size_t)size) bytes.clear();
    }
    fclose(f);
    if (bytes.empty()) return bytes;
    if (memcmp(bytes.data(), "wOFF", 4) == 0) {
        std::vector<uint8_t> font;
        if (!unpackWoff(bytes, font)) font.clear();
        bytes.swap(font);
        if (bytes.size() <= 64) { bytes.clear(); return bytes; }
    }
    const uint32_t kind = be32(bytes.data());
    if (kind != 0x00010000u && kind != 0x4F54544Fu /*OTTO*/ && kind != 0x74727565u /*true*/ &&
        kind != 0x74746366u /*ttcf*/ && kind != 0x74797031u /*typ1*/) bytes.clear();
    return bytes;
}

// %20 and the like in a URL.
inline std::string unescape(const std::string &s) {
    auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; };
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0) {
            out += (char)(hex(s[i + 1]) * 16 + hex(s[i + 2]));
            i += 2;
        } else out += s[i];
    }
    return out;
}

struct Face { std::string family, url; };

// Every @font-face rule of a stylesheet that names a family and a file.
inline std::vector<Face> cssFaces(const std::string &css) {
    std::vector<Face> faces;
    std::string low = css;
    for (char &c : low) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    for (size_t p = 0; (p = low.find("/*", p)) != std::string::npos;) {   // commented-out rules
        size_t e = low.find("*/", p + 2);
        e = e == std::string::npos ? low.size() : e + 2;
        for (size_t i = p; i < e; ++i) low[i] = ' ';
        p = e;
    }
    auto clean = [](std::string s) {
        const char *skip = " \t\r\n'\"";
        const size_t a = s.find_first_not_of(skip), b = s.find_last_not_of(skip);
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    for (size_t p = 0; (p = low.find("@font-face", p)) != std::string::npos;) {
        const size_t open = low.find('{', p), end = open == std::string::npos ? open : low.find('}', open);
        if (end == std::string::npos) break;
        p = end;
        Face face;
        size_t at = low.find("font-family", open);
        if (at < end && (at = low.find(':', at)) < end) {
            const size_t stop = std::min(low.find(';', at), end);
            face.family = clean(css.substr(at + 1, stop - at - 1));
        }
        // The first file in a format we read; a rule may offer several.
        for (at = open; (at = low.find("url(", at)) < end;) {
            const size_t stop = low.find(')', at);
            if (stop >= end) break;
            std::string url = clean(css.substr(at + 4, stop - at - 4));
            url = unescape(url.substr(0, url.find_first_of("?#")));
            std::string ext = url.substr(std::min(url.size(), url.rfind('.')));
            for (char &c : ext) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
            if (ext != ".eot" && ext != ".svg" && ext != ".woff2") { face.url = url; break; }
            at = stop;
        }
        if (!face.family.empty() && !face.url.empty()) faces.push_back(face);
    }
    return faces;
}

} // namespace font_file
