#include "test.h"

#include "base/utf8.h"
#include "editor/modal.h"
#include "platform/os.h"

#include <stdio.h>
#include <string.h>

// An editor with a modal interpreter, and the application's side played here: what Insert mode
// types, the clipboard, the actions asked for and the last message.
typedef struct Rig {
    Buffer *buf;
    Editor *ed;
    ModalShared *sh;
    Modal *m;
    char clipboard[1024];
    char actions[1024];
    char message[512];
    char opened[256];
    int scrolled;
} Rig;

static void host_action(void *user, const char *name) {
    Rig *r = user;
    size_t n = strlen(r->actions);
    snprintf(r->actions + n, sizeof r->actions - n, "%s%s", n ? " " : "", name);
}

static void host_open(void *user, Str path) {
    Rig *r = user;
    snprintf(r->opened, sizeof r->opened, "%.*s", STR_ARG(path));
}

static void host_message(void *user, Str text) {
    Rig *r = user;
    snprintf(r->message, sizeof r->message, "%.*s", STR_ARG(text));
}

static void host_clip_set(void *user, Str text) {
    Rig *r = user;
    snprintf(r->clipboard, sizeof r->clipboard, "%.*s", STR_ARG(text));
}

static Str host_clip_get(void *user, Arena *arena) {
    Rig *r = user;
    return str_dup(arena, str_from_cstr(r->clipboard));
}

static Str host_comment(void *user, Arena *arena) {
    (void)user;
    return str_dup(arena, S("//"));
}

static void host_scroll(void *user, ModalScroll where) {
    Rig *r = user;
    r->scrolled = (int)where + 1;
}

static void rig_open(Rig *r, const char *text, ModalOptions o) {
    memset(r, 0, sizeof *r);
    r->buf = buf_new(1, str_from_cstr(text));
    r->ed = editor_new(r->buf);
    r->sh = modal_shared_new();
    ModalHost host = {r,
                      host_action,
                      host_open,
                      host_message,
                      host_clip_set,
                      host_clip_get,
                      host_comment,
                      host_scroll};
    modal_shared_set_host(r->sh, &host);
    modal_shared_set_options(r->sh, o);
    r->m = modal_new(r->ed, r->sh);
    editor_set_cursor(r->ed, 0);
}

static void vim(Rig *r, const char *text) {
    rig_open(r, text,
             (ModalOptions){.flavor = MODAL_FLAVOR_VIM, .clipboard = MODAL_CLIPBOARD_NEVER});
}

static void helix(Rig *r, const char *text) {
    rig_open(r, text,
             (ModalOptions){.flavor = MODAL_FLAVOR_HELIX, .clipboard = MODAL_CLIPBOARD_NEVER});
}

static void rig_close(Rig *r) {
    modal_free(r->m);
    modal_shared_free(r->sh);
    editor_free(r->ed);
    buf_free(r->buf);
}

static const struct {
    const char *name;
    u32 key;
} k_names[] = {
    {"Esc", MODAL_KEY_ESCAPE},
    {"CR", MODAL_KEY_ENTER},
    {"BS", MODAL_KEY_BACKSPACE},
    {"Tab", MODAL_KEY_TAB},
    {"Del", MODAL_KEY_DELETE},
    {"Left", MODAL_KEY_LEFT},
    {"Right", MODAL_KEY_RIGHT},
    {"Up", MODAL_KEY_UP},
    {"Down", MODAL_KEY_DOWN},
    {"Home", MODAL_KEY_HOME},
    {"End", MODAL_KEY_END},
    {"PageDown", MODAL_KEY_PAGE_DOWN},
    {"lt", '<'},
    {"Space", ' '},
};

// What the application does with a key the interpreter leaves in Insert mode.
static void app_key(Rig *r, u32 key) {
    switch (key) {
    case MODAL_KEY_ENTER:
        editor_newline(r->ed);
        break;
    case MODAL_KEY_BACKSPACE:
        editor_delete(r->ed, MOVE_LEFT);
        break;
    case MODAL_KEY_TAB:
        editor_tab(r->ed);
        break;
    case MODAL_KEY_DELETE:
        editor_delete(r->ed, MOVE_RIGHT);
        break;
    case MODAL_KEY_LEFT:
        editor_move(r->ed, MOVE_LEFT, false);
        break;
    case MODAL_KEY_RIGHT:
        editor_move(r->ed, MOVE_RIGHT, false);
        break;
    default:
        break;
    }
}

static void press(Rig *r, u32 key) {
    if (key >= 0x20 && !(key >= 0xE000 && key < 0xF000)) {
        u8 enc[4];
        Str s = {(const char *)enc, utf8_encode(key, enc)};
        if (!modal_text(r->m, s)) editor_type(r->ed, s);
        return;
    }
    if (!modal_key(r->m, key)) app_key(r, key);
}

// Keys as Vim's documentation writes them: "ciwfoo<Esc>", "<C-r>", "<A-;>".
static void keys(Rig *r, const char *s) {
    while (*s) {
        if (*s == '<') {
            const char *end = strchr(s, '>');
            if (end && end > s + 1) {
                Str name = {s + 1, (usize)(end - s - 1)};
                u32 key = 0;
                if (name.len == 3 && name.ptr[0] == 'C' && name.ptr[1] == '-')
                    key = MODAL_CTRL(name.ptr[2]);
                if (name.len == 3 && name.ptr[0] == 'A' && name.ptr[1] == '-')
                    key = MODAL_ALT(name.ptr[2]);
                for (usize i = 0; !key && i < ARRAY_LEN(k_names); i++)
                    if (str_eq(name, str_from_cstr(k_names[i].name))) key = k_names[i].key;
                if (key) {
                    press(r, key);
                    s = end + 1;
                    continue;
                }
            }
        }
        u32 cp;
        bool valid;
        u32 n = utf8_decode((const u8 *)s, strlen(s), &cp, &valid);
        press(r, cp);
        s += n ? n : 1;
    }
}

static bool text_is(Rig *r, const char *want) {
    ArenaMark scratch = scratch_begin(NULL);
    Str got = rope_to_str(buf_text(r->buf), scratch.arena);
    bool ok = str_eq(got, str_from_cstr(want));
    if (!ok) fprintf(stderr, "    text is \"%.*s\", expected \"%s\"\n", STR_ARG(got), want);
    scratch_end(scratch);
    return ok;
}

static bool cursor_is(Rig *r, u32 at) {
    SelRange p = editor_primary(r->ed);
    bool ok = p.start == at && p.end == at;
    if (!ok)
        fprintf(stderr, "    primary is [%u, %u), expected a cursor at %u\n", p.start, p.end, at);
    return ok;
}

static bool sel_is(Rig *r, u32 i, u32 start, u32 end) {
    if (i >= editor_sel_count(r->ed)) {
        fprintf(stderr, "    no selection %u (%u of them)\n", i, editor_sel_count(r->ed));
        return false;
    }
    SelRange s = editor_sel(r->ed, i);
    bool ok = s.start == start && s.end == end;
    if (!ok)
        fprintf(stderr, "    selection %u is [%u, %u), expected [%u, %u)\n", i, s.start, s.end,
                start, end);
    return ok;
}

static bool reg_is(Rig *r, u32 name, const char *want, bool linewise) {
    Str text;
    bool lw;
    if (!modal_register(r->sh, name, &text, &lw)) {
        fprintf(stderr, "    register %c is empty\n", (char)name);
        return false;
    }
    bool ok = str_eq(text, str_from_cstr(want)) && lw == linewise;
    if (!ok)
        fprintf(stderr, "    register %c is \"%.*s\" (%s)\n", (char)name, STR_ARG(text),
                lw ? "lines" : "chars");
    return ok;
}

// --- Vim: motions ----------------------------------------------------------------------------

TEST(modal_vim_moves_by_characters_and_lines) {
    Rig r;
    vim(&r, "abc\ndefgh\nij\n");
    keys(&r, "l");
    CHECK(cursor_is(&r, 1));
    keys(&r, "ll");
    CHECK(cursor_is(&r, 2)); // the cursor stays on the last character
    keys(&r, "j");
    CHECK(cursor_is(&r, 6));
    keys(&r, "$j");
    CHECK(cursor_is(&r, 11)); // $ keeps going to the end of each line
    keys(&r, "k");
    CHECK(cursor_is(&r, 8));
    keys(&r, "0");
    CHECK(cursor_is(&r, 4));
    keys(&r, "gg");
    CHECK(cursor_is(&r, 0));
    keys(&r, "G");
    CHECK(cursor_is(&r, 10)); // the last line; the final line break makes none
    keys(&r, "2G");
    CHECK(cursor_is(&r, 4));
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    rig_close(&r);
}

TEST(modal_vim_word_motions) {
    Rig r;
    vim(&r, "foo.bar baz\n\nqux");
    keys(&r, "w");
    CHECK(cursor_is(&r, 3));
    keys(&r, "w");
    CHECK(cursor_is(&r, 4));
    keys(&r, "W");
    CHECK(cursor_is(&r, 8));
    keys(&r, "w");
    CHECK(cursor_is(&r, 12)); // an empty line is a word
    keys(&r, "w");
    CHECK(cursor_is(&r, 13));
    keys(&r, "b");
    CHECK(cursor_is(&r, 12));
    keys(&r, "bB");
    CHECK(cursor_is(&r, 0));
    keys(&r, "e");
    CHECK(cursor_is(&r, 2));
    keys(&r, "E");
    CHECK(cursor_is(&r, 6));
    keys(&r, "3w");
    CHECK(cursor_is(&r, 13));
    keys(&r, "ge");
    CHECK(cursor_is(&r, 12));
    rig_close(&r);
}

TEST(modal_vim_find_character_and_repeat) {
    Rig r;
    vim(&r, "a,b,c,d");
    keys(&r, "f,");
    CHECK(cursor_is(&r, 1));
    keys(&r, ";");
    CHECK(cursor_is(&r, 3));
    keys(&r, ",");
    CHECK(cursor_is(&r, 1));
    keys(&r, "0t,");
    CHECK(cursor_is(&r, 0));
    keys(&r, "$F,");
    CHECK(cursor_is(&r, 5));
    keys(&r, "T,");
    CHECK(cursor_is(&r, 4));
    keys(&r, "0"
             "2f,");
    CHECK(cursor_is(&r, 3));
    keys(&r, "fz"); // not there: nothing moves
    CHECK(cursor_is(&r, 3));
    rig_close(&r);
}

TEST(modal_vim_brackets_paragraphs_and_lines) {
    Rig r;
    vim(&r, "f(a, (b)) x\n\npara\ngraph\n\nend");
    keys(&r, "%");
    CHECK(cursor_is(&r, 8));
    keys(&r, "%");
    CHECK(cursor_is(&r, 1));
    keys(&r, "}");
    CHECK(cursor_is(&r, 12));
    keys(&r, "}");
    CHECK(cursor_is(&r, 24));
    keys(&r, "{");
    CHECK(cursor_is(&r, 12));
    keys(&r, "+");
    CHECK(cursor_is(&r, 13));
    keys(&r, "-");
    CHECK(cursor_is(&r, 12));
    rig_close(&r);
}

// --- Vim: operators --------------------------------------------------------------------------

TEST(modal_vim_delete_with_motions_and_counts) {
    Rig r;
    vim(&r, "one two three four five six\n");
    keys(&r, "dw");
    CHECK(text_is(&r, "two three four five six\n"));
    CHECK(reg_is(&r, '"', "one ", false));
    keys(&r, "d2w");
    CHECK(text_is(&r, "four five six\n"));
    keys(&r, "2d2w"); // counts multiply
    CHECK(text_is(&r, "\n"));
    rig_close(&r);

    vim(&r, "last word\nnext");
    keys(&r, "wdw"); // dw on the last word keeps the line break
    CHECK(text_is(&r, "last \nnext"));
    keys(&r, "0d$");
    CHECK(text_is(&r, "\nnext"));
    keys(&r, "jdiw");
    CHECK(text_is(&r, "\n"));
    rig_close(&r);
}

