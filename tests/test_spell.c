#include "test.h"

#include "base/utf8.h"
#include "workspace/spell.h"

#include <stdlib.h>
#include <string.h>

static Str words_of(Arena *a, Str text, bool names) {
    SpellWord w[64];
    u32 n = spell_words(text, names, w, 64);
    Str out = S("");
    for (u32 i = 0; i < n; i++)
        out = str_fmt(a, "%.*s%s%.*s", STR_ARG(out), i ? "," : "", (int)(w[i].end - w[i].start),
                      text.ptr + w[i].start);
    return out;
}

TEST(spell_words_of_prose_and_names) {
    Arena *a = arena_new(0);
    CHECK_STR(words_of(a, S("The quick brown fox, isn't it?"), false),
              S("The,quick,brown,fox,isn't"));
    // Code in prose is left alone: paths, addresses, files, names, numbers next to letters.
    CHECK_STR(words_of(a,
                       S("see src/app.c or http://x.org, call foo() on parse_log "
                         "and getValue, HTTPServer, utf8, h264, a@b.c, version 1.2 works"),
                       false),
              S("see,call,and,version,works"));
    // Acronyms and short words are not checked; other scripts are.
    CHECK_STR(words_of(a, S("NASA and an IO of perché ok"), false), S("and,perché"));
    // Quotes around a word are not part of it; the typographic apostrophe inside is.
    CHECK_STR(words_of(a, S("'quoted' don\xe2\x80\x99t \xe2\x80\x9chello\xe2\x80\x9d"), false),
              S("quoted,don\xe2\x80\x99t,hello"));
    // Names of code split into their words.
    CHECK_STR(words_of(a, S("parseHTTPHeader read_file_names2 getX"), true),
              S("parse,Header,read,file,names,get"));
    SpellWord one[1];
    CHECK_EQ(spell_words(S("many words here"), false, one, 1), 1);
    arena_free(a);
}

TEST(spell_known_words_and_endings) {
    SpellDict *d = spell_new();
    CHECK_EQ(spell_add_list(d, S("120\nfile/S\nparse/DSG\nrun\nstop\nbig\nhappy\nclass\n"
                                 "# a comment\n  \nfox\tnoun\nfox\n")),
             8);
    CHECK(spell_known(d, S("file")));
    CHECK(spell_known(d, S("Files")));
    CHECK(spell_known(d, S("FILE")));
    CHECK(spell_known(d, S("parsed")));
    CHECK(spell_known(d, S("parsing")));
    CHECK(spell_known(d, S("parser"))); // also a word every program uses
    CHECK(spell_known(d, S("running")));
    CHECK(spell_known(d, S("stopped")));
    CHECK(spell_known(d, S("bigger")));
    CHECK(spell_known(d, S("happier")));
    CHECK(spell_known(d, S("happily")));
    CHECK(spell_known(d, S("classes")));
    CHECK(spell_known(d, S("unhappy")));
    CHECK(spell_known(d, S("refile")));
    CHECK(spell_known(d, S("file's")));
    CHECK(spell_known(d, S("fox")));
    CHECK(spell_known(d, S("doesn't")));
    CHECK(spell_known(d, S("doesn\xe2\x80\x99t")));
    CHECK(spell_known(d, S("json")));
    CHECK(!spell_known(d, S("fiel")));
    CHECK(!spell_known(d, S("clas")));
    CHECK(!spell_known(d, S("120")));
    CHECK(!spell_known(d, S("noun")));
    CHECK(!spell_add_word(d, S("file")));
    CHECK(!spell_add_word(d, S("two words")));
    CHECK(!spell_add_word(d, S("123")));
    CHECK(spell_add_word(d, S("Wye")));
    CHECK(spell_known(d, S("wye")));
    spell_free(d);
}

