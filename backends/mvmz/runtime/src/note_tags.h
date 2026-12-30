#pragma once
// Makes the loops that read note tags quicker.
//
// Most MV plugins read the notes of the whole database while the game starts,
// each with its own copy of the same loop:
//
//     var notedata = obj.note.split(/[\r\n]+/);
//     for (var i = 0; i < notedata.length; i++) {
//       var line = notedata[i];
//       if (line.match(note1)) { ...            // note1 = /<(?:MY TAG)>/i
//       } else if (line.match(note2)) { ...
//
// Karryn's Prison cuts the same 2,160 notes up 53,587 times and makes 5.6
// million matches, of which 0.4% find something. Nearly all of those patterns
// need a "<" and two certain characters after it. run() turns the loop into
//
//     var notedata = __hrpgNoteLines(obj.note);
//     for (var i = 0; i < notedata.length; i++) {
//       var line = notedata[i],line$lt=notedata.$lt[i];
//       if (line$lt&133&&line.match(note1)) { ...
//
// where the lines of a note are kept while the game starts, and $lt has a bit
// for the two characters after each "<" of a line (kAny: it has a "<" at all).
// The number in a test has the bits its pattern can start with, so a line with
// none of them cannot match. A failed match changes nothing a script can see (these
// patterns are not global or sticky), so leaving it out does the same.
//
// Only a function without functions inside is changed, only when every use of
// its lines is one of those above, and only for patterns that cannot match
// without a "<". An eval() of a tag's value is taken for what it is used for, a
// number or a condition, not for something that changes the loop's own
// variables. Line numbers stay as they are.
#include "script_compact.h"
#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace note_tags {

// The engine's part, run once before the first changed script.
static const char kHelper[] =
    "(function(){var kept=new Map(),size=0,timer=false,cut=/[\\r\\n]+/;"
    "Object.defineProperty(globalThis,'__hrpgNoteLines',{value:function(note){"
    "var lines=kept.get(note);if(lines!==undefined){if(lines.$cut)cut.test(lines.$cut);return lines;}"
    "lines=note.split(cut);"
    "if(typeof note!=='string')return mark(lines);"
    "lines.$cut=lines.length>1?RegExp.lastMatch:'';"  // cutting leaves RegExp.$1 and the like behind
    "mark(lines);"
    "if(size>200000){kept.clear();size=0;}"
    "kept.set(note,lines);size+=lines.length;"
    "if(!timer&&typeof setTimeout==='function'){timer=true;setTimeout(function(){timer=false;kept.clear();size=0;},3000);}"
    "return lines;}});"
    "function mark(lines){var lt=[];for(var i=0;i<lines.length;i++){var s=lines[i],bits=0;"
    "if(typeof s!=='string')bits=1073741823;"
    "else for(var j=s.indexOf('<');j>=0;j=s.indexOf('<',j+1)){bits|=536870912;"
    "if(j+2<s.length){var a=s.charCodeAt(j+1),b=s.charCodeAt(j+2);"
    "if(a>64&&a<91)a+=32;if(b>64&&b<91)b+=32;bits|=1<<(a*7+b)%29;}}"
    "lt.push(bits);}lines.$lt=lt;return lines;}"
    "})()";

struct Stats { unsigned functions = 0, splits = 0, matches = 0; };

// Bits of $lt: 0-28 for two characters after a "<" (upper case as lower case),
// 29 for any "<". All of them fit a small integer of a 32-bit V8.
enum : uint32_t { kAny = 1u << 29, kAll = (1u << 30) - 1 };
inline uint32_t pairBit(int a, int b) {
    if (a >= 'A' && a <= 'Z') a += 32;
    if (b >= 'A' && b <= 'Z') b += 32;
    return 1u << (a * 7 + b) % 29;
}

// What a regular expression needs of a line: the bits of which a line it
// matches has at least one, or 0 when it can match without a "<" or when a
// failed match could leave a trace.
class Needs {
public:
    Needs(const char *re, size_t n) : re_(re), end_(n) {}

