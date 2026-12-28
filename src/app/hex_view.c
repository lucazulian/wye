// hex_view.c: a file's bytes in a tab of their own (TAB_HEX), edited a byte at a time. Each row
// shows its offset, its bytes as hexadecimal digits and the same bytes as characters. The
// editing itself, undo included, is text/hex.c; here are the tab, the file and what is drawn.
//
// The tab's document is a virtual one (no path, a title), so the file can be open as text
// beside it: the two are separate, and the one saved last is what the file holds.
#include "app/app.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "text/hex.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// What a file may weigh to be read whole into memory.
#define HEX_MAX_BYTES (256ull << 20)

struct HexView {
    HexDoc doc;
    char *path;   // absolute
    FileInfo was; // the file when it was read or last saved
    f64 scroll;   // the first row shown, in rows
    // The geometry of the last frame, for the mouse and for tests.
    RectF area;
    f32 x_digits, x_chars, cell, row_h, top;
    u32 per_row, rows_shown;
};

bool hex_view_is(const Tab *t) {
    return t && t->kind == TAB_HEX && t->od->hex;
}

static Tab *active(App *app) {
    Tab *t = app_active_tab(app);
    return hex_view_is(t) ? t : NULL;
}

bool hex_view_modified(const OpenDoc *od) {
    return od->hex && hex_modified(&od->hex->doc);
}

void hex_view_free(OpenDoc *od) {
    if (!od->hex) return;
    hex_free(&od->hex->doc);
    free(od->hex->path);
    free(od->hex);
    od->hex = NULL;
}

static u32 per_row(App *app) {
    return CLAMP(app->settings.hex_bytes_per_row, 4, 64);
}

// --- opening and saving ------------------------------------------------------------------------

static Tab *tab_for_path(App *app, const char *abs) {
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->hex && !strcmp(od->hex->path, abs)) return app_doc_tab(app, od, false, false);
    }
    return NULL;
}

static void open_path(App *app, const char *abs) {
    Tab *open = tab_for_path(app, abs);
    if (open) {
        app_reveal_tab(app, open);
        app->win->focus = FOCUS_EDITOR;
        return;
    }
    FileInfo info = os_file_info(abs);
    if (!info.exists || info.is_dir) {
        app_set_status(app, "%s is not a file", abs);
        return;
    }
    if (info.size > HEX_MAX_BYTES) {
        app_set_status(app, "%s is over 256 MB: too big for the hex editor", abs);
        return;
    }
    Arena *arena = arena_new(0);
    Str bytes;
    if (!os_read_file(arena, abs, &bytes)) {
        app_set_status(app, "cannot read %s: %s", abs, strerror(errno));
        arena_free(arena);
        return;
    }
    HexView *v = calloc(1, sizeof *v);
    ASSERT(v);
    hex_init(&v->doc, bytes);
    arena_free(arena);
    v->path = strdup(abs);
    ASSERT(v->path);
    v->was = os_file_info(abs);
    const char *slash = strrchr(abs, '/');
    char title[300];
    snprintf(title, sizeof title, "%s (hex)", slash ? slash + 1 : abs);
    OpenDoc *od = app_add_virtual(app, doc_new(1), title);
    od->hex = v;
    Tab *t = app_show_doc(app, od);
    t->kind = TAB_HEX;
    OpenDoc *text = app_find_doc(app, abs);
    if (text && app_needs_saving(text))
        app_set_status(app, "the hex editor shows %s as saved, without the changes in its tab",
                       slash ? slash + 1 : abs);
}

static void write_now(App *app, HexView *v) {
    Str bytes = {(const char *)v->doc.bytes.items, v->doc.bytes.len};
    if (!os_write_file(v->path, bytes)) {
        app_set_status(app, "cannot save %s: %s", v->path, strerror(errno));
        return;
    }
    hex_mark_saved(&v->doc);
    v->was = os_file_info(v->path);
    app_set_status_as(app, ANNOUNCE_SAVE, "saved %s", v->path);
    // A text tab on the same file follows it, as it follows any change made on disk.
    OpenDoc *text = app_find_doc(app, v->path);
    if (text) app_follow_disk(app, text);
    app->dirty = true;
}

