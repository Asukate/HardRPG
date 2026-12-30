// Which loops over note tags are changed, into what, and which are left alone.
#include "note_tags.h"
#include <cstdio>
static int bad = 0;
static std::string change(const std::string &in, note_tags::Stats *st = nullptr) {
    std::string text, out;
    std::vector<script_compact::Span> spans;
    if (!script_compact::Compactor(in.data(), in.size(), &spans).run(text)) return "(refused)";
    return note_tags::Rewriter(text, spans).run(out, st) ? out : "";
}
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++bad; } } while (0)
static void same(const char *why, const std::string &in) {
    const std::string got = change(in);
    if (!got.empty()) { std::printf("FAIL changed (%s):\n%s\n", why, got.c_str()); ++bad; }
}
// The usual loop with one part exchanged.
static std::string loop(const std::string &from = "", const std::string &to = "") {
    std::string s =
        "D.f = function(group) {\n"
        "  var note1 = /<(?:MY TAG)>/i;\n"
        "  for (var n = 1; n < group.length; n++) {\n"
        "    var obj = group[n];\n"
        "    var notedata = obj.note.split(/[\\r\\n]+/);\n"
        "    obj.a = 0;\n"
        "    for (var i = 0; i < notedata.length; i++) {\n"
        "      var line = notedata[i];\n"
        "      if (line.match(note1)) {\n"
        "        obj.a = 1;\n"
        "      }\n"
        "    }\n"
        "  }\n"
        "};\n";
    if (!from.empty()) {
        const size_t at = s.find(from);
        if (at == std::string::npos) { std::printf("FAIL no such part: %s\n", from.c_str()); ++bad; return s; }
        s.replace(at, from.size(), to);
    }
    return s;
}
static bool tests(const std::string &s) { return change(s).find("line$lt&") != std::string::npos; }

