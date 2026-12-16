// Closing tags as they are typed and pairs of tags renamed together (editor/html_tags.c).
#include "test.h"

#include "base/arena.h"
#include "editor/html_tags.h"

#include <stdlib.h>
#include <string.h>

enum { HTML, JSX, XML };

// A copy with nothing after it, so that reading past the end is an ASan error.
static Str exact(const char *text) {
    usize n = strlen(text);
    char *copy = malloc(n ? n : 1);
    memcpy(copy, text, n);
    return (Str){copy, n};
}

static Str closing(Arena *a, const char *before, int mode) {
    Str text = exact(before);
    Str out = html_close_tag(a, text, mode == JSX, mode == XML);
    free((void *)text.ptr);
    return out;
}

TEST(html_tag_close_after_an_opening_tag) {
    Arena *a = arena_new(0);
    CHECK_STR(closing(a, "<div>", HTML), S("</div>"));
    CHECK_STR(closing(a, "text <p class=\"a b\" id='x'>", HTML), S("</p>"));
    CHECK_STR(closing(a, "<div>text<span>", HTML), S("</span>"));
    CHECK_STR(closing(a, "<DIV>", HTML), S("</DIV>"));
    CHECK_STR(closing(a, "<div\n  class=\"x\"\n>", HTML), S("</div>"));
    CHECK_STR(closing(a, "<my-el data-x=1>", HTML), S("</my-el>"));
    CHECK_STR(closing(a, "<svg:rect>", XML), S("</svg:rect>"));
    CHECK_STR(closing(a, "<script>", HTML), S("</script>"));
    CHECK_STR(closing(a, "<a title=\"x<y\">", HTML), S("</a>"));
    CHECK_STR(closing(a, "<a title=\"x>y\">", HTML), S("</a>"));
    CHECK_STR(closing(a, "<a a='<b>'>", HTML), S("</a>"));
    CHECK_STR(closing(a, "<a a=\"<b>\" c='<d>'>", JSX), S("</a>"));
    CHECK_STR(closing(a, "<!-- c --><b>", HTML), S("</b>"));
    CHECK_STR(closing(a, "<é>", XML), S("</é>"));
    arena_free(a);
}

TEST(html_tag_close_nothing_after_other_tags) {
    Arena *a = arena_new(0);
    const char *none[] = {"",
                          "div",
                          "<div",
                          ">",
                          "<br>",
                          "<img src=\"a.png\">",
                          "<INPUT>",
                          "<meta charset=utf-8>",
                          "<div/>",
                          "<div />",
                          "<a href='x'/>",
                          "</div>",
                          "</div >",
                          "<!-- x -->",
                          "<!-- <div>",
                          "<!DOCTYPE html>",
                          "<?xml version=\"1.0\"?>",
                          "<![CDATA[ x ]]>",
                          "<>",
                          "< div>",
                          "<1a>",
                          "<a title=\"x>",
                          "<a title='x>",
                          "<p>a >",
                          "<p>a<b c",
                          "a -> b",
                          "<p></p>>"};
    for (usize i = 0; i < ARRAY_LEN(none); i++) CHECK_STR(closing(a, none[i], HTML), S(""));
    arena_free(a);
}

TEST(html_tag_close_void_elements_only_in_html) {
    Arena *a = arena_new(0);
    CHECK_STR(closing(a, "<br>", HTML), S(""));
    CHECK_STR(closing(a, "<br>", XML), S("</br>"));
    CHECK_STR(closing(a, "<br>", JSX), S("</br>"));
    CHECK_STR(closing(a, "<keygen>", HTML), S(""));
    CHECK_STR(closing(a, "<brr>", HTML), S("</brr>"));
    arena_free(a);
}

TEST(html_tag_close_in_jsx) {
    Arena *a = arena_new(0);
    CHECK_STR(closing(a, "return <div>", JSX), S("</div>"));
    CHECK_STR(closing(a, "return<div>", JSX), S("</div>"));
    CHECK_STR(closing(a, "x = (<Foo.Bar>", JSX), S("</Foo.Bar>"));
    CHECK_STR(closing(a, "<>", JSX), S("</>"));
    CHECK_STR(closing(a, "<p>Hello <b>", JSX), S("</b>"));
    CHECK_STR(closing(a, "<div onClick={() => go(\"}\")}>", JSX), S("</div>"));
    CHECK_STR(closing(a, "<div style={{a: 1}} x={`a${b}`}>", JSX), S("</div>"));
    CHECK_STR(closing(a, "cond ? <a>", JSX), S("</a>"));
    CHECK_STR(closing(a, "<a<b>", HTML), S("</b>"));
    CHECK_STR(closing(a, "<!-- x --> <b>", XML), S("</b>"));
    CHECK_STR(closing(a, "<!-- x <b>", XML), S(""));
    const char *none[] = {"const f = () =>",
                          "x.map(i =>",
                          "if (a < b && c >",
                          "useState<string>",
                          "f()<T>",
                          "a[0]<T>",
                          "<div onClick={() =>",
                          "const f = <T,>",
                          "<a/>",
                          "</>",
                          "<div x={\"}>"};
    for (usize i = 0; i < ARRAY_LEN(none); i++) CHECK_STR(closing(a, none[i], JSX), S(""));
    arena_free(a);
}