TEST(modal_vim_change_word_is_change_to_end) {
    Rig r;
    vim(&r, "hello world");
    keys(&r, "cwbye<Esc>");
    CHECK(text_is(&r, "bye world"));
    CHECK(cursor_is(&r, 2));
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    keys(&r, "u");
    CHECK(text_is(&r, "hello world")); // the change and its typing are one undo step
    keys(&r, "<C-r>");
    CHECK(text_is(&r, "bye world"));
    rig_close(&r);
}

TEST(modal_vim_lines) {
    Rig r;
    vim(&r, "a\nb\nc\nd\n");
    keys(&r, "dd");
    CHECK(text_is(&r, "b\nc\nd\n"));
    CHECK(reg_is(&r, '"', "a\n", true));
    keys(&r, "p");
    CHECK(text_is(&r, "b\na\nc\nd\n"));
    CHECK(cursor_is(&r, 2));
    keys(&r, "2yyP");
    CHECK(text_is(&r, "b\na\nc\na\nc\nd\n"));
    keys(&r, "G3dd"); // from the empty last line: only what there is
    keys(&r, "gg2dd");
    CHECK(text_is(&r, "c\na\nc\n")); // 3dd on the last line takes the one there is
    rig_close(&r);

    vim(&r, "x\nlast");
    keys(&r, "jdd"); // the last line, without a line break: the one before goes
    CHECK(text_is(&r, "x"));
    rig_close(&r);

    vim(&r, "    indented\nline");
    keys(&r, "ccnew<Esc>");
    CHECK(text_is(&r, "    new\nline"));
    keys(&r, "jSx<Esc>");
    CHECK(text_is(&r, "    new\nx"));
    rig_close(&r);
}

TEST(modal_vim_shorthands) {
    Rig r;
    vim(&r, "abcdef\nghi");
    keys(&r, "x");
    CHECK(text_is(&r, "bcdef\nghi"));
    keys(&r, "3x");
    CHECK(text_is(&r, "ef\nghi"));
    keys(&r, "$X");
    CHECK(text_is(&r, "f\nghi"));
    keys(&r, "jlD");
    CHECK(text_is(&r, "f\ng"));
    keys(&r, "Cz<Esc>"); // D left the cursor on the g
    CHECK(text_is(&r, "f\nz"));
    keys(&r, "0sY<Esc>");
    CHECK(text_is(&r, "f\nY"));
    keys(&r, "kJ");
    CHECK(text_is(&r, "f Y"));
    rig_close(&r);
}

TEST(modal_vim_text_objects) {
    Rig r;
    vim(&r, "call(a, \"x y\", [1, 2]) end");
    keys(&r, "2fadi(");
    CHECK(text_is(&r, "call() end"));
    keys(&r, "u");
    keys(&r, "0f\"ldi\"");
    CHECK(text_is(&r, "call(a, \"\", [1, 2]) end"));
    keys(&r, "u0f1ca[[]<Esc>");
    CHECK(text_is(&r, "call(a, \"x y\", []) end"));
    keys(&r, "u0fxda\""); // no blank after it: the one before goes
    CHECK(text_is(&r, "call(a,, [1, 2]) end"));
    keys(&r, "u$yiw");
    CHECK(reg_is(&r, '"', "end", false));
    keys(&r, "u0wdaw"); // a word of punctuation
    CHECK(text_is(&r, "calla, \"x y\", [1, 2]) end"));
    rig_close(&r);

    vim(&r, "fn {\n    one\n    two\n}\n");
    keys(&r, "jdi{");
    CHECK(text_is(&r, "fn {\n}\n"));
    keys(&r, "uggf{da{");
    CHECK(text_is(&r, "fn \n"));
    rig_close(&r);

    vim(&r, "a\nb\n\nc\n");
    keys(&r, "dap");
    CHECK(text_is(&r, "c\n"));
    rig_close(&r);

    vim(&r, "<a><b>text</b></a>");
    keys(&r, "fedit");
    CHECK(text_is(&r, "<a><b></b></a>"));
    keys(&r, "udat");
    CHECK(text_is(&r, "<a></a>"));
    rig_close(&r);
}

TEST(modal_vim_case_indent_and_comments) {
    Rig r;
    vim(&r, "hello world\nline");
    keys(&r, "gUiw");
    CHECK(text_is(&r, "HELLO world\nline"));
    keys(&r, "wg~w");
    CHECK(text_is(&r, "HELLO WORLD\nline"));
    keys(&r, "guu");
    CHECK(text_is(&r, "hello world\nline"));
    keys(&r, "~");
    CHECK(text_is(&r, "Hello world\nline"));
    CHECK(cursor_is(&r, 1));
    keys(&r, ">>");
    CHECK(text_is(&r, "    Hello world\nline"));
    keys(&r, "<<");
    CHECK(text_is(&r, "Hello world\nline"));
    keys(&r, "gcj");
    CHECK(text_is(&r, "// Hello world\n// line"));
    keys(&r, "gcc");
    CHECK(text_is(&r, "Hello world\n// line"));
    keys(&r, "rJ");
    CHECK(text_is(&r, "Jello world\n// line"));
    keys(&r, "3rx");
    CHECK(text_is(&r, "xxxlo world\n// line"));
    rig_close(&r);
}

TEST(modal_vim_increment) {
    Rig r;
    vim(&r, "x = 9; y = -3");
    keys(&r, "<C-a>");
    CHECK(text_is(&r, "x = 10; y = -3"));
    keys(&r, "w5<C-x>");
    CHECK(text_is(&r, "x = 10; y = -8")); // the next number on the line
    rig_close(&r);
}

// --- Vim: registers, put, the clipboard -------------------------------------------------------

TEST(modal_vim_named_and_numbered_registers) {
    Rig r;
    vim(&r, "alpha beta gamma\nline2\n");
    keys(&r, "\"ayiw");
    CHECK(reg_is(&r, 'a', "alpha", false));
    Str none;
    bool none_lines;
    CHECK(!modal_register(r.sh, '0', &none, &none_lines)); // a named register is not a yank's 0
    keys(&r, "yl");
    CHECK(reg_is(&r, '0', "a", false));
    keys(&r, "w\"Ayiw");
    CHECK(reg_is(&r, 'a', "alphabeta", false));
    keys(&r, "j\"_dd");
    CHECK(text_is(&r, "alpha beta gamma\n"));
    CHECK(reg_is(&r, '"', "alphabeta", false)); // the black hole leaves the others alone
    keys(&r, "dd");
    CHECK(reg_is(&r, '1', "alpha beta gamma\n", true));
    keys(&r, "\"ap");
    CHECK(text_is(&r, "alphabeta"));
    keys(&r, "x");
    CHECK(reg_is(&r, '-', "a", false));
    rig_close(&r);
}

TEST(modal_vim_put_characters) {
    Rig r;
    vim(&r, "abc");
    keys(&r, "ylp");
    CHECK(text_is(&r, "aabc"));
    CHECK(cursor_is(&r, 1));
    keys(&r, "3P");
    CHECK(text_is(&r, "aaaaabc"));
    keys(&r, "$ylgp");
    CHECK(text_is(&r, "aaaaabcc"));
    rig_close(&r);
}

TEST(modal_vim_clipboard_options) {
    Rig r;
    rig_open(&r, "one two",
             (ModalOptions){.flavor = MODAL_FLAVOR_VIM, .clipboard = MODAL_CLIPBOARD_ALWAYS});
    keys(&r, "yiw");
    CHECK(!strcmp(r.clipboard, "one"));
    keys(&r, "wdiw");
    CHECK(!strcmp(r.clipboard, "two"));
    snprintf(r.clipboard, sizeof r.clipboard, "from outside");
    keys(&r, "p");
    CHECK(text_is(&r, "one from outside"));
    rig_close(&r);

    rig_open(&r, "one two",
             (ModalOptions){.flavor = MODAL_FLAVOR_VIM, .clipboard = MODAL_CLIPBOARD_ON_YANK});
    keys(&r, "yiw");
    CHECK(!strcmp(r.clipboard, "one"));
    keys(&r, "wdiw");
    CHECK(!strcmp(r.clipboard, "one")); // a delete stays in the registers
    keys(&r, "p");
    CHECK(text_is(&r, "one two"));
    rig_close(&r);

    vim(&r, "one two");
    keys(&r, "yiw");
    CHECK(!r.clipboard[0]);
    keys(&r, "\"+yiw");
    CHECK(!strcmp(r.clipboard, "one"));
    snprintf(r.clipboard, sizeof r.clipboard, "clip");
    keys(&r, "\"+P");
    CHECK(text_is(&r, "clipone two"));
    rig_close(&r);
}

// --- Vim: Insert mode, Replace mode, repeat ----------------------------------------------------

TEST(modal_vim_insert_commands) {
    Rig r;
    vim(&r, "  mid\n");
    keys(&r, "lix<Esc>");
    CHECK(text_is(&r, " x mid\n"));
    CHECK(cursor_is(&r, 1));
    keys(&r, "ay<Esc>");
    CHECK(text_is(&r, " xy mid\n"));
    keys(&r, "I<<Esc>");
    CHECK(text_is(&r, " <xy mid\n"));
    keys(&r, "A><Esc>");
    CHECK(text_is(&r, " <xy mid>\n"));
    keys(&r, "oafter<Esc>");
    CHECK(text_is(&r, " <xy mid>\n after\n"));
    keys(&r, "Obefore<Esc>");
    CHECK(text_is(&r, " <xy mid>\n before\n after\n"));
    keys(&r, "gg0gIz<Esc>");
    CHECK(text_is(&r, "z <xy mid>\n before\n after\n"));
    rig_close(&r);
}

TEST(modal_vim_insert_count_and_keys) {
    Rig r;
    vim(&r, "");
    keys(&r, "3ia<Esc>");
    CHECK(text_is(&r, "aaa"));
    keys(&r, "u");
    CHECK(text_is(&r, ""));
    keys(&r, "ione two<C-w>three<Esc>");
    CHECK(text_is(&r, "one three"));
    keys(&r, "yiwA <C-r>\"<Esc>");
    CHECK(text_is(&r, "one three three"));
    keys(&r, "2ox<Esc>");
    CHECK(text_is(&r, "one three three\nx\nx"));
    rig_close(&r);
}

TEST(modal_vim_replace_mode) {
    Rig r;
    vim(&r, "abcd");
    keys(&r, "lRxyzw<Esc>");
    CHECK(text_is(&r, "axyzw"));
    CHECK(cursor_is(&r, 4));
    keys(&r, "u");
    CHECK(text_is(&r, "abcd"));
    rig_close(&r);
}

TEST(modal_vim_dot_repeats_the_last_change) {
    Rig r;
    vim(&r, "a b c d e f");
    keys(&r, "dw.");
    CHECK(text_is(&r, "c d e f"));
    keys(&r, "2.");
    CHECK(text_is(&r, "e f"));
    rig_close(&r);

    vim(&r, "foo bar baz");
    keys(&r, "ciwX<Esc>w.w.");
    CHECK(text_is(&r, "X X X"));
    rig_close(&r);

    vim(&r, "a\nb\nc");
    keys(&r, "A;<Esc>j.j.");
    CHECK(text_is(&r, "a;\nb;\nc;"));
    keys(&r, "u");
    CHECK(text_is(&r, "a;\nb;\nc"));
    rig_close(&r);

    vim(&r, "x");
    keys(&r, "3ia<Esc>.");
    CHECK(text_is(&r, "aaaaaax"));
    rig_close(&r);
}

// --- Vim: Visual mode ----------------------------------------------------------------------------

