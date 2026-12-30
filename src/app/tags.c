// tags: HTML, XML and JSX tags in the editor, and Emmet.
//
//   Typing the '>' of an opening tag writes its closing tag after the cursor ("auto_close_tags").
//   Renaming a tag renames the tag it pairs with as the name is typed ("linked_edits"): the
//   pair is found while the cursor is in a tag's name, and followed with anchors, so typing,
//   deleting and pasting in the name all count.
//   emmet-expand turns the abbreviation before the cursor into markup or CSS, with its tab
//   stops; Tab does it too where an abbreviation is plainly one ("emmet.expand_with_tab").
#include "app.h"

#include "base/utf8.h"
#include "editor/emmet.h"
#include "editor/html_tags.h"

#include <string.h>

#define LINKED_MAX_TEXT MB(1) // larger files are not watched for linked edits
#define LINKED_NAME_MAX 128

typedef enum TagKind { TAGS_NONE, TAGS_HTML, TAGS_XML, TAGS_JSX, TAGS_CSS } TagKind;

static TagKind kind_of(App *app, OpenDoc *od) {
    const Language *lang = od ? app_doc_language(app, od) : NULL;
    if (!lang) return TAGS_NONE;
    Str name = language_name(lang);
    static const char *const html[] = {"html", "vue", "svelte", "astro", "php", "erb", "heex"};
    for (u32 i = 0; i < ARRAY_LEN(html); i++)
        if (str_eq(name, str_from_cstr(html[i]))) return TAGS_HTML;
    if (str_eq(name, S("xml"))) return TAGS_XML;
    if (str_eq(name, S("tsx")) || str_eq(name, S("javascript"))) return TAGS_JSX;
    if (str_eq(name, S("css")) || str_eq(name, S("scss")) || str_eq(name, S("less")))
        return TAGS_CSS;
    return TAGS_NONE;
}

static Tab *editing_tab(App *app) {
    if (app->win->focus != FOCUS_EDITOR || app->win->picker.open || app->win->ctx.open) return NULL;
    Tab *t = app_text_tab(app);
    if (!t || t->od->multi || t->od->title || t->od->load) return NULL;
    if (editor_sel_count(t->ed) != 1) return NULL;
    SelRange s = editor_primary(t->ed);
    return s.start == s.end ? t : NULL;
}

// --- expanding the selection --------------------------------------------------------------------

void tags_expand_selection(App *app, Tab *t) {
    TagKind k = kind_of(app, t->od);
    if (k == TAGS_NONE || k == TAGS_CSS) {
        const Language *lang = app_doc_language(app, t->od);
        Str name = lang ? language_name(lang) : S("plain text");
        app_set_status(app, "%.*s has no tags", STR_ARG(name));
        return;
    }
    if (!editor_expand_to_tag(t->ed, k == TAGS_JSX, k == TAGS_XML))
        app_set_status(app, "no element around");
}

// --- closing tags -----------------------------------------------------------------------------

void tags_typed(App *app, Str s) {
    if (!app->settings.auto_close_tags || s.len != 1 || s.ptr[0] != '>') return;
    Tab *t = editing_tab(app);
    TagKind k = t ? kind_of(app, t->od) : TAGS_NONE;
    if (k == TAGS_NONE || k == TAGS_CSS) return;
    u32 head = sel_head(editor_primary(t->ed));
    u32 from = head > KB(8) ? head - KB(8) : 0;
    ArenaMark scratch = scratch_begin(NULL);
    Str before = editor_text(t->ed, scratch.arena, from, head);
    while (before.len && !utf8_valid(before)) before = str_sub(before, 1, before.len);
    Str close = html_close_tag(scratch.arena, before, k == TAGS_JSX, k == TAGS_XML);
    if (close.len) {
        // Not when the same closing tag is already right after the cursor.
        Str after = editor_text(t->ed, scratch.arena, head,
                                MIN(head + (u32)close.len, buf_len(editor_buffer(t->ed))));
        if (!str_eq(after, close)) {
            editor_insert(t->ed, close);
            editor_set_cursor(t->ed, head);
        }
    }
    scratch_end(scratch);
}