TEST(html_tag_close_looks_at_the_last_8_kb) {
    Arena *a = arena_new(0);
    usize n = 20000;
    char *text = malloc(n + 1);
    memset(text, 'x', n);
    memcpy(text, "<div>", 5);
    memcpy(text + n - 6, "<span>", 6);
    text[n] = 0;
    CHECK_STR(closing(a, text, HTML), S("</span>"));
    // A tag that starts more than 8 KB back is not seen.
    memcpy(text + n - 6, "xxxxx>", 6);
    memcpy(text + 100, "<b ", 3);
    CHECK_STR(closing(a, text, HTML), S(""));
    free(text);
    arena_free(a);
}

typedef struct Pair {
    bool ok;
    u32 s, e, os, oe;
} Pair;

static Pair pair_at(const char *text, u32 offset, int mode) {
    Pair p = {0};
    Str copy = exact(text);
    p.ok = html_tag_pair(copy, offset, mode == JSX, mode == XML, &p.s, &p.e, &p.os, &p.oe);
    free((void *)copy.ptr);
    return p;
}

#define CHECK_PAIR(text, offset, mode, s_, e_, os_, oe_)                                           \
    do {                                                                                           \
        Pair p_ = pair_at(text, offset, mode);                                                     \
        CHECK(p_.ok);                                                                              \
        CHECK_EQ(p_.s, s_);                                                                        \
        CHECK_EQ(p_.e, e_);                                                                        \
        CHECK_EQ(p_.os, os_);                                                                      \
        CHECK_EQ(p_.oe, oe_);                                                                      \
    } while (0)

TEST(html_tag_pair_of_nested_elements) {
    const char *t = "<div><div></div></div>";
    CHECK_PAIR(t, 1, HTML, 1, 4, 18, 21);
    CHECK_PAIR(t, 4, HTML, 1, 4, 18, 21);
    CHECK_PAIR(t, 2, HTML, 1, 4, 18, 21);
    CHECK_PAIR(t, 6, HTML, 6, 9, 12, 15);
    CHECK_PAIR(t, 15, HTML, 12, 15, 6, 9);
    CHECK_PAIR(t, 18, HTML, 18, 21, 1, 4);
    const char *u = "<ul><li>a</li><li>b</li></ul>";
    CHECK_PAIR(u, 2, HTML, 1, 3, 26, 28);
    CHECK_PAIR(u, 16, HTML, 15, 17, 21, 23);
    CHECK_PAIR(u, 27, HTML, 26, 28, 1, 3);
}

TEST(html_tag_pair_skips_what_is_not_a_tag) {
    CHECK_PAIR("<div><!-- </div> --></div>", 1, HTML, 1, 4, 22, 25);
    CHECK_PAIR("<div title=\"</div>\"></div>", 1, HTML, 1, 4, 22, 25);
    CHECK_PAIR("<div><![CDATA[</div>]]></div>", 1, XML, 1, 4, 25, 28);
    CHECK_PAIR("<script>if (a<b) x='</div>';</script>", 1, HTML, 1, 7, 30, 36);
    CHECK_PAIR("<div><br><img src=x><p/></div>", 1, HTML, 1, 4, 26, 29);
    CHECK_PAIR("<div a={x > 1 && '</div>'}></div>", 1, JSX, 1, 4, 29, 32);
    CHECK_PAIR("<div>a < b</div>", 1, HTML, 1, 4, 12, 15);
    CHECK_PAIR("<DIV></div>", 1, HTML, 1, 4, 7, 10);
    CHECK(!pair_at("<A></a>", 1, XML).ok);
    CHECK(!pair_at("<A></a>", 1, JSX).ok);
}

TEST(html_tag_pair_of_fragments_in_jsx) {
    const char *t = "<><a></a></>";
    CHECK_PAIR(t, 1, JSX, 1, 1, 11, 11);
    CHECK_PAIR(t, 11, JSX, 11, 11, 1, 1);
    CHECK_PAIR(t, 3, JSX, 3, 4, 7, 8);
    CHECK(!pair_at(t, 1, HTML).ok);
}