    uint32_t bits() {
        while (end_ > 1 && re_[end_ - 1] != '/') {
            const char f = re_[--end_];
            if (f != 'i' && f != 'm' && f != 's') return 0;
        }
        if (end_ < 3) return 0;
        --end_;  // the closing "/"
        uint32_t best = 0;
        int depth = 0;
        for (size_t i = 1; i < end_; ++i) {
            const char c = re_[i];
            if (c == '[') { i = classEnd(i); continue; }
            if (c == '(') { ++depth; continue; }
            if (c == ')') { --depth; continue; }
            if (c == '|' && depth == 0) return 0;
            if (c == '\\') ++i;
            if (depth || i >= end_ || re_[i] != '<' || optional(i + 1)) continue;
            uint32_t b = 0;
            if (at(i + 1) == '+' || !pairs(i + 1, b)) b = kAll;
            if (!best || best == kAll) best = b;
        }
        return best;
    }

private:
    int at(size_t i) const { return i < end_ ? (uint8_t)re_[i] : -1; }
    bool optional(size_t i) const { return at(i) == '*' || at(i) == '?' || at(i) == '{'; }
    size_t classEnd(size_t i) const {
        for (++i; i < end_ && re_[i] != ']'; ++i) if (re_[i] == '\\') ++i;
        return i;
    }

    // One character that has to be there: its code and the place after it.
    bool character(size_t &i, int &c) const {
        c = at(i);
        if (c == '[') {  // "[ ]"
            c = at(i + 1);
            if (c < ' ' || c >= 128 || c == '^' || c == '\\' || c == ']' || at(i + 2) != ']') return false;
            i += 3;
        } else if (c == '\\') {
            c = at(i + 1);
            if (c <= ' ' || c >= 128 || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) return false;
            i += 2;
        } else {
            if (c < ' ' || c >= 128 || std::strchr("^$.*+?()]{}|/", c)) return false;
            ++i;
        }
        return !optional(i);
    }

    // The bits of the two characters that have to follow, starting at i; with
    // `first` set, that is the first one already.
    bool pairs(size_t i, uint32_t &b, int first = -1) const {
        if (at(i) == '(') {
            size_t k = i + 1;
            if (at(k) == '?') { if (at(k + 1) != ':') return false; k += 2; }
            int depth = 1;
            if (!pairs(k, b, first)) return false;
            for (; k < end_ && depth; ++k) {
                const char c = re_[k];
                if (c == '\\') ++k;
                else if (c == '[') k = classEnd(k);
                else if (c == '(') ++depth;
                else if (c == ')') --depth;
                else if (c == '|' && depth == 1 && !pairs(k + 1, b, first)) return false;
            }
            return depth == 0 && !optional(k);
        }
        int c;
        if (!character(i, c)) return false;
        if (first >= 0) { b |= pairBit(first, c); return true; }
        return at(i) != '+' && pairs(i, b, c);
    }

    const char *re_;
    size_t end_;
};
inline uint32_t needs(const std::string &re) { return Needs(re.data(), re.size()).bits(); }

class Rewriter {
public:
    Rewriter(const std::string &text, const std::vector<script_compact::Span> &spans)
        : t_(text), spans_(spans) {}

    // True when something was changed.
    bool run(std::string &out, Stats *stats = nullptr) {
        if (t_.find("$lt") != std::string::npos || t_.find("__hrpgNoteLines") != std::string::npos) return false;
        findFunctions();
        for (const Range &f : functions_) {
            tokens(f.from, f.to + 1);
            if (tk_.size() > 4 && !functionInside()) function(0, tk_.size() - 1);
        }
        if (edits_.empty()) return false;
        std::sort(edits_.begin(), edits_.end(), [](const Edit &a, const Edit &b) { return a.from < b.from; });
        out.clear();
        out.reserve(t_.size() + edits_.size() * 24);
        size_t at = 0;
        for (const Edit &e : edits_) {
            out.append(t_, at, e.from - at);
            out += e.with;
            at = e.to;
        }
        out.append(t_, at, std::string::npos);
        if (stats) *stats = stats_;
        return true;
    }

private:
    // kind: 'w' word or number, 'r' regular expression, 's' string or template, 'p' sign
    struct Token { size_t from, to; char kind; };
    struct Range { size_t from, to; };
    struct Edit { size_t from, to; std::string with; };