TEST(spell_suggestions) {
    Arena *a = arena_new(0);
    SpellDict *d = spell_new();
    spell_add_list(d, S("the\nthey\nthen\ntea\nquick\nbrown\nbrow\ncrown\nreceive\nrecipe\n"));
    Str s[8];
    u32 n = spell_suggest(d, S("teh"), a, s, 8);
    CHECK(n >= 2);
    CHECK_STR(s[0], S("the")); // a swap is one edit, and the first letter is kept
    n = spell_suggest(d, S("Brwn"), a, s, 8);
    CHECK(n >= 1);
    CHECK_STR(s[0], S("Brown"));
    n = spell_suggest(d, S("RECIEVE"), a, s, 8);
    CHECK(n >= 1);
    CHECK_STR(s[0], S("RECEIVE"));
    CHECK_EQ(spell_suggest(d, S("zzzzzzzz"), a, s, 8), 0);
    CHECK_EQ(spell_suggest(d, S("brwn"), a, s, 1), 1);
    spell_free(d);
    arena_free(a);
}

TEST(spell_many_words) {
    SpellDict *d = spell_new();
    u32 before = spell_count(d);
    Arena *a = arena_new(0);
    Str list = S("");
    for (u32 i = 0; i < 5000; i++)
        list = str_fmt(a, "%.*sw%c%c%cx\n", STR_ARG(list), 'a' + i % 26, 'a' + i / 26 % 26,
                       'a' + i / 676 % 26);
    CHECK_EQ(spell_add_list(d, list), 5000);
    CHECK_EQ(spell_count(d), before + 5000);
    CHECK(spell_known(d, S("wabcx")));
    CHECK(spell_known(d, S("wzzhx")) ==
          (('z' - 'a') + 26 * ('z' - 'a') + 676 * ('h' - 'a') < 5000));
    arena_free(a);
    spell_free(d);
}

// Where letters end, for each edge of the ranges that are not letters.
TEST(spell_letters_at_their_edges) {
    Arena *a = arena_new(0);
    static const struct {
        u32 cp;
        bool letter;
    } k_cases[] = {
        {0xBF, false},   {0xC0, true},     {0xD6, true},    {0xD7, false},   {0xD8, true},
        {0xF6, true},    {0xF7, false},    {0xF8, true},    {0x1FFF, true},  {0x2000, false},
        {0x2BFF, false}, {0x2C00, true},   {0x2FFF, true},  {0x3000, false}, {0x303F, false},
        {0x3040, true},  {0xFDFF, true},   {0xFE00, false}, {0xFE0F, false}, {0xFE10, true},
        {0x1EFFF, true}, {0x1F000, false},
    };
    for (usize i = 0; i < ARRAY_LEN(k_cases); i++) {
        u8 enc[4];
        u32 n = utf8_encode(k_cases[i].cp, enc);
        Str text = str_fmt(a, "abc%.*sdef", (int)n, (const char *)enc);
        Str want = k_cases[i].letter ? text : S("abc,def");
        Str got = words_of(a, text, false);
        if (!str_eq(got, want)) test_fail(__FILE__, __LINE__, "U+%X", k_cases[i].cp);
    }
    // The ASCII letters and their neighbours.
    CHECK_STR(words_of(a, S("Aaa@bbb[ccc`ddd{eee Zzz"), true), S("Aaa,bbb,ccc,ddd,eee,Zzz"));
    CHECK_STR(words_of(a, S("zzz aaa ZZZa"), false), S("zzz,aaa"));
    // A broken UTF-8 byte is no letter.
    CHECK_STR(words_of(a,
                       S("abc\xff"
                         "def"),
                       false),
              S("abc,def"));
    arena_free(a);
}