int main() {
    using note_tags::needs;
    using note_tags::pairBit;
    const uint32_t all = note_tags::kAll;
    CHECK(needs("/<(?:MY TAG)>/i") == pairBit('m', 'y'));
    CHECK(needs("/<AB|C>/") == 0);
    CHECK(needs("/<(?:AB|CD):[ ](\\d+)>/i") == (pairBit('a', 'b') | pairBit('c', 'd')));
    CHECK(needs("/<\\/(?:ab|(?:cd|ef)g)>/i") == (pairBit('/', 'a') | pairBit('/', 'c') | pairBit('/', 'e')));
    CHECK(needs("/<[ ]x/") == pairBit(' ', 'x'));
    CHECK(needs("/[ ]*<ab>/i") == pairBit('a', 'b'));
    CHECK(needs("/a<\\/b/") == pairBit('/', 'b'));
    CHECK(needs("/<(.*) RATE>/i") == all && needs("/<\\w+>/") == all && needs("/<a?b>/") == all && needs("/<a+b>/") == all);
    CHECK(needs("/<ab?c>/") == all && needs("/<(?:ab)?>/") == all && needs("/<(?:ab|c)>/") == all && needs("/<(?:ab|)>/") == all);
    CHECK(needs("/<+ab/") == all && needs("/<\\u65e5a>/") == all && needs("/<[ab]c>/") == all && needs("/<a/") == all);
    CHECK(needs("/<(?=ab)/") == all && needs("/<(?:a{0,2}b)/") == all && needs("/<$/") == all && needs("/<(?:[)|]a|bc)>/") == all);
    CHECK(needs("/(.*):[ ](.*)/i") == 0 && needs("/<?ab/") == 0 && needs("/<*ab/") == 0 && needs("/<{0}ab/") == 0);
    CHECK(needs("/[<]ab/") == 0 && needs("/(?:<ab)?c/") == 0 && needs("/(?!<ab)c/") == 0);
    CHECK(needs("/<ab>/g") == 0 && needs("/<ab>/y") == 0 && needs("/<ab>/iu") == 0);

    note_tags::Stats st;
    const std::string bit = std::to_string(pairBit('m', 'y'));
    std::string want = loop();
    auto put = [&](const std::string &a, const std::string &b) { want.replace(want.find(a), a.size(), b); };
    put("obj.note.split(/[\\r\\n]+/)", "__hrpgNoteLines(obj.note)");
    put("notedata[i];", "notedata[i],line$lt=notedata.$lt[i];");
    put("line.match", "line$lt&" + bit + "&&line.match");
    CHECK(change(loop(), &st) == want && st.functions == 1 && st.splits == 1 && st.matches == 1);

    CHECK(tests(loop("var line", "let line")) && tests(loop("var line", "const line")));
    CHECK(tests(loop("match(note1))", "match(note1) && obj.b)")) && tests(loop("match(note1))", "match(/<ab>/i))")));
    CHECK(tests(loop("match(note1)) {", "match(/x/)) {} else if (line.match(note1)) {")));
    CHECK(tests(loop("obj.note.split(/[\\r\\n]+/)", "(obj.note && obj.note.indexOf(\"<\") >= 0) ? obj.note.split(/[\\r\\n]+/) : []")));
    CHECK(tests(loop("/<(?:MY TAG)>/i;", "/<(?:MY TAG)>/i")) && tests(loop("notedata[i];", "notedata[i]")));
    CHECK(tests(loop("obj.a = 1", "obj.a = eval(RegExp.$1)")));
    CHECK(tests(loop("var note1", "var note2 = /<x>/\n  var note1")));
    CHECK(tests("(function() {\n" + loop() + "})();"));
    // The lines are kept, but no test is changed.
    const std::pair<const char *, const char *> kept[] = {
        {"match(note1))", "match(note1) !== null)"}, {"if (line", "if (!line"}, {"if (line", "if (obj.b || line"},
        {"match(note1))", "match(note1)[0])"}, {"match(note1)", "match(note2)"}, {"obj.a = 1", "line = ''"},
        {"obj.a = 1", "line += 'x'"}, {"/<(?:MY TAG)>/i", "/<(?:MY TAG)>/gi"}, {"/<(?:MY TAG)>/i", "/MY TAG/i"},
        {"obj.a = 1", "note1 = /x/"}, {"obj.a = 1", "note1 = obj.re"}, {"obj.a = 1", "note1.compile('x')"},
        {"i < notedata.length", "i <= notedata.length"}, {"var note1", "if (group.x) var note1"}, {"var line", "line"}, {"/<(?:MY TAG)>/i;", "/<(?:MY TAG)>/i\n.source;"},
        {"var note1 = /<(?:MY TAG)>/i;", "if (group.x) { var note1 = /<(?:MY TAG)>/i; }"},
        {"      if (line.match(note1)) {", "}for (;;) {if (line.match(note1)) {"},
    };
    for (const auto &k : kept) {
        const std::string got = change(loop(k.first, k.second));
        if (got.find("__hrpgNoteLines(") == std::string::npos || got.find("$lt") != std::string::npos) {
            std::printf("FAIL <%s>: %s\n", k.second, got.c_str());
            ++bad;
        }
    }
    // The array of lines is used in another way.
    for (const char *use : {"notedata.push('x')", "notedata.length = 0", "notedata[i] = ''", "notedata[i]++", "obj.l = notedata",
                            "g(notedata)", "notedata.reverse()", "notedata[i + 1] = 2", "delete notedata[i]", "g(...notedata)",
                            "notedata = obj.l", "g(arguments)"})
        same(use, loop("obj.a = 1", use));
    same("function inside", loop("obj.a = 1", "g(function() { return notedata; })"));
    same("arrow inside", loop("obj.a = 1", "g(() => line)"));
    same("other cut", loop("/[\\r\\n]+/", "/[\\n]/"));
    same("other call", loop("obj.note.split(/[\\r\\n]+/)", "obj.note.split(/[\\r\\n]+/).reverse()"));
    same("in a string", "x = 'var notedata = obj.note.split(/[\\\\r\\\\n]+/);';");
    same("in a comment", "function f() { /* var notedata = obj.note.split(/[\\r\\n]+/); */ }");
    same("names in use", loop() + "var $lt;");
    if (!bad) std::puts("note_tags ok");
    return bad != 0;
}