TEST(modal_vim_visual_characters) {
    Rig r;
    vim(&r, "hello world\nnext");
    keys(&r, "v");
    CHECK_EQ(modal_mode(r.m), MODAL_VISUAL);
    CHECK(sel_is(&r, 0, 0, 1)); // the character under the cursor is selected
    keys(&r, "e");
    CHECK(sel_is(&r, 0, 0, 5));
    keys(&r, "y");
    CHECK(reg_is(&r, '"', "hello", false));
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    CHECK(cursor_is(&r, 0));
    keys(&r, "wvjd"); // j onto a shorter line ends on its last character
    CHECK(text_is(&r, "hello "));
    keys(&r, "u0vllo");
    CHECK(sel_is(&r, 0, 0, 3));
    keys(&r, "<Esc>");
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    keys(&r, "gv");
    CHECK_EQ(modal_mode(r.m), MODAL_VISUAL);
    CHECK(sel_is(&r, 0, 0, 3));
    keys(&r, "U");
    CHECK(text_is(&r, "HELlo world\nnext"));
    keys(&r, "wviwc!<Esc>");
    CHECK(text_is(&r, "HELlo !\nnext"));
    rig_close(&r);
}

TEST(modal_vim_visual_lines_and_put) {
    Rig r;
    vim(&r, "a\nb\nc\nd\n");
    keys(&r, "Vj");
    CHECK_EQ(modal_mode(r.m), MODAL_VISUAL_LINE);
    CHECK(sel_is(&r, 0, 0, 4));
    keys(&r, ">");
    CHECK(text_is(&r, "    a\n    b\nc\nd\n"));
    keys(&r, "jjVd");
    CHECK(text_is(&r, "    a\n    b\nd\n"));
    keys(&r, "ggyiwjviwp");
    CHECK(text_is(&r, "    a\n    a\nd\n"));
    CHECK(reg_is(&r, '"', "b", false));
    keys(&r, "ggVjJ");
    CHECK(text_is(&r, "    a a\nd\n"));
    rig_close(&r);
}

TEST(modal_vim_visual_block) {
    Rig r;
    vim(&r, "abcd\nefgh\nijkl\n");
    keys(&r, "l<C-v>jld");
    CHECK(text_is(&r, "ad\neh\nijkl\n"));
    keys(&r, "u");
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    keys(&r, "gg0<C-v>jjI-<Esc>");
    CHECK(text_is(&r, "-abcd\n-efgh\n-ijkl\n"));
    rig_close(&r);

    vim(&r, "ab\ncd\n");
    keys(&r, "<C-v>jA+<Esc>");
    CHECK(text_is(&r, "a+b\nc+d\n"));
    keys(&r, "0<C-v>jy");
    CHECK(reg_is(&r, '"', "a\nc", false));
    rig_close(&r);
}

TEST(modal_vim_selection_from_outside_enters_visual) {
    Rig r;
    vim(&r, "some text");
    editor_select(r.ed, 0, 4); // a drag of the mouse
    modal_sync(r.m);
    CHECK_EQ(modal_mode(r.m), MODAL_VISUAL);
    keys(&r, "d");
    CHECK(text_is(&r, " text"));
    editor_select(r.ed, 1, 3);
    modal_sync(r.m);
    editor_set_cursor(r.ed, 2);
    modal_sync(r.m);
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    rig_close(&r);
}

// --- Vim: marks, macros, search ----------------------------------------------------------------

TEST(modal_vim_marks_and_jumps) {
    Rig r;
    vim(&r, "one\ntwo\nthree\nfour\n");
    keys(&r, "jlmaG");
    keys(&r, "`a");
    CHECK(cursor_is(&r, 5));
    keys(&r, "G'a");
    CHECK(cursor_is(&r, 4));
    keys(&r, "''");
    CHECK(cursor_is(&r, 14));
    keys(&r, "gg");
    keys(&r, "d'a");
    CHECK(text_is(&r, "three\nfour\n"));
    keys(&r, "`z");
    CHECK(strstr(r.message, "not set") != NULL);
    rig_close(&r);
}

TEST(modal_vim_macros) {
    Rig r;
    vim(&r, "1\n2\n3\n4\n5\n");
    keys(&r, "qaA.<Esc>jq");
    CHECK_EQ(modal_recording(r.m), 0);
    CHECK(reg_is(&r, 'a', "A.\x1bj", false));
    keys(&r, "@a");
    CHECK(text_is(&r, "1.\n2.\n3\n4\n5\n"));
    keys(&r, "2@a");
    CHECK(text_is(&r, "1.\n2.\n3.\n4.\n5\n"));
    keys(&r, "@@");
    CHECK(text_is(&r, "1.\n2.\n3.\n4.\n5.\n"));
    keys(&r, "qbq@b"); // an empty macro does nothing
    CHECK(text_is(&r, "1.\n2.\n3.\n4.\n5.\n"));
    rig_close(&r);
}

TEST(modal_vim_search) {
    Rig r;
    vim(&r, "foo bar\nbaz foo\nfoo");
    keys(&r, "/foo<CR>");
    CHECK(cursor_is(&r, 12));
    keys(&r, "n");
    CHECK(cursor_is(&r, 16));
    keys(&r, "n");
    CHECK(cursor_is(&r, 0)); // wraps around
    keys(&r, "N");
    CHECK(cursor_is(&r, 16));
    keys(&r, "?bar<CR>");
    CHECK(cursor_is(&r, 4));
    keys(&r, "n");
    CHECK(cursor_is(&r, 4));
    keys(&r, "gg*");
    CHECK(cursor_is(&r, 12));
    keys(&r, "#");
    CHECK(cursor_is(&r, 0));
    keys(&r, "d/baz<CR>");
    CHECK(text_is(&r, "baz foo\nfoo"));
    keys(&r, "/zzz<CR>");
    CHECK(strstr(r.message, "not found") != NULL);
    keys(&r, ":noh<CR>");
    CHECK_EQ(editor_find_count(r.ed), 0);
    rig_close(&r);
}

// --- Vim: the command line --------------------------------------------------------------------

TEST(modal_vim_command_line_shows_and_edits) {
    Rig r;
    vim(&r, "x");
    keys(&r, ":abc<BS>");
    CHECK_EQ(modal_mode(r.m), MODAL_COMMAND);
    ArenaMark scratch = scratch_begin(NULL);
    CHECK_STR(modal_pending(r.m, scratch.arena), S(":ab"));
    scratch_end(scratch);
    keys(&r, "<Esc>");
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    keys(&r, ":<BS>");
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    rig_close(&r);
}

TEST(modal_vim_substitute) {
    Rig r;
    vim(&r, "a a\na a\na a\n");
    keys(&r, ":s/a/b/<CR>");
    CHECK(text_is(&r, "b a\na a\na a\n"));
    keys(&r, ":%s/a/c/g<CR>");
    CHECK(text_is(&r, "b c\nc c\nc c\n"));
    keys(&r, "u:2,3s/a/d<CR>");
    CHECK(text_is(&r, "b a\nd a\nd a\n"));
    keys(&r, "gg&"); // the last substitution, on this line
    CHECK(text_is(&r, "b d\nd a\nd a\n"));
    // Wye's regular expressions: ( ) are groups; \1 and & in the replacement as in Vim.
    keys(&r, ":%s/(.) (.)/\\2-\\1 [&]/<CR>");
    CHECK(text_is(&r, "d-b [b d]\na-d [d a]\na-d [d a]\n"));
    keys(&r, ":%s/zz/y/<CR>");
    CHECK(strstr(r.message, "not found") != NULL);
    rig_close(&r);

    rig_open(&r, "a a\n", (ModalOptions){.flavor = MODAL_FLAVOR_VIM, .substitute_global = true});
    keys(&r, ":s/a/b/<CR>");
    CHECK(text_is(&r, "b b\n"));
    keys(&r, ":s/b/c/g<CR>"); // g turns it back off
    CHECK(text_is(&r, "c b\n"));
    rig_close(&r);
}

TEST(modal_vim_ex_lines) {
    Rig r;
    vim(&r, "1\n2\n3\n4\n5\n");
    keys(&r, ":2,3d<CR>");
    CHECK(text_is(&r, "1\n4\n5\n"));
    CHECK(reg_is(&r, '"', "2\n3\n", true));
    keys(&r, ":3<CR>");
    CHECK(cursor_is(&r, 4));
    keys(&r, ":1y a<CR>");
    CHECK(reg_is(&r, 'a', "1\n", true));
    keys(&r, ":%>\r");
    keys(&r, ":%normal A!<CR>");
    CHECK(text_is(&r, "    1!\n    4!\n    5!\n"));
    rig_close(&r);

    vim(&r, "b\nfoo\na\nfoo2\nc\n");
    keys(&r, ":g/foo/d<CR>");
    CHECK(text_is(&r, "b\na\nc\n"));
    keys(&r, ":sort<CR>");
    CHECK(text_is(&r, "a\nb\nc\n"));
    keys(&r, ":v/b/d<CR>");
    CHECK(text_is(&r, "b\n"));
    rig_close(&r);
}

TEST(modal_vim_ex_application_commands) {
    Rig r;
    vim(&r, "x");
    keys(&r, ":w<CR>");
    CHECK(!strcmp(r.actions, "save"));
    r.actions[0] = 0;
    keys(&r, ":wq<CR>");
    CHECK(!strcmp(r.actions, "save close-tab"));
    r.actions[0] = 0;
    keys(&r, "ZZ");
    CHECK(!strcmp(r.actions, "save close-tab"));
    r.actions[0] = 0;
    keys(&r, ":q!<CR>:bn<CR>:vs<CR>");
    CHECK(!strcmp(r.actions, "close-tab next-tab split-right"));
    keys(&r, ":e src/main.c<CR>");
    CHECK(!strcmp(r.opened, "src/main.c"));
    keys(&r, ":frobnicate<CR>");
    CHECK(strstr(r.message, "not an editor command") != NULL);
    r.actions[0] = 0;
    keys(&r, "gd<C-w>v");
    CHECK(!strcmp(r.actions, "go-to-definition split-right"));
    keys(&r, "zz");
    CHECK_EQ(r.scrolled, (int)MODAL_SCROLL_CENTER + 1);
    keys(&r, "yl:reg<CR>");
    CHECK(strstr(r.message, "\"0 x") != NULL);
    rig_close(&r);
}

// --- Vim: options and display ------------------------------------------------------------------

TEST(modal_vim_options) {
    Rig r;
    rig_open(&r, "aXbx", (ModalOptions){.flavor = MODAL_FLAVOR_VIM, .smartcase_find = true});
    keys(&r, "fx");
    CHECK(cursor_is(&r, 1)); // lowercase finds both cases
    keys(&r, "0fX");
    CHECK(cursor_is(&r, 1));
    keys(&r, "lfX"); // uppercase only itself
    CHECK(cursor_is(&r, 2));
    rig_close(&r);

    rig_open(&r, "a.c abc a.c", (ModalOptions){.flavor = MODAL_FLAVOR_VIM, .literal_search = true});
    keys(&r, "/a.c<CR>");
    CHECK(cursor_is(&r, 8));
    rig_close(&r);

    rig_open(&r, "text", (ModalOptions){.flavor = MODAL_FLAVOR_VIM, .start_in_insert = true});
    keys(&r, "ab");
    CHECK(text_is(&r, "abtext"));
    keys(&r, "<Esc>x");
    CHECK(text_is(&r, "atext"));
    rig_close(&r);
}

TEST(modal_vim_mode_names_and_pending_keys) {
    CHECK(!strcmp(modal_mode_name(MODAL_FLAVOR_VIM, MODAL_VISUAL_LINE), "V-LINE"));
    CHECK(!strcmp(modal_mode_name(MODAL_FLAVOR_HELIX, MODAL_SELECT), "SEL"));
    Rig r;
    vim(&r, "a b");
    keys(&r, "2\"a");
    ArenaMark scratch = scratch_begin(NULL);
    CHECK_STR(modal_pending(r.m, scratch.arena), S("2\"a"));
    keys(&r, "d");
    CHECK_EQ(modal_mode(r.m), MODAL_OPERATOR);
    keys(&r, "<Esc>");
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    CHECK_STR(modal_pending(r.m, scratch.arena), S(""));
    keys(&r, "qz");
    CHECK_EQ(modal_recording(r.m), 'z');
    keys(&r, "q");
    scratch_end(scratch);
    CHECK_EQ(modal_cursor(r.m, 0), 0);
    keys(&r, "vl");
    CHECK_EQ(modal_cursor(r.m, 0), 1); // on the character, not after the selection
    keys(&r, "<Esc>V");
    CHECK_EQ(modal_cursor(r.m, 0), 1); // Visual line mode keeps the column
    rig_close(&r);
}

