#include "test.h"

#include "office/html_text.h"
#include "base/array.h"
#include "base/utf8.h"

#include <stdlib.h>
#include <string.h>

// The page in a buffer of its own size, so that a read past its end is a sanitizer's report.
static Str page_text(Arena *a, Str html, Str *title) {
    char *copy = malloc(html.len ? html.len : 1);
    if (html.len) memcpy(copy, html.ptr, html.len);
    Str out = html_to_text(a, (Str){copy, html.len}, title);
    if (title) *title = str_dup(a, *title);
    free(copy);
    return out;
}

static Str text_of(Arena *a, const char *html) {
    return page_text(a, str_from_cstr(html), NULL);
}

TEST(html_text_headings_paragraphs_breaks) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    CHECK_STR(text_of(a, "<h1>Title</h1><p>One\n   two</p><p>Three<br>four<BR/>five</p>"
                         "<h3 class=x>Small</h3>end"),
              S("# Title\n\nOne two\n\nThree\nfour\nfive\n\n### Small\n\nend"));
    CHECK_STR(text_of(a, "<h6>six</h6><h7>not one</h7>"), S("###### six\n\nnot one"));
    // Line breaks after blocks, never more than one blank line, none at either end.
    CHECK_STR(text_of(a, "\n <div>a</div><div>b</div><p></p><p></p><p>c</p>  \n"), S("a\nb\n\nc"));
    CHECK_STR(text_of(a, "a<br><br><br><br>b"), S("a\n\nb"));
    CHECK_STR(text_of(a, "a <b>bold</b> <i>it</i>alic"), S("a bold italic"));
    CHECK_STR(text_of(a, "<table><tr><td>1</td><td>2</td></tr><tr><th>3</th></tr></table>x"),
              S("1 2\n3\n\nx"));
    CHECK_STR(text_of(a, ""), S(""));
    scratch_end(scratch);
}

TEST(html_text_lists) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    CHECK_STR(text_of(a, "<p>Items:</p><ul><li>one</li><li>two<ul><li>deep</li></ul></li>"
                         "<li>three</ul><p>after</p>"),
              S("Items:\n\n- one\n- two\n  - deep\n- three\n\nafter"));
    CHECK_STR(text_of(a, "<ol><li>a<li>b</ol>"), S("- a\n- b"));
    // Stray ends are harmless.
    CHECK_STR(text_of(a, "</ul></ul><li>x"), S("- x"));
    // An item of a list inside a list keeps its indentation, at the start of the page too.
    CHECK_STR(text_of(a, "<ul><ul><li>a<li>b</ul><li>c</ul>"), S("  - a\n  - b\n- c"));
    CHECK_STR(text_of(a, "<ol><ol><li><p>x"), S("  -\n\nx"));
    scratch_end(scratch);
}

TEST(html_text_links) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    CHECK_STR(text_of(a, "See <a href=\"https://x.org/a?b=1&amp;c=2\">the  page</a>, or "
                         "<A HREF='/rel path'>this</A>."),
              S("See [the page](https://x.org/a?b=1&c=2), or [this](/rel%20path)."));
    CHECK_STR(text_of(a, "<a href=x.html>unquoted</a>"), S("[unquoted](x.html)"));
    // No address, an anchor in the page, javascript, no text: the text alone.
    CHECK_STR(text_of(a, "<a>plain</a> <a href=\"#top\">top</a> <a href=\" JavaScript:go()\">"
                         "js</a> <a href=\"/x\"> </a>end"),
              S("plain top js end"));
    // Parentheses cannot end the link early.
    CHECK_STR(text_of(a, "<a href=\"/wiki/A_(b)\">A</a>"), S("[A](/wiki/A_%28b%29)"));
    // A link in a link: the outer one goes on.
    CHECK_STR(text_of(a, "<a href=1>x <a href=2>y</a> z</a>"), S("[x y](1) z"));
    scratch_end(scratch);
}

TEST(html_text_pre) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    CHECK_STR(text_of(a, "<p>Code:</p><pre>\nint  x;\n  <b>y</b> &lt; 2\n</pre>after"),
              S("Code:\n\n```\nint  x;\n  y < 2\n```\n\nafter"));
    CHECK_STR(text_of(a, "<pre><code>a<br>b</code></pre>"), S("```\na\nb\n```"));
    // Not closed: the fence is.
    CHECK_STR(text_of(a, "<pre>open"), S("```\nopen\n```"));
    scratch_end(scratch);
}