    static bool wordChar(uint8_t c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$' ||
               c == '\\' || c >= 0xC0;
    }

    size_t firstSpan(size_t from) const {
        return std::lower_bound(spans_.begin(), spans_.end(), from,
                                [](const script_compact::Span &s, size_t v) { return s.from < v; }) - spans_.begin();
    }

    void tokens(size_t i, const size_t n) {
        tk_.clear();
        size_t sp = firstSpan(i);
        while (i < n) {
            if (sp < spans_.size() && i == spans_[sp].from) {
                const auto &s = spans_[sp++];
                if (s.kind != 'c') tk_.push_back({s.from, s.to, s.kind == 'r' ? 'r' : 's'});
                i = s.to;
                continue;
            }
            const uint8_t c = (uint8_t)t_[i];
            if (c <= ' ' || c == 0xA0) { ++i; continue; }
            const size_t from = i;
            if (wordChar(c)) {
                while (i < n && wordChar((uint8_t)t_[i])) ++i;
                tk_.push_back({from, i, 'w'});
                continue;
            }
            static const char *const signs[] = {"===", "!==", "**=", "<<=", ">>=", "&&=", "||=", "??=", "...", "==", "!=",
                                                "=>", "&&", "||", "??", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=",
                                                "|=", "^=", "<=", ">=", "?."};
            size_t len = 1;
            if (i + 1 < n && std::strchr("=>&|?+-.*<", t_[i + 1]) && std::strchr("=!*<>&|?.+-/%^", (char)c))
                for (const char *s : signs) {
                    const size_t l = std::strlen(s);
                    if (t_.compare(i, l, s) == 0) { len = l; break; }
                }
            i += len;
            tk_.push_back({from, i, 'p'});
        }
    }

    bool is(size_t k, const char *s) const {
        if (k >= tk_.size()) return false;
        const Token &x = tk_[k];
        const size_t l = std::strlen(s);
        return x.kind != 's' && x.kind != 'r' && x.to - x.from == l && t_.compare(x.from, l, s) == 0;
    }
    std::string text(size_t k) const { return k < tk_.size() ? t_.substr(tk_[k].from, tk_[k].to - tk_[k].from) : ""; }
    bool word(size_t k) const { return k < tk_.size() && tk_[k].kind == 'w'; }
    bool name(size_t k) const {
        return word(k) && !(t_[tk_[k].from] >= '0' && t_[tk_[k].from] <= '9') &&
               t_.find('\\', tk_[k].from) >= tk_[k].to;
    }
    bool sameWord(size_t k, const std::string &w) const {
        return word(k) && tk_[k].to - tk_[k].from == w.size() && t_.compare(tk_[k].from, w.size(), w) == 0;
    }
    bool declares(size_t k) const { return is(k, "var") || is(k, "let") || is(k, "const"); }
    // The token after a statement's or a declaration's value.
    // Without a ";", a word that only starts a statement ends the one before.
    bool ends(size_t k) const {
        return is(k, ";") || is(k, ",") || is(k, "}") || declares(k) || is(k, "for") || is(k, "if") || is(k, "return");
    }
    // The declaration at k is not the body of an "if" or in the head of a loop.
    bool ownStatement(size_t k) const {
        return declares(k) && k && !is(k - 1, ")") && !is(k - 1, "(") && !is(k - 1, "else") && !is(k - 1, "do") && !is(k - 1, ":");
    }
    bool lineCut(size_t k) const {  // /[\r\n]+/
        return k < tk_.size() && tk_[k].kind == 'r' && isLineCut(tk_[k].from, tk_[k].to);
    }