TEST(html_tag_pair_none) {
    CHECK(!pair_at("<div>", 1, HTML).ok);
    CHECK(!pair_at("</div>", 3, HTML).ok);
    CHECK(!pair_at("<div/>", 1, HTML).ok);
    CHECK(!pair_at("<br></br>", 1, HTML).ok);
    CHECK(!pair_at("<div></div>", 0, HTML).ok);
    CHECK(!pair_at("<div class=x></div>", 7, HTML).ok);
    CHECK(!pair_at("<div></div>", 5, HTML).ok);
    CHECK(!pair_at("<div></div>", 99, HTML).ok);
    CHECK(!pair_at("text", 2, HTML).ok);
    CHECK(!pair_at("", 0, HTML).ok);
    CHECK(!pair_at("<!-- <div></div> -->", 6, HTML).ok);
    CHECK(!pair_at("<div><span></div>", 7, HTML).ok);
    CHECK(pair_at("<br></br>", 1, XML).ok);
    // A scan that runs into the end of the text in the middle of a tag.
    const char *cut[] = {"<a>x<",      "<a>x<b",        "<a>x</",         "<a>x</b",
                         "<a>x</b ",   "<a>x<b ",       "<a>x<b /",       "<a>x<b/",
                         "<a>x<b c='", "<a><script>x<", "<a><script>x</", "<a><script>x</scr",
                         "<a>x<!--",   "<a>x<!",        "<a>x<![CDATA[ y"};
    for (int mode = 0; mode < 3; mode++)
        for (usize i = 0; i < ARRAY_LEN(cut); i++) CHECK(!pair_at(cut[i], 1, mode).ok);
    CHECK(!pair_at("<a>x<b", 5, HTML).ok);
    CHECK(!pair_at("<a>x</b", 6, HTML).ok);
}

TEST(html_tag_name_chars) {
    const char *yes = "azAZ09-_:.";
    for (const char *c = yes; *c; c++) CHECK(html_tag_name_char((u8)*c));
    const char *no = " <>/=\"'{}\t\n";
    for (const char *c = no; *c; c++) CHECK(!html_tag_name_char((u8)*c));
    CHECK(html_tag_name_char(0xE9));
    CHECK(!html_tag_name_char(0));
}

TEST(html_tag_close_name_characters) {
    Arena *a = arena_new(0);
    CHECK_STR(closing(a, "<z>", HTML), S("</z>"));
    CHECK_STR(closing(a, "<Z>", HTML), S("</Z>"));
    CHECK_STR(closing(a, "<_a>", XML), S("</_a>"));
    CHECK_STR(closing(a, "<:a>", XML), S("</:a>"));
    CHECK_STR(closing(a, "<\x80>", XML), S("</\x80>"));
    CHECK_STR(closing(a, "<\x7f>", XML), S(""));
    CHECK_STR(closing(a, "<a\x80>", XML), S("</a\x80>"));
    CHECK_STR(closing(a, "<a\x7f>", XML), S(""));
    CHECK_STR(closing(a, "<area>", HTML), S(""));
    CHECK_STR(closing(a, "<div\f>", HTML), S("</div>"));
    CHECK_STR(closing(a, "<", HTML), S(""));
    CHECK_STR(closing(a, "<a", HTML), S(""));
    arena_free(a);
}

TEST(html_tag_close_in_jsx_after_code) {
    Arena *a = arena_new(0);
    // A '<' right after a name is a generic, whatever the name is made of.
    const char *generic[] = {"a<T>", "z<T>", "A<T>", "Z<T>",    "0<T>",
                             "9<T>", "_<T>", "$<T>", "\x80<T>", "xreturn<T>"};
    for (usize i = 0; i < ARRAY_LEN(generic); i++) CHECK_STR(closing(a, generic[i], JSX), S(""));
    const char *tag[] = {"\x7f<T>", "@<T>",  "yield<T>", "await<T>",  "case<T>", "default<T>",
                         "else<T>", "in<T>", "of<T>",    "typeof<T>", "do<T>",   "=<T>"};
    for (usize i = 0; i < ARRAY_LEN(tag); i++) CHECK_STR(closing(a, tag[i], JSX), S("</T>"));
    // Strings in an expression, with each quote and an escaped one.
    CHECK_STR(closing(a, "<a b={'}'}>", JSX), S("</a>"));
    CHECK_STR(closing(a, "<a b={\"}\"}>", JSX), S("</a>"));
    CHECK_STR(closing(a, "<a b={`}`}>", JSX), S("</a>"));
    CHECK_STR(closing(a, "<a b={'\\'}'}>", JSX), S("</a>"));
    CHECK_STR(closing(a, "<a b={'x}>", JSX), S(""));
    CHECK_STR(closing(a, "<a b={x>", JSX), S(""));
    CHECK_STR(closing(a, "<a b={'\\", JSX), S(""));
    arena_free(a);
}