static void ask_overwrite(App *app, OpenDoc *od);

// The answer is about the hex tab that asked, and about the file as it was then: changed
// again meanwhile, it is asked about again.
static void overwrite_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    OpenDoc *od = app->win->asked.save_od;
    app->win->asked.save_od = NULL;
    if (item->ref != 0 || !od || !od->hex) return;
    FileInfo now = os_file_info(od->hex->path), seen = app->win->asked.save_seen;
    if (now.exists != seen.exists || now.size != seen.size || now.mtime_ns != seen.mtime_ns) {
        ask_overwrite(app, od);
        return;
    }
    write_now(app, od->hex);
}

static void ask_overwrite(App *app, OpenDoc *od) {
    static const char *const choices[] = {"Overwrite the file on disk", "Cancel"};
    app->win->asked.save_od = od;
    app->win->asked.save_seen = os_file_info(od->hex->path);
    app_ask(app, "The file changed on disk since the hex editor read it", choices, 2,
            overwrite_answer);
}

bool hex_view_save(App *app, OpenDoc *od) {
    HexView *v = od->hex;
    if (!v) return false;
    FileInfo now = os_file_info(v->path);
    if (now.exists && (now.mtime_ns != v->was.mtime_ns || now.size != v->was.size)) {
        Tab *t = active(app);
        if (t && t->od == od) {
            ask_overwrite(app, od);
        } else {
            app_set_status(app, "%s changed on disk: save it from its hex tab", v->path);
        }
        return false;
    }
    write_now(app, v);
    return !hex_modified(&v->doc);
}

// --- keys and typing ---------------------------------------------------------------------------

static void reveal_cursor(App *app, HexView *v) {
    f64 row = (f64)(v->doc.cursor / per_row(app));
    f64 shown = MAX(1, (f64)v->rows_shown - 1);
    if (row < v->scroll) v->scroll = row;
    if (row >= v->scroll + shown) v->scroll = row - shown + 1;
    app->dirty = true;
}

static void offset_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    Tab *t = active(app);
    if (!t) return;
    HexView *v = t->od->hex;
    u64 at;
    if (!hex_parse_offset(text, &at)) {
        app_set_status(app, "not an offset: %.*s (decimal, 0x1F or 1Fh)", STR_ARG(str_trim(text)));
        return;
    }
    if (at >= v->doc.bytes.len && v->doc.bytes.len) {
        app_set_status(app, "the file ends at offset %llu",
                       (unsigned long long)v->doc.bytes.len - 1);
        at = v->doc.bytes.len - 1;
    }
    hex_move_to(&v->doc, at);
    reveal_cursor(app, v);
    app->win->focus = FOCUS_EDITOR;
}

void act_hex(App *app, int what, int b) {
    UNUSED(b);
    if (what == HEX_OPEN) {
        ArenaMark scratch = scratch_begin(NULL);
        Str abs;
        bool is_dir, is_root;
        if (!files_target(app, scratch.arena, &abs, &is_dir, &is_root) || is_dir)
            app_set_status(app, "choose a file, in the file tree or in a tab");
        else
            open_path(app, str_cstr(scratch.arena, abs));
        scratch_end(scratch);
        return;
    }
    Tab *t = active(app);
    if (!t) return;
    HexView *v = t->od->hex;
    HexDoc *h = &v->doc;
    i64 row = per_row(app), page = row * MAX(1, (i64)v->rows_shown - 1);
    switch (what) {
    case HEX_LEFT:
        hex_move(h, -1);
        break;
    case HEX_RIGHT:
        hex_move(h, 1);
        break;
    case HEX_UP:
        hex_move(h, -row);
        break;
    case HEX_DOWN:
        hex_move(h, row);
        break;
    case HEX_PAGE_UP:
        hex_move(h, -page);
        v->scroll -= (f64)(page / row);
        break;
    case HEX_PAGE_DOWN:
        hex_move(h, page);
        v->scroll += (f64)(page / row);
        break;
    case HEX_ROW_START:
        hex_move_to(h, h->cursor - h->cursor % (u64)row);
        break;
    case HEX_ROW_END:
        hex_move_to(h, h->cursor - h->cursor % (u64)row + (u64)row - 1);
        break;
    case HEX_FILE_START:
        hex_move_to(h, 0);
        break;
    case HEX_FILE_END:
        hex_move_to(h, UINT64_MAX);
        break;
    case HEX_SWITCH_COLUMN:
        hex_set_text_column(h, !h->text);
        break;
    case HEX_GO_TO_OFFSET:
        picker_open(app, PICK_INPUT, "Go to offset (decimal, 0x1F or 1Fh)", offset_answer);
        return;
    default:
        return;
    }
    reveal_cursor(app, v);
}

