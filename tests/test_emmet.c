// Emmet abbreviations (editor/emmet.c): finding them before the cursor, expanding them.
#include "test.h"

#include "base/arena.h"
#include "editor/emmet.h"
#include "language/snippet.h"

#include <stdlib.h>
#include <string.h>

// A copy with nothing after it, so that reading past the end is an ASan error.
static Str exact(Str text) {
    char *copy = malloc(text.len ? text.len : 1);
    memcpy(copy, text.ptr, text.len);
    return (Str){copy, text.len};
}

static Str expand_str(Arena *a, Str abbrev, EmmetSyntax syntax) {
    Str copy = exact(abbrev), out = S("<failed>");
    if (!emmet_expand(a, copy, syntax, &out)) out = S("<failed>");
    free((void *)copy.ptr);
    return out;
}

static Str expand(Arena *a, const char *abbrev, EmmetSyntax syntax) {
    return expand_str(a, str_from_cstr(abbrev), syntax);
}

#define CHECK_EXPANDS(abbrev, syntax, want) CHECK_STR(expand(a, abbrev, syntax), S(want))
#define CHECK_REFUSED(abbrev, syntax) CHECK_STR(expand(a, abbrev, syntax), S("<failed>"))

TEST(emmet_expand_elements_ids_and_classes) {
    Arena *a = arena_new(0);
    CHECK_EXPANDS("div", EMMET_HTML, "<div>${1}</div>$0");
    CHECK_EXPANDS("div#main.a.b", EMMET_HTML, "<div id=\"main\" class=\"a b\">${1}</div>$0");
    CHECK_EXPANDS("p.x#y", EMMET_HTML, "<p class=\"x\" id=\"y\">${1}</p>$0");
    CHECK_EXPANDS(".foo", EMMET_HTML, "<div class=\"foo\">${1}</div>$0");
    CHECK_EXPANDS("#a#b", EMMET_HTML, "<div id=\"b\">${1}</div>$0");
    CHECK_EXPANDS("foo", EMMET_HTML, "<foo>${1}</foo>$0");
    CHECK_EXPANDS("my-element", EMMET_HTML, "<my-element>${1}</my-element>$0");
    CHECK_EXPANDS("div.md:flex.w-1/2", EMMET_HTML, "<div class=\"md:flex w-1/2\">${1}</div>$0");
    arena_free(a);
}

TEST(emmet_expand_children_siblings_and_climbing) {
    Arena *a = arena_new(0);
    CHECK_EXPANDS("ul>li", EMMET_HTML, "<ul>\n\t<li>${1}</li>\n</ul>$0");
    CHECK_EXPANDS("div+p", EMMET_HTML, "<div>${1}</div>\n<p>${2}</p>$0");
    CHECK_EXPANDS("div>p^span", EMMET_HTML, "<div>\n\t<p>${1}</p>\n</div>\n<span>${2}</span>$0");
    CHECK_EXPANDS("div>section>p^^h1", EMMET_HTML,
                  "<div>\n\t<section>\n\t\t<p>${1}</p>\n\t</section>\n</div>\n<h1>${2}</h1>$0");
    // Climbing above the top stays at the top.
    CHECK_EXPANDS("div>p^^^^h1", EMMET_HTML, "<div>\n\t<p>${1}</p>\n</div>\n<h1>${2}</h1>$0");
    CHECK_EXPANDS("div>div>p", EMMET_HTML, "<div>\n\t<div>\n\t\t<p>${1}</p>\n\t</div>\n</div>$0");
    arena_free(a);
}

TEST(emmet_expand_inline_elements_stay_on_their_line) {
    Arena *a = arena_new(0);
    CHECK_EXPANDS("a+span", EMMET_HTML, "<a href=\"${1}\">${2}</a><span>${3}</span>$0");
    CHECK_EXPANDS("p>span*2", EMMET_HTML, "<p><span>${1}</span><span>${2}</span></p>$0");
    // Three inline elements go on lines of their own.
    CHECK_EXPANDS("p>b*3", EMMET_HTML, "<p>\n\t<b>${1}</b>\n\t<b>${2}</b>\n\t<b>${3}</b>\n</p>$0");
    CHECK_EXPANDS("p{Click }+a{here}", EMMET_HTML, "<p>Click </p>\n<a href=\"${1}\">here</a>$0");
    CHECK_EXPANDS("p>{Click }+a{here}", EMMET_HTML, "<p>Click <a href=\"${1}\">here</a></p>$0");
    CHECK_EXPANDS("p{hi}>div", EMMET_HTML, "<p>\n\thi\n\t<div>${1}</div>\n</p>$0");
    arena_free(a);
}