TEST(html_tag_close_inside_a_comment) {
    Arena *a = arena_new(0);
    CHECK_STR(closing(a, "<!----><b>", HTML), S("</b>"));
    CHECK_STR(closing(a, "<!---><b>", HTML), S(""));
    CHECK_STR(closing(a, "<!--a--><!--b--><c>", HTML), S("</c>"));
    CHECK_STR(closing(a, "<!--a--><!--b<c>", HTML), S(""));
    arena_free(a);
}

TEST(html_tag_close_tries_256_tags_back) {
    Arena *a = arena_new(0);
    // 255 '<' that are no tags inside the value, then the tag: the 256th try.
    char text[600] = "<a b='";
    for (int i = 0; i < 255; i++) strcat(text, "<");
    strcat(text, "'>");
    CHECK_STR(closing(a, text, HTML), S("</a>"));
    char more[600] = "<a b='";
    for (int i = 0; i < 256; i++) strcat(more, "<");
    strcat(more, "'>");
    CHECK_STR(closing(a, more, HTML), S(""));
    arena_free(a);
}

TEST(html_tag_pair_name_characters_and_case) {
    CHECK_PAIR("<A></a>", 1, HTML, 1, 2, 5, 6);
    CHECK_PAIR("<Z></z>", 1, HTML, 1, 2, 5, 6);
    CHECK(!pair_at("<xa></ya>", 1, HTML).ok);
    const char *spaces[] = {"<a></a >", "<a></a\t>", "<a></a\n>", "<a></a\r>", "<a></a\f>"};
    for (usize i = 0; i < ARRAY_LEN(spaces); i++) CHECK_PAIR(spaces[i], 1, HTML, 1, 2, 5, 6);
}

TEST(html_tag_pair_skips_raw_text_comments_and_cdata) {
    CHECK_PAIR("<div><script>x='</div>'</script></div>", 1, HTML, 1, 4, 34, 37);
    CHECK_PAIR("<div><style>a::after{content:'</div>'}</style></div>", 1, HTML, 1, 4, 48, 51);
    CHECK_PAIR("<div><script><xscript></div></script></div>", 1, HTML, 1, 4, 39, 42);
    CHECK_PAIR("<div></script></div>", 1, HTML, 1, 4, 16, 19);
    CHECK_PAIR("<div><!-- a > </div> --></div>", 1, HTML, 1, 4, 26, 29);
    CHECK_PAIR("<div><![CDATA[ a > </div> ]]></div>", 1, XML, 1, 4, 31, 34);
    CHECK_PAIR("<a><!--></a>--></a>", 1, HTML, 1, 2, 17, 18);
    CHECK_PAIR("<div><!x></div>", 1, HTML, 1, 4, 11, 14);
    CHECK_PAIR("<div><!-x></div>", 1, HTML, 1, 4, 12, 15);
    CHECK_PAIR("<div><?x></div>", 1, HTML, 1, 4, 11, 14);
    CHECK_PAIR("<><!--</>--></>", 1, JSX, 1, 1, 14, 14);
    // Only tags of the same name count, from either end.
    CHECK_PAIR("<a><b></a>", 8, HTML, 8, 9, 1, 2);
    CHECK_PAIR("<a><a/></a>", 9, HTML, 9, 10, 1, 2);
    CHECK_PAIR("<a></b></a>", 9, HTML, 9, 10, 1, 2);
}

TEST(html_tag_pair_looks_512_kb_around) {
    usize n = 600 * 1024;
    char *text = malloc(n + 32);
    memset(text, 'x', n + 32);
    memcpy(text, "<div>", 5);
    memcpy(text + n, "<b></b></div>", 13);
    Str s = {text, n + 13};
    u32 st, en, os, oe;
    CHECK(html_tag_pair(s, (u32)n + 1, false, false, &st, &en, &os, &oe));
    CHECK_EQ(os, n + 5);
    // The pair of <div> is more than 512 KB away.
    CHECK(!html_tag_pair(s, 1, false, false, &st, &en, &os, &oe));
    CHECK(!html_tag_pair(s, (u32)n + 9, false, false, &st, &en, &os, &oe));
    free(text);
}