TEST(html_text_entities) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    CHECK_STR(text_of(a, "&lt;a&gt; &amp; &quot;q&quot; &apos;s&apos; caf&eacute; &copy;"
                         " &#65;&#x42;&#X43; &#128512; &hellip;"),
              S("<a> & \"q\" 's' caf\xc3\xa9 \xc2\xa9 ABC \xf0\x9f\x98\x80 \xe2\x80\xa6"));
    // Bad numbers become U+FFFD; unknown names, and names without ';', stay as written.
    CHECK_STR(text_of(a, "&#0; &#xD800; &#x110000; &#99999999999;"),
              S("\xef\xbf\xbd \xef\xbf\xbd \xef\xbf\xbd \xef\xbf\xbd"));
    CHECK_STR(text_of(a, "&nosuch; &amp &# &#x; a&b"), S("&nosuch; &amp &# &#x; a&b"));
    // A number without ';' is still one; &nbsp; is a space; &shy; is nothing.
    CHECK_STR(text_of(a, "&#65x a&nbsp;&nbsp;b co&shy;de"), S("Ax a b code"));
    scratch_end(scratch);
}

TEST(html_text_dropped) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str title;
    Str t = page_text(a,
                      S("<!DOCTYPE html><html><head><title> The\n  Page &amp; co </title>"
                        "<style>p { color: red }</style><meta charset=utf-8></head><body>"
                        "<nav><a href=/>Home</a></nav><script>if (a < b) "
                        "document.write('</p>')</script><!-- a <p>comment</p> -->"
                        "<p>Body</p><svg><title>icon</title><text>svg</text></svg>"
                        "<template><p>later</p></template><?xml no?>"
                        "<SCRIPT type=x>alert(1)</SCRIPT >after</body></html>"),
                      &title);
    CHECK_STR(t, S("Body\n\nafter"));
    CHECK_STR(title, S("The Page & co"));
    // A head that ends without its end tag.
    t = page_text(a, S("<head><title>T</title><body>shown"), &title);
    CHECK_STR(t, S("shown"));
    CHECK_STR(title, S("T"));
    // No title; a title only in an svg is not the page's.
    page_text(a, S("<p>x</p>"), &title);
    CHECK_STR(title, S(""));
    page_text(a, S("<svg><title>icon</title></svg><title>page</title>"), &title);
    CHECK_STR(title, S("page"));
    // Nested dropped elements are dropped whole; a self-closing one drops nothing.
    CHECK_STR(text_of(a, "<nav>a<svg>b</svg>c</nav>d<svg/>e"), S("de"));
    scratch_end(scratch);
}

// Whatever the bytes: no crash, valid UTF-8 out, what is not a tag kept as text.
TEST(html_text_malformed) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    CHECK_STR(text_of(a, "a < b and c<3 <"), S("a < b and c<3 <"));
    CHECK_STR(text_of(a, "x <p class=\"never closed"), S("x"));
    CHECK_STR(text_of(a, "x <!-- never closed"), S("x"));
    CHECK_STR(text_of(a, "x <script>never closed"), S("x"));
    CHECK_STR(text_of(a, "x </ y> z </>"), S("x z"));
    CHECK_STR(text_of(a, "<p a='>' b=\">\">in</p>"), S("in"));
    CHECK_STR(text_of(a, "<averyveryverylongtagname>t</averyveryverylongtagname>"), S("t"));
    Str bad = page_text(a, S("\xff\xfe<p>\xc3</p>ok\x01\x7f"), NULL);
    CHECK(utf8_valid(bad));
    CHECK_STR(bad, S("\xef\xbf\xbd\xef\xbf\xbd\n\n\xef\xbf\xbd\n\nok"));
    scratch_end(scratch);
}

// The text is cut at HTML_TEXT_MAX, at a character.
TEST(html_text_limit) {
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf b = {0};
    array_push(&b, 'x');
    while (b.len < HTML_TEXT_MAX + 100) array_append(&b, (const u8 *)"\xc3\xa9", 2);
    Str t = page_text(scratch.arena, (Str){(const char *)b.items, b.len}, NULL);
    CHECK(t.len <= HTML_TEXT_MAX && t.len >= HTML_TEXT_MAX - 1);
    CHECK(utf8_valid(t));
    // Exactly HTML_TEXT_MAX bytes fit; a character that does not stops the text, even when
    // a shorter one would fit after it.
    array_clear(&b);
    for (usize i = 0; i < HTML_TEXT_MAX; i++) array_push(&b, 'x');
    t = page_text(scratch.arena, (Str){(const char *)b.items, b.len}, NULL);
    CHECK_EQ(t.len, HTML_TEXT_MAX);
    b.len = HTML_TEXT_MAX - 1;
    array_append(&b, (const u8 *)"\xc3\xa9y", 3);
    t = page_text(scratch.arena, (Str){(const char *)b.items, b.len}, NULL);
    CHECK_EQ(t.len, HTML_TEXT_MAX - 1);
    // A link that does not fit is not opened.
    b.len = HTML_TEXT_MAX - 1;
    array_append(&b, (const u8 *)"x<a href=u>t</a>", 16);
    t = page_text(scratch.arena, (Str){(const char *)b.items, b.len}, NULL);
    CHECK_EQ(t.len, HTML_TEXT_MAX);
    array_free(&b);
    scratch_end(scratch);
}

