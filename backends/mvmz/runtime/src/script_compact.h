#pragma once
// Makes a game script's text smaller before the engine keeps it.
//
// V8 holds the whole text of every script for as long as the game runs, two
// bytes per character as soon as one character is outside Latin-1. Karryn's
// Prison held 23 MB that way, of a 112 MB heap. compact() returns the same
// program as Latin-1 text:
//   - comments outside any brackets become their line breaks (line numbers
//     stay right, and no function's toString() can see them),
//   - characters outside Latin-1 become '?' in other comments and \uXXXX in
//     strings, templates, regular expressions and names.
// It returns false, and the caller keeps the original, for anything it is not
// sure about or when the result would not be smaller.
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace script_compact {

// A part of the result that is not code: a comment, a string, a template
// (with everything inside its ${...}) or a regular expression.
struct Span { size_t from, to; char kind; };  // kind: 'c' 's' 't' 'r'

// What a character can be. Whole runs of a kind are copied at once: this
// runs over every script at every start, on the Vita too.
enum : uint8_t { kPart = 1, kStart = 2, kSpace = 4, kStops = 8, kWide = 16 };  // kStops: may end or change a string
struct Kinds {
    uint8_t of[256] = {};
    constexpr Kinds() {
        for (int c = 'a'; c <= 'z'; ++c) of[c] = of[c - 32] = kPart | kStart;
        for (int c = '0'; c <= '9'; ++c) of[c] = kPart;
        of['_'] = of['$'] = kPart | kStart;
        for (char c : {' ', '\t', '\n', '\r', '\v', '\f'}) of[(int)c] |= kSpace;
        for (char c : {'"', '\'', '`', '\\', '\n', '\r', '$', '/', '[', ']'}) of[(int)c] |= kStops;
        for (int c = 0x80; c < 0x100; ++c) of[c] = kStops | kWide;
    }
};
inline constexpr Kinds kKinds{};

class Compactor {
public:
    Compactor(const char *s, size_t n, std::vector<Span> *spans = nullptr)
        : s_((const uint8_t *)s), n_(n), spans_(spans) {}

    bool run(std::string &out) {
        out_.resize(n_ + n_ / 16 + 64);
        to_ = &out_[0];
        if (n_ >= 3 && s_[0] == 0xEF && s_[1] == 0xBB && s_[2] == 0xBF) i_ = 3;
        if (!code(false) || !stack_.empty()) return false;
        out_.resize(size());
        out.swap(out_);
        return true;
    }

    // Bytes V8 needs for the original text.
    static size_t originalBytes(const char *s, size_t n) {
        size_t units = 0; bool wide = false;
        for (size_t i = 0; i < n; ++i) {
            for (size_t w; i + sizeof w <= n; i += sizeof w, units += sizeof w) {  // plain text, a word at a time
                memcpy(&w, s + i, sizeof w);
                if (w & (size_t)0x8080808080808080ull) break;
            }
            if (i >= n) break;
            const uint8_t c = (uint8_t)s[i];
            if ((c & 0xC0) == 0x80) continue;
            units += c >= 0xF0 ? 2 : 1;
            wide = wide || c >= 0xC4;
        }
        return wide ? units * 2 : units;
    }

private:
    enum Prev { kNone, kValue, kOperator, kCloseBrace };

    static bool idStart(uint8_t c) { return kKinds.of[c] & kStart; }
    static bool idPart(uint8_t c) { return kKinds.of[c] & kPart; }

    // Copies up to the next character of one of these kinds (While: up to the
    // first that is of none of them).
    void copyUntil(uint8_t kinds, size_t end) {
        const uint8_t *s = s_ + i_, *const e = s_ + end;
        char *to = to_;
        for (; s < e && !(kKinds.of[*s] & kinds); ++s) *to++ = (char)*s;
        to_ = to;
        i_ = (size_t)(s - s_);
    }
    void copyWhile(uint8_t kinds) {
        const uint8_t *s = s_ + i_, *const e = s_ + n_;
        char *to = to_;
        for (; s < e && (kKinds.of[*s] & kinds); ++s) *to++ = (char)*s;
        to_ = to;
        i_ = (size_t)(s - s_);
    }
    // A value cannot end with one of these words.
    static bool beforeValue(std::string_view w) {
        if (w.size() < 2 || w.size() > 10) return false;
        switch (w[0]) {
        case 'r': return w == "return";
        case 't': return w == "typeof" || w == "throw";
        case 'i': return w == "in" || w == "instanceof";
        case 'o': return w == "of";
        case 'n': return w == "new";
        case 'd': return w == "do" || w == "delete" || w == "default";
        case 'v': return w == "void";
        case 'c': return w == "case";
        case 'e': return w == "else" || w == "extends";
        case 'y': return w == "yield";
        case 'a': return w == "await";
        default: return false;
        }
    }

    bool part(bool (Compactor::*read)(), char kind) {
        const size_t from = size();
        ++depth_;
        const bool ok = (this->*read)();
        if (--depth_ == 0 && ok && spans_) spans_->push_back({from, size(), kind});
        return ok;
    }
    bool quotedHere() { return quoted(s_[i_]); }

    int at(size_t k) const { return i_ + k < n_ ? s_[i_ + k] : -1; }
    size_t size() const { return (size_t)(to_ - out_.data()); }
    // out_ always has room for the rest of the script as it is: only escape()
    // writes more than it reads, and makes room.
    void latin(uint32_t cp) { *to_++ = (char)(uint8_t)cp; }

    // Decodes one character at i_ and steps over it.
    bool next(uint32_t &cp) {
        const uint8_t c = s_[i_];
        if (c < 0x80) { cp = c; ++i_; return true; }
        const int k = c >= 0xF0 && c <= 0xF4 ? 3 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : 0;
        if (!k || i_ + k >= n_) return false;
        cp = c & (k == 1 ? 0x1F : k == 2 ? 0x0F : 0x07);
        for (int j = 1; j <= k; ++j) {
            if ((s_[i_ + j] & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (s_[i_ + j] & 0x3F);
        }
        static const uint32_t least[4] = {0, 0x80, 0x800, 0x10000};
        if (cp < least[k] || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) return false;
        i_ += (size_t)k + 1;
        return true;
    }

    void escape(uint32_t cp) {
        static const char hex[] = "0123456789abcdef";
        auto unit = [&](uint32_t u) {
            const char e[6] = {'\\', 'u', hex[u >> 12 & 15], hex[u >> 8 & 15], hex[u >> 4 & 15], hex[u & 15]};
            memcpy(to_, e, 6);
            to_ += 6;
        };
        const size_t used = size();
        if (out_.size() - used < n_ - i_ + 32) {
            out_.resize(used + (n_ - i_) + n_ / 4 + 64);
            to_ = &out_[used];
        }
        if (cp >= 0x10000) { cp -= 0x10000; unit(0xD800 + (cp >> 10)); unit(0xDC00 + (cp & 0x3FF)); }
        else unit(cp);
    }

    bool comment() {
        const bool block = at(1) == '*', keep = !stack_.empty();
        const size_t from = i_;
        if (block) {
            i_ += 2;
            for (;; ++i_) {
                if (i_ + 1 >= n_) return false;
                if (s_[i_] == '*' && s_[i_ + 1] == '/') { i_ += 2; break; }
            }
        } else {
            while (i_ < n_ && s_[i_] != '\n' && s_[i_] != '\r') ++i_;
        }
        const size_t end = i_;
        i_ = from;
        if (!keep) {
            if (block) latin(' ');
            for (; i_ < end; ++i_) {
                const uint8_t c = s_[i_];
                if (c == '\n' || c == '\r') latin(c);
                else if (c == 0xE2 && at(1) == 0x80 && (at(2) == 0xA8 || at(2) == 0xA9)) return false;  // these end a line
            }
            return true;
        }
        while (copyUntil(kWide, end), i_ < end) {
            uint32_t cp;
            if (!next(cp)) return false;
            if (cp == 0x2028 || cp == 0x2029) return false;  // these end a line
            latin(cp < 0x100 ? cp : '?');
        }
        return true;
    }

    bool quoted(uint8_t q) {
        latin(q); ++i_;
        while (copyUntil(kStops, n_), i_ < n_) {
            uint32_t cp;
            if (s_[i_] == '\\') {
                ++i_;
                if (i_ >= n_ || !next(cp)) return false;
                if (cp == 0x2028 || cp == 0x2029) return false;
                if (cp >= 0x100) { escape(cp); continue; }  // "\X" is X
                latin('\\'); latin(cp);
                if (cp == '\r' && at(0) == '\n') { latin('\n'); ++i_; }
                continue;
            }
            if (!next(cp)) return false;
            if (cp == q) { latin(cp); return true; }
            if (cp == '\n' || cp == '\r') return false;
            if (cp >= 0x100) escape(cp); else latin(cp);
        }
        return false;
    }

    bool regex() {
        latin('/'); ++i_;
        bool set = false;
        while (copyUntil(kStops, n_), i_ < n_) {
            uint32_t cp;
            if (s_[i_] == '\\') {
                ++i_;
                if (i_ >= n_ || !next(cp) || cp == '\n' || cp == '\r' || cp == 0x2028 || cp == 0x2029) return false;
                if (cp >= 0x100) { escape(cp); continue; }
                latin('\\'); latin(cp);
                continue;
            }
            if (!next(cp) || cp == '\n' || cp == '\r' || cp == 0x2028 || cp == 0x2029) return false;
            if (cp >= 0x100) { escape(cp); continue; }
            latin(cp);
            if (cp == '[') set = true;
            else if (cp == ']') set = false;
            else if (cp == '/' && !set) {
                while (i_ < n_ && idPart(s_[i_])) latin(s_[i_++]);
                return true;
            }
        }
        return false;
    }

    bool templ() {
        latin('`'); ++i_;
        while (copyUntil(kStops, n_), i_ < n_) {
            uint32_t cp;
            if (s_[i_] == '$' && at(1) == '{') {
                latin('$'); latin('{'); i_ += 2;
                stack_.push_back('$');
                if (!code(true)) return false;
                continue;
            }
            if (s_[i_] == '\\') {
                ++i_;
                if (i_ >= n_ || !next(cp) || cp == 0x2028 || cp == 0x2029) return false;
                if (cp >= 0x100) { escape(cp); continue; }
                latin('\\'); latin(cp);
                continue;
            }
            if (!next(cp)) return false;
            if (cp == '`') { latin(cp); return true; }
            if (cp >= 0x100) escape(cp); else latin(cp);
        }
        return false;
    }

    bool word(Prev &prev) {
        const size_t from = size();
        const bool member = prevDot_;
        while (copyWhile(kPart), i_ < n_) {
            if (s_[i_] == '\\') return false;
            if (s_[i_] < 0x80) break;
            const size_t mark = i_;
            uint32_t cp;
            if (!next(cp) || cp >= 0x10000) return false;
            if (cp == 0x3000 || cp == 0xFEFF || cp == 0xA0 || (cp >= 0x2000 && cp <= 0x206F)) { i_ = mark; break; }
            if (cp >= 0x100) escape(cp); else latin(cp);
        }
        if (size() == from) return false;
        const std::string_view w(out_.data() + from, size() - from);
        prev = !member && beforeValue(w) ? kOperator : kValue;
        head_ = !member && (w == "if" || w == "while" || w == "for" || w == "with");
        if (!member && (w == "of" || w == "yield" || w == "await")) unsure_ = true;  // names in old scripts
        return true;
    }

    // Up to the end, or to the "}" that ends a template's ${...}.
    bool code(bool inTemplate) {
        Prev prev = kNone;
        const size_t base = stack_.size();
        while (i_ < n_) {
            const uint8_t c = s_[i_];
            if (kKinds.of[c] & kSpace) { copyWhile(kSpace); continue; }
            if (c == '/' && (at(1) == '/' || at(1) == '*')) { if (!part(&Compactor::comment, 'c')) return false; continue; }
            const bool unsure = unsure_;
            unsure_ = false;
            if (c == '/') {
                if (prev == kCloseBrace || unsure) return false;  // a regular expression or a division?
                if (prev == kValue) { latin(c); ++i_; prev = kOperator; }
                else { if (!part(&Compactor::regex, 'r')) return false; prev = kValue; }
                prevDot_ = false; head_ = false;
                continue;
            }
            if (c == '"' || c == '\'') { if (!part(&Compactor::quotedHere, 's')) return false; prev = kValue; prevDot_ = false; head_ = false; continue; }
            if (c == '`') {
                if (prev == kValue || prev == kCloseBrace || unsure) return false;  // a tag function could see the raw text
                if (!part(&Compactor::templ, 't')) return false;
                prev = kValue; prevDot_ = false; head_ = false;
                continue;
            }
            if (c >= '0' && c <= '9') {
                while (i_ < n_ && (idPart(s_[i_]) || (s_[i_] == '.' && !dotDone_))) {
                    if (s_[i_] == '.') dotDone_ = true;
                    latin(s_[i_++]);
                }
                dotDone_ = false;
                prev = kValue; prevDot_ = false; head_ = false;
                continue;
            }
            if (idStart(c) || c >= 0x80) {
                if (c >= 0x80) {
                    const size_t mark = i_;
                    uint32_t cp;
                    if (!next(cp)) return false;
                    if (cp == 0x3000 || cp == 0xFEFF || cp == 0xA0) { latin(' '); unsure_ = unsure; continue; }
                    if (cp < 0xC0 || (cp >= 0x2000 && cp <= 0x206F)) return false;
                    i_ = mark;
                }
                if (!word(prev)) return false;
                prevDot_ = false;
                continue;
            }
            if (c == '\\') return false;
            if (c == '<' && at(1) == '!' && at(2) == '-' && at(3) == '-') return false;
            if (c == '-' && at(1) == '-' && at(2) == '>') return false;
            latin(c); ++i_;
            const bool dot = c == '.' && at(0) != '.' && !(prevDot_ && prev == kOperator);
            if (c == '(') {
                stack_.push_back(head_ ? 'h' : '(');
                prev = kOperator;
            } else if (c == '[' || c == '{') {
                stack_.push_back((char)c);
                prev = kOperator;
            } else if (c == ')' || c == ']' || c == '}') {
                if (stack_.empty()) return false;
                const char open = stack_.back();
                if (c == '}' && open == '$') {
                    if (!inTemplate || stack_.size() != base) return false;
                    stack_.pop_back();
                    prevDot_ = false; head_ = false;
                    return true;
                }
                if (c == ')' ? open != '(' && open != 'h' : c == ']' ? open != '[' : open != '{') return false;
                stack_.pop_back();
                prev = c == '}' ? kCloseBrace : c == ')' && open == 'h' ? kOperator : kValue;
            } else if ((c == '+' || c == '-') && at(0) == c) {
                latin(c); ++i_;  // x++ / y is a division, ++/x/ is not a program
                if (prev != kValue) prev = kOperator;
            } else {
                prev = kOperator;
            }
            prevDot_ = dot;
            head_ = false;
        }
        return !inTemplate;
    }

    const uint8_t *s_;
    size_t n_, i_ = 0;
    std::vector<Span> *spans_;
    int depth_ = 0;
    std::string out_;
    char *to_ = nullptr;  // where the next character goes
    std::vector<char> stack_;
    bool head_ = false;  // after "if", "while", "for" or "with"
    bool prevDot_ = false, unsure_ = false, dotDone_ = false;
};

// `out` is Latin-1 (one byte per character).
inline bool compact(const char *s, size_t n, std::string &out, std::vector<Span> *spans = nullptr) {
    if (!Compactor(s, n, spans).run(out)) return false;
    return out.size() + 256 < Compactor::originalBytes(s, n);
}

}  // namespace script_compact