    // The innermost "function ... (...) {...}" around each note cut into lines.
    void findFunctions() {
        std::vector<size_t> open;
        std::vector<Range> wanted;  // from: "{", to: 0 until its "}" is found
        size_t sp = 0;
        const char *const d = t_.data();
        for (size_t i = 0, n = t_.size(); i < n; ++i) {
            if (sp < spans_.size() && i == spans_[sp].from) {
                const auto &s = spans_[sp++];
                if (s.kind == 'r' && isLineCut(s.from, s.to)) {
                    for (size_t k = open.size(); k-- > 0;) {
                        if (!functionAt(open[k])) continue;
                        if (std::none_of(wanted.begin(), wanted.end(), [&](const Range &w) { return w.from == open[k]; }))
                            wanted.push_back({open[k], 0});
                        break;
                    }
                }
                i = s.to - 1;
                continue;
            }
            if (d[i] == '{') open.push_back(i);
            else if (d[i] == '}') {
                if (open.empty()) return;
                for (Range &w : wanted) if (w.from == open.back()) { w.to = i; functions_.push_back(w); }
                open.pop_back();
            }
        }
    }

    bool isLineCut(size_t from, size_t to) const {
        return to - from == 9 && (t_.compare(from, 9, "/[\\r\\n]+/") == 0 || t_.compare(from, 9, "/[\\n\\r]+/") == 0);
    }

    // Is the "{" at i the start of a "function name(a, b) {"?
    bool functionAt(size_t i) const {
        auto back = [&] { while (i && (uint8_t)t_[i - 1] <= ' ') --i; };
        back();
        if (!i || t_[--i] != ')') return false;
        while (i && t_[i - 1] != '(') {
            const uint8_t c = (uint8_t)t_[--i];
            if (!wordChar(c) && c > ' ' && c != ',') return false;  // names only
        }
        if (!i) return false;
        --i;
        back();
        size_t end = i;
        while (i && wordChar((uint8_t)t_[i - 1])) --i;
        if (t_.compare(i, end - i, "function") == 0) return true;
        back();
        end = i;
        while (i && wordChar((uint8_t)t_[i - 1])) --i;
        return t_.compare(i, end - i, "function") == 0;
    }

    // Any other function between the tokens' braces?
    bool functionInside() const {
        std::vector<size_t> round;
        size_t closed = 0;
        for (size_t k = 0; k < tk_.size(); ++k) {
            if (is(k, "function") || is(k, "=>") || is(k, "class")) return true;
            if (is(k, "(")) round.push_back(k);
            else if (is(k, ")")) { closed = round.empty() ? 0 : round.back(); if (!round.empty()) round.pop_back(); }
            else if (is(k, "{") && k && is(k - 1, ")") && closed) {
                const size_t h = closed - 1;  // the word before "("
                if (!(is(h, "if") || is(h, "for") || is(h, "while") || is(h, "switch") || is(h, "catch"))) return true;
            }
        }
        return false;
    }

    struct Lines { std::string name; bool ok; std::vector<Edit> cuts; };
    struct Line { std::string name; bool ok; std::vector<Edit> marks; std::vector<Range> valid; };  // valid: tokens after a declaration, in its block
    struct Pattern { std::string name; uint32_t bits; size_t from, to; };  // to: end of the block it is declared in

    template <class T> static T *find(std::vector<T> &v, const std::string &name) {
        for (T &x : v) if (x.name == name) return &x;
        return nullptr;
    }