TEST(emmet_expand_multiplication_and_numbering) {
    Arena *a = arena_new(0);
    CHECK_EXPANDS("ul>li.item$*3", EMMET_HTML,
                  "<ul>\n\t<li class=\"item1\">${1}</li>\n\t<li class=\"item2\">${2}</li>\n"
                  "\t<li class=\"item3\">${3}</li>\n</ul>$0");
    CHECK_EXPANDS("li.i$$$*2", EMMET_HTML,
                  "<li class=\"i001\">${1}</li>\n<li class=\"i002\">${2}</li>$0");
    CHECK_EXPANDS("li{$@-}*3", EMMET_HTML, "<li>3</li>\n<li>2</li>\n<li>1</li>$0");
    CHECK_EXPANDS("li{$@3}*2", EMMET_HTML, "<li>3</li>\n<li>4</li>$0");
    CHECK_EXPANDS("li{$@-3}*2", EMMET_HTML, "<li>4</li>\n<li>3</li>$0");
    CHECK_EXPANDS("h$*2", EMMET_HTML, "<h1>${1}</h1>\n<h2>${2}</h2>$0");
    CHECK_EXPANDS("a[href=#s$]*2", EMMET_HTML,
                  "<a href=\"#s1\">${1}</a><a href=\"#s2\">${2}</a>$0");
    // '$' takes the number of the nearest multiplied element.
    CHECK_EXPANDS("ul>li*2>a{$}", EMMET_HTML,
                  "<ul>\n\t<li><a href=\"${1}\">1</a></li>\n\t<li><a href=\"${2}\">2</a></li>\n"
                  "</ul>$0");
    // Without a multiplication, '$' is 1; "\$" is a dollar sign, escaped for the snippet.
    CHECK_EXPANDS("p{$}", EMMET_HTML, "<p>1</p>$0");
    CHECK_EXPANDS("p{cost \\$5}", EMMET_HTML, "<p>cost \\$5</p>$0");
    CHECK_EXPANDS("p{a$@b}", EMMET_HTML, "<p>a1@b</p>$0");
    arena_free(a);
}

TEST(emmet_expand_groups) {
    Arena *a = arena_new(0);
    CHECK_EXPANDS("(div>p)*2", EMMET_HTML,
                  "<div>\n\t<p>${1}</p>\n</div>\n<div>\n\t<p>${2}</p>\n</div>$0");
    CHECK_EXPANDS("div>(header>h1)+footer", EMMET_HTML,
                  "<div>\n\t<header>\n\t\t<h1>${1}</h1>\n\t</header>\n\t<footer>${2}</footer>\n"
                  "</div>$0");
    CHECK_EXPANDS("ul>(li>{$})*2", EMMET_HTML, "<ul>\n\t<li>1</li>\n\t<li>2</li>\n</ul>$0");
    CHECK_EXPANDS("((p))", EMMET_HTML, "<p>${1}</p>$0");
    arena_free(a);
}

TEST(emmet_expand_implicit_tags) {
    Arena *a = arena_new(0);
    CHECK_EXPANDS("ul>.a", EMMET_HTML, "<ul>\n\t<li class=\"a\">${1}</li>\n</ul>$0");
    CHECK_EXPANDS("ol>.a", EMMET_HTML, "<ol>\n\t<li class=\"a\">${1}</li>\n</ol>$0");
    CHECK_EXPANDS("table>.row>.cell", EMMET_HTML,
                  "<table>\n\t<tr class=\"row\">\n\t\t<td class=\"cell\">${1}</td>\n\t</tr>\n"
                  "</table>$0");
    CHECK_EXPANDS("select>.o", EMMET_HTML,
                  "<select name=\"${1}\" id=\"${2}\">\n\t<option class=\"o\">${3}</option>\n"
                  "</select>$0");
    CHECK_EXPANDS("em>.x", EMMET_HTML, "<em><span class=\"x\">${1}</span></em>$0");
    CHECK_EXPANDS("div>[title=t]", EMMET_HTML, "<div>\n\t<div title=\"t\">${1}</div>\n</div>$0");
    CHECK_EXPANDS("ul>(.a)", EMMET_HTML, "<ul>\n\t<li class=\"a\">${1}</li>\n</ul>$0");
    arena_free(a);
}