TEST(spell_words_edges) {
    Arena *a = arena_new(0);
    // Every blank separates; a control character is not a blank and not a letter.
    CHECK_STR(words_of(a, S("one\ttwo\nthree\rfour\ffive\vsix\x01sev"), false),
              S("one,two,three,four,five,six,sev"));
    // Each mark that makes a run of characters code.
    static const char marks[] = "/\\@_=<>{}[]#$%&|~`^*+";
    for (const char *m = marks; *m; m++) {
        Str text = str_fmt(a, "word%cword ok fine", *m);
        if (!str_eq(words_of(a, text, false), S("fine")))
            test_fail(__FILE__, __LINE__, "mark %c", *m);
    }
    CHECK_STR(words_of(a, S("call() a:b: ns::name okay"), false), S("okay"));
    // A dot between letters or digits is code; at an end it is punctuation.
    CHECK_STR(words_of(a, S(".start end. mid.dle 1.2 v.2 2.v and"), false), S("start,end,and"));
    // Digits next to letters are code; alone, or next to punctuation, they are not.
    CHECK_STR(words_of(a, S("abc1 1abc 2024 (1)word word,2 end"), false), S("word,word,end"));
    // Capitals inside a word, at the end of the run too.
    CHECK_STR(words_of(a, S("aB ABc wordAB ABCd good"), false), S("good"));
    // Three letters are checked, two are not; apostrophes are not letters; capitals only are not
    // checked, a capital first is.
    CHECK_STR(words_of(a, S("ab abc a'b ab'c ABC Abc été"), false), S("abc,ab'c,Abc,été"));
    // An apostrophe needs a letter after it to be inside a word, the typographic one too.
    CHECK_STR(words_of(a, S("dogs' don\xe2\x80\x99 won\xe2\x80\x99t"), false),
              S("dogs,don,won\xe2\x80\x99t"));
    CHECK_STR(words_of(a, S("end\xe2\x80\x99"), false), S("end"));
    CHECK_STR(words_of(a, S("ab\xe2\x80"), false), S(""));
    // Names: the splits, and a run of capitals that ends the name.
    CHECK_STR(words_of(a, S("fooBar2baz XMLParser parseXML a_bcd"), true),
              S("foo,Bar,baz,Parser,parse,bcd"));
    arena_free(a);
}

TEST(spell_dictionary_edges) {
    SpellDict *d = spell_new();
    char long_word[66];
    memset(long_word, 'q', sizeof long_word);
    CHECK(spell_add_word(d, (Str){long_word, 64}));
    CHECK(!spell_add_word(d, (Str){long_word, 65}));
    CHECK(spell_known(d, (Str){long_word, 64}));
    CHECK(spell_known(d, (Str){long_word, 65})); // too long to check
    CHECK(!spell_known(d, (Str){long_word, 63}));
    CHECK(!spell_add_word(d, S("")));
    CHECK(!spell_add_word(d, S("del\x7f")));
    CHECK(!spell_add_word(d, S("tab\there")));
    CHECK(spell_add_word(d, S("été")));
    CHECK(spell_known(d, S("été")));
    CHECK(spell_add_word(d, S("~tilde")));
    // Lines: CRLF, a count, comments, words with flags or morphology, blanks.
    CHECK_EQ(spell_add_list(d, S("3\r\nalpha\r\nbeta/XY\r\n#gamma\r\ndelta po:noun\r\n\r\n9to5\n")),
             4);
    CHECK(spell_known(d, S("alpha")) && spell_known(d, S("beta")) && spell_known(d, S("delta")));
    CHECK(!spell_known(d, S("gamma")));
    CHECK(spell_known(d, S("9to5")));
    CHECK(spell_add_list(d, S("last")) == 1 && spell_known(d, S("last")));
    spell_free(d);
}