TEST(html_text_is_html) {
    CHECK(html_is_html(S("text/html; charset=utf-8"), S("plain")));
    CHECK(html_is_html(S("Application/XHTML+xml"), S("")));
    CHECK(!html_is_html(S("text/plain"), S("<html>")));
    CHECK(!html_is_html(S("application/json"), S("<!doctype html>")));
    CHECK(html_is_html(S(""), S("\xef\xbb\xbf  <!DOCTYPE HTML>\n<html>")));
    CHECK(html_is_html(S("application/octet-stream"), S("<html lang=en>")));
    CHECK(html_is_html(S(""), S("<head>")));
    CHECK(html_is_html(S(""), S("\xef\xbb\xbf<html>")));
    CHECK(html_is_html(S(""), S("<body/>")));
    CHECK(html_is_html(S(""), S("<html")));
    CHECK(!html_is_html(S(""), S("<htmlx>")));
    CHECK(!html_is_html(S(""), S("# Markdown")));
    CHECK(!html_is_html(S(""), S("")));
}

// Each element and reference at its edges: what a person would see from each.
TEST(html_text_cases) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    static const char *const cases[][2] = {
        // Markers of an empty item or heading lose their space.
        {"<ul><li><li>x</ul>", "-\n- x"},
        {"<h1></h1>x", "#\n\nx"},
        {"<li><br>x", "-\nx"},
        {"<h0>x</h0><h1x>y</h1x>", "xy"},
        {"<h1-x>a</h1-x><h1:x>b</h1:x>", "ab"},
        // Lists: nested, and the text after them.
        {"<ul><li>a<ul><li>b</ul>c</ul>", "- a\n  - b\nc"},
        {"<ul><li>a</ul>b", "- a\n\nb"},
        // pre: the first line break is not the text's; only that one.
        {"<pre>\n\nx</pre>", "```\n\nx\n```"},
        {"<pre>a\nb</pre>", "```\na\nb\n```"},
        {"a<pre>b</pre>", "a\n\n```\nb\n```"},
        // Tag names of every letter; anything else after '<' is text.
        {"<z>t</z><Z>u", "tu"},
        // Hexadecimal digits in either case; a reference ends at its last digit.
        {"&#xaf;&#xAF;&#x1g;", "\xc2\xaf\xc2\xafg;"},
        // Controls and the byte order mark are not written; what is next to them is.
        {"&#31;a&#32;b!~&#127;&#159;&#160;&#161;&#xFEFF;&#xFEFE;&#xFF00;",
         "a b!~\xc2\xa0\xc2\xa1\xef\xbb\xbe\xef\xbc\x80"},
        // The last code point, surrogates, and past the last.
        {"&#x10FFFF;|&#x110000;|&#x10FFFF0;|&#xD7FF;|&#xD800;|&#xDFFF;|&#xE000;",
         "\xf4\x8f\xbf\xbf|\xef\xbf\xbd|\xef\xbf\xbd|\xed\x9f\xbf|\xef\xbf\xbd|\xef\xbf\xbd|"
         "\xee\x80\x80"},
        {"a&thinsp;x&abcdefghi;", "a x&abcdefghi;"},
        // References cut by the end of the page.
        {"a&", "a&"},
        {"&#", "&#"},
        {"&#x", "&#x"},
        {"&#65", "A"},
        {"&lt", "&lt"},
        // Tags cut by the end of the page.
        {"x<a", "x"},
        {"x<a href", "x"},
        {"x<a href=", "x"},
        {"x<a href=\"y", "x"},
        {"x</", "x"},
        {"x<", "x<"},
        {"x<pre", "x"},
        {"x<!", "x"},
        {"x<?", "x"},
        // Raw text elements end at their own end tag only.
        {"<script>a</scriptx>b</script>c", "c"},
        {"<script>x</SCRIPT/>y", "y"},
        {"<script>x</script\t>z", "z"},
        {"<style>a</sty", ""},
        {"a<script>x</script", "a"},
        {"<script>x<", ""},
        {"<script></scrip", ""},
        {"<script>a/script>b</script>c", "c"},
        {"<script>x</xcript>y</script>z", "z"},
        {"<script>x</sxript>y</script>z", "z"},
        {"<script>x</script>y", "y"},
        // A character cut by the end of the page.
        {"a\xc3", "a\xef\xbf\xbd"},
        // Comments and declarations.
        {"<!-->x", "x"},
        {"a<!--", "a"},
        {"<!x>y", "y"},
        {"<!-x>z", "z"},
        // Dropped elements: a slash before an attribute does not close one.
        {"<nav/class=x>hidden</nav>shown", "shown"},
        {"<nav><svg/>x</nav>y", "y"},
        {"a<nav><p>x</p></nav>b", "ab"},
        {"<head>junk</head>y", "y"},
        {"<head><meta>junk<body>x", "x"},
        // Attributes: without a value, without a space between, of names near href.
        {"<a title href=\"u\">t</a>", "[t](u)"},
        {"<a href= \"u\">t</a>", "[t](u)"},
        {"<a href=\"u\"href=\"w\">t</a>", "[t](w)"},
        {"<a href=\"good\" hre=\"b1\" xref=\"b2\" hxef=\"b3\" hrex=\"b4\" hreff=\"b5\">t</a>",
         "[t](good)"},
        {"<a href=\"xavascript:1\">t</a>", "[t](xavascript:1)"},
        // In an address, white space and invisible characters go, and what would end the
        // link is escaped.
        {"<a href=\"a&#9;b&#10;c&#13;d&#12;e&shy;f&#1;g\">t</a>", "[t](abcdefg)"},
        {"<a href=\"a<b>c d(e)\">t</a>", "[t](a%3Cb%3Ec%20d%28e%29)"},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        Str got = text_of(a, cases[i][0]);
        if (!str_eq(got, str_from_cstr(cases[i][1])))
            test_fail(__FILE__, __LINE__, "case %zu: \"%s\" gave \"%.*s\"", i, cases[i][0],
                      STR_ARG(got));
    }
    scratch_end(scratch);
}