// --- linked edits ---------------------------------------------------------------------------

struct TagLink {
    OpenDoc *od;
    bool armed;
    usize edits; // of the buffer when the pair was found or last made the same
    u32 head;
    Anchor a0, a1, b0, b1; // the name at the cursor, and its pair's
    char name[LINKED_NAME_MAX];
    // The pair asked of the file's language server, where Wye does not read the tags itself:
    // the answer awaited is the one with this number.
    u64 asked;
};

static struct TagLink *tag_link_of(App *app) {
    if (!app->tag_link) {
        app->tag_link = calloc(1, sizeof *app->tag_link);
        ASSERT(app->tag_link);
    }
    return app->tag_link;
}

static bool valid_name(Str name) {
    if (!name.len || name.len >= LINKED_NAME_MAX || !utf8_valid(name)) return false;
    for (usize i = 0; i < name.len;) {
        u32 c;
        bool valid;
        u32 n = utf8_decode((const u8 *)name.ptr + i, name.len - i, &c, &valid);
        if (!valid || !n || !html_tag_name_char(c)) return false;
        i += n;
    }
    return true;
}

static void link_arm(App *app, Tab *t, TagKind k) {
    struct TagLink *lk = tag_link_of(app);
    lk->armed = false;
    Buffer *buf = t->od->doc->buf;
    u32 len = buf_len(buf);
    if (len > LINKED_MAX_TEXT) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(buf), scratch.arena);
    u32 head = sel_head(editor_primary(t->ed)), ns, ne, os, oe;
    if (html_tag_pair(text, head, k == TAGS_JSX, k == TAGS_XML, &ns, &ne, &os, &oe) &&
        ne - ns < LINKED_NAME_MAX) {
        lk->armed = true;
        // Leaning outwards, so that typing at either end of a name is inside it.
        lk->a0 = buf_anchor_at(buf, ns, BIAS_LEFT);
        lk->a1 = buf_anchor_at(buf, ne, BIAS_RIGHT);
        lk->b0 = buf_anchor_at(buf, os, BIAS_LEFT);
        lk->b1 = buf_anchor_at(buf, oe, BIAS_RIGHT);
        memcpy(lk->name, text.ptr + ns, ne - ns);
        lk->name[ne - ns] = 0;
    }
    scratch_end(scratch);
    UNUSED(app);
}

// The server's answer about the cursor: two ranges that hold one text are followed as a pair
// of tag names is.
static void on_linked_ranges(void *user, u64 asked, LspReply *reply) {
    App *app = user;
    struct TagLink *lk = app->tag_link;
    if (!lk || asked != lk->asked || !lk->od || lk->od->lsp != reply->doc) return;
    if (reply->error.len || !reply->doc_unchanged) return;
    ArenaMark scratch = scratch_begin(NULL);
    Buffer *buf = lk->od->doc->buf;
    LspRange *r;
    u32 n = lsp_parse_linked_ranges(reply, scratch.arena, &r);
    // The range the cursor is in, and the other one.
    u32 at = n == 2 && lk->head >= r[0].start && lk->head <= r[0].end   ? 0
             : n == 2 && lk->head >= r[1].start && lk->head <= r[1].end ? 1
                                                                        : 2;
    if (at < 2 && r[at].end - r[at].start < LINKED_NAME_MAX) {
        const LspRange *a = &r[at], *b = &r[1 - at];
        lk->armed = true;
        lk->a0 = buf_anchor_at(buf, a->start, BIAS_LEFT);
        lk->a1 = buf_anchor_at(buf, a->end, BIAS_RIGHT);
        lk->b0 = buf_anchor_at(buf, b->start, BIAS_LEFT);
        lk->b1 = buf_anchor_at(buf, b->end, BIAS_RIGHT);
        u32 len = rope_read(buf_text(buf), a->start, a->end, lk->name);
        lk->name[len] = 0;
    }
    scratch_end(scratch);
}

