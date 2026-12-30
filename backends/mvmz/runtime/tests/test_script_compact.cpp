// The shorter script text must be the same program, or be refused.
#include "script_compact.h"
#include <cstdio>
#include <cstdlib>

static int failed = 0;
static void check(const char *in, const char *want) {
    std::string out;
    const std::string s(in);
    const bool ok = script_compact::Compactor(s.data(), s.size()).run(out);
    if (want ? !ok || out != want : ok) {
        std::printf("FAIL <%s>\n  want <%s>\n  got  <%s>\n", in, want ? want : "(refused)", ok ? out.c_str() : "(refused)");
        ++failed;
    }
}

int main() {
    // Comments outside brackets go, their line breaks stay.
    check("/*: 日本\n * @help x\n */\nvar a = 1; // é日\nb();", " \n\n\nvar a = 1; \nb();");
    check("a/**/in b", "a in b");
    // Comments inside a function stay (toString shows them), as Latin-1.
    check("function f() { /* 日x */ return 1; // 本\n}", "function f() { /* ?x */ return 1; // ?\n}");
    // Text: escapes, also after a backslash and outside the basic plane.
    check("x('日', \"\\\\日\", '\\日', '\xF0\x9F\x98\x80')", "x('\\u65e5', \"\\\\\\u65e5\", '\\u65e5', '\\ud83d\\ude00')");
    check("x('é')", "x('\xE9')");
    check("x('a\\\nb')", "x('a\\\nb')");
    check("`日 ${ {a: '}'}.a + `x${1}` } 本`", "`\\u65e5 ${ {a: '}'}.a + `x${1}` } \\u672c`");
    check("var 変数 = 1;", "var \\u5909\\u6570 = 1;");
    check("a\xE3\x80\x80= 1;", "a = 1;");
    // Regular expressions and divisions.
    check("x = /[/'日]\\/\"/g; y = a / b / c; // '", "x = /[/'\\u65e5]\\/\"/g; y = a / b / c; ");
    check("if (a) /'/.test(b); (a) / 2 / c;", "if (a) /'/.test(b); (a) / 2 / c;");
    check("return /'/; a.return / 2; i++ / 2;", "return /'/; a.return / 2; i++ / 2;");
    check("x = 1. / 2 / 3 + .5 / 2;", "x = 1. / 2 / 3 + .5 / 2;");
    // Not sure: the original is kept.
    check("function f() {} /'/.test(a)", nullptr);
    check("tag`日`", nullptr);
    check("a = 1; <!-- it's\n", nullptr);
    check("a = 'x\n';", nullptr);
    check("a = (1;", nullptr);
    check("a = 1)", nullptr);
    check("/* open", nullptr);
    check("// a\xE2\x80\xA8" "b()", nullptr);
    check("x('\xFF')", nullptr);
    std::string out;
    if (script_compact::compact("a = 1;", 6, out)) { std::puts("FAIL: no gain must keep the original"); ++failed; }
    if (!failed) std::puts("script_compact ok");
    return failed ? 1 : 0;
}
