#pragma once
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <string>

// Flattens self-redefining obfuscated string-table lookup functions so callers
// that cached the function reference before the first call (e.g. `const a = _0x1c32;`
// before the rotation IIFE) do not re-create a closure and overwrite the function
// binding on every lookup.
//
// Variant 1 (memoized array getter):
//   function D(a, b) {
//       const arr = F();
//       return D = function(c, d) {
//           c = c - OFF;
//           let r = arr[c];
//           return r;
//       }, D(a, b);
//   }
// Verified against `function F(){ const V=[...]; F=function(){ return V; };`
// Rewritten to:
//   var __hrpg_st_<hash>;function D(a,b){return(__hrpg_st_<hash>||(__hrpg_st_<hash>=F()))[a-OFF];}
//
// Variant 2 (direct array binding):
//   function D(a, b) {
//       return D = function(c, d) {
//           c = c - OFF;
//           let r = ARR[c];
//           return r;
//       }, D(a, b);
//   }
// Verified against `(const|var|let) ARR=[`
// Rewritten to:
//   function D(a,b){return ARR[a-OFF];}
//
// Line count is preserved so stack traces keep original line numbers.
namespace string_lookup_flat {

namespace detail {

inline bool isWs(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline bool isIdStart(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}

inline bool isIdChar(char c) {
    return isIdStart(c) || (c >= '0' && c <= '9');
}

inline bool isHex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

inline void skipWs(const std::string &s, size_t &p) {
    while (p < s.size() && isWs(s[p])) ++p;
}

inline bool matchChar(const std::string &s, size_t &p, char ch) {
    skipWs(s, p);
    if (p < s.size() && s[p] == ch) {
        ++p;
        return true;
    }
    return false;
}

inline bool matchKw(const std::string &s, size_t &p, const char *kw) {
    skipWs(s, p);
    const size_t n = std::char_traits<char>::length(kw);
    if (p + n > s.size() || s.compare(p, n, kw) != 0) return false;
    if (p + n < s.size() && isIdChar(s[p + n])) return false;
    p += n;
    return true;
}

inline bool matchDeclKw(const std::string &s, size_t &p) {
    return matchKw(s, p, "const") || matchKw(s, p, "let") || matchKw(s, p, "var");
}

inline bool readObfId(const std::string &s, size_t &p, std::string &out) {
    skipWs(s, p);
    if (p + 4 > s.size() || s[p] != '_' || s[p + 1] != '0' || s[p + 2] != 'x') return false;
    size_t q = p + 3;
    while (q < s.size() && isHex(s[q])) ++q;
    if (q == p + 3) return false;
    if (q < s.size() && isIdChar(s[q])) return false;
    out.assign(s, p, q - p);
    p = q;
    return true;
}

inline bool readNumLiteral(const std::string &s, size_t &p, std::string &out) {
    skipWs(s, p);
    const size_t start = p;
    if (p + 2 < s.size() && s[p] == '0' && (s[p + 1] == 'x' || s[p + 1] == 'X')) {
        p += 2;
        const size_t h0 = p;
        while (p < s.size() && isHex(s[p])) ++p;
        if (p == h0) { p = start; return false; }
    } else if (p < s.size() && s[p] >= '0' && s[p] <= '9') {
        while (p < s.size() && s[p] >= '0' && s[p] <= '9') ++p;
    } else {
        return false;
    }
    if (p < s.size() && isIdChar(s[p])) { p = start; return false; }
    out.assign(s, start, p - start);
    return true;
}

inline bool expectExactId(const std::string &s, size_t &p, const std::string &want) {
    skipWs(s, p);
    if (p + want.size() > s.size() || s.compare(p, want.size(), want) != 0) return false;
    if (p + want.size() < s.size() && isIdChar(s[p + want.size()])) return false;
    p += want.size();
    return true;
}

inline bool isStatementBoundaryBefore(const std::string &s, size_t pos) {
    size_t i = pos;
    while (i > 0 && (s[i - 1] == ' ' || s[i - 1] == '\t' || s[i - 1] == '\r')) --i;
    if (i == 0) return true;
    const char prev = s[i - 1];
    return prev == ';' || prev == '}' || prev == '{' || prev == '\n';
}

inline bool hasSelfMemoizingArrayFn(const std::string &s, const std::string &fnName) {
    const std::string head = "function " + fnName;
    size_t pos = 0;
    while ((pos = s.find(head, pos)) != std::string::npos) {
        size_t p = pos + head.size();
        pos += head.size();
        if (p < s.size() && isIdChar(s[p])) continue;
        if (!matchChar(s, p, '(') || !matchChar(s, p, ')') || !matchChar(s, p, '{')) continue;
        if (!matchDeclKw(s, p)) continue;
        std::string arrVar;
        if (!readObfId(s, p, arrVar)) continue;
        if (!matchChar(s, p, '=') || !matchChar(s, p, '[')) continue;
        // Verify memoization `fnName = function() { return arrVar; }` appears after this point.
        const std::string memoNeedle = fnName + "=";
        size_t mp = p;
        while ((mp = s.find(memoNeedle, mp)) != std::string::npos) {
            size_t q = mp + memoNeedle.size();
            mp += memoNeedle.size();
            if (matchKw(s, q, "function") && matchChar(s, q, '(') && matchChar(s, q, ')') &&
                matchChar(s, q, '{') && matchKw(s, q, "return") &&
                expectExactId(s, q, arrVar) && matchChar(s, q, ';') && matchChar(s, q, '}')) {
                return true;
            }
        }
    }
    return false;
}

inline bool hasArrayBinding(const std::string &s, const std::string &arrName) {
    size_t pos = 0;
    while ((pos = s.find(arrName, pos)) != std::string::npos) {
        const bool boundLeft = (pos == 0 || !isIdChar(s[pos - 1]));
        const size_t after = pos + arrName.size();
        const bool boundRight = (after >= s.size() || !isIdChar(s[after]));
        if (boundLeft && boundRight) {
            // Check preceding decl keyword (const/var/let) and following `= [`
            size_t p = after;
            if (matchChar(s, p, '=') && matchChar(s, p, '[')) {
                size_t k = pos;
                while (k > 0 && isWs(s[k - 1])) --k;
                size_t ks = k;
                while (ks > 0 && isIdChar(s[ks - 1])) --ks;
                const std::string kw = s.substr(ks, k - ks);
                if (kw == "const" || kw == "var" || kw == "let") return true;
            }
        }
        pos = after;
    }
    return false;
}

inline uint32_t fnv1a(const std::string &s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

} // namespace detail

// Rewrites matching self-redefining string-table decoders in `text`.
// `key` (typically the plugin path) salts the deterministic cache variable name
// so different plugins cannot collide and V8 code cache keys stay stable.
// Returns the number of decoders flattened.
inline int flatten(std::string &text, const std::string &key = "") {
    if (text.find("function _0x") == std::string::npos) return 0;

    int count = 0;
    const uint32_t keyHash = detail::fnv1a(key);
    size_t searchPos = 0;
    const std::string needle = "function _0x";

    while ((searchPos = text.find(needle, searchPos)) != std::string::npos) {
        if (!detail::isStatementBoundaryBefore(text, searchPos)) {
            searchPos += needle.size();
            continue;
        }
        size_t p = searchPos + 8; // right after "function"
        std::string decName, p1, p2;
        if (!detail::readObfId(text, p, decName) ||
            !detail::matchChar(text, p, '(') ||
            !detail::readObfId(text, p, p1) ||
            !detail::matchChar(text, p, ',') ||
            !detail::readObfId(text, p, p2) ||
            !detail::matchChar(text, p, ')') ||
            !detail::matchChar(text, p, '{')) {
            searchPos += needle.size();
            continue;
        }

        // Check Variant 1: optional `const arrLocal = F();`
        size_t saved = p;
        bool isV1 = false;
        std::string arrLocal, getterFn;
        if (detail::matchDeclKw(text, p) &&
            detail::readObfId(text, p, arrLocal) &&
            detail::matchChar(text, p, '=') &&
            detail::readObfId(text, p, getterFn) &&
            detail::matchChar(text, p, '(') &&
            detail::matchChar(text, p, ')') &&
            detail::matchChar(text, p, ';')) {
            isV1 = true;
        } else {
            p = saved;
        }

        std::string q1, q2, offLit, resVar, directArr;
        if (!detail::matchKw(text, p, "return") ||
            !detail::expectExactId(text, p, decName) ||
            !detail::matchChar(text, p, '=') ||
            !detail::matchKw(text, p, "function") ||
            !detail::matchChar(text, p, '(') ||
            !detail::readObfId(text, p, q1) ||
            !detail::matchChar(text, p, ',') ||
            !detail::readObfId(text, p, q2) ||
            !detail::matchChar(text, p, ')') ||
            !detail::matchChar(text, p, '{') ||
            !detail::expectExactId(text, p, q1) ||
            !detail::matchChar(text, p, '=') ||
            !detail::expectExactId(text, p, q1) ||
            !detail::matchChar(text, p, '-') ||
            !detail::readNumLiteral(text, p, offLit) ||
            !detail::matchChar(text, p, ';') ||
            !detail::matchDeclKw(text, p) ||
            !detail::readObfId(text, p, resVar) ||
            !detail::matchChar(text, p, '=')) {
            searchPos += needle.size();
            continue;
        }

        if (isV1) {
            if (!detail::expectExactId(text, p, arrLocal)) {
                searchPos += needle.size();
                continue;
            }
        } else {
            if (!detail::readObfId(text, p, directArr)) {
                searchPos += needle.size();
                continue;
            }
        }

        if (!detail::matchChar(text, p, '[') ||
            !detail::expectExactId(text, p, q1) ||
            !detail::matchChar(text, p, ']') ||
            !detail::matchChar(text, p, ';') ||
            !detail::matchKw(text, p, "return") ||
            !detail::expectExactId(text, p, resVar) ||
            !detail::matchChar(text, p, ';') ||
            !detail::matchChar(text, p, '}') ||
            !detail::matchChar(text, p, ',') ||
            !detail::expectExactId(text, p, decName) ||
            !detail::matchChar(text, p, '(') ||
            !detail::expectExactId(text, p, p1) ||
            !detail::matchChar(text, p, ',') ||
            !detail::expectExactId(text, p, p2) ||
            !detail::matchChar(text, p, ')') ||
            !detail::matchChar(text, p, ';') ||
            !detail::matchChar(text, p, '}')) {
            searchPos += needle.size();
            continue;
        }

        // Verify the backing array source before rewriting.
        if (isV1) {
            if (!detail::hasSelfMemoizingArrayFn(text, getterFn)) {
                searchPos = p;
                continue;
            }
        } else {
            if (!detail::hasArrayBinding(text, directArr)) {
                searchPos = p;
                continue;
            }
        }

        size_t newlines = 0;
        for (size_t i = searchPos; i < p; ++i) {
            if (text[i] == '\n') ++newlines;
        }

        std::string repl;
        if (isV1) {
            char slot[64];
            snprintf(slot, sizeof(slot), "__hrpg_st_%08x_%d", (unsigned)keyHash, count);
            repl = "var ";
            repl += slot;
            repl += ";function ";
            repl += decName;
            repl += "(";
            repl += p1;
            repl += ",";
            repl += p2;
            repl += "){return(";
            repl += slot;
            repl += "||(";
            repl += slot;
            repl += "=";
            repl += getterFn;
            repl += "()))[";
            repl += p1;
            repl += "-";
            repl += offLit;
            repl += "];}";
        } else {
            repl = "function ";
            repl += decName;
            repl += "(";
            repl += p1;
            repl += ",";
            repl += p2;
            repl += "){return ";
            repl += directArr;
            repl += "[";
            repl += p1;
            repl += "-";
            repl += offLit;
            repl += "];}";
        }
        repl.append(newlines, '\n');

        text.replace(searchPos, p - searchPos, repl);
        searchPos += repl.size();
        ++count;
    }

    return count;
}

} // namespace string_lookup_flat