TEST(modal_vim_yank_is_highlighted) {
    Rig r;
    vim(&r, "one two");
    u32 s, e;
    u64 serial;
    CHECK(!modal_last_yank(r.m, &s, &e, &serial));
    keys(&r, "wyiw");
    CHECK(modal_last_yank(r.m, &s, &e, &serial));
    CHECK_EQ(s, 4);
    CHECK_EQ(e, 7);
    u64 first = serial;
    keys(&r, "yy");
    CHECK(modal_last_yank(r.m, &s, &e, &serial) && serial != first);
    rig_close(&r);
}

// --- Helix
// ----------------------------------------------------------------------------------------

TEST(modal_helix_words_select_then_act) {
    Rig r;
    helix(&r, "one two three");
    keys(&r, "w");
    CHECK(sel_is(&r, 0, 0, 4));
    keys(&r, "d");
    CHECK(text_is(&r, "two three"));
    CHECK(reg_is(&r, '"', "one ", false));
    keys(&r, "e");
    CHECK(sel_is(&r, 0, 0, 3));
    keys(&r, "c2<Esc>");
    CHECK(text_is(&r, "2 three"));
    keys(&r, "u");
    CHECK(text_is(&r, "two three"));
    keys(&r, "U");
    CHECK(text_is(&r, "2 three"));
    rig_close(&r);
}

TEST(modal_helix_lines_and_select_mode) {
    Rig r;
    helix(&r, "a\nb\nc\nd\n");
    keys(&r, "x");
    CHECK(sel_is(&r, 0, 0, 2));
    keys(&r, "x");
    CHECK(sel_is(&r, 0, 0, 4));
    keys(&r, "d");
    CHECK(text_is(&r, "c\nd\n"));
    keys(&r, "vj");
    CHECK_EQ(modal_mode(r.m), MODAL_SELECT);
    CHECK(sel_is(&r, 0, 0, 3));
    keys(&r, "<Esc>;");
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    CHECK(sel_is(&r, 0, 2, 2));
    keys(&r, "%");
    CHECK(sel_is(&r, 0, 0, 4));
    keys(&r, "y");
    CHECK(reg_is(&r, '"', "c\nd\n", true));
    rig_close(&r);
}

TEST(modal_helix_multiple_selections) {
    Rig r;
    helix(&r, "foo bar foo baz foo");
    keys(&r, "%sfoo<CR>");
    CHECK_EQ(editor_sel_count(r.ed), 3);
    keys(&r, "cX<Esc>");
    CHECK(text_is(&r, "X bar X baz X"));
    keys(&r, ",");
    CHECK_EQ(editor_sel_count(r.ed), 1);
    keys(&r, "%S <CR>");
    CHECK_EQ(editor_sel_count(r.ed), 5);
    keys(&r, "Kba<CR>");
    CHECK_EQ(editor_sel_count(r.ed), 2);
    keys(&r, "<A-K>z<CR>");
    CHECK_EQ(editor_sel_count(r.ed), 1);
    CHECK(sel_is(&r, 0, 2, 5));
    rig_close(&r);

    helix(&r, "ab\ncd\nef\n");
    keys(&r, "CC");
    CHECK_EQ(editor_sel_count(r.ed), 3);
    keys(&r, "i-<Esc>");
    CHECK(text_is(&r, "-ab\n-cd\n-ef\n"));
    rig_close(&r);
}

TEST(modal_helix_find_goto_and_flip) {
    Rig r;
    helix(&r, "  abc(def)\nnext\n");
    keys(&r, "gs");
    CHECK(cursor_is(&r, 2));
    keys(&r, "f(");
    CHECK(sel_is(&r, 0, 2, 6));
    keys(&r, "<A-;>");
    CHECK(editor_primary(r.ed).reversed);
    keys(&r, "gl");
    CHECK(cursor_is(&r, 9));
    keys(&r, "mm");
    CHECK(cursor_is(&r, 5));
    keys(&r, "ge");
    CHECK(cursor_is(&r, 11));
    keys(&r, "gg");
    CHECK(cursor_is(&r, 0));
    keys(&r, "2G");
    CHECK(cursor_is(&r, 11));
    keys(&r, "gh");
    CHECK(cursor_is(&r, 11));
    rig_close(&r);
}

TEST(modal_helix_match_mode) {
    Rig r;
    helix(&r, "x(a b) \"q\"");
    keys(&r, "lllmi(");
    CHECK(sel_is(&r, 0, 2, 5));
    keys(&r, "ma(");
    CHECK(sel_is(&r, 0, 1, 6));
    keys(&r, "mr([");
    CHECK(text_is(&r, "x[a b] \"q\""));
    keys(&r, ";md[");
    CHECK(text_is(&r, "xa b \"q\""));
    keys(&r, "ggwms{");
    CHECK(text_is(&r, "{xa }b \"q\"")); // w took the blank after the word
    rig_close(&r);
}

TEST(modal_helix_put_replace_and_case) {
    Rig r;
    helix(&r, "one two");
    keys(&r, "ey");
    keys(&r, "glp");
    CHECK(text_is(&r, "one twoone"));
    CHECK(sel_is(&r, 0, 7, 10));
    keys(&r, "u");
    keys(&r, "ggwwR");
    CHECK(text_is(&r, "one one"));
    keys(&r, "~");
    CHECK(text_is(&r, "one ONE"));
    keys(&r, "`");
    CHECK(text_is(&r, "one one"));
    keys(&r, "ra");
    CHECK(text_is(&r, "one aaa"));
    keys(&r, "<Space>y");
    CHECK(!strcmp(r.clipboard, "aaa"));
    rig_close(&r);
}

TEST(modal_helix_insert_repeat_and_macros) {
    Rig r;
    helix(&r, "a\nb\nc\n");
    keys(&r, "A;<Esc>");
    CHECK(text_is(&r, "a;\nb\nc\n"));
    keys(&r, "j.");
    CHECK(text_is(&r, "a;\nb;\nc\n"));
    keys(&r, "QI-<Esc>jQ"); // recorded into @, on the second line
    CHECK(text_is(&r, "a;\n-b;\nc\n"));
    CHECK(reg_is(&r, '@', "I-\x1bj", false));
    keys(&r, "ggq");
    CHECK(text_is(&r, "-a;\n-b;\nc\n"));
    keys(&r, "o!<Esc>"); // q ended on the second line
    CHECK(text_is(&r, "-a;\n-b;\n!\nc\n"));
    rig_close(&r);
}

TEST(modal_helix_commands_and_spaces) {
    Rig r;
    helix(&r, "x");
    keys(&r, ":w<CR>");
    CHECK(!strcmp(r.actions, "save"));
    r.actions[0] = 0;
    keys(&r, "<Space>f<Space>bgd<C-w>s");
    CHECK(!strcmp(r.actions, "find-file tab-switcher go-to-definition split-down"));
    keys(&r, "<C-c>");
    CHECK(text_is(&r, "// x"));
    keys(&r, "<C-a>");
    CHECK(text_is(&r, "// x"));
    rig_close(&r);

    helix(&r, "n = 41");
    keys(&r, "gl<C-a>");
    CHECK(text_is(&r, "n = 42"));
    rig_close(&r);
}

TEST(modal_helix_search_selects_matches) {
    Rig r;
    helix(&r, "ab ab ab");
    keys(&r, "/ab<CR>");
    CHECK(sel_is(&r, 0, 3, 5));
    keys(&r, "n");
    CHECK(sel_is(&r, 0, 6, 8));
    keys(&r, "vn");
    CHECK_EQ(editor_sel_count(r.ed), 2);
    rig_close(&r);
}

TEST(modal_flavor_change_resets_the_mode) {
    Rig r;
    vim(&r, "abc");
    keys(&r, "v");
    CHECK_EQ(modal_mode(r.m), MODAL_VISUAL);
    modal_shared_set_options(r.sh, (ModalOptions){.flavor = MODAL_FLAVOR_HELIX});
    keys(&r, "w");
    CHECK_EQ(modal_flavor(r.m), MODAL_FLAVOR_HELIX);
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    modal_set_mode(r.m, MODAL_INSERT);
    CHECK_EQ(modal_mode(r.m), MODAL_INSERT);
    modal_set_mode(r.m, MODAL_NORMAL);
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    rig_close(&r);
}

// Found by modal_prop_vim_commands_keep_the_text_undoable: an operator whose motion failed
// left Operator-pending mode behind, and Escape no longer left it.
TEST(modal_vim_escape_after_a_failed_repeat) {
    Rig r;
    vim(&r, "");
    keys(&r, "Vdw.<Esc>");
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    rig_close(&r);
}

// A macro that plays itself twice would replay about a million keys before the depth limit:
// the keys one command may replay are counted, and the macro stops.
TEST(modal_vim_macro_that_plays_itself_twice_stops) {
    Rig r;
    vim(&r, "a b c d e f g h\n");
    keys(&r, "qaxq");
    modal_set_register(r.sh, 'a', S("x@a@a"), false);
    keys(&r, "@a");
    CHECK(text_is(&r, "\n"));
    // Stopped by the limit of keys, not by the depth alone, which would take minutes.
    CHECK(str_find(str_from_cstr(r.message), S("too many keys")) != STR_NPOS);
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    rig_close(&r);
}

// A change made in Visual mode is not one . can repeat from Normal mode: . repeats the change
// before it, rather than the Visual mode's last keys as a broken Normal mode command.
TEST(modal_vim_dot_skips_visual_changes) {
    Rig r;
    vim(&r, "ab cd ef\n");
    keys(&r, "xwvld");
    CHECK(text_is(&r, "b  ef\n"));
    keys(&r, ".");
    CHECK(text_is(&r, "b ef\n"));
    keys(&r, "0vlcX<Esc>");
    CHECK(text_is(&r, "Xef\n"));
    keys(&r, ".");
    CHECK(text_is(&r, "ef\n")); // the x, again
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    rig_close(&r);
}

TEST(modal_vim_search_backward_wraps_and_counts) {
    Rig r;
    // foo at 2, 6 and 14.
    vim(&r, "x foo\nfoo bar\nfoo end\n");
    keys(&r, "G?foo<CR>");
    CHECK(cursor_is(&r, 6));
    keys(&r, "n");
    CHECK(cursor_is(&r, 2));
    keys(&r, "n"); // wraps to the last
    CHECK(cursor_is(&r, 14));
    keys(&r, "N"); // forward, wraps to the first
    CHECK(cursor_is(&r, 2));
    keys(&r, "2n"); // backward twice: 14, then 6
    CHECK(cursor_is(&r, 6));
    keys(&r, "3N"); // forward three times: 14, 2, 6
    CHECK(cursor_is(&r, 6));
    keys(&r, "/zzz<CR>");
    CHECK(str_find(str_from_cstr(r.message), S("pattern not found: zzz")) != STR_NPOS);
    CHECK(cursor_is(&r, 6));
    rig_close(&r);
}

// Backward search reads the text before the cursor in windows that grow: a match far back is
// found, and the nearest one is taken.
TEST(modal_vim_search_backward_far) {
    Rig r;
    char text[20100];
    memcpy(text, "foo foo", 7);
    memset(text + 7, 'a', 20000);
    memcpy(text + 20007, "\n", 2);
    vim(&r, text);
    keys(&r, "$?foo<CR>");
    CHECK(cursor_is(&r, 4));
    rig_close(&r);
}