    // "NAME = <value>.split(/[\r\n]+/)" at token k (the name), or the same as
    // "NAME = (<test>) ? <value>.split(/[\r\n]+/) : []": the edit, if it is one.
    bool cutAt(size_t k, size_t end, Edit &e) const {
        size_t v = k + 2;
        bool choice = false;
        if (is(v, "(")) {
            int depth = 0;
            for (; v < end; ++v) {
                if (is(v, "(")) ++depth;
                else if (is(v, ")") && --depth == 0) break;
            }
            if (!is(++v, "?")) return false;
            ++v;
            choice = true;
        }
        const size_t from = v;
        while (v < end && !(is(v, ".") && is(v + 1, "split") && is(v + 2, "("))) {
            if (!word(v) && !is(v, ".") && !is(v, "[") && !is(v, "]")) return false;
            ++v;
        }
        if (v == from || v >= end || !name(from) || !lineCut(v + 3) || !is(v + 4, ")")) return false;
        if (choice ? !(is(v + 5, ":") && is(v + 6, "[") && is(v + 7, "]") && ends(v + 8)) : !ends(v + 5)) return false;
        e = {tk_[from].from, tk_[v + 4].to, "__hrpgNoteLines(" + t_.substr(tk_[from].from, tk_[v].from - tk_[from].from) + ")"};
        return true;
    }

