// autosave: files saved by themselves, as "autosave" says, and the rules of the .editorconfig
// files above a file, applied over the settings.
//
// A file is saved by autosave only when saving it is safe and needs no question: it has a
// name, it is loaded, it did not change on disk since it was read, and it is not another
// Wye's file. Autosave writes the text as it is: format on save and the whitespace rules are
// for an explicit save, since they would move the text under the cursor while typing.
#include "app.h"

#include <string.h>

bool app_window_focused(App *app) {
    if (app->win->test_window_focus) return app->win->test_window_focus == 1;
    return app->opt.hidden || window_has_focus(app->win->window);
}

static bool doc_alive(const App *app, const OpenDoc *od) {
    for (usize i = 0; od && i < app->docs.len; i++)
        if (app->docs.items[i] == od) return true;
    return false;
}

static bool can_autosave(const OpenDoc *od) {
    if (!od->path || od->title || od->load || od->conflict || od->missing) return false;
    if (od->shared_name || !doc_is_dirty(od->doc)) return false;
    // A save waits for the formatter or for extensions: it saves.
    if (od->format_request || od->will_save) return false;
    if (od->large & LARGE_FILE_READ_ONLY) return false;
    return doc_disk_state(od->doc) != DISK_MODIFIED;
}

// Saves without the status line saying so: the person did not ask.
static bool autosave_doc(App *app, OpenDoc *od) {
    if (!can_autosave(od) || preview_is_binary(od->path)) return false;
    char status[sizeof app->win->status];
    memcpy(status, app->win->status, sizeof status);
    u64 until = app->win->status_until_ns;
    if (!app_save_now(app, od)) return false;
    memcpy(app->win->status, status, sizeof status);
    app->win->status_until_ns = until;
    od->autosave_due_ns = 0;
    return true;
}

static OpenDoc *focused_doc(App *app) {
    Tab *t = app_active_tab(app);
    if (!t || t->kind != TAB_TEXT || app->win->focus != FOCUS_EDITOR) return NULL;
    return t->od;
}

void autosave_tick(App *app) {
    u8 mode = app->settings.autosave;
    bool focused = app_window_focused(app);
    OpenDoc *now = focused ? focused_doc(app) : NULL;
    if (!app->autosave.looked) {
        app->autosave.looked = true;
        app->autosave.had_focus = focused;
        app->autosave.last = now;
    }
    if (mode == AUTOSAVE_ON_FOCUS_CHANGE && app->autosave.last != now &&
        doc_alive(app, app->autosave.last))
        autosave_doc(app, app->autosave.last);
    if (mode == AUTOSAVE_ON_WINDOW_CHANGE && app->autosave.had_focus && !focused)
        for (usize i = 0; i < app->docs.len; i++) autosave_doc(app, app->docs.items[i]);
    app->autosave.last = now;
    app->autosave.had_focus = focused;
    if (mode != AUTOSAVE_AFTER_DELAY) return;
    u64 delay = (u64)app->settings.autosave_delay_ms * 1000000ull;
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        usize edits = buf_text_edit_count(od->doc->buf);
        if (edits != od->autosave_edits) {
            od->autosave_edits = edits;
            od->autosave_due_ns = can_autosave(od) ? app->now_ns + delay : 0;
        } else if (od->autosave_due_ns && app->now_ns >= od->autosave_due_ns) {
            if (!autosave_doc(app, od)) od->autosave_due_ns = 0;
        }
    }
}

u32 autosave_wait_ms(App *app, u32 ms) {
    if (app->settings.autosave != AUTOSAVE_AFTER_DELAY) return ms;
    for (usize i = 0; i < app->docs.len; i++) {
        u64 due = app->docs.items[i]->autosave_due_ns;
        if (!due) continue;
        u64 left = due > app->now_ns ? (due - app->now_ns) / 1000000ull + 1 : 1;
        ms = (u32)MIN((u64)ms, left);
    }
    return ms;
}

// --- EditorConfig ----------------------------------------------------------------------------

const EditorConfig *editorconfig_rules(App *app, OpenDoc *od) {
    bool on = app->settings.editorconfig && od->path && !od->title && !collab_is_remote(od);
    u64 key = on ? str_hash(str_from_cstr(od->path)) * 31 + app->ec_generation + 1 : 1;
    if (od->ec_key != key || !key) {
        od->ec_key = key;
        memset(&od->ec, 0, sizeof od->ec); // compared whole, padding included
        editorconfig_init(&od->ec);
        if (on) editorconfig_resolve(&od->ec, od->path);
    }
    return &od->ec;
}

void editorconfig_indent(App *app, OpenDoc *od, u32 *indent, u32 *tab, bool *use_tabs) {
    const EditorConfig *ec = editorconfig_rules(app, od);
    if (ec->indent_style >= 0) *use_tabs = ec->indent_style == 1;
    if (ec->tab_width) *tab = CLAMP(ec->tab_width, 1, 16);
    if (ec->indent_size) *indent = CLAMP(ec->indent_size, 1, 16);
    // "indent_size = tab" with no tab_width: a level is a tab of the width the settings give.
    else if (ec->indent_size_is_tab)
        *indent = *tab;
}

void editorconfig_on_save(App *app, OpenDoc *od, bool *trim, bool *newline) {
    const EditorConfig *ec = editorconfig_rules(app, od);
    if (ec->trim_trailing_whitespace >= 0) *trim = ec->trim_trailing_whitespace == 1;
    if (ec->insert_final_newline >= 0) *newline = ec->insert_final_newline == 1;
    // A lone CR is not a line ending a document can be written with: left as it is.
    if (ec->end_of_line == EC_EOL_LF) od->doc->line_ending = LINE_ENDING_LF;
    if (ec->end_of_line == EC_EOL_CRLF) od->doc->line_ending = LINE_ENDING_CRLF;
    Encoding encoding;
    bool bom;
    if (editorconfig_charset(app, od, &encoding, &bom) &&
        (encoding != od->doc->encoding || bom != od->doc->has_bom))
        doc_set_encoding(od->doc, encoding, bom);
}

bool editorconfig_charset(App *app, OpenDoc *od, Encoding *encoding, bool *bom) {
    static const Encoding k_charsets[] = {
        [EC_CHARSET_UTF8] = ENCODING_UTF8,         [EC_CHARSET_UTF8_BOM] = ENCODING_UTF8,
        [EC_CHARSET_LATIN1] = ENCODING_ISO_8859_1, [EC_CHARSET_UTF16BE] = ENCODING_UTF16BE,
        [EC_CHARSET_UTF16LE] = ENCODING_UTF16LE,
    };
    u8 charset = editorconfig_rules(app, od)->charset;
    if (charset == EC_CHARSET_UNSET || charset >= ARRAY_LEN(k_charsets)) return false;
    *encoding = k_charsets[charset];
    // EditorConfig says nothing of the mark of UTF-16: a file that is in it already keeps
    // what it has, and one written in it for the first time gets the mark, which tells
    // every reader what the bytes are.
    if (charset == EC_CHARSET_UTF16BE || charset == EC_CHARSET_UTF16LE)
        *bom = od->doc->encoding != *encoding || od->doc->has_bom;
    else
        *bom = charset == EC_CHARSET_UTF8_BOM;
    return true;
}

void editorconfig_forget(App *app) {
    app->ec_generation++;
}