TEST(modal_vim_put_counts_places_and_cursors) {
    Rig r;
    vim(&r, "ab\ncd\n");
    keys(&r, "yl3p");
    CHECK(text_is(&r, "aaaab\ncd\n"));
    CHECK(cursor_is(&r, 3)); // on the last character put
    keys(&r, "u0yy2p");
    CHECK(text_is(&r, "ab\nab\nab\ncd\n"));
    CHECK(cursor_is(&r, 3)); // the first line put
    rig_close(&r);

    vim(&r, "ab\ncd"); // no line break at the end
    keys(&r, "yyGp");
    CHECK(text_is(&r, "ab\ncd\nab"));
    CHECK(cursor_is(&r, 6));
    rig_close(&r);

    vim(&r, "\nab\n");
    modal_set_register(r.sh, 'a', S("xé"), false);
    keys(&r, "\"ap"); // on an empty line: at the cursor
    CHECK(text_is(&r, "xé\nab\n"));
    CHECK(cursor_is(&r, 1)); // on the é, not inside it
    keys(&r, "\"zp");
    CHECK(str_find(str_from_cstr(r.message), S("register z is empty")) != STR_NPOS);
    rig_close(&r);
}

TEST(modal_vim_put_at_every_cursor) {
    Rig r;
    vim(&r, "ab\ncd\n");
    editor_add_selection(r.ed, 3, 3);
    modal_set_register(r.sh, 'a', S("XY"), false);
    keys(&r, "\"ap");
    CHECK(text_is(&r, "aXYb\ncXYd\n"));
    CHECK_EQ(editor_sel_count(r.ed), 2);
    CHECK(sel_is(&r, 0, 2, 2) && sel_is(&r, 1, 7, 7));
    rig_close(&r);
}

TEST(modal_vim_command_line_history_and_editing) {
    Rig r;
    vim(&r, "a a\nb\n");
    keys(&r, ":s/a/x/<CR>:s/x/y/<CR>");
    CHECK(text_is(&r, "y a\nb\n"));
    CHECK(reg_is(&r, ':', "s/x/y/", false));
    ArenaMark scratch = scratch_begin(NULL);
    keys(&r, ":<Up>");
    CHECK_STR(modal_pending(r.m, scratch.arena), S(":s/x/y/")); // the newest first
    keys(&r, "<Up>");
    CHECK_STR(modal_pending(r.m, scratch.arena), S(":s/a/x/"));
    keys(&r, "<Up>"); // no older one
    CHECK_STR(modal_pending(r.m, scratch.arena), S(":s/a/x/"));
    keys(&r, "<Down><Down>");
    CHECK_STR(modal_pending(r.m, scratch.arena), S(":"));
    keys(&r, "abé<BS>");
    CHECK_STR(modal_pending(r.m, scratch.arena), S(":ab"));
    keys(&r, "<C-u>");
    CHECK_STR(modal_pending(r.m, scratch.arena), S(":"));
    keys(&r, "<BS>"); // on an empty line: leaves
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    // The same line twice is kept once.
    keys(&r, ":s/b/c/<CR>:s/b/c/<CR>:<Up><Up>");
    CHECK_STR(modal_pending(r.m, scratch.arena), S(":s/x/y/"));
    keys(&r, "<Esc>");
    // The oldest lines go, past the size of the history.
    for (u32 i = 0; i < 60; i++) {
        char line[16];
        snprintf(line, sizeof line, ":%u<CR>", i % 2 + 1);
        keys(&r, line);
        snprintf(line, sizeof line, ":k%u<CR>", i);
        keys(&r, line);
    }
    keys(&r, ":");
    for (u32 i = 0; i < 200; i++) keys(&r, "<Up>");
    Str oldest = modal_pending(r.m, scratch.arena);
    CHECK(!str_eq(oldest, S(":s/a/x/")) && str_starts_with(oldest, S(":")));
    keys(&r, "<Esc>");
    scratch_end(scratch);
    rig_close(&r);
}

TEST(modal_vim_insert_keys_are_repeated) {
    Rig r;
    vim(&r, "abc\nabc\nabc\nabc\nabc\nabc\n");
    keys(&r, "ix<Del>y<CR>z<Esc>");
    CHECK(text_is(&r, "xy\nzbc\nabc\nabc\nabc\nabc\nabc\n"));
    keys(&r, "3G0.");
    CHECK(text_is(&r, "xy\nzbc\nxy\nzbc\nabc\nabc\nabc\nabc\n"));
    keys(&r, "5G$aone two<C-w>X<Left>Y<Esc>");
    CHECK(text_is(&r, "xy\nzbc\nxy\nzbc\nabcone YX\nabc\nabc\nabc\n"));
    keys(&r, "6G$.");
    CHECK(text_is(&r, "xy\nzbc\nxy\nzbc\nabcone YX\nabcone YX\nabc\nabc\n"));
    CHECK(reg_is(&r, '.', "one two\x17X\xEE\x80\x81Y", false));
    keys(&r, "7GqaA-!<PageDown><Esc>q");
    CHECK(text_is(&r, "xy\nzbc\nxy\nzbc\nabcone YX\nabcone YX\nabc-!\nabc\n"));
    keys(&r, "6G@a"); // a key with no character is not typed
    CHECK(text_is(&r, "xy\nzbc\nxy\nzbc\nabcone YX\nabcone YX-!\nabc-!\nabc\n"));
    rig_close(&r);
}

TEST(modal_vim_ctrl_o_runs_one_command) {
    Rig r;
    vim(&r, "abc\n");
    keys(&r, "A<C-o>0X");
    CHECK_EQ(modal_mode(r.m), MODAL_INSERT);
    keys(&r, "<Esc>");
    CHECK(text_is(&r, "Xabc\n"));
    rig_close(&r);
}

TEST(modal_vim_replace_mode_keys) {
    Rig r;
    vim(&r, "abc\n");
    keys(&r, "Rxy<BS><BS>");
    CHECK(text_is(&r, "xyc\n")); // Backspace moves back, it does not take back
    CHECK(cursor_is(&r, 0));
    keys(&r, "<Del>"); // a key without a character is the application's
    CHECK(text_is(&r, "yc\n"));
    keys(&r, "<Esc>$Rz<CR>w<Esc>");
    CHECK(text_is(&r, "yz\nw\n")); // at the end of the line, characters are added
    keys(&r, "u");
    CHECK(text_is(&r, "yc\n"));
    rig_close(&r);
}

TEST(modal_vim_insert_counts_and_dot_register) {
    Rig r;
    vim(&r, "\n");
    keys(&r, "3ia<Esc>");
    CHECK(text_is(&r, "aaa\n"));
    CHECK(cursor_is(&r, 2));
    CHECK(reg_is(&r, '.', "a", false));
    keys(&r, ".");
    CHECK(text_is(&r, "aaaaaa\n"));
    keys(&r, "2ob<Esc>");
    CHECK(text_is(&r, "aaaaaa\nb\nb\n"));
    rig_close(&r);
}

TEST(modal_mode_names) {
    static const struct {
        ModalMode mode;
        const char *vim, *helix;
    } k_modes[] = {
        {MODAL_NORMAL, "NORMAL", "NOR"},      {MODAL_INSERT, "INSERT", "INS"},
        {MODAL_REPLACE, "REPLACE", "NOR"},    {MODAL_VISUAL, "VISUAL", "NOR"},
        {MODAL_VISUAL_LINE, "V-LINE", "NOR"}, {MODAL_VISUAL_BLOCK, "V-BLOCK", "NOR"},
        {MODAL_OPERATOR, "O-PENDING", "NOR"}, {MODAL_SELECT, "NORMAL", "SEL"},
        {MODAL_COMMAND, "COMMAND", "NOR"},
    };
    for (usize i = 0; i < ARRAY_LEN(k_modes); i++) {
        CHECK_STR(str_from_cstr(modal_mode_name(MODAL_FLAVOR_VIM, k_modes[i].mode)),
                  str_from_cstr(k_modes[i].vim));
        CHECK_STR(str_from_cstr(modal_mode_name(MODAL_FLAVOR_HELIX, k_modes[i].mode)),
                  str_from_cstr(k_modes[i].helix));
    }
}

TEST(modal_pending_shows_keys_and_prompts) {
    Rig r;
    vim(&r, "a\n");
    ArenaMark scratch = scratch_begin(NULL);
    keys(&r, "2<C-w>");
    CHECK_STR(modal_pending(r.m, scratch.arena), S("2^W"));
    keys(&r, "<Esc>\"ad/");
    CHECK_STR(modal_pending(r.m, scratch.arena), S("\"ad/"));
    keys(&r, "<Esc>");
    rig_close(&r);
    helix(&r, "a\n");
    keys(&r, "<Space>");
    CHECK_STR(modal_pending(r.m, scratch.arena), S("<space>"));
    keys(&r, "<Esc>s");
    CHECK_STR(modal_pending(r.m, scratch.arena), S("select: "));
    keys(&r, "é");
    CHECK_STR(modal_pending(r.m, scratch.arena), S("select: é"));
    keys(&r, "<Esc>S");
    CHECK_STR(modal_pending(r.m, scratch.arena), S("split: "));
    keys(&r, "<Esc>K");
    CHECK_STR(modal_pending(r.m, scratch.arena), S("keep: "));
    keys(&r, "<Esc><A-K>");
    CHECK_STR(modal_pending(r.m, scratch.arena), S("remove: "));
    keys(&r, "<Esc>");
    scratch_end(scratch);
    rig_close(&r);
}

TEST(modal_registers_reject_unknown_names) {
    Rig r;
    vim(&r, "one\n");
    keys(&r, "yiw\"!yy"); // "! is refused, and yy yanks into the unnamed register
    CHECK(reg_is(&r, '"', "one\n", true));
    Str text;
    bool linewise;
    CHECK(!modal_register(r.sh, '!', &text, &linewise));
    rig_close(&r);
    helix(&r, "a\n");
    keys(&r, "QxQ");
    CHECK(modal_register(r.sh, '@', &text, &linewise));
    CHECK_STR(text, S("x"));
    CHECK(!modal_register(r.sh, '"', &text, &linewise));
    rig_close(&r);
}

TEST(modal_cursor_is_on_a_character) {
    Rig r;
    helix(&r, "aé b\n");
    keys(&r, "e");
    CHECK(sel_is(&r, 0, 0, 3));
    CHECK_EQ(modal_cursor(r.m, 0), 1); // on the é, not inside it
    keys(&r, "i");
    CHECK_EQ(modal_cursor(r.m, 0), 0);
    keys(&r, "<Esc>");
    rig_close(&r);
    vim(&r, "ab\ncd\n");
    keys(&r, "lvj");
    CHECK_EQ(modal_cursor(r.m, 0), 4);
    keys(&r, "<Esc>");
    CHECK_EQ(modal_cursor(r.m, 0), 4);
    rig_close(&r);
}

TEST(modal_vim_increment_signs_and_repeat) {
    Rig r;
    vim(&r, "-5 x\n");
    keys(&r, "<C-a>");
    CHECK(text_is(&r, "-4 x\n"));
    keys(&r, "10<C-a>");
    CHECK(text_is(&r, "6 x\n"));
    keys(&r, ".");
    CHECK(text_is(&r, "16 x\n"));
    keys(&r, "$<C-a>"); // no number after the cursor: nothing, and . keeps the last change
    CHECK(text_is(&r, "16 x\n"));
    keys(&r, "0.");
    CHECK(text_is(&r, "26 x\n"));
    rig_close(&r);
}

TEST(modal_vim_numbered_registers_shift) {
    Rig r;
    vim(&r, "1\n2\n3\nwor d\n");
    keys(&r, "dddd");
    CHECK(reg_is(&r, '1', "2\n", true));
    CHECK(reg_is(&r, '2', "1\n", true));
    keys(&r, "jdw");
    CHECK(reg_is(&r, '-', "wor ", false));
    CHECK(reg_is(&r, '1', "2\n", true)); // a small delete does not shift them
    rig_close(&r);
}

TEST(modal_set_mode_from_outside) {
    Rig r;
    vim(&r, "abc\n");
    keys(&r, "ll");
    modal_set_mode(r.m, MODAL_NORMAL); // already: the cursor stays
    CHECK(cursor_is(&r, 2));
    modal_set_mode(r.m, MODAL_INSERT);
    CHECK_EQ(modal_mode(r.m), MODAL_INSERT);
    modal_set_mode(r.m, MODAL_NORMAL);
    CHECK(cursor_is(&r, 1)); // leaving Insert mode steps back
    rig_close(&r);
}