// Text a server's linked ranges may hold: one word of anything, on one line.
static bool linked_text(Str text) {
    if (text.len >= LINKED_NAME_MAX || !utf8_valid(text)) return false;
    for (usize i = 0; i < text.len; i++)
        if ((u8)text.ptr[i] <= ' ') return false;
    return true;
}

const char *tags_linked_text(App *app) {
    return app->tag_link && app->tag_link->armed ? app->tag_link->name : "";
}

void tags_tick(App *app) {
    struct TagLink *lk = tag_link_of(app);
    Tab *t = app->settings.linked_edits ? editing_tab(app) : NULL;
    TagKind k = t ? kind_of(app, t->od) : TAGS_NONE;
    // Where Wye does not read the tags, the file's language server may know what is linked.
    bool server = t && (k == TAGS_NONE || k == TAGS_CSS) &&
                  lsp_doc_can(t->od->lsp, "linkedEditingRangeProvider");
    if (!server && (k == TAGS_NONE || k == TAGS_CSS)) {
        lk->od = NULL;
        lk->armed = false;
        return;
    }
    Buffer *buf = t->od->doc->buf;
    usize edits = buf_text_edit_count(buf);
    u32 head = sel_head(editor_primary(t->ed));
    if (lk->od == t->od && lk->edits == edits && lk->head == head) return;
    bool keep = false; // the pair followed, and the cursor is still in the name
    if (lk->armed && lk->od == t->od && lk->edits != edits) {
        u32 a0 = buf_anchor_offset(buf, lk->a0), a1 = buf_anchor_offset(buf, lk->a1);
        u32 b0 = buf_anchor_offset(buf, lk->b0), b1 = buf_anchor_offset(buf, lk->b1);
        ArenaMark scratch = scratch_begin(NULL);
        Str now = a1 >= a0 ? editor_text(t->ed, scratch.arena, a0, a1) : S("");
        Str other = b1 >= b0 ? editor_text(t->ed, scratch.arena, b0, b1) : S("");
        Str old = str_from_cstr(lk->name);
        // The name at the cursor changed, its pair did not: the pair follows. A name that is
        // no longer one (a space typed after it) leaves the pair alone; an empty one is
        // followed too, so that a name can be deleted and typed again.
        bool valid = server ? linked_text(now) : valid_name(now) || !now.len;
        if (head >= a0 && head <= a1 && !str_eq(now, old) && str_eq(other, old) && valid &&
            (b1 <= a0 || b0 >= a1)) {
            Replacement r = {b0, b1, now};
            editor_apply(t->ed, &r, 1);
            memcpy(lk->name, now.ptr, now.len);
            lk->name[now.len] = 0;
            keep = true;
        }
        scratch_end(scratch);
    }
    lk->od = t->od;
    lk->edits = buf_text_edit_count(buf);
    lk->head = sel_head(editor_primary(t->ed));
    if (server) {
        // A pair that followed stays as it is; any other place is asked about.
        if (keep) return;
        lk->armed = false;
        lsp_request_at(t->od->lsp, "textDocument/linkedEditingRange", lk->head, (LspExtra){0},
                       on_linked_ranges, app, ++lk->asked);
        return;
    }
    // Found again from the text, unless an empty name, which no tag has, is being typed.
    if (!keep || lk->name[0]) link_arm(app, t, k);
}

// --- Emmet ------------------------------------------------------------------------------------

static EmmetSyntax syntax_of(TagKind k) {
    return k == TAGS_CSS ? EMMET_CSS : k == TAGS_JSX ? EMMET_JSX : EMMET_HTML;
}