TEST(spell_endings_edges) {
    SpellDict *d = spell_new();
    spell_add_list(d, S("cat\nwalk\ntry\nmake\nshop\nhope\nkind\nreal\ncare\nwork\nlocal\n"
                        "move\nact\nact\ngo\nbox\nmove\n"));
    static const struct {
        const char *word;
        bool known;
    } k_cases[] = {
        {"cats", true},           {"cat's", true},      {"catss", false},       {"walked", true},
        {"walking", true},        {"walker", true},     {"tries", true},        {"tried", true},
        {"trier", true},          {"making", true},     {"maked", true},        {"shopped", true},
        {"shopping", true},       {"shopper", true},    {"hoped", true},        {"kindness", true},
        {"kindly", true},         {"really", true},     {"careful", true},      {"careless", true},
        {"workable", true},       {"localize", true},   {"localization", true}, {"movement", true},
        {"boxes", true},          {"unkind", true},     {"rework", true},       {"re-work", true},
        {"unkindly", true},       {"unkindness", true}, {"ungo", false},        {"walkingly", true},
        {"walkingnesses", false}, {"gos", false},       {"es", false},          {"xkind", false},
        {"kinds's", true},        {"overwork", true},   {"interact", true},
    };
    for (usize i = 0; i < ARRAY_LEN(k_cases); i++)
        if (spell_known(d, str_from_cstr(k_cases[i].word)) != k_cases[i].known)
            test_fail(__FILE__, __LINE__, "%s", k_cases[i].word);
    spell_free(d);
}

TEST(spell_suggestions_edges) {
    Arena *a = arena_new(0);
    SpellDict *d = spell_new();
    spell_add_list(d, S("abcdef\nabcxyz\nab\nabcdefgh\nzbcdef\nabdcef\nbacdef\n"));
    Str s[8];
    // Two edits away is suggested, three is not; nor a length two away and one more.
    u32 n = spell_suggest(d, S("abcdxx"), a, s, 8);
    bool has_abcdef = false, has_xyz = false;
    for (u32 i = 0; i < n; i++) {
        has_abcdef |= str_eq(s[i], S("abcdef"));
        has_xyz |= str_eq(s[i], S("abcxyz"));
    }
    CHECK(has_abcdef && !has_xyz);
    n = spell_suggest(d, S("abcd"), a, s, 8);
    bool has_ab = false, has_gh = false;
    for (u32 i = 0; i < n; i++) {
        has_ab |= str_eq(s[i], S("ab"));
        has_gh |= str_eq(s[i], S("abcdefgh"));
    }
    CHECK(has_ab && !has_gh);
    // A swap of neighbours is one edit: closest first, the same letters first among equals, then
    // the same first letter, then alphabetical.
    n = spell_suggest(d, S("abcedf"), a, s, 8);
    CHECK(n >= 3);
    CHECK_STR(s[0], S("abcdef"));
    n = spell_suggest(d, S("xbcdef"), a, s, 3);
    CHECK_EQ(n, 3);
    CHECK_STR(s[0], S("abcdef"));
    CHECK_STR(s[1], S("zbcdef"));
    // The case of the word: capitals, a capital first, as in the dictionary otherwise.
    CHECK_EQ(spell_suggest(d, S("ABCDEX"), a, s, 1), 1);
    CHECK_STR(s[0], S("ABCDEF"));
    CHECK_EQ(spell_suggest(d, S("Abcdex"), a, s, 1), 1);
    CHECK_STR(s[0], S("Abcdef"));
    CHECK_EQ(spell_suggest(d, S("aBcdex"), a, s, 1), 1);
    CHECK_STR(s[0], S("abcdef"));
    CHECK_EQ(spell_suggest(d, S("abcdef"), a, s, 8), 4); // never the word itself
    CHECK_EQ(spell_suggest(d, S("abcdex"), a, s, 0), 0);
    CHECK_EQ(spell_suggest(d, S(""), a, s, 8), 0);
    spell_free(d);
    // More candidates than are kept: the best ones stay.
    d = spell_new();
    Str list = S("");
    for (u32 i = 0; i < 200; i++)
        list = str_fmt(a, "%.*swor%c%c\n", STR_ARG(list), 'a' + i % 26, 'a' + i / 26);
    list = str_concat(a, list, S("word\n"));
    spell_add_list(d, list);
    n = spell_suggest(d, S("wrod"), a, s, 1);
    CHECK_EQ(n, 1);
    CHECK_STR(s[0], S("word"));
    spell_free(d);
    arena_free(a);
}