TEST(modal_vim_sync_clamps_a_cursor_past_the_line) {
    Rig r;
    vim(&r, "abc\nd\n");
    editor_set_cursor(r.ed, 3); // a click after the last character
    modal_sync(r.m);
    CHECK(cursor_is(&r, 2));
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    rig_close(&r);
}

TEST(modal_vim_macro_left_incomplete_ends_in_normal_mode) {
    Rig r;
    vim(&r, "a b\n");
    modal_set_register(r.sh, 'a', S("d"), false);
    keys(&r, "@a");
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    keys(&r, "w");
    CHECK(cursor_is(&r, 2)); // w is a motion, not the end of "dw"
    CHECK(text_is(&r, "a b\n"));
    rig_close(&r);
}

TEST(modal_vim_ctrl_keys_left_to_the_application) {
    Rig r;
    vim(&r, "a\n");
    CHECK(!modal_key(r.m, MODAL_CTRL('p')));
    CHECK(!modal_key(r.m, MODAL_CTRL('s')));
    CHECK(modal_key(r.m, MODAL_CTRL('v')));
    keys(&r, "<Esc>:");
    CHECK(modal_key(r.m, MODAL_CTRL('p'))); // the command line takes every key
    keys(&r, "<Esc>");
    rig_close(&r);
}

TEST(modal_vim_find_a_character_of_several_bytes) {
    Rig r;
    vim(&r, "aé b\n");
    keys(&r, "fé");
    CHECK(cursor_is(&r, 1));
    keys(&r, "fb");
    CHECK(cursor_is(&r, 4));
    rig_close(&r);
}

TEST(modal_ex_addresses_empty_matches_and_case) {
    Rig r;
    vim(&r, "1\n2\n3\n4\n");
    keys(&r, "3G:.-1d<CR>");
    CHECK(text_is(&r, "1\n3\n4\n"));
    keys(&r, ":so<CR>");
    CHECK(str_find(str_from_cstr(r.message), S("not an editor command: so")) != STR_NPOS);
    CHECK(text_is(&r, "1\n3\n4\n"));
    rig_close(&r);
    vim(&r, "abc\n");
    keys(&r, ":s/x*/-/g<CR>");
    CHECK(text_is(&r, "-a-b-c-\n"));
    rig_close(&r);
    vim(&r, "aab\nx\ny\n");
    keys(&r, ":s/a*/-/g<CR>"); // no empty match where another has just ended
    CHECK(text_is(&r, "-b-\nx\ny\n"));
    keys(&r, ":2,3s/^/# /<CR>");
    CHECK(text_is(&r, "-b-\n# x\n# y\n"));
    rig_close(&r);
    vim(&r, "foo\nFoo\nfoo\n");
    keys(&r, ":g/Foo/d<CR>");
    CHECK(text_is(&r, "foo\nfoo\n")); // a capital letter makes case count
    keys(&r, ":g/FOO/d<CR>");
    CHECK(text_is(&r, "foo\nfoo\n"));
    rig_close(&r);
}

// Backward search finds the nearest match even when the text before the cursor holds more
// matches than one read returns, and wraps to a last match far from the end.
TEST(modal_vim_search_backward_dense_and_wrapping_far) {
    Rig r;
    char *text = malloc(70010);
    memset(text, 'a', 5000);
    memcpy(text + 5000, "\n", 2);
    vim(&r, text);
    keys(&r, "$?a<CR>");
    CHECK(cursor_is(&r, 4998));
    keys(&r, "2N"); // forward twice, wrapping to the first
    CHECK(cursor_is(&r, 0));
    rig_close(&r);
    memcpy(text, "x foo", 5);
    memset(text + 5, 'b', 70000);
    memcpy(text + 70005, "\n", 2);
    vim(&r, text);
    keys(&r, "?foo<CR>");
    CHECK(cursor_is(&r, 2));
    rig_close(&r);
    free(text);
}

TEST(modal_search_smart_case_and_word_edges) {
    Rig r;
    vim(&r, "x foo Foo\n");
    keys(&r, "/Foo<CR>");
    CHECK(cursor_is(&r, 6)); // a capital letter: case counts
    keys(&r, "0/foo<CR>");
    CHECK(cursor_is(&r, 2));
    keys(&r, "n");
    CHECK(cursor_is(&r, 6)); // all lowercase: either case
    CHECK(reg_is(&r, '/', "foo", false));
    rig_close(&r);
    vim(&r, "xab ab a.b\n");
    keys(&r, "/\\<ab\\><CR>");
    CHECK(cursor_is(&r, 4));
    keys(&r, "0/a\\.b<CR>");
    CHECK(cursor_is(&r, 7));
    keys(&r, "0d/a(<CR>");
    CHECK(text_is(&r, "xab ab a.b\n"));
    CHECK(strstr(r.message, "invalid pattern") != NULL);
    rig_close(&r);
    vim(&r, "a\nA\nz\nZ\n");
    keys(&r, ":g/A/d<CR>:g/Z/d<CR>");
    CHECK(text_is(&r, "a\nz\n"));
    rig_close(&r);
}

TEST(modal_vim_put_leaves_the_cursor_on_what_was_put) {
    Rig r;
    vim(&r, "\xC3\xA9"
            "a\n");
    keys(&r, "ylp");
    CHECK(text_is(&r, "\xC3\xA9\xC3\xA9"
                      "a\n"));
    CHECK(cursor_is(&r, 2)); // on the é, not inside it
    rig_close(&r);
    vim(&r, "  x\ny\n");
    keys(&r, "yyjp");
    CHECK(text_is(&r, "  x\ny\n  x\n"));
    CHECK(cursor_is(&r, 8)); // on the first character that is not a blank
    rig_close(&r);
    vim(&r, "ab\n");
    keys(&r, "yl3p");
    CHECK(text_is(&r, "aaaab\n"));
    CHECK(cursor_is(&r, 3));
    rig_close(&r);
}

TEST(modal_command_history_keeps_each_kind_and_the_last_fifty) {
    Rig r;
    vim(&r, "a a a a\n");
    keys(&r, ":s/a/b/<CR>/a<CR>:<Up><CR>");
    CHECK(text_is(&r, "b b a a\n"));
    rig_close(&r);
    char text[200] = {0};
    for (int i = 0; i < 60; i++) strcat(text, "l\n");
    vim(&r, text);
    for (int i = 1; i <= 51; i++) {
        char line[16];
        snprintf(line, sizeof line, ":%d<CR>", i);
        keys(&r, line);
    }
    keys(&r, ":");
    for (int i = 0; i < 50; i++) keys(&r, "<Up>");
    keys(&r, "<CR>");
    CHECK(cursor_is(&r, 2)); // :2, the oldest kept
    rig_close(&r);
}

TEST(modal_vim_jumps_back_and_forth) {
    Rig r;
    vim(&r, "a\nb\nc\n");
    keys(&r, "G``");
    CHECK(cursor_is(&r, 0));
    keys(&r, "``");
    CHECK(cursor_is(&r, 4));
    rig_close(&r);
}

TEST(modal_vim_macro_replays_moves_and_drops_ctrl_keys) {
    Rig r;
    vim(&r, "ab\nab\nab\n");
    keys(&r, "qaia<Right>b<C-_><Esc>q");
    CHECK(text_is(&r, "aabb\nab\nab\n"));
    keys(&r, "j0@a");
    CHECK(text_is(&r, "aabb\naabb\nab\n")); // Ctrl+_ is not typed
    char macro[16];
    u8 up[4];
    u32 up_len = utf8_encode(MODAL_KEY_UP, up);
    snprintf(macro, sizeof macro, "iQ%.*sZ\x1b", (int)up_len, (const char *)up);
    modal_set_register(r.sh, 'b', str_from_cstr(macro), false);
    keys(&r, "3G0@b"); // the arrow is played back too
    CHECK(text_is(&r, "aabb\naZabb\nQab\n"));
    rig_close(&r);
}

TEST(modal_vim_replace_mode_takes_a_space_and_any_character) {
    Rig r;
    vim(&r, "abc\n");
    keys(&r, "R \xEF\x80\x80<Esc>");
    CHECK(text_is(&r, " \xEF\x80\x80"
                      "c\n"));
    rig_close(&r);
}

TEST(modal_vim_change_to_a_search) {
    Rig r;
    vim(&r, "abc\n");
    keys(&r, "c/c<CR>X<Esc>");
    CHECK(text_is(&r, "Xc\n"));
    rig_close(&r);
}

TEST(modal_pending_ctrl_key_and_alt_keys_in_vim) {
    Rig r;
    vim(&r, "a\n");
    keys(&r, "<C-w>");
    ArenaMark scratch = scratch_begin(NULL);
    CHECK_STR(modal_pending(r.m, scratch.arena), S("^W"));
    scratch_end(scratch);
    keys(&r, "<Esc>");
    CHECK(!modal_key(r.m, MODAL_KEY_PAGE_DOWN)); // a key no grammar binds is the application's
    rig_close(&r);
}

TEST(modal_cursor_after_visual_and_in_insert) {
    Rig r;
    vim(&r, "abc\n");
    keys(&r, "vl<Esc>0");
    CHECK_EQ(modal_cursor(r.m, 0), 0);
    keys(&r, "i");
    editor_move(r.ed, MOVE_RIGHT, true); // Shift+Right in Insert mode
    CHECK_EQ(modal_cursor(r.m, 0), 1);
    keys(&r, "<Esc>");
    rig_close(&r);
    helix(&r, "abc d\n");
    keys(&r, "e<A-;>");
    CHECK_EQ(modal_cursor(r.m, 0), 0); // flipped: the cursor is at the start
    editor_set_cursor(r.ed, 2);
    CHECK_EQ(modal_cursor(r.m, 0), 2);
    rig_close(&r);
}

TEST(modal_set_mode_and_sync_keep_what_holds) {
    Rig r;
    vim(&r, "abc\n");
    keys(&r, "l");
    modal_set_mode(r.m, MODAL_NORMAL);
    CHECK(cursor_is(&r, 1));
    keys(&r, "vl");
    modal_sync(r.m);
    CHECK_EQ(modal_mode(r.m), MODAL_VISUAL);
    keys(&r, "<Esc>i");
    modal_sync(r.m);
    CHECK_EQ(modal_mode(r.m), MODAL_INSERT);
    keys(&r, "<Esc>");
    modal_set_register(r.sh, 'a', S("vi"), false);
    keys(&r, "0@a"); // a macro left waiting for its text object stays in Visual mode
    CHECK_EQ(modal_mode(r.m), MODAL_VISUAL);
    rig_close(&r);
}

TEST(modal_registers_stay_apart) {
    Rig r;
    helix(&r, "a b\n");
    keys(&r, "/b<CR>QxQ");
    CHECK(reg_is(&r, '/', "b", false));
    CHECK(reg_is(&r, '@', "x", false));
    rig_close(&r);
    char text[64] = {0};
    for (int i = 0; i < 11; i++) {
        char line[8];
        snprintf(line, sizeof line, "%d\n", i);
        strcat(text, line);
    }
    vim(&r, text);
    keys(&r, ":2<CR>");
    for (int i = 0; i < 10; i++) keys(&r, "dd");
    CHECK(reg_is(&r, ':', "2", false)); // the numbered registers end at 9
    CHECK(reg_is(&r, '9', "2\n", true));
    CHECK(reg_is(&r, '1', "10\n", true));
    rig_close(&r);
}

TEST(modal_vim_clipboard_of_one_character_or_none) {
    Rig r;
    vim(&r, "a\n");
    keys(&r, "\"+p");
    CHECK(strstr(r.message, "empty") != NULL);
    snprintf(r.clipboard, sizeof r.clipboard, "x");
    keys(&r, "\"+p");
    CHECK(text_is(&r, "ax\n"));
    rig_close(&r);
}

TEST(modal_view_rows_for_h_and_l) {
    Rig r;
    vim(&r, "0\n1\n2\n3\n4\n5\n6\n");
    modal_set_view(r.m, 2, 4);
    keys(&r, "H");
    CHECK(cursor_is(&r, 4));
    keys(&r, "L");
    CHECK(cursor_is(&r, 8));
    rig_close(&r);
}