// Tab expands only what is plainly an abbreviation: in markup, one with an operator, or a tag
// name of HTML on its own; in a stylesheet, one at the start of a declaration.
static bool plainly_emmet(Str abbrev, Str line_before, TagKind k) {
    static const char *const k_tags[] = {
        "a",     "abbr",   "address",  "article", "aside",  "audio",  "b",       "blockquote",
        "body",  "br",     "button",   "canvas",  "code",   "dd",     "div",     "dl",
        "dt",    "em",     "fieldset", "figure",  "footer", "form",   "h1",      "h2",
        "h3",    "h4",     "h5",       "h6",      "head",   "header", "hr",      "html",
        "i",     "iframe", "img",      "input",   "label",  "li",     "link",    "main",
        "meta",  "nav",    "ol",       "option",  "p",      "pre",    "section", "select",
        "small", "span",   "strong",   "style",   "table",  "tbody",  "td",      "textarea",
        "tfoot", "th",     "thead",    "title",   "tr",     "ul",     "video",   "script"};
    if (k == TAGS_CSS) return !str_trim(str_sub(line_before, 0, line_before.len - abbrev.len)).len;
    for (usize i = 0; i < abbrev.len; i++)
        if (strchr(".#>+*[{(^!:$@", abbrev.ptr[i])) return true;
    if (k == TAGS_JSX) return false; // a word in code is a name more often than a tag
    for (u32 i = 0; i < ARRAY_LEN(k_tags); i++)
        if (str_eq(abbrev, str_from_cstr(k_tags[i]))) return true;
    return false;
}

static bool expand(App *app, Tab *t, bool tab_key) {
    TagKind k = kind_of(app, t->od);
    if (k == TAGS_NONE || k == TAGS_XML) return false;
    Editor *ed = t->ed;
    const Rope *rope = buf_text(editor_buffer(ed));
    u32 head = sel_head(editor_primary(ed));
    u32 start = rope_line_start(rope, rope_offset_to_point(rope, head).row);
    ArenaMark scratch = scratch_begin(NULL);
    Str before = editor_text(ed, scratch.arena, start, head);
    Str abbrev = emmet_abbreviation_before(before, syntax_of(k));
    Str out;
    bool done = abbrev.len && (!tab_key || plainly_emmet(abbrev, before, k)) &&
                emmet_expand(scratch.arena, abbrev, syntax_of(k), &out);
    if (done) {
        Snippet sn = editor_expand_snippet(ed, scratch.arena, out, NULL);
        editor_complete(ed, (u32)abbrev.len, 0, &sn);
        app->dirty = true;
    }
    scratch_end(scratch);
    return done;
}

bool emmet_tab_applies(App *app) {
    if (!app->settings.emmet_tab) return false;
    Tab *t = editing_tab(app);
    if (!t || editor_snippet_active(t->ed) || app->assist.menu.open) return false;
    TagKind k = kind_of(app, t->od);
    if (k == TAGS_NONE || k == TAGS_XML) return false;
    const Rope *rope = buf_text(editor_buffer(t->ed));
    u32 head = sel_head(editor_primary(t->ed));
    u32 start = rope_line_start(rope, rope_offset_to_point(rope, head).row);
    ArenaMark scratch = scratch_begin(NULL);
    Str before = editor_text(t->ed, scratch.arena, start, head);
    Str abbrev = emmet_abbreviation_before(before, syntax_of(k));
    Str out;
    bool yes = abbrev.len && plainly_emmet(abbrev, before, k) &&
               emmet_expand(scratch.arena, abbrev, syntax_of(k), &out);
    scratch_end(scratch);
    return yes;
}

void act_emmet_expand(App *app, int from_tab, int b) {
    UNUSED(b);
    Tab *t = editing_tab(app);
    if (!t) {
        if (!from_tab) app_set_status(app, "Emmet works with one cursor in a file");
        return;
    }
    if (!expand(app, t, from_tab != 0) && !from_tab)
        app_set_status(app, kind_of(app, t->od) == TAGS_NONE || kind_of(app, t->od) == TAGS_XML
                                ? "Emmet works in HTML, JSX and stylesheets"
                                : "no Emmet abbreviation before the cursor");
}
