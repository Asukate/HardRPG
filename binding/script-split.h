#pragma once
/* Splits a very large data script so that it can be compiled in pieces.
 *
 * Some games keep all their dialogue as one hash literal in a script: Monster
 * Girl Quest Paradox has a 16 MB section that is a single constant (issue 134).
 * Compiling it needs about nine times its size at once, more than the Vita has.
 *
 *   module A::B          module A::B; C = {}
 *     C = {              end
 *       1 => {...},      module A::B; C.update({ 1 => {...},
 *       2 => {...},  =>  })
 *     }                  end
 *   end                  module A::B; C.update({ 2 => {...}, ...
 *
 * Hash#update keeps the literal's order and lets a later duplicate key win, as
 * the literal does. Only scripts of this shape are split: module or class
 * lines, comments, and constants that are hash literals. Other code after the
 * constants (`C[701] = C[703]`) runs unchanged as one last piece. Anything else
 * the scanner does not know for certain makes it give up, and the script is
 * then run whole as before. */
#include <cctype>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

namespace ScriptSplit {
struct Piece {
    std::string before;      /* goes in front of the text, on its first line */
    size_t from = 0, to = 0; /* text taken from the script */
    std::string after;
    int line = 1;            /* line number of `from` in the script */
};

class Splitter {
public:
    Splitter(const char *source, size_t length, size_t pieceBytes)
        : s(source), n(length), pieceBytes(pieceBytes) {}

    /* False: not a script this can split; `out` is then meaningless. */
    bool run(std::vector<Piece> &out) {
        if (n >= 3 && !memcmp(s, "\xEF\xBB\xBF", 3))
            at = 3;
        size_t constants = 0;
        for (;;) {
            if (!blank(true))
                return false;
            if (at >= n)
                return opened.empty() && constants > 0;
            if (word("module") || word("class")) {
                const bool module = s[at] == 'm';
                const size_t from = at;
                at += module ? 6 : 5;
                spaces();
                if (!constantPath())
                    return false;
                /* `class A < B` could not be reopened the same way without
                 * naming B again; that is what the copied line does. */
                spaces();
                if (!module && at < n && s[at] == '<' && at + 1 < n && s[at + 1] != '<') {
                    ++at;
                    spaces();
                    if (!constantPath())
                        return false;
                }
                opened.push_back(std::string(s + from, at - from));
                if (!endOfStatement())
                    return false;
            } else if (word("end")) {
                if (opened.empty())
                    return false;
                opened.pop_back();
                at += 3;
                if (!endOfStatement())
                    return false;
            } else if (std::isupper((unsigned char)s[at])) {
                const size_t from = at, pieces = out.size();
                const int fromLine = line;
                if (constant(out)) {
                    ++constants;
                    continue;
                }
                if (out.size() != pieces)
                    return false;
                at = from;
                line = fromLine;
                return constants > 0 && rest(out);
            } else {
                return constants > 0 && rest(out);
            }
        }
    }

private:
    const char *s;
    const size_t n, pieceBytes;
    size_t at = 0;
    int line = 1;
    std::vector<std::string> opened;