TEST(modal_helix_prompt_ends_its_step) {
    Rig r;
    helix(&r, "abc abc\n");
    keys(&r, "%sabc<CR>cx<Esc>");
    CHECK(text_is(&r, "x x\n"));
    keys(&r, "u");
    CHECK(text_is(&r, "abc abc\n"));
    rig_close(&r);
}

// In Visual block mode the cursor is on the block's last column, not after it.
TEST(modal_vim_block_cursor_is_inside_the_block) {
    Rig r;
    vim(&r, "abc\nabc\n");
    keys(&r, "<C-v>jl");
    CHECK_EQ(modal_cursor(r.m, editor_primary_index(r.ed)), 5);
    keys(&r, "h");
    CHECK_EQ(modal_cursor(r.m, editor_primary_index(r.ed)), 4);
    keys(&r, "<Esc>$<C-v>h");
    CHECK_EQ(modal_cursor(r.m, editor_primary_index(r.ed)), 5); // moved left: at the start
    rig_close(&r);
}

TEST(modal_insert_ctrl_keys_and_mode_changes_from_outside) {
    Rig r;
    vim(&r, "abc def\n");
    keys(&r, "A");
    CHECK(modal_key(r.m, MODAL_CTRL('w'))); // Vim's, not the application's as well
    CHECK(!modal_key(r.m, MODAL_CTRL('k')));
    keys(&r, "<Esc>");
    CHECK(text_is(&r, "abc \n"));
    rig_close(&r);
    vim(&r, "abc\n");
    modal_set_mode(r.m, MODAL_NORMAL); // already Normal: no Insert mode left open behind it
    keys(&r, "xxu");
    CHECK(text_is(&r, "bc\n"));
    keys(&r, "R<C-_><Esc>");
    CHECK(text_is(&r, "bc\n")); // a Ctrl key replaces nothing
    rig_close(&r);
}

TEST(modal_vim_put_lines_that_start_empty) {
    Rig r;
    vim(&r, "a\n\nb\n");
    keys(&r, "jyjggp");
    CHECK(text_is(&r, "a\n\nb\n\nb\n"));
    CHECK(cursor_is(&r, 2));
    rig_close(&r);
}

TEST(modal_ex_delete_into_a_register_with_a_count_and_short_names) {
    Rig r;
    vim(&r, "1\n2\n3\n");
    keys(&r, ":1d a 2<CR>");
    CHECK(text_is(&r, "3\n"));
    CHECK(reg_is(&r, 'a', "1\n2\n", true));
    rig_close(&r);
    vim(&r, "b\na\n");
    keys(&r, ":sor<CR>");
    CHECK(text_is(&r, "a\nb\n"));
    rig_close(&r);
}

TEST(modal_increment_at_several_cursors) {
    Rig r;
    helix(&r, "9 9\n");
    keys(&r, "%s9<CR><C-a>"); // each selection's own number, not the next one's
    CHECK(text_is(&r, "10 10\n"));
    CHECK_EQ(editor_sel_count(r.ed), 2);
    CHECK_EQ(sel_head(editor_sel(r.ed, 0)), 1); // on the last digit of each
    CHECK_EQ(sel_head(editor_sel(r.ed, 1)), 4);
    rig_close(&r);
}

TEST(modal_vim_counted_insert_and_escape_at_every_cursor) {
    Rig r;
    vim(&r, "\n");
    keys(&r, "3iab<Esc>");
    CHECK(text_is(&r, "ababab\n"));
    rig_close(&r);
    vim(&r, "ab\nab\n");
    SelRange two[2] = {{0, 0, false}, {3, 3, false}};
    editor_set_selections(r.ed, two, 2, 0);
    keys(&r, "ix<Esc>");
    CHECK(text_is(&r, "xab\nxab\n"));
    CHECK_EQ(editor_sel_count(r.ed), 2);
    CHECK_EQ(sel_head(editor_sel(r.ed, 0)), 0); // each cursor back on the x it typed
    CHECK_EQ(sel_head(editor_sel(r.ed, 1)), 4);
    rig_close(&r);
}

TEST(modal_ex_indent_join_and_sort) {
    Rig r;
    vim(&r, "a\nb\nc\n");
    keys(&r, ":>><CR>");
    CHECK(text_is(&r, "        a\nb\nc\n")); // >> is two steps
    keys(&r, ":<<CR>j:2,3><CR>");
    CHECK(text_is(&r, "    a\n    b\n    c\n"));
    rig_close(&r);
    vim(&r, "a\nb\nc\nd\n");
    keys(&r, ":j<CR>");
    CHECK(text_is(&r, "a b\nc\nd\n"));
    keys(&r, ":1,3j<CR>");
    CHECK(text_is(&r, "a b c d\n"));
    keys(&r, ":j<CR>"); // the last line has nothing to join
    CHECK(text_is(&r, "a b c d\n"));
    rig_close(&r);
    vim(&r, "z\nb\nB\na\nb\n");
    keys(&r, ":2,5sort u<CR>");
    CHECK(text_is(&r, "z\nB\na\nb\n"));
    CHECK(cursor_is(&r, 2));
    keys(&r, ":sort! i<CR>");
    CHECK(text_is(&r, "z\nb\nB\na\n"));
    rig_close(&r);
    vim(&r, "1\n2\n3\n4\n");
    keys(&r, "j:d 2<CR>");
    CHECK(text_is(&r, "1\n4\n"));
    keys(&r, ":y 2<CR>");
    CHECK(reg_is(&r, '"', "4\n", true)); // only as many lines as there are
    rig_close(&r);
}

TEST(modal_command_line_editing) {
    Rig r;
    vim(&r, "e\n");
    keys(&r, ":\xC3\xA9<BS>s/e/x/<CR>"); // Backspace takes the whole é
    CHECK(text_is(&r, "x\n"));
    keys(&r, ":abc<C-u>s/x/y/<Del><CR>");
    CHECK(text_is(&r, "y\n"));
    keys(&r, "/y<CR>:<Up><Down><CR>"); // past the newest line: an empty one
    CHECK(text_is(&r, "y\n"));
    keys(&r, "/<Up><CR>");
    CHECK(reg_is(&r, '/', "y", false)); // the searches' own history
    rig_close(&r);
    vim(&r, "\xEF\x80\x80\n");
    keys(&r, ":s/\xEF\x80\x80/q/<CR>");
    CHECK(text_is(&r, "q\n"));
    rig_close(&r);
}

TEST(modal_vim_insert_keys_played_back) {
    Rig r;
    vim(&r, "abc def\nxy\n");
    keys(&r, "A<C-u>x<Esc>");
    CHECK(text_is(&r, "x\nxy\n"));
    keys(&r, "j.");
    CHECK(text_is(&r, "x\nx\n"));
    rig_close(&r);
    vim(&r, "ab\ncd\n");
    char macro[64];
    u8 k[3][4];
    u32 n0 = utf8_encode(MODAL_KEY_HOME, k[0]), n1 = utf8_encode(MODAL_KEY_END, k[1]),
        n2 = utf8_encode(MODAL_KEY_DOWN, k[2]);
    snprintf(macro, sizeof macro, "A\bx%.*sy%.*sz%.*sw\x1b", (int)n0, (const char *)k[0], (int)n1,
             (const char *)k[1], (int)n2, (const char *)k[2]);
    modal_set_register(r.sh, 'a', str_from_cstr(macro), false);
    keys(&r, "@a");
    CHECK(text_is(&r, "yaxz\ncdw\n"));
    rig_close(&r);
    vim(&r, "a\nb\n");
    keys(&r, "yiwA <C-r>\"<Esc>");
    CHECK(text_is(&r, "a a\nb\n"));
    keys(&r, "j.");
    CHECK(text_is(&r, "a a\nb a\n"));
    rig_close(&r);
}

TEST(modal_vim_insert_keys_that_stay_vim_s) {
    Rig r;
    vim(&r, "a\n");
    keys(&r, "i");
    CHECK(modal_key(r.m, MODAL_CTRL('u')));
    CHECK(modal_key(r.m, MODAL_CTRL('r')));
    CHECK(modal_key(r.m, MODAL_KEY_ESCAPE)); // drops the Ctrl+R
    CHECK_EQ(modal_mode(r.m), MODAL_INSERT);
    CHECK(modal_key(r.m, MODAL_CTRL('o')));
    keys(&r, "0");
    CHECK(modal_key(r.m, MODAL_CTRL('c')));
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    keys(&r, "3ia<Esc>o");
    CHECK(!modal_key(r.m, MODAL_KEY_ENTER)); // the application's, once a count was played
    keys(&r, "<Esc>");
    rig_close(&r);
    vim(&r, "\n");
    keys(&r, "Aa<C-_>b<CR>c<Esc>");
    CHECK(reg_is(&r, '.', "ab\rc", false));
    rig_close(&r);
}

TEST(modal_vim_replace_at_every_cursor_and_repeated) {
    Rig r;
    vim(&r, "ab\nab\nab\n");
    SelRange two[2] = {{0, 0, false}, {3, 3, false}};
    editor_set_selections(r.ed, two, 2, 0);
    keys(&r, "Rxyz<Esc>");
    CHECK(text_is(&r, "xyz\nxyz\nab\n"));
    keys(&r, "G0.");
    CHECK(text_is(&r, "xyz\nxyz\nxyz\n"));
    rig_close(&r);
    vim(&r, "abc\n");
    CHECK(modal_key(r.m, 'R'));
    CHECK(modal_key(r.m, MODAL_KEY_ESCAPE));
    CHECK_EQ(modal_mode(r.m), MODAL_NORMAL);
    rig_close(&r);
}

TEST(modal_vim_leaving_insert_ends_its_change) {
    Rig r;
    vim(&r, "\n");
    keys(&r, "ia<Esc>ib<Esc>u");
    CHECK(text_is(&r, "a\n"));
    rig_close(&r);
    vim(&r, "abc\nd\n");
    keys(&r, "A1<Esc>0gi2<Esc>");
    CHECK(text_is(&r, "abc12\nd\n"));
    keys(&r, "j0`.");
    CHECK(cursor_is(&r, 4));
    rig_close(&r);
    vim(&r, "ab\nab\n");
    keys(&r, "<C-v>j$Ax<Esc>");
    CHECK_EQ(editor_sel_count(r.ed), 1); // one cursor again, on the top row
    CHECK(cursor_is(&r, 2));
    keys(&r, "Ay<Esc>");
    CHECK(text_is(&r, "abxy\nabx\n"));
    rig_close(&r);
    vim(&r, "a\n");
    keys(&r, "2ox<Esc>3iy<Esc>");
    CHECK(text_is(&r, "a\nx\nyyyx\n"));
    rig_close(&r);
    vim(&r, "abc\n");
    keys(&r, "Ax<Esc>0.");
    CHECK(text_is(&r, "abcxx\n"));
    rig_close(&r);
    vim(&r, "a\nb\n");
    keys(&r, "ji<Esc>");
    CHECK(cursor_is(&r, 2)); // at the start of a line there is nothing to step back onto
    rig_close(&r);
}

TEST(modal_set_mode_from_outside_in_each_flavour) {
    Rig r;
    vim(&r, "abc\n");
    keys(&r, "d");
    modal_set_mode(r.m, MODAL_NORMAL);
    ArenaMark scratch = scratch_begin(NULL);
    CHECK_EQ(modal_pending(r.m, scratch.arena).len, 0);
    scratch_end(scratch);
    keys(&r, "x");
    CHECK(text_is(&r, "bc\n"));
    keys(&r, "vl");
    modal_set_mode(r.m, MODAL_INSERT);
    CHECK_EQ(modal_mode(r.m), MODAL_INSERT);
    CHECK(sel_is(&r, 0, 2, 2)); // at the selection's end
    modal_set_mode(r.m, MODAL_NORMAL);
    keys(&r, "0i<C-r>");
    modal_set_mode(r.m, MODAL_NORMAL);
    keys(&r, "ix<Esc>"); // no register left waiting
    CHECK(text_is(&r, "xbc\n"));
    SelRange two[2] = {{0, 1, false}, {2, 3, false}};
    editor_set_selections(r.ed, two, 2, 1);
    modal_set_mode(r.m, MODAL_NORMAL);
    CHECK_EQ(editor_sel_count(r.ed), 1);
    CHECK_EQ(editor_sel(r.ed, 0).start, editor_sel(r.ed, 0).end);
    rig_close(&r);
    helix(&r, "abc d\n");
    keys(&r, "e");
    modal_set_mode(r.m, MODAL_INSERT);
    CHECK(sel_is(&r, 0, 0, 3)); // Helix keeps the selection
    modal_set_mode(r.m, MODAL_NORMAL);
    CHECK(sel_is(&r, 0, 0, 3));
    rig_close(&r);
}