    void function(size_t a, size_t b) {
        std::vector<Lines> lines;
        std::vector<Line> line;
        std::vector<Pattern> patterns;
        std::vector<size_t> blockEnd(b - a + 1, b);
        {
            std::vector<size_t> open;
            for (size_t k = a; k <= b; ++k) {
                if (is(k, "arguments") || is(k, "with") || is(k, "debugger")) return;
                if (is(k, "{")) open.push_back(k);
                else if (is(k, "}") && !open.empty()) { blockEnd[open.back() - a] = k; open.pop_back(); }
            }
        }
        // What the function gives values to.
        std::vector<size_t> open;
        for (size_t k = a; k < b; ++k) {
            if (is(k, "{")) open.push_back(k);
            else if (is(k, "}")) open.pop_back();
            if (!name(k) || is(k - 1, ".") || !is(k + 1, "=")) continue;
            const std::string w = text(k);
            Edit e;
            if (cutAt(k, b, e)) {
                Lines *l = find(lines, w);
                if (!l) { lines.push_back({w, true, {}}); l = &lines.back(); }
                l->cuts.push_back(e);
            } else if (name(k + 2) && is(k + 3, "[") && word(k + 4) && is(k + 5, "]") && ends(k + 6) && ownStatement(k - 1)) {
                Line *l = find(line, w);
                if (!l) { line.push_back({w, true, {}, {}}); l = &line.back(); }
                l->marks.push_back({k + 2, k + 4, ""});
                l->valid.push_back({k, blockEnd[open.back() - a]});
            } else if (k + 2 < b && tk_[k + 2].kind == 'r') {
                Pattern *p = find(patterns, w);
                const bool ok = ownStatement(k - 1) && ends(k + 3);
                const uint32_t bits = ok ? needs(text(k + 2)) : 0;
                if (p) p->bits = p->bits && bits && k > p->from && k < p->to ? p->bits | bits : 0;
                else patterns.push_back({w, bits, k, blockEnd[open.back() - a]});
            }
        }
        if (lines.empty()) return;
        // Every use of them has to be one that is known.
        for (size_t k = a; k < b; ++k) {
            if (!name(k) || is(k - 1, ".")) continue;
            const std::string w = text(k);
            const bool changed = is(k - 1, "++") || is(k - 1, "--") || is(k - 1, "delete") || is(k - 1, "...");
            if (Lines *l = find(lines, w)) {
                Edit e;
                const bool cut = is(k + 1, "=") && cutAt(k, b, e);
                const bool length = is(k + 1, ".") && is(k + 2, "length") && !writes(k + 3);
                const bool item = is(k + 1, "[") && word(k + 2) && is(k + 3, "]") && !writes(k + 4) && !is(k + 4, "(");
                if (changed || !(cut || length || item)) l->ok = false;
            }
            if (Line *l = find(line, w)) {
                const bool given = is(k + 1, "=") && name(k + 2) && is(k + 3, "[") && word(k + 4) && is(k + 5, "]") &&
                                   ends(k + 6) && ownStatement(k - 1);
                if (changed || (!given && (writes(k + 1) || is(k + 1, "of") || is(k + 1, "in")))) l->ok = false;
            }
            if (Pattern *p = find(patterns, w)) {
                const bool given = is(k + 1, "=") && k + 2 < b && tk_[k + 2].kind == 'r';
                if (changed || (!given && (writes(k + 1) || is(k + 1, "of") || is(k + 1, "in"))) ||
                    (is(k + 1, ".") && is(k + 2, "compile"))) p->bits = 0;
            }
        }
        // A line can only be marked when its number stays below the length.
        for (Line &l : line) {
            for (Edit &m : l.marks) {
                const Lines *from = find(lines, text(m.from));
                const std::string at = text(m.to);
                bool bound = false;
                for (size_t k = a; from && k < b && !bound; ++k)
                    bound = sameWord(k, at) && is(k + 1, "<") && sameWord(k + 2, from->name) && is(k + 3, ".") && is(k + 4, "length");
                if (!from || !from->ok || !bound) { l.ok = false; break; }
                const size_t p = tk_[m.to + 1].to;
                m = {p, p, "," + l.name + "$lt=" + from->name + ".$lt[" + at + "]"};
            }
        }
        unsigned matches = 0;
        std::vector<Edit> tests;
        for (size_t k = a; k + 7 < b; ++k) {
            // if ( LINE . match ( PATTERN )   and then ")", "&&" or "||"
            if (!is(k, "if") || !is(k + 1, "(") || !name(k + 2) || !is(k + 3, ".") || !is(k + 4, "match") || !is(k + 5, "(") ||
                !is(k + 7, ")") || !(is(k + 8, ")") || is(k + 8, "&&") || is(k + 8, "||"))) continue;
            const Line *l = find(line, text(k + 2));
            if (!l || !l->ok) continue;
            if (std::none_of(l->valid.begin(), l->valid.end(), [&](const Range &v) { return k > v.from && k < v.to; })) continue;
            uint32_t bits;
            if (tk_[k + 6].kind == 'r') {
                bits = needs(text(k + 6));
            } else {
                const Pattern *p = find(patterns, text(k + 6));
                if (!p || k < p->from || k > p->to) continue;
                bits = p->bits;
            }
            if (!bits) continue;
            tests.push_back({tk_[k + 2].from, tk_[k + 2].from, l->name + "$lt&" + std::to_string(bits) + "&&"});
            ++matches;
        }
        unsigned cuts = 0;
        for (const Lines &l : lines) {
            if (!l.ok) continue;
            edits_.insert(edits_.end(), l.cuts.begin(), l.cuts.end());
            cuts += (unsigned)l.cuts.size();
        }
        if (!cuts) return;
        if (matches) {
            for (const Line &l : line) if (l.ok) edits_.insert(edits_.end(), l.marks.begin(), l.marks.end());
            edits_.insert(edits_.end(), tests.begin(), tests.end());
        }
        ++stats_.functions;
        stats_.splits += cuts;
        stats_.matches += matches;
    }

    bool writes(size_t k) const {
        static const char *const w[] = {"=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "**=", "<<=", ">>=",
                                        "&&=", "||=", "??=", "++", "--"};
        for (const char *s : w) if (is(k, s)) return true;
        return is(k, ">") && is(k + 1, ">=");  // ">>>="
    }

    const std::string &t_;
    const std::vector<script_compact::Span> &spans_;
    std::vector<Token> tk_;
    std::vector<Range> functions_;
    std::vector<Edit> edits_;
    Stats stats_;
};

// Cheap look before the work above.
inline bool worthALook(const char *s, size_t n) {
    const std::string_view text(s, n);
    return text.find("[\\r\\n]+/") != text.npos || text.find("[\\n\\r]+/") != text.npos;
}

}  // namespace note_tags