bool hex_view_type(App *app, Str s) {
    Tab *t = active(app);
    if (!t || app->win->focus != FOCUS_EDITOR) return false;
    HexView *v = t->od->hex;
    u32 typed = 0;
    for (usize i = 0; i < s.len;) {
        u32 cp;
        bool valid;
        u32 n = utf8_decode((const u8 *)s.ptr + i, s.len - i, &cp, &valid);
        i += n ? n : 1;
        typed += valid && hex_type(&v->doc, cp);
    }
    if (!typed && s.len)
        app_set_status(app, v->doc.text ? "only printable ASCII here"
                                        : "only the digits 0-9 and a-f here");
    reveal_cursor(app, v);
    return true;
}

bool hex_view_undo(App *app, bool redo) {
    Tab *t = active(app);
    if (!t || app->win->focus != FOCUS_EDITOR) return false;
    HexView *v = t->od->hex;
    if (redo ? !hex_redo(&v->doc) : !hex_undo(&v->doc))
        app_set_status(app, redo ? "nothing to redo" : "nothing to undo");
    reveal_cursor(app, v);
    return true;
}

bool hex_view_go_to_offset(App *app) {
    if (!active(app)) return false;
    act_hex(app, HEX_GO_TO_OFFSET, 0);
    return true;
}

bool hex_view_enabled(App *app, const char *action) {
    Tab *t = active(app);
    if (!strcmp(action, "open-in-hex-editor")) {
        if (app->win->focus == FOCUS_TREE) return true;
        Tab *any = app_active_tab(app);
        return any && any->od->path && !any->od->multi;
    }
    if (!t) return false;
    if (!strcmp(action, "undo")) return t->od->hex->doc.undo.len > 0;
    if (!strcmp(action, "redo")) return t->od->hex->doc.redo.len > 0;
    return true;
}

// --- drawing -----------------------------------------------------------------------------------

// Where the digits of the byte in column `col` start: three cells a byte, and one more between
// groups of eight.
static f32 digits_x(const HexView *v, u32 col) {
    return v->x_digits + (f32)(col * 3 + col / 8) * v->cell;
}

static f32 char_x(const HexView *v, u32 col) {
    return v->x_chars + (f32)col * v->cell;
}

static u32 offset_digits(u64 size) {
    return size > 0xffffffffull ? 16 : 8;
}