TEST(modal_vim_clipboard_lines_and_star) {
    Rig r;
    vim(&r, "a\nb\n");
    keys(&r, "\"*p");
    CHECK(strstr(r.message, "empty") != NULL);
    snprintf(r.clipboard, sizeof r.clipboard, "x\n");
    keys(&r, "\"*p");
    CHECK(text_is(&r, "a\nx\nb\n")); // a line break at the end: lines
    rig_close(&r);
}

TEST(modal_increment_finds_the_number_and_keeps_the_primary) {
    Rig r;
    vim(&r, "a123 x\n");
    keys(&r, "ll<C-a>");
    CHECK(text_is(&r, "a124 x\n"));
    keys(&r, "$<C-a>");
    CHECK(text_is(&r, "a124 x\n")); // no number at or after the cursor
    keys(&r, "0<C-x>");
    CHECK(text_is(&r, "a123 x\n"));
    rig_close(&r);
    helix(&r, "9 99 x\n");
    keys(&r, "%s\\d+<CR>");
    u32 primary = editor_primary_index(r.ed);
    keys(&r, "<C-a>");
    CHECK(text_is(&r, "10 100 x\n"));
    CHECK_EQ(sel_head(editor_sel(r.ed, 1)), 5);
    CHECK_EQ(editor_primary_index(r.ed), primary);
    rig_close(&r);
    helix(&r, "9 x\n");
    SelRange two[2] = {{0, 1, false}, {2, 3, false}};
    editor_set_selections(r.ed, two, 2, 1);
    keys(&r, "<C-a>"); // one number for two selections
    CHECK(text_is(&r, "10 x\n"));
    CHECK_EQ(editor_sel_count(r.ed), 1);
    rig_close(&r);
}

// One case of a table: the text, the keys typed from its start, the text they leave.
typedef struct VimCase {
    const char *text;
    const char *keys;
    const char *want;
} VimCase;

static void check_vim_cases(const VimCase *cases, usize count) {
    for (usize i = 0; i < count; i++) {
        Rig r;
        vim(&r, cases[i].text);
        keys(&r, cases[i].keys);
        bool ok = text_is(&r, cases[i].want);
        if (!ok) fprintf(stderr, "    after %s\n", cases[i].keys);
        CHECK(ok);
        rig_close(&r);
    }
}

TEST(modal_vim_word_objects) {
    static const VimCase k_cases[] = {
        // aw takes the blanks after the word, or those before it when none follow.
        {"foo bar", "wdaw", "foo"},
        {"ab  \ncd", "ldaw", "\ncd"},
        {"one two three", "d2aw", "three"},
        // On blanks: iw is the blanks, aw the blanks and the word after them.
        {"a   b", "ldiw", "ab"},
        {"a   b c", "ldaw", "a c"},
        // A count of iw counts the blanks between words too.
        {"one two three", "d2iw", "two three"},
        {"one two three", "d3iw", " three"},
        // W is what blanks separate; w stops at punctuation.
        {"x foo-bar y", "wdiW", "x  y"},
        {"x foo-bar y", "wdiw", "x -bar y"},
        {"x foo-bar y", "wdaW", "x y"},
    };
    check_vim_cases(k_cases, ARRAY_LEN(k_cases));
}

TEST(modal_vim_paragraph_objects) {
    const char *text = "a\nb\n\n\nc\nd\n\ne\n";
    const VimCase cases[] = {
        {text, "4jdip", "a\nb\n\n\n\ne\n"},
        // ap takes the blank lines after the paragraph, or those before it at the end.
        {text, "4jdap", "a\nb\n\n\ne\n"},
        {text, "Gdap", "a\nb\n\n\nc\nd\n"},
        // On blank lines: ip is the blank lines, ap those and the paragraph after them.
        {text, "2jdip", "a\nb\nc\nd\n\ne\n"},
        {text, "2jdap", "a\nb\n\ne\n"},
        {text, "6jdap", "a\nb\n\n\nc\nd\n"},
        // A count of ip counts a run of blank lines as a paragraph.
        {text, "d2ip", "c\nd\n\ne\n"},
        {text, "d2ap", "e\n"},
        {text, "d9ap", ""},
    };
    check_vim_cases(cases, ARRAY_LEN(cases));
}

TEST(modal_vim_sentence_objects) {
    const char *text = "One two. Three four!  Five? Six";
    const VimCase cases[] = {
        {text, "dis", " Three four!  Five? Six"},
        {text, "das", "Three four!  Five? Six"},
        {text, "fTdis", "One two.   Five? Six"},
        {text, "fTdas", "One two. Five? Six"},
        {text, "fFdis", "One two. Three four!   Six"},
        // The last one has no mark to end it.
        {text, "$dis", "One two. Three four!  Five? "},
        // An empty line ends a sentence as a mark does, and a mark inside a word does not.
        {"a b\n\nc d. e", "Gdis", "a b\n\n e"},
        {"a b\n\nc d. e", "Gdas", "a b\n\ne"},
        {"v1.2 is out. Next", "dis", " Next"},
        {"So\tit ends.\tNext", "$dis", "So\tit ends.\t"},
    };
    check_vim_cases(cases, ARRAY_LEN(cases));
}

TEST(modal_vim_bracket_objects) {
    static const VimCase k_cases[] = {
        {"a <b c> d", "fbdi<", "a <> d"},
        {"a <b c> d", "fbdi>", "a <> d"},
        {"a <b c> d", "fbda>", "a  d"},
        {"x [a] {b}", "fadi]", "x [] {b}"},
        {"x [a] {b}", "fbdiB", "x [a] {}"},
        {"x (a)", "fadab", "x "},
        // On the closing bracket, its own pair; a pair closed before the cursor is passed over.
        {"f(a)", "f)di(", "f()"},
        {"f(a, (b), c)", "fcdi(", "f()"},
        // A count goes out that many pairs; with fewer around, nothing is done.
        {"f(a, (b))", "fbd2i(", "f()"},
        {"f(a, (b))", "fbd3i(", "f(a, (b))"},
        // Nothing without both brackets around the cursor.
        {"f(a", "fadi(", "f(a"},
        {"f(a) x", "$di(", "f(a) x"},
        // Brackets on lines of their own: the lines between them, unless there are none.
        {"f {\n  a\n}\n", "jdi{", "f {\n}\n"},
        {"f {\n}\n", "f{di{", "f {}\n"},
        {"f {\n  a }\n", "jdi{", "f {}\n"},
    };
    check_vim_cases(k_cases, ARRAY_LEN(k_cases));
}

TEST(modal_vim_quote_objects) {
    static const VimCase k_cases[] = {
        {"x 'a' y", "fadi'", "x '' y"},
        {"x `a` y", "fadi`", "x `` y"},
        // An escaped quote is part of the text.
        {"say \"a \\\" b\" x", "fadi\"", "say \"\" x"},
        // Before the first pair of the line the object is that pair; after the last, none.
        {"x \"a\" y", "di\"", "x \"\" y"},
        {"\"a\" x", "$di\"", "\"a\" x"},
        {"\"a\" mid \"b\"", "fmdi\"", "\"a\" mid \"\""},
        {"x \"a", "di\"", "x \"a"},
        // a" takes the blanks after the closing quote, or those before the opening one.
        {"x \"a\"  y", "fada\"", "x y"},
        {"x  \"a\"", "fada\"", "x"},
        // Quotes pair within their line.
        {"\"a\nb\" c", "jdi\"", "\"a\nb\" c"},
    };
    check_vim_cases(k_cases, ARRAY_LEN(k_cases));
}

TEST(modal_vim_indent_objects) {
    static const VimCase k_cases[] = {
        // ii: the lines around as indented as this one or more, blank lines between them too.
        {"if x:\n    a\n\n    b\nend\n", "jdii", "if x:\nend\n"},
        {"if x:\n    a\n      deeper\n    b\nend\n", "jdii", "if x:\nend\n"},
        // ai: the line above them as well.
        {"if x:\n    a\n\n    b\nend\n", "jdai", "end\n"},
        {"  a\n  b\n", "dai", ""},
        // Blank lines at either end are left; from a blank line, the lines after it decide.
        {"x\n  a\n\ny\n", "jdii", "x\n\ny\n"},
        {"x\n\n  a\ny\n", "2jdii", "x\n\ny\n"},
        {"x\n  a\n\n  b\ny\n", "jjdii", "x\ny\n"},
        {"a\n  b\n    c\n  d\ne\n", "2jdii", "a\n  b\n  d\ne\n"},
        // From the first line of the text.
        {"  a\n  b\nc\n", "jdii", "c\n"},
    };
    check_vim_cases(k_cases, ARRAY_LEN(k_cases));
}

// What an object yanks is put back as lines only when the object is made of lines.
TEST(modal_vim_objects_of_lines_and_of_characters) {
    static const struct {
        const char *text, *keys, *yanked;
        bool linewise;
    } k_cases[] = {
        {"x \"a b\" y", "fayi\"", "a b", false},  {"f(a, b)", "fayi(", "a, b", false},
        {"f(a, b)", "faya(", "(a, b)", false},    {"<p>text</p>", "feyit", "text", false},
        {"one two", "yaw", "one ", false},        {"One. Two.", "yis", "One.", false},
        {"a\nb\n\nc\n", "yip", "a\nb\n", true},   {"x\n  a\n  b\ny\n", "jyii", "  a\n  b\n", true},
        {"f {\n  a\n}\n", "jyi{", "  a\n", true},
    };
    for (usize i = 0; i < ARRAY_LEN(k_cases); i++) {
        Rig r;
        vim(&r, k_cases[i].text);
        keys(&r, k_cases[i].keys);
        bool ok = reg_is(&r, '"', k_cases[i].yanked, k_cases[i].linewise);
        if (!ok) fprintf(stderr, "    after %s\n", k_cases[i].keys);
        CHECK(ok);
        rig_close(&r);
    }
}

TEST(modal_vim_motions_over_long_characters_and_empty_lines) {
    static const VimCase k_cases[] = {
        // A character of several bytes is one step.
        {"a😀b", "lx", "ab"},
        {"a😀b", "$X", "ab"},
        {"éa", "x", "a"},
        {"€a", "x", "a"},
        // ge: the end of the word before; an empty line is a word of its own.
        {"one two", "$gex", "on two"},
        {"a b", "wgex", " b"},
        {"one\n\ntwo", "Ggeix<Esc>", "one\nx\ntwo"},
        // w goes over the end of a line, and stops on an empty one.
        {"one two\nthree", "wwx", "one two\nhree"},
        {"one  \n  two", "wx", "one  \n  wo"},
        {"one\n\ntwo", "wix<Esc>", "one\nx\ntwo"},
        // } and {: the empty line after or before, or the end of the text.
        {"a\n\nb\n\nc", "}ix<Esc>", "a\nx\nb\n\nc"},
        {"a\nb", "}x", "a\n"},
        {"\n\na\nb\n\nc", "}ix<Esc>", "\n\na\nb\nx\nc"},
        {"a\nb\n\n\nc", "G{ix<Esc>", "a\nb\n\nx\nc"},
        {"a\nb", "G{ix<Esc>", "xa\nb"},
    };
    check_vim_cases(k_cases, ARRAY_LEN(k_cases));
}