    static bool ident(char c) { return std::isalnum((unsigned char)c) || c == '_' || (c & 0x80); }
    bool word(const char *w) const {
        const size_t k = strlen(w);
        return n - at >= k && !memcmp(s + at, w, k) && (at + k == n || !ident(s[at + k]));
    }
    void spaces() {
        while (at < n && (s[at] == ' ' || s[at] == '\t' || s[at] == '\r'))
            ++at;
    }
    bool constantPath() {
        for (;;) {
            if (at >= n || !std::isupper((unsigned char)s[at]))
                return false;
            while (at < n && ident(s[at]))
                ++at;
            if (n - at < 2 || s[at] != ':' || s[at + 1] != ':')
                return true;
            at += 2;
        }
    }
    /* Spaces, line ends and comments. A magic comment that changes what a
     * literal means would be lost in the later pieces. */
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
            } else if (c == '=' && (at == 0 || s[at - 1] == '\n') && n - at > 6 && !memcmp(s + at, "=begin", 6) &&
                       std::isspace((unsigned char)s[at + 6])) {
                for (;;) {
                    while (at < n && s[at] != '\n')
                        ++at;
                    if (at >= n)
                        return false;
                    ++at;
                    ++line;
                    if (n - at >= 4 && !memcmp(s + at, "=end", 4) &&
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
    std::string open() const {
        std::string text;
        for (const std::string &o : opened)
            text += o + "; ";
        return text;
    }
    std::string close() const {
        std::string text;
        for (size_t i = 0; i < opened.size(); ++i)
            text += "\nend";
        return text;
    }
    /* The rest of the script as it is; its own `end`s close what is open. */
    bool rest(std::vector<Piece> &out) {
        if (n - at > pieceBytes)
            return false;
        Piece p;
        p.before = open();
        p.from = at;
        p.to = n;
        p.line = line;
        out.push_back(p);
        return true;
    }
    bool constant(std::vector<Piece> &out) {
        const size_t nameAt = at;
        while (at < n && ident(s[at]))
            ++at;
        const std::string name(s + nameAt, at - nameAt);
        spaces();
        if (at + 1 >= n || s[at] != '=' || s[at + 1] == '=' || s[at + 1] == '~' || s[at + 1] == '>')
            return false;
        ++at;
        if (!blank(true) || at >= n || s[at] != '{')
            return false;
        ++at;
        Piece first;
        first.before = open() + name + " = {}" + close();
        first.from = first.to = nameAt;
        first.line = line;
        out.push_back(first);

        const std::string before = open() + name + ".update({ ";
        const std::string after = "\n})" + close();
        size_t from = at;
        int fromLine = line;
        int depth = 0;
        bool entry = false; /* the piece holds something other than comments */
        auto finish = [&](size_t to) {
            if (entry) {
                Piece p;
                p.before = before;
                p.from = from;
                p.to = to;
                p.after = after;
                p.line = fromLine;
                out.push_back(p);
            }
            from = at;
            fromLine = line;
            entry = false;
        };
        for (;;) {
            if (!blank(true) || at >= n)
                return false;
            const char c = s[at];
            if (c == '}' && depth == 0) {
                const size_t to = at++;
                finish(to);
                break;
            }
            if (c == ',' && depth == 0) {
                const size_t to = at++;
                if (to - from >= pieceBytes)
                    finish(to);
                continue;
            }
            entry = true;
            if (c == '{' || c == '[' || c == '(') {
                ++depth;
                ++at;
            } else if (c == '}' || c == ']' || c == ')') {
                if (--depth < 0)
                    return false;
                ++at;
            } else if (c == '"') {
                if (!quoted('"'))
                    return false;
            } else if (c == '\'') {
                if (!quoted('\''))
                    return false;
            } else if (std::isdigit((unsigned char)c) || ident(c)) {
                const size_t w = at;
                while (at < n && ident(s[at]))
                    ++at;
                /* A block, a `do ... end` or a condition is code, not data. */
                static const char *const code[] = {"do", "if", "unless", "while", "until", "case", "begin", "def",
                                                   "class", "module", "end", "lambda", "proc", "for", "__END__",
                                                   "__LINE__", "return", "BEGIN", "END"};
                for (const char *k : code)
                    if (strlen(k) == at - w && !memcmp(s + w, k, at - w))
                        return false;
            } else if (c == '=' || c == '>' || c == ':' || c == ',' || c == '.' || c == '-' || c == '+' || c == '*') {
                ++at; /* =>, symbols, ranges, signs, products */
            } else {
                /* % / ? ` < | & $ @ ; ! and so on: literals and operators whose
                 * extent needs a real parser. */
                return false;
            }
        }
        /* `}.freeze`, or a next line starting with a dot, would act on the whole hash. */
        if (!endOfStatement())
            return false;
        const size_t mark = at;
        const int markLine = line;
        if (!blank(true))
            return false;
        const bool chained = at < n && s[at] == '.';
        at = mark;
        line = markLine;
        return !chained;
    }
    bool quoted(char q) {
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
                return false; /* interpolated: code */
            }
        }
        return false;
    }
};

inline bool split(const char *source, size_t length, size_t pieceBytes, std::vector<Piece> &out) {
    out.clear();
    return Splitter(source, length, pieceBytes).run(out);
}
}