// The words of texts held in buffers of exactly their size, so that a read past the end of a
// chunk at the end of the text is caught.
TEST(spell_words_stay_inside) {
    static const char *const k_texts[] = {
        "word",
        "ab\xe2\x80\x99",
        "don\xe2\x80\x99t",
        "end.",
        "a.b",
        "x()",
        "ns::x",
        "abc1",
        "1abc",
        "aB",
        "ABc",
        "wordAB",
        "fooBar",
        "HTTPServer",
        "it's",
        "dogs'",
        "été",
        "abc\xc3",
    };
    for (usize i = 0; i < ARRAY_LEN(k_texts); i++) {
        usize n = strlen(k_texts[i]);
        char *exact = malloc(n);
        memcpy(exact, k_texts[i], n);
        for (int names = 0; names < 2; names++) {
            SpellWord w[8];
            u32 count = spell_words((Str){exact, n}, names, w, 8);
            for (u32 k = 0; k < count; k++) CHECK(w[k].end <= n);
        }
        free(exact);
    }
}

// Every word stays findable after the table grew, the first one of all included.
TEST(spell_all_words_after_growing) {
    SpellDict *d = spell_new();
    Arena *a = arena_new(0);
    for (u32 i = 0; i < 3000; i++) spell_add_word(d, str_fmt(a, "zq%ux", i * 7919));
    for (u32 i = 0; i < 3000; i++)
        if (!spell_known(d, str_fmt(a, "zq%ux", i * 7919))) {
            test_fail(__FILE__, __LINE__, "word %u lost", i);
            break;
        }
    CHECK(spell_known(d, S("args"))); // the first word of the built-in list
    arena_free(a);
    spell_free(d);
}

static bool suggests(const SpellDict *d, Arena *a, Str word, Str want) {
    Str s[16];
    u32 m = spell_suggest(d, word, a, s, ARRAY_LEN(s));
    for (u32 i = 0; i < m; i++)
        if (str_eq(s[i], want)) return true;
    return false;
}

// Capitals of other scripts than ASCII are the same word, and suggestions take them back.
TEST(spell_case_of_every_script) {
    Arena *a = arena_new(0);
    SpellDict *d = spell_new();
    spell_add_list(d, S("perché\ncittà\nпривет\nλογος\nışık\nstraße\n"));
    CHECK(spell_known(d, S("Perché")));
    CHECK(spell_known(d, S("PERCHÉ")));
    CHECK(spell_known(d, S("CITTÀ")));
    CHECK(spell_known(d, S("Привет")));
    CHECK(spell_known(d, S("ПРИВЕТ")));
    CHECK(spell_known(d, S("ΛΟΓΟΣ"))); // the final sigma is a sigma
    CHECK(spell_known(d, S("Işık")));  // the dotless i has I for capital
    CHECK(spell_known(d, S("Straße")));
    CHECK(!spell_known(d, S("Citta")));
    CHECK(suggests(d, a, S("Citta"), S("Città")));
    CHECK(suggests(d, a, S("PERCHE"), S("PERCHÉ")));
    // A list in another encoding than UTF-8 adds nothing.
    CHECK_EQ(spell_add_list(d, S("caf\xe9\n")), 0);
    spell_free(d);
    arena_free(a);
}

// An elided article or preposition before a known word: Italian, French, Catalan.
TEST(spell_elisions) {
    SpellDict *d = spell_new();
    spell_add_list(d, S("albero\nanno\nè\nil\nhome\n"));
    CHECK(spell_known(d, S("l'albero")));
    CHECK(spell_known(d, S("dell'anno")));
    CHECK(spell_known(d, S("c'è")));
    CHECK(spell_known(d, S("l\xe2\x80\x99"
                           "albero")));
    CHECK(spell_known(d, S("qu'il")));
    CHECK(spell_known(d, S("lorsqu'il"))); // seven letters elided
    CHECK(spell_known(d, S("l'home")));
    CHECK(spell_known(d, S("all'l'albero"))); // one after the other
    CHECK(!spell_known(d, S("l'alberro")));
    CHECK(!spell_known(d, S("abcdefgh'albero"))); // too long to be elided
    CHECK(!spell_known(d, S("'albero")));
    CHECK(!spell_known(d, S("albero'")));
    CHECK(!spell_known(d, S("l'")));
    spell_free(d);
}