// Titles: references, controls left out, single spaces, at most 512 bytes.
TEST(html_text_title_cases) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str title;
    page_text(a, S("<title>a&#1;b c</title>"), &title);
    CHECK_STR(title, S("ab c"));
    page_text(a, S("<title> a  b </title>"), &title);
    CHECK_STR(title, S("a b"));
    page_text(a, S("<title>first</title><title>second</title>"), &title);
    CHECK_STR(title, S("first"));
    page_text(a, S("<svg><nav></nav><title>icon</title></svg><title>page</title>"), &title);
    CHECK_STR(title, S("page"));
    ByteBuf b = {0};
    array_append(&b, (const u8 *)"<title>", 7);
    for (int i = 0; i < 600; i++) array_push(&b, 'x');
    page_text(a, (Str){(const char *)b.items, b.len}, &title);
    CHECK_EQ(title.len, 512);
    // Words: "xx" and a space, 171 of them are 512 bytes; no space at the end.
    b.len = 7;
    for (int i = 0; i < 300; i++) array_append(&b, (const u8 *)"xx ", 3);
    page_text(a, (Str){(const char *)b.items, b.len}, &title);
    CHECK_EQ(title.len, 512);
    CHECK(str_ends_with(title, S("xx")));
    array_free(&b);
    scratch_end(scratch);
}

// An address of 2048 bytes is given, one longer is not, nor one that escaping makes longer.
TEST(html_text_href_limit) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    for (int extra = 0; extra < 3; extra++) {
        ByteBuf b = {0};
        array_append(&b, (const u8 *)"<a href=\"", 9);
        usize n = extra == 2 ? 2040 : 2048 + (usize)extra;
        for (usize i = 0; i < n; i++) array_push(&b, 'a');
        // 2045 bytes, 2051 once its spaces are escaped.
        if (extra == 2) array_append(&b, (const u8 *)"b   c", 5);
        array_append(&b, (const u8 *)"\">t</a>", 7);
        Str t = page_text(a, (Str){(const char *)b.items, b.len}, NULL);
        CHECK_EQ(str_starts_with(t, S("[t](")), extra == 0);
        if (extra) CHECK_STR(t, S("t"));
        array_free(&b);
    }
    scratch_end(scratch);
}