void hex_view_draw(App *app, Tab *t, RectF area, bool focused) {
    HexView *v = t->od->hex;
    Renderer *r = app->win->renderer;
    FontSet *fonts = app->win->fonts;
    FontMetrics m = fontset_metrics(fonts);
    u32 n = per_row(app);
    u64 size = v->doc.bytes.len;
    u64 rows = MAX(1, (size + n - 1) / n);
    v->area = area;
    v->per_row = n;
    v->cell = digit_width(fonts);
    v->row_h = m.line_height;
    f32 pad = px(app, UI_PAD);
    u32 digits = offset_digits(size);
    v->x_digits = area.x + pad + (f32)(digits + 2) * v->cell;
    v->x_chars = digits_x(v, n) + v->cell;
    v->top = area.y + pad + v->row_h; // below the row of column numbers
    v->rows_shown = (u32)MAX(1, floorf((area.y + area.h - v->top) / v->row_h));
    v->scroll = CLAMP(v->scroll, 0, (f64)(rows > v->rows_shown ? rows - v->rows_shown : 0));
    gfx_rect(r, area, g_theme.background);
    gfx_clip(r, &area);
    char text[32];
    f32 right = area.x + area.w;
    // The column numbers.
    f32 baseline = area.y + pad + m.baseline;
    for (u32 c = 0; c < n; c++) {
        snprintf(text, sizeof text, "%02X", c & 0xff);
        draw_text(r, fonts, str_from_cstr(text), digits_x(v, c), baseline, g_theme.dim, area.x,
                  right);
    }
    u64 first = (u64)v->scroll;
    const HexDoc *h = &v->doc;
    u64 cursor_row = h->cursor / n;
    for (u32 i = 0; i <= v->rows_shown && first + i < rows; i++) {
        u64 row = first + i;
        f32 y = v->top + (f32)i * v->row_h;
        baseline = y + m.baseline;
        if (row == cursor_row && size)
            gfx_rect(r, (RectF){area.x, y, area.w, v->row_h}, g_theme.line_highlight);
        snprintf(text, sizeof text, "%0*llX", (int)digits, (unsigned long long)(row * n));
        draw_text(r, fonts, str_from_cstr(text), area.x + pad, baseline, g_theme.line_number,
                  area.x, right);
        for (u32 c = 0; c < n && row * n + c < size; c++) {
            u64 at = row * n + c;
            u8 byte = h->bytes.items[at];
            if (at == h->cursor) {
                // The cursor's column has a solid mark; the other column, an outline.
                RectF in_digits = {digits_x(v, c), y, 2 * v->cell, v->row_h};
                RectF in_chars = {char_x(v, c), y, v->cell, v->row_h};
                Color mark = focused ? g_theme.selection : color_alpha(g_theme.selection, 0.5f);
                gfx_rect(r, h->text ? in_chars : in_digits, mark);
                gfx_rect_styled(r, h->text ? in_digits : in_chars, color_alpha(mark, 0), 0,
                                px(app, 1), g_theme.cursor);
                if (!h->text && h->low && focused)
                    gfx_rect(r,
                             (RectF){in_digits.x + v->cell, y + v->row_h - px(app, 2), v->cell,
                                     px(app, 2)},
                             g_theme.cursor);
            }
            snprintf(text, sizeof text, "%02X", byte);
            Color color = byte ? g_theme.text : g_theme.dim;
            draw_text(r, fonts, str_from_cstr(text), digits_x(v, c), baseline, color, area.x,
                      right);
            char shown = hex_shown_char(byte);
            draw_text(r, fonts, (Str){&shown, 1}, char_x(v, c), baseline,
                      shown == '.' && byte != '.' ? g_theme.dim : g_theme.text, area.x, right);
        }
    }
    if (!size)
        draw_text(r, app->win->ui_fonts, S("The file is empty: there are no bytes to change."),
                  area.x + pad, v->top + m.baseline, g_theme.dim, area.x, right);
    gfx_clip(r, NULL);
}

// --- mouse -------------------------------------------------------------------------------------

// The byte under a point, and whether it is in the column of characters.
static bool byte_at(const HexView *v, f32 x, f32 y, u64 *at, bool *text) {
    if (!v->cell || !v->row_h || y < v->top) return false;
    u64 row = (u64)v->scroll + (u64)((y - v->top) / v->row_h);
    i64 col = -1;
    if (x >= v->x_chars && x < char_x(v, v->per_row)) {
        col = (i64)((x - v->x_chars) / v->cell);
        *text = true;
    } else {
        for (u32 c = 0; c < v->per_row && col < 0; c++)
            if (x >= digits_x(v, c) - v->cell * 0.5f && x < digits_x(v, c) + v->cell * 2.5f)
                col = c;
        *text = false;
    }
    if (col < 0) return false;
    *at = row * v->per_row + (u64)col;
    return *at < v->doc.bytes.len;
}