TEST(spell_english_endings_turned_off) {
    SpellDict *d = spell_new();
    spell_add_list(d, S("file\nhappy\n"));
    CHECK(spell_known(d, S("files")) && spell_known(d, S("unhappy")));
    spell_set_english_endings(d, false);
    CHECK(spell_known(d, S("file")));
    CHECK(!spell_known(d, S("files")));
    CHECK(!spell_known(d, S("unhappy")));
    CHECK(spell_known(d, S("l'file"))); // elisions are not English
    spell_free(d);
}

static const char k_aff[] = "# rules\n"
                            "SET UTF-8\n"
                            "SFX S Y 2\n"
                            "SFX S o i o\n"
                            "SFX S 0 s [^o]\n"
                            "PFX R Y 1\n"
                            "PFX R 0 ri .\n"
                            "SFX N N 1\n"
                            "SFX N 0 ne/XY .\n"
                            "SFX H Y 2\n"
                            "SFX H are hi [cg]are\n"
                            "SFX H are i [^cg]are\n"
                            "NEEDAFFIX X\n"
                            "FORBIDDENWORD F\n"
                            "ONLYINCOMPOUND C\n";

TEST(spell_hunspell_affixes) {
    SpellDict *d = spell_new();
    spell_set_english_endings(d, false);
    CHECK_EQ(spell_add_hunspell(d,
                                S("8\ngatto/SR\nfare/R\ncasa/SX\nbrutto/F\ncane/NR\npagare/H\n"
                                  "parlare/H\nmezzo/C\n"),
                                str_from_cstr(k_aff)),
             6);
    CHECK(spell_known(d, S("gatto")));
    CHECK(spell_known(d, S("gatti")));
    CHECK(spell_known(d, S("Gatti")));
    CHECK(spell_known(d, S("rigatto")));
    CHECK(spell_known(d, S("rigatti"))); // a prefix and a suffix, both cross products
    CHECK(!spell_known(d, S("gattos"))); // the condition [^o] refuses it
    CHECK(spell_known(d, S("rifare")));
    CHECK(!spell_known(d, S("fari"))); // fare has no S
    CHECK(!spell_known(d, S("casa"))); // NEEDAFFIX: only a stem
    CHECK(spell_known(d, S("casas")));
    CHECK(!spell_known(d, S("brutto"))); // FORBIDDENWORD
    CHECK(!spell_known(d, S("mezzo")));  // ONLYINCOMPOUND, and compounds are not made
    CHECK(spell_known(d, S("canene")));
    CHECK(spell_known(d, S("ricane")));
    CHECK(!spell_known(d, S("ricanene"))); // N allows no cross product
    CHECK(spell_known(d, S("paghi")));     // [cg]are
    CHECK(spell_known(d, S("parli")));     // [^cg]are
    CHECK(!spell_known(d, S("pagi")));
    CHECK(!spell_known(d, S("parlhi")));
    CHECK(!spell_known(d, S("ri")));
    // A word made a word by itself.
    CHECK(spell_add_word(d, S("casa")));
    CHECK(spell_known(d, S("casa")));
    CHECK(!spell_add_word(d, S("casa")));
    spell_free(d);
}