TEST(emmet_expand_attributes) {
    Arena *a = arena_new(0);
    CHECK_EXPANDS("div[title]", EMMET_HTML, "<div title=\"${1}\">${2}</div>$0");
    CHECK_EXPANDS("div[title=]", EMMET_HTML, "<div title=\"${1}\">${2}</div>$0");
    CHECK_EXPANDS("div[data-x=1 title=\"a b\" lang='en']", EMMET_HTML,
                  "<div data-x=\"1\" title=\"a b\" lang=\"en\">${1}</div>$0");
    CHECK_EXPANDS("div[title='say \"hi\"']", EMMET_HTML, "<div title='say \"hi\"'>${1}</div>$0");
    CHECK_EXPANDS("input[type=checkbox checked]", EMMET_HTML,
                  "<input type=\"checkbox\" checked>$0");
    CHECK_EXPANDS("div[class=a].b", EMMET_HTML, "<div class=\"a b\">${1}</div>$0");
    CHECK_EXPANDS("div[a][b]", EMMET_HTML, "<div a=\"${1}\" b=\"${2}\">${3}</div>$0");
    CHECK_EXPANDS("div[x={y}]", EMMET_HTML, "<div x=\"{y\\}\">${1}</div>$0");
    CHECK_EXPANDS("div[  a  ]", EMMET_HTML, "<div a=\"${1}\">${2}</div>$0");
    arena_free(a);
}

TEST(emmet_expand_text) {
    Arena *a = arena_new(0);
    CHECK_EXPANDS("{hello}", EMMET_HTML, "hello$0");
    CHECK_EXPANDS("p{a{b}c}", EMMET_HTML, "<p>a{b\\}c</p>$0");
    CHECK_EXPANDS("p{a}{b}", EMMET_HTML, "<p>ab</p>$0");
    CHECK_EXPANDS("p{back\\slash}", EMMET_HTML, "<p>back\\\\slash</p>$0");
    CHECK_EXPANDS("{a}+{b}", EMMET_HTML, "ab$0");
    arena_free(a);
}

TEST(emmet_expand_void_elements) {
    Arena *a = arena_new(0);
    CHECK_EXPANDS("br", EMMET_HTML, "<br>$0");
    CHECK_EXPANDS("hr.x", EMMET_HTML, "<hr class=\"x\">$0");
    CHECK_EXPANDS("br", EMMET_JSX, "<br />$0");
    CHECK_EXPANDS("img", EMMET_HTML, "<img src=\"${1}\" alt=\"${2}\">$0");
    CHECK_EXPANDS("img", EMMET_JSX, "<img src=\"${1}\" alt=\"${2}\" />$0");
    // A void element given children is written in full.
    CHECK_EXPANDS("br>b", EMMET_HTML, "<br><b>${1}</b></br>$0");
    arena_free(a);
}

