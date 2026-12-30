// app/encoding.c: the encoding of a file as a person meets it. The status bar names it when
// it is not plain UTF-8; Reopen with Encoding reads the file's bytes again as another one;
// Save with Encoding writes the file in another one; and a save says which character stops it
// when the encoding has no bytes for the text. The encodings are text/encoding.h's.
#include "app/app.h"

#include "base/utf8.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

// An encoding and whether its byte order mark goes with it, as one name: "utf-8-bom".
static bool choice_from_name(Str name, Encoding *encoding, bool *bom) {
    *bom = str_ends_with(name, S("-bom"));
    if (*bom) name = str_sub(name, 0, name.len - 4);
    return encoding_from_name(name, encoding) && (!*bom || encoding_bom(*encoding).len);
}

static void choice_label(Encoding encoding, bool bom, char *out, usize cap) {
    snprintf(out, cap, "%s%s", encoding_label(encoding), bom ? " with BOM" : "");
}

void app_encoding_name(const OpenDoc *od, char *out, usize cap) {
    snprintf(out, cap, "%s%s", encoding_name(od->doc->encoding), od->doc->has_bom ? "-bom" : "");
}

bool app_encoding_status(const OpenDoc *od, char *out, usize cap) {
    const Document *doc = od->doc;
    if (doc->encoding == ENCODING_UTF8 && !doc->has_bom && !doc->lossy) return false;
    char label[80];
    choice_label(doc->encoding, doc->has_bom, label, sizeof label);
    snprintf(out, cap, "%s%s", label, doc->lossy ? ", damaged" : "");
    return true;
}

Str app_decode_like(App *app, Arena *arena, Str raw, const OpenDoc *od) {
    if (od && od->doc->encoding_chosen) return doc_decode_as(arena, raw, od->doc->encoding);
    return doc_decode(arena, raw, (Encoding)app->settings.fallback_encoding);
}

bool app_refuse_unencodable(App *app, OpenDoc *od) {
    u32 at;
    if (!doc_unencodable(od->doc, &at)) return false;
    const Rope *rope = buf_text(od->doc->buf);
    TextPoint p = rope_offset_to_point(rope, at);
    char bytes[4];
    usize n = rope_read(rope, at, MIN(at + 4, rope_len(rope)), bytes);
    u32 cp;
    n = utf8_decode((const u8 *)bytes, n, &cp, NULL);
    app_set_status(app,
                   "not saved: %s cannot write '%.*s' (U+%04X) at line %u, column %u. "
                   "Save with Encoding chooses another",
                   encoding_label(od->doc->encoding), (int)n, bytes, cp, p.row + 1, p.col + 1);
    return true;
}

// The file of the active tab, when it is one whose bytes this Wye reads and writes.
static OpenDoc *file_doc(App *app) {
    Tab *tab = app_text_tab(app);
    OpenDoc *od = tab ? tab->od : NULL;
    if (!od || od->multi || od->title) {
        app_set_status(app, "encoding: the active tab is not a file");
        return NULL;
    }
    if (collab_is_remote(od)) {
        app_set_status(app, "encoding: this file is read and written on another machine");
        return NULL;
    }
    if (od->load) {
        app_set_status(app, "still loading: its encoding can be chosen once the file is in");
        return NULL;
    }
    return od;
}

static void reopen(App *app, Encoding encoding) {
    OpenDoc *od = file_doc(app);
    if (!od) return;
    if (!od->path || !od->doc->on_disk) {
        app_set_status(app, "encoding: this file is not on disk yet, there is nothing to read");
        return;
    }
    // The text read again would replace them, and undo would bring them back as text of the
    // encoding left behind.
    if (doc_is_dirty(od->doc)) {
        app_set_status(app, "save or undo your changes before reopening with another encoding");
        return;
    }
    predict_not_typing(app, od);
    if (!doc_reload_as(od->doc, encoding)) {
        app_set_status(app, "cannot read %s: %s", od->path, strerror(errno));
        return;
    }
    od->conflict = false;
    git_refresh(app); // what git has is read as the file is
    app_set_status(app,
                   od->doc->lossy ? "reopened as %s: bytes it cannot read were replaced"
                                  : "reopened as %s",
                   encoding_label(encoding));
}

static void save_with(App *app, Encoding encoding, bool bom) {
    OpenDoc *od = file_doc(app);
    if (!od) return;
    Document was = *od->doc;
    doc_set_encoding(od->doc, encoding, bom);
    // A save applies the rules of the .editorconfig files, which would undo the choice.
    Encoding rule;
    bool rule_bom;
    bool overruled = editorconfig_charset(editorconfig_rules(app, od), od->doc, &rule, &rule_bom) &&
                     (rule != encoding || rule_bom != bom);
    if (overruled)
        app_set_status(app, "an .editorconfig file sets this file's charset: change it there");
    if (overruled || app_refuse_unencodable(app, od)) {
        od->doc->encoding = was.encoding;
        od->doc->has_bom = was.has_bom;
        od->doc->encoding_chosen = was.encoding_chosen;
        return;
    }
    app_run_action(app, "save");
}

bool app_encoding_action(App *app, const char *name) {
    bool save = !strncmp(name, "save-with-encoding:", 19);
    if (!save && strncmp(name, "reopen-with-encoding:", 21)) return false;
    Str choice = str_from_cstr(name + (save ? 19 : 21));
    Encoding encoding;
    bool bom;
    // A file is read with the mark it has: only a save chooses one.
    if (!choice_from_name(choice, &encoding, &bom) || (bom && !save))
        app_set_status(app, "%.*s is not an encoding to %s", STR_ARG(choice),
                       save ? "save with" : "reopen with");
    else if (save)
        save_with(app, encoding, bom);
    else
        reopen(app, encoding);
    return true;
}

static void reopen_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    reopen(app, (Encoding)(item->ref / 2));
}

static void save_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    save_with(app, (Encoding)(item->ref / 2), item->ref % 2);
}

void app_choose_encoding(App *app, bool save) {
    OpenDoc *od = file_doc(app);
    if (!od) return;
    Picker *p = &app->win->picker;
    array_clear(&p->all);
    u32 current = 0;
    for (u32 e = 0; e < ENCODING_COUNT; e++) {
        // With and without the mark, for the encodings that have one, when writing.
        u32 marks = save && encoding_bom((Encoding)e).len ? 2 : 1;
        for (u32 bom = 0; bom < marks; bom++) {
            PickItem item = {.ref = e * 2 + bom};
            choice_label((Encoding)e, bom, item.label, sizeof item.label);
            snprintf(item.detail, sizeof item.detail, "%s%s", encoding_name((Encoding)e),
                     bom ? "-bom" : "");
            if (e == (u32)od->doc->encoding && bom == (u32)(save && od->doc->has_bom))
                current = (u32)p->all.len;
            array_push(&p->all, item);
        }
    }
    picker_open_list(app, save ? "Save with encoding" : "Reopen with encoding",
                     save ? save_answer : reopen_answer);
    p->preselect = current;
}