TEST(spell_hunspell_flag_kinds) {
    SpellDict *d = spell_new();
    spell_set_english_endings(d, false);
    spell_add_hunspell(d, S("1\ngatto/AaBb\n"),
                       S("FLAG long\nSFX Aa Y 1\nSFX Aa o i o\nSFX Ab Y 1\nSFX Ab o e o\n"));
    CHECK(spell_known(d, S("gatti")));
    CHECK(!spell_known(d, S("gatte")));
    spell_add_hunspell(d, S("1\ncane/7,12\n"),
                       S("FLAG num\nSFX 12 Y 1\nSFX 12 e i e\nSFX 1 Y 1\nSFX 1 e o e\n"));
    CHECK(spell_known(d, S("cani")));
    CHECK(!spell_known(d, S("cano")));
    spell_add_hunspell(d, S("2\nfare/2\nmela/9\n"),
                       S("AF 2\nAF S\nAF R\nPFX R Y 1\nPFX R 0 ri .\nSFX S Y 1\nSFX S a e a\n"));
    CHECK(spell_known(d, S("rifare")));
    CHECK(spell_known(d, S("mela"))); // an alias that does not exist: no flags
    CHECK(!spell_known(d, S("mele")));
    spell_add_hunspell(d, S("1\nlibro/À\n"), S("SFX À Y 1\nSFX À o i o\n"));
    CHECK(spell_known(d, S("libri")));
    // The flags of one .aff do not reach the words of another.
    spell_add_hunspell(d, S("1\nsole/S\n"), S("SFX S Y 1\nSFX S e xyz e\n"));
    CHECK(spell_known(d, S("solxyz")));
    CHECK(!spell_known(d, S("mele")));
    CHECK(!spell_known(d, S("sola")));
    spell_free(d);
}

TEST(spell_hunspell_latin1_and_damage) {
    SpellDict *d = spell_new();
    spell_set_english_endings(d, false);
    // Latin-1 and Latin-9, whole files in it, a byte order mark on UTF-8.
    spell_add_hunspell(d, S("2\ncitt\xe0\ncaf\xe9/S\n"),
                       S("SET ISO8859-1\nSFX S Y 1\nSFX S 0 s .\n"));
    CHECK(spell_known(d, S("città")));
    CHECK(spell_known(d, S("cafés")));
    spell_add_hunspell(d,
                       S("1\n\xbd"
                         "uvre\n"),
                       S("SET ISO8859-15\n"));
    CHECK(spell_known(d, S("œuvre")));
    spell_add_hunspell(d,
                       S("\xEF\xBB\xBF"
                         "1\nbom\n"),
                       S("\xEF\xBB\xBFSET UTF-8\n"));
    CHECK(spell_known(d, S("bom")));
    // Broken rules are skipped; the words still come in.
    CHECK_EQ(spell_add_hunspell(
                 d, S("3\nalfa/ZQ\nbeta/W\ngamma\n"),
                 S("SFX\nSFX Z\nSFX Z Y\nSFX Z Y 999999999999\nSFX Z o\n"
                   "SFX Z a e [ab\nSFX Q Y 1\nSFX Q a i a\n"
                   "SFX W Y 1\nSFX W 0 "
                   "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx .\n"
                   "PFX\nAF\nFLAG\n")),
             3);
    CHECK(spell_known(d, S("alfa")) && spell_known(d, S("beta")) && spell_known(d, S("gamma")));
    CHECK(!spell_known(d, S("alfe"))); // its condition never closes
    spell_free(d);
}

// The forms the rules make are suggested too, though the dictionary holds only their stems.
TEST(spell_suggestions_of_affixed_forms) {
    Arena *a = arena_new(0);
    SpellDict *d = spell_new();
    spell_set_english_endings(d, false);
    spell_add_hunspell(d, S("2\ngatto/S\ncasa/SX\n"),
                       S("SFX S Y 2\nSFX S o i o\nSFX S 0 s [^o]\nNEEDAFFIX X\n"));
    CHECK(suggests(d, a, S("gattii"), S("gatti")));
    CHECK(suggests(d, a, S("Gatii"), S("Gatti")));
    CHECK(suggests(d, a, S("casaz"), S("casas")));
    CHECK(!suggests(d, a, S("casaz"), S("casa"))); // a stem alone is no word
    spell_free(d);
    arena_free(a);
}