TEST(emmet_expand_aliases) {
    Arena *a = arena_new(0);
    CHECK_EXPANDS("a", EMMET_HTML, "<a href=\"${1}\">${2}</a>$0");
    CHECK_EXPANDS("a.btn", EMMET_HTML, "<a href=\"${1}\" class=\"btn\">${2}</a>$0");
    CHECK_EXPANDS("a[href=/x]", EMMET_HTML, "<a href=\"/x\">${1}</a>$0");
    CHECK_EXPANDS("a:link", EMMET_HTML, "<a href=\"http://\">${1}</a>$0");
    CHECK_EXPANDS("a:mail", EMMET_HTML, "<a href=\"mailto:\">${1}</a>$0");
    CHECK_EXPANDS("link:css", EMMET_HTML, "<link rel=\"stylesheet\" href=\"style.css\">$0");
    CHECK_EXPANDS("input:email", EMMET_HTML, "<input type=\"email\" name=\"${1}\" id=\"${2}\">$0");
    CHECK_EXPANDS("input", EMMET_HTML, "<input type=\"text\">$0");
    CHECK_EXPANDS("btn:s", EMMET_HTML, "<button type=\"submit\">${1}</button>$0");
    CHECK_EXPANDS("bq", EMMET_HTML, "<blockquote>${1}</blockquote>$0");
    CHECK_EXPANDS("meta:vp", EMMET_HTML,
                  "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">$0");
    CHECK_EXPANDS("ul+", EMMET_HTML, "<ul>\n\t<li>${1}</li>\n</ul>$0");
    // A '+' before something that starts an element is a sibling.
    CHECK_EXPANDS("ul+.x", EMMET_HTML, "<ul>${1}</ul>\n<div class=\"x\">${2}</div>$0");
    CHECK_EXPANDS("ul+p", EMMET_HTML, "<ul>${1}</ul>\n<p>${2}</p>$0");
    CHECK_EXPANDS("dl+", EMMET_HTML, "<dl>\n\t<dt>${1}</dt>\n\t<dd>${2}</dd>\n</dl>$0");
    CHECK_EXPANDS("table+", EMMET_HTML, "<table>\n\t<tr>\n\t\t<td>${1}</td>\n\t</tr>\n</table>$0");
    CHECK_EXPANDS("ul+>li", EMMET_HTML, "<ul>\n\t<li>${1}</li>\n\t<li>${2}</li>\n</ul>$0");
    CHECK_EXPANDS("!", EMMET_HTML,
                  "<!DOCTYPE html>\n<html lang=\"en\">\n\t<head>\n\t\t<meta charset=\"UTF-8\">\n"
                  "\t\t<meta name=\"viewport\" content=\"width=device-width, "
                  "initial-scale=1.0\">\n\t\t<title>Document</title>\n\t</head>\n"
                  "\t<body>${1}</body>\n</html>$0");
    CHECK_STR(expand(a, "html:5", EMMET_HTML), expand(a, "!", EMMET_HTML));
    CHECK_REFUSED("!.x", EMMET_HTML);
    CHECK_REFUSED("!>p", EMMET_HTML);
    arena_free(a);
}

TEST(emmet_expand_jsx) {
    Arena *a = arena_new(0);
    CHECK_EXPANDS(".a", EMMET_JSX, "<div className=\"a\">${1}</div>$0");
    CHECK_EXPANDS("label", EMMET_JSX, "<label htmlFor=\"${1}\">${2}</label>$0");
    CHECK_EXPANDS("button[onClick={() => go(1)}]", EMMET_JSX,
                  "<button onClick={() => go(1)\\}>${1}</button>$0");
    CHECK_EXPANDS("input[disabled]", EMMET_JSX, "<input type=\"text\" disabled />$0");
    CHECK_EXPANDS("Foo>Bar", EMMET_JSX, "<Foo>\n\t<Bar>${1}</Bar>\n</Foo>$0");
    arena_free(a);
}

TEST(emmet_expand_refuses_what_is_not_an_abbreviation) {
    Arena *a = arena_new(0);
    const char *bad[] = {"",    "div>", ">div",    "div+",   "div^",       "(div",  "div)",  "a*0",
                         "a*",  "a**2", "div[",    "div[a",  "div[a=\"b]", "div{",  "p{a",   ".",
                         "#",   "div.", "div#",    "1div",   "div..a",     "{a}>b", "(a)>b", "a b",
                         "a,b", "a>>b", "div[=x]", "a*1001", "!!"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        Str out = S("unchanged");
        CHECK(!emmet_expand(a, str_from_cstr(bad[i]), EMMET_HTML, &out));
        CHECK_STR(out, S("unchanged"));
    }
    arena_free(a);
}

TEST(emmet_expand_is_bounded) {
    Arena *a = arena_new(0);
    // 1000 nodes are allowed, not one more.
    CHECK(!str_eq(expand(a, "b*1000", EMMET_HTML), S("<failed>")));
    CHECK_STR(expand(a, "b*1000", EMMET_HTML), expand(a, "b*1000", EMMET_HTML));
    CHECK_REFUSED("b*500>i*2", EMMET_HTML);
    CHECK_REFUSED("a*10>b*10>c*10", EMMET_HTML);
    CHECK_REFUSED("ul>li*1000", EMMET_HTML);
    // 64 KB of output.
    CHECK_REFUSED(
        "div.aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa*1000",
        EMMET_HTML);
    // Nesting.
    char deep[400] = {0};
    for (int i = 0; i < 100; i++) strcat(deep, i ? ">a" : "a");
    CHECK_REFUSED(deep, EMMET_HTML);
    char groups[400] = {0};
    for (int i = 0; i < 100; i++) strcat(groups, "(");
    strcat(groups, "a");
    for (int i = 0; i < 100; i++) strcat(groups, ")");
    CHECK_REFUSED(groups, EMMET_HTML);
    // 64 levels of elements, not 65.
    char limit[300] = "a";
    for (int i = 1; i < 64; i++) strcat(limit, ">b");
    CHECK(!str_eq(expand(a, limit, EMMET_HTML), S("<failed>")));
    strcat(limit, ">b");
    CHECK_REFUSED(limit, EMMET_HTML);
    char ok_deep[200] = {0};
    for (int i = 0; i < 30; i++) strcat(ok_deep, i ? ">b" : "b");
    CHECK(!str_eq(expand(a, ok_deep, EMMET_HTML), S("<failed>")));
    arena_free(a);
}

TEST(emmet_expand_gives_valid_snippets) {
    Arena *a = arena_new(0);
    Str out = expand(a, "ul>li.item$*2>a{x}+img", EMMET_HTML);
    Snippet sn = snippet_parse(a, out, S(""), S("  "), NULL);
    CHECK_STR(sn.text,
              S("<ul>\n  <li class=\"item1\"><a href=\"\">x</a><img src=\"\" alt=\"\"></li>\n"
                "  <li class=\"item2\"><a href=\"\">x</a><img src=\"\" alt=\"\"></li>\n"
                "</ul>"));
    CHECK_EQ(sn.count, 7);
    CHECK_EQ(sn.stops[0].number, 1);
    CHECK_EQ(sn.stops[5].number, 6);
    CHECK_EQ(sn.stops[6].number, 0);
    CHECK_EQ(sn.stops[6].start, sn.text.len);
    sn = snippet_parse(a, expand(a, "p{$1 \\$ {x} a\\b}", EMMET_HTML), S(""), S("\t"), NULL);
    CHECK_STR(sn.text, S("<p>11 $ {x} a\\b</p>"));
    arena_free(a);
}

TEST(emmet_expand_css) {
    Arena *a = arena_new(0);
    CHECK_EXPANDS("m10", EMMET_CSS, "margin: 10px;$0");
    CHECK_EXPANDS("p10-20", EMMET_CSS, "padding: 10px 20px;$0");
    CHECK_EXPANDS("m-10", EMMET_CSS, "margin: -10px;$0");
    CHECK_EXPANDS("m10--5", EMMET_CSS, "margin: 10px -5px;$0");
    CHECK_EXPANDS("m0", EMMET_CSS, "margin: 0;$0");
    CHECK_EXPANDS("m1.5", EMMET_CSS, "margin: 1.5em;$0");
    CHECK_EXPANDS("w100p", EMMET_CSS, "width: 100%;$0");
    CHECK_EXPANDS("w100%", EMMET_CSS, "width: 100%;$0");
    CHECK_EXPANDS("h2e", EMMET_CSS, "height: 2em;$0");
    CHECK_EXPANDS("fz1.2r", EMMET_CSS, "font-size: 1.2rem;$0");
    CHECK_EXPANDS("ti3x", EMMET_CSS, "text-indent: 3ex;$0");
    CHECK_EXPANDS("h100vh", EMMET_CSS, "height: 100vh;$0");
    CHECK_EXPANDS("fz14", EMMET_CSS, "font-size: 14px;$0");
    CHECK_EXPANDS("z10", EMMET_CSS, "z-index: 10;$0");
    CHECK_EXPANDS("lh1.5", EMMET_CSS, "line-height: 1.5;$0");
    CHECK_EXPANDS("op0.5", EMMET_CSS, "opacity: 0.5;$0");
    CHECK_EXPANDS("df", EMMET_CSS, "display: flex;$0");
    CHECK_EXPANDS("pos:a", EMMET_CSS, "position: absolute;$0");
    CHECK_EXPANDS("c#f00", EMMET_CSS, "color: #f00;$0");
    CHECK_EXPANDS("c#f", EMMET_CSS, "color: #fff;$0");
    CHECK_EXPANDS("c#e0", EMMET_CSS, "color: #e0e0e0;$0");
    CHECK_EXPANDS("bgc#123456", EMMET_CSS, "background-color: #123456;$0");
    CHECK_EXPANDS("bgc", EMMET_CSS, "background-color: ${1:#fff};$0");
    CHECK_EXPANDS("m", EMMET_CSS, "margin: ${1};$0");
    CHECK_EXPANDS("fw:b", EMMET_CSS, "font-weight: bold;$0");
    CHECK_EXPANDS("ta:c", EMMET_CSS, "text-align: center;$0");
    CHECK_EXPANDS("jcc", EMMET_CSS, "justify-content: center;$0");
    CHECK_EXPANDS("aic", EMMET_CSS, "align-items: center;$0");
    CHECK_EXPANDS("m:a", EMMET_CSS, "margin: auto;$0");
    CHECK_EXPANDS("d:inline-grid", EMMET_CSS, "display: inline-grid;$0");
    CHECK_EXPANDS("bd1-s-#000", EMMET_CSS, "border: 1px solid #000;$0");
    CHECK_EXPANDS("m10!", EMMET_CSS, "margin: 10px !important;$0");
    CHECK_EXPANDS("df!", EMMET_CSS, "display: flex !important;$0");
    CHECK_EXPANDS("p!", EMMET_CSS, "padding: ${1} !important;$0");
    CHECK_EXPANDS("m10+p5+c", EMMET_CSS, "margin: 10px;\npadding: 5px;\ncolor: ${1:#000};$0");
    CHECK_EXPANDS("ct", EMMET_CSS, "content: ${1:''};$0");
    CHECK_EXPANDS("c#F00", EMMET_CSS, "color: #F00;$0");
    CHECK_EXPANDS("c#12345678", EMMET_CSS, "color: #12345678;$0");
    CHECK_EXPANDS("m.5", EMMET_CSS, "margin: .5em;$0");
    // The longest property whose value reads: "bdt" has none here, "bd" has.
    CHECK_EXPANDS("bdt-a", EMMET_CSS, "border: transparent auto;$0");
    const char *bad[] = {"c#g00",       "c#0g0", "m10#f", "m10:a",  "zzz",    "bgcred",
                         "c#123456789", "m:;a",  "m1.",   "m10-1.", "m10q",   "#fff",
                         "m10-",        "m-",    "c#",    "c#ggg",  "m:",     "m:a;",
                         "!",           "m10+",  "+m10",  "m.",     "m10-20-"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++) CHECK_REFUSED(bad[i], EMMET_CSS);
    arena_free(a);
}

// Where the abbreviation starts, as a copy in a static buffer: the line is freed.
static Str before(const char *line, EmmetSyntax syntax) {
    static char result[10000];
    Str copy = exact(str_from_cstr(line));
    Str got = emmet_abbreviation_before(copy, syntax);
    memcpy(result, got.ptr, got.len);
    free((void *)copy.ptr);
    return (Str){result, got.len};
}

TEST(emmet_abbreviation_before_the_cursor) {
    CHECK_STR(before("div", EMMET_HTML), S("div"));
    CHECK_STR(before("    ul>li.item$*3", EMMET_HTML), S("ul>li.item$*3"));
    CHECK_STR(before("foo bar", EMMET_HTML), S("bar"));
    CHECK_STR(before("x div[title=\"a b\" c]", EMMET_HTML), S("div[title=\"a b\" c]"));
    CHECK_STR(before("x p{hello world}", EMMET_HTML), S("p{hello world}"));
    CHECK_STR(before("x (div>p)*2", EMMET_HTML), S("(div>p)*2"));
    CHECK_STR(before("render(div.x", EMMET_HTML), S("div.x"));
    CHECK_STR(before("<p>div", EMMET_HTML), S("div"));
    CHECK_STR(before("<p class=\"a\">.b", EMMET_HTML), S(".b"));
    CHECK_STR(before("x = ()=>div", EMMET_JSX), S("div"));
    CHECK_STR(before("a;b", EMMET_HTML), S("b"));
    CHECK_STR(before("{div", EMMET_HTML), S("div"));
    CHECK_STR(before("a] b", EMMET_HTML), S("b"));
    CHECK_STR(before("div>", EMMET_HTML), S("div>"));
    // A tag being typed, unbalanced brackets, nothing.
    CHECK_STR(before("<div", EMMET_HTML), S(""));
    CHECK_STR(before("<Foo", EMMET_JSX), S(""));
    CHECK_STR(before("x]", EMMET_HTML), S(""));
    CHECK_STR(before("x}", EMMET_HTML), S(""));
    CHECK_STR(before("div[a=\"b]", EMMET_HTML), S(""));
    CHECK_STR(before("", EMMET_HTML), S(""));
    CHECK_STR(before("foo ", EMMET_HTML), S(""));
    CHECK_STR(before("x >>", EMMET_HTML), S(""));
    CHECK_STR(before("  m10", EMMET_CSS), S("m10"));
    CHECK_STR(before("color: red; p10-20!", EMMET_CSS), S("p10-20!"));
    CHECK_STR(before("a{pos:a", EMMET_CSS), S("pos:a"));
    CHECK_STR(before("  -m10", EMMET_CSS), S("m10"));
    CHECK_STR(before("x 10", EMMET_CSS), S(""));
    Str line = S("x div");
    CHECK(emmet_abbreviation_before(line, EMMET_HTML).ptr == line.ptr + 2);
    // Nested braces, brackets and parentheses.
    CHECK_STR(before("x p{a{b}c}", EMMET_HTML), S("p{a{b}c}"));
    CHECK_STR(before("x div[a[b]]", EMMET_HTML), S("div[a[b]]"));
    CHECK_STR(before("f((div)", EMMET_HTML), S("(div)"));
    CHECK_STR(before("x A", EMMET_HTML), S("A"));
    // A '>' ends a tag only with a '<' before it, on its line, and no other '>' between.
    CHECK_STR(before("<p>x>div", EMMET_HTML), S("x>div"));
    CHECK_STR(before("if (a < b) div", EMMET_JSX), S("div"));
    Str empty = S("x ");
    CHECK(emmet_abbreviation_before(empty, EMMET_HTML).ptr == empty.ptr + 2);
    CHECK_STR(before("<a\nb>div", EMMET_HTML), S("b>div"));
    CHECK_STR(before("x div[\"a\"]", EMMET_HTML), S("div[\"a\"]"));
}

TEST(emmet_abbreviation_before_is_bounded) {
    char *long_line = malloc(10000);
    memset(long_line, 'a', 9999);
    long_line[9999] = 0;
    CHECK_STR(before(long_line, EMMET_HTML), S(""));
    CHECK_STR(before(long_line, EMMET_CSS), S(""));
    // 4 KB at most.
    CHECK_EQ(before(long_line + 9999 - 4096, EMMET_HTML).len, 4096);
    CHECK_STR(before(long_line + 9999 - 4097, EMMET_HTML), S(""));
    CHECK_EQ(before(long_line + 9999 - 4096, EMMET_CSS).len, 4096);
    CHECK_STR(before(long_line + 9999 - 4097, EMMET_CSS), S(""));
    long_line[9000] = ' ';
    CHECK_EQ(before(long_line, EMMET_HTML).len, 998);
    free(long_line);
}

TEST(emmet_expand_edges) {
    Arena *a = arena_new(0);
    CHECK_EXPANDS("A", EMMET_HTML, "<A>${1}</A>$0");
    CHECK_EXPANDS("BR", EMMET_HTML, "<BR>$0");
    CHECK_EXPANDS("h$@", EMMET_HTML, "<h1@>${1}</h1@>$0");
    CHECK_EXPANDS("p{\\x}", EMMET_HTML, "<p>\\\\x</p>$0");
    CHECK_EXPANDS("p{a\\}b}", EMMET_HTML, "<p>a\\\\\\}b</p>$0");
    CHECK_EXPANDS("p{$@99999999999}", EMMET_HTML, "<p>1000000000</p>$0");
    CHECK_EXPANDS("ul>li*3>{$@-}", EMMET_HTML,
                  "<ul>\n\t<li>3</li>\n\t<li>2</li>\n\t<li>1</li>\n</ul>$0");
    CHECK_REFUSED("div[a={x]", EMMET_JSX);
    // A value at the very end of the abbreviation.
    CHECK_EXPANDS(".a$\\", EMMET_HTML, "<div class=\"a1\\\\\">${1}</div>$0");
    CHECK_EXPANDS("h$@-", EMMET_HTML, "<h1>${1}</h1>$0");
    CHECK_EXPANDS("h$", EMMET_HTML, "<h1>${1}</h1>$0");
    CHECK_EXPANDS("p{$$$$}", EMMET_HTML, "<p>0001</p>$0");
    CHECK_REFUSED(".a b", EMMET_HTML);
    CHECK_EXPANDS("a[x={y} x=z]", EMMET_JSX, "<a href=\"${1}\" x=\"z\">${2}</a>$0");
    CHECK_EXPANDS("h$@3", EMMET_HTML, "<h3>${1}</h3>$0");
    CHECK_EXPANDS("p{$@12}", EMMET_HTML, "<p>12</p>$0");
    CHECK_EXPANDS(".a\x80"
                  "b",
                  EMMET_HTML,
                  "<div class=\"a\x80"
                  "b\">${1}</div>$0");
    CHECK_REFUSED(".a\x7f", EMMET_HTML);
    // A later attribute replaces an earlier one, value or not.
    CHECK_EXPANDS("input[disabled=x disabled]", EMMET_HTML, "<input type=\"text\" disabled>$0");
    CHECK_EXPANDS("div[a b=1 a=2]", EMMET_HTML, "<div a=\"2\" b=\"1\">${1}</div>$0");
    // A NUL is a character like another in text and quoted values.
    CHECK_STR(expand_str(a, (Str){"p{a\0b}", 6}, EMMET_HTML), ((Str){"<p>a\0b</p>$0", 12}));
    CHECK_STR(expand_str(a, (Str){"div[a=\"x\0y\"]", 12}, EMMET_HTML),
              ((Str){"<div a=\"x\0y\">${1}</div>$0", 25}));
    // Groups one after the other do not nest.
    char groups[400] = "(a)";
    for (int i = 0; i < 70; i++) strcat(groups, "+(b)");
    CHECK(!str_eq(expand(a, groups, EMMET_HTML), S("<failed>")));
    arena_free(a);
}

TEST(emmet_expand_bounds_are_exact) {
    Arena *a = arena_new(0);
    // 255 lines of 256 bytes: "<b>" 249 x "</b>", joined by newlines, then "$0": 64 KB.
    char abbrev[300] = "b{";
    memset(abbrev + 2, 'x', 249);
    strcpy(abbrev + 251, "}*255");
    CHECK_EQ(expand(a, abbrev, EMMET_HTML).len, KB(64));
    memset(abbrev + 2, 'x', 250);
    strcpy(abbrev + 252, "}*255");
    CHECK_REFUSED(abbrev, EMMET_HTML);
    // 4 KB of abbreviation at most.
    char *text = malloc(5000);
    memset(text, 'x', 5000);
    memcpy(text, "p{", 2);
    text[4095] = '}';
    CHECK(!str_eq(expand_str(a, (Str){text, 4096}, EMMET_HTML), S("<failed>")));
    text[4095] = 'x';
    text[4096] = '}';
    CHECK_STR(expand_str(a, (Str){text, 4097}, EMMET_HTML), S("<failed>"));
    free(text);
    arena_free(a);
}