void hex_view_mouse_down(App *app, Tab *t, const Event *ev) {
    HexView *v = t->od->hex;
    u64 at;
    bool text;
    app->win->focus = FOCUS_EDITOR;
    if (!byte_at(v, ev->x, ev->y, &at, &text)) return;
    hex_move_to(&v->doc, at);
    hex_set_text_column(&v->doc, text);
    app->dirty = true;
}

void hex_view_scroll(App *app, Tab *t, const Event *ev) {
    HexView *v = t->od->hex;
    if (v->row_h > 0) v->scroll -= ev->scroll_y / v->row_h;
    app->dirty = true;
}

// --- status and tests --------------------------------------------------------------------------

bool hex_view_status(App *app, char *out, usize cap) {
    Tab *t = active(app);
    if (!t) return false;
    const HexDoc *h = &t->od->hex->doc;
    if (!h->bytes.len) {
        snprintf(out, cap, "0 bytes");
        return true;
    }
    u8 byte = h->bytes.items[h->cursor];
    snprintf(out, cap, "Offset 0x%llX · byte %02X", (unsigned long long)h->cursor, byte);
    return true;
}

Str hex_view_text(App *app, Arena *arena) {
    Tab *t = active(app);
    if (!t) return S("closed");
    const HexView *v = t->od->hex;
    const HexDoc *h = &v->doc;
    u32 n = per_row(app);
    Str out = str_fmt(arena, "file: %s\nsize: %llu\ncursor: %llu %s%s\nmodified: %s\nundo: %u\n",
                      v->path, (unsigned long long)h->bytes.len, (unsigned long long)h->cursor,
                      h->text ? "text" : "digits", !h->text && h->low ? " low" : "",
                      hex_modified(h) ? "yes" : "no", (u32)h->undo.len);
    // The row of the cursor, as it is drawn.
    u64 start = h->cursor - h->cursor % n;
    out = str_fmt(arena, "%.*srow: %0*llX ", STR_ARG(out), (int)offset_digits(h->bytes.len),
                  (unsigned long long)start);
    for (u64 at = start; at < start + n && at < h->bytes.len; at++)
        out = str_fmt(arena, "%.*s %02X", STR_ARG(out), h->bytes.items[at]);
    out = str_fmt(arena, "%.*s |", STR_ARG(out));
    for (u64 at = start; at < start + n && at < h->bytes.len; at++)
        out = str_fmt(arena, "%.*s%c", STR_ARG(out), hex_shown_char(h->bytes.items[at]));
    return str_fmt(arena, "%.*s|\nfirst row shown: %llu", STR_ARG(out),
                   (unsigned long long)v->scroll);
}

// "hex-byte N" is the digits of byte N, "hex-char N" its character; both must be shown.
bool hex_view_target(App *app, Str kind, Str arg, RectF *out) {
    Tab *t = active(app);
    if (!t) return false;
    const HexView *v = t->od->hex;
    bool chars = str_eq(kind, S("hex-char"));
    if (!chars && !str_eq(kind, S("hex-byte"))) return false;
    u64 at;
    if (!hex_parse_offset(arg, &at) || at >= v->doc.bytes.len) return false;
    u64 row = at / v->per_row;
    if (row < (u64)v->scroll || row >= (u64)v->scroll + v->rows_shown) return false;
    u32 col = (u32)(at % v->per_row);
    f32 y = v->top + (f32)(row - (u64)v->scroll) * v->row_h;
    *out = chars ? (RectF){char_x(v, col), y, v->cell, v->row_h}
                 : (RectF){digits_x(v, col), y, 2 * v->cell, v->row_h};
    return true;
}
