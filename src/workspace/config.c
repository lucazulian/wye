#include "workspace/config.h"

#include "base/json.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

static void copy_str(char *dst, usize cap, Str s) {
    usize n = MIN(s.len, cap - 1);
    if (n) memcpy(dst, s.ptr, n);
    dst[n] = 0;
}

const char *const k_panel_names[PANEL_COUNT] = {
    "files", "git", "debug", "collab", "agent", "extensions", "outline", "database", "terminal"};

// "panel_positions": { "git": "right", "terminal": "top", ... }; a side is
// "left", "right", "top" or "bottom" ("up" and "down" work too).
static void read_panel_positions(const JsonValue *v, u8 *dock) {
    if (!v || v->type != JSON_OBJECT) return;
    static const struct {
        const char *name;
        u8 dock;
    } sides[] = {
        {"left", DOCK_LEFT}, {"right", DOCK_RIGHT},   {"top", DOCK_TOP},
        {"up", DOCK_TOP},    {"bottom", DOCK_BOTTOM}, {"down", DOCK_BOTTOM},
    };
    for (u32 i = 0; i < PANEL_COUNT; i++) {
        const JsonValue *side = json_get(v, k_panel_names[i]);
        if (!side || side->type != JSON_STRING) continue;
        for (u32 k = 0; k < ARRAY_LEN(sides); k++)
            if (str_eq(side->string, str_from_cstr(sides[k].name))) dock[i] = sides[k].dock;
    }
}

void settings_default(Settings *s) {
    memset(s, 0, sizeof *s);
    s->font_size = 13;
    s->tab_width = 4;
    s->indent_width = 4;
    s->show_sidebar = true;
    s->sidebar_width = 240;
    s->restore_session = true;
    s->semantic_highlighting = true;
    s->download_language_servers = true;
    s->file_icons = true;
    s->file_icon_colors = true;
    s->inline_blame = true;
    s->tree_indent_guides = true;
    keycast_settings_default(&s->keystrokes);
    copy_str(s->review.base, sizeof s->review.base, S("head"));
    s->review.context = 3;
    s->review.word_diff = true;
    s->review.collapse_reviewed = true;
    s->review.file_list = true;
    s->review.comments = true;
    s->cursor_blink = true;
    s->cursor_width = 1.5f;
    s->ui_row_padding = 4;
    s->ui_radius = 4;
    s->line_numbers = true;
    s->highlight_current_line = true;
    s->show_tab_bar = true;
    s->breadcrumbs = true;
    s->sticky_scroll = true;
    s->show_status_bar = true;
    s->scrollbar_width = 0;
    copy_str(s->theme, sizeof s->theme, S("wye-dark"));
}

static bool parse_color(Str s, u32 *out);

// "keystrokes": true, or { "show": true, "mode": "all", "position": "top-right", ... }
static void read_keystrokes(const JsonValue *v, KeycastSettings *k) {
    if (v && v->type == JSON_BOOL) k->show = v->boolean;
    if (!v || v->type != JSON_OBJECT) return;
    k->show = json_bool(json_get(v, "show"), k->show);
    k->mouse = json_bool(json_get(v, "mouse_clicks"), k->mouse);
    Str mode = json_str(json_get(v, "mode"), S(""));
    static const char *const modes[] = {"commands", "modified", "all"};
    for (u8 i = 0; i < ARRAY_LEN(modes); i++)
        if (str_eq(mode, str_from_cstr(modes[i]))) k->mode = i;
    Str position = json_str(json_get(v, "position"), S(""));
    for (u8 i = 0; i < KEYCAST_POSITION_COUNT; i++)
        if (str_eq(position, str_from_cstr(k_keycast_positions[i]))) k->position = i;
    k->margin_x = (f32)CLAMP(json_num(json_get(v, "margin_x"), k->margin_x), 0, 2000);
    k->margin_y = (f32)CLAMP(json_num(json_get(v, "margin_y"), k->margin_y), 0, 2000);
    k->font_size = (f32)CLAMP(json_num(json_get(v, "font_size"), k->font_size), 8, 96);
    k->fade_delay = (f32)CLAMP(json_num(json_get(v, "fade_delay"), k->fade_delay), 0.1, 60);
    k->fade_duration = (f32)CLAMP(json_num(json_get(v, "fade_duration"), k->fade_duration), 0, 10);
    k->keystroke_delay =
        (f32)CLAMP(json_num(json_get(v, "keystroke_delay"), k->keystroke_delay), 0, 10);
    u32 color;
    if (parse_color(json_str(json_get(v, "background"), S("")), &color)) k->background = color;
    if (parse_color(json_str(json_get(v, "text"), S("")), &color)) k->text = color;
    const JsonValue *font = json_get(v, "font");
    if (font && font->type == JSON_STRING) copy_str(k->font, sizeof k->font, font->string);
}

// "review": { "base": "merge-base", "context": 3, ... }
static void read_review(const JsonValue *v, ReviewSettings *r) {
    if (!v || v->type != JSON_OBJECT) return;
    const JsonValue *base = json_get(v, "base");
    if (base && base->type == JSON_STRING && str_trim(base->string).len)
        copy_str(r->base, sizeof r->base, str_trim(base->string));
    const JsonValue *branch = json_get(v, "base_branch");
    if (branch && branch->type == JSON_STRING)
        copy_str(r->base_branch, sizeof r->base_branch, str_trim(branch->string));
    r->context = (u32)CLAMP(json_int(json_get(v, "context"), r->context), 0, 20);
    r->word_diff = json_bool(json_get(v, "word_diff"), r->word_diff);
    r->ignore_whitespace = json_bool(json_get(v, "ignore_whitespace"), r->ignore_whitespace);
    r->collapse_reviewed = json_bool(json_get(v, "collapse_reviewed"), r->collapse_reviewed);
    r->file_list = json_bool(json_get(v, "file_list"), r->file_list);
    r->comments = json_bool(json_get(v, "comments"), r->comments);
    r->guide = json_bool(json_get(v, "guide"), r->guide);
}

// "font_features": { "calt": false, "ss01": true, "cv05": 2 } or "calt=0,ss01";
// "ligatures": false turns the usual ligature features off.
static void read_features(const JsonValue *v, const JsonValue *ligatures, char *out, usize cap) {
    usize n = 0;
    if (v && v->type == JSON_STRING) {
        copy_str(out, cap, v->string);
        n = strlen(out);
    } else if (v && v->type == JSON_OBJECT) {
        out[0] = 0;
        for (u32 i = 0; i < v->member_count && n + 16 < cap; i++) {
            Str tag = v->members[i].key;
            const JsonValue *val = v->members[i].value;
            long value = val->type == JSON_BOOL ? val->boolean : (long)json_int(val, 1);
            if (!tag.len || tag.len > 4) continue;
            n += (usize)snprintf(out + n, cap - n, "%s%.*s=%ld", n ? "," : "", STR_ARG(tag), value);
        }
    }
    if (ligatures && ligatures->type == JSON_BOOL && !ligatures->boolean && n + 24 < cap)
        snprintf(out + n, cap - n, "%scalt=0,liga=0,dlig=0", n ? "," : "");
}

bool settings_load(Settings *s, Str json, Arena *arena, Str *error) {
    JsonValue *root = json_parse(arena, json, error);
    if (!root) return false;
    if (root->type != JSON_OBJECT) {
        if (error) *error = S("settings must be a JSON object");
        return false;
    }
    s->font_size = (f32)CLAMP(json_num(json_get(root, "font_size"), s->font_size), 6, 72);
    s->tab_width = (u32)CLAMP(json_int(json_get(root, "tab_width"), s->tab_width), 1, 16);
    s->indent_width = (u32)CLAMP(json_int(json_get(root, "indent_width"), s->indent_width), 1, 16);
    s->use_tabs = json_bool(json_get(root, "use_tabs"), s->use_tabs);
    s->soft_wrap = json_bool(json_get(root, "soft_wrap"), s->soft_wrap);
    s->show_sidebar = json_bool(json_get(root, "show_sidebar"), s->show_sidebar);
    s->sidebar_width =
        (f32)CLAMP(json_num(json_get(root, "sidebar_width"), s->sidebar_width), 120, 800);
    s->restore_session = json_bool(json_get(root, "restore_session"), s->restore_session);
    s->format_on_save = json_bool(json_get(root, "format_on_save"), s->format_on_save);
    s->remove_trailing_whitespace_on_save =
        json_bool(json_get(root, "remove_trailing_whitespace_on_save"),
                  s->remove_trailing_whitespace_on_save);
    s->ensure_final_newline_on_save =
        json_bool(json_get(root, "ensure_final_newline_on_save"), s->ensure_final_newline_on_save);
    s->inlay_hints = json_bool(json_get(root, "inlay_hints"), s->inlay_hints);
    s->semantic_highlighting =
        json_bool(json_get(root, "semantic_highlighting"), s->semantic_highlighting);
    s->download_language_servers =
        json_bool(json_get(root, "download_language_servers"), s->download_language_servers);
    s->file_icons = json_bool(json_get(root, "file_icons"), s->file_icons);
    s->file_icon_colors = json_bool(json_get(root, "file_icon_colors"), s->file_icon_colors);
    s->inline_blame = json_bool(json_get(root, "inline_blame"), s->inline_blame);
    s->tab_icons = json_bool(json_get(root, "tab_icons"), s->tab_icons);
    s->tree_indent_guides = json_bool(json_get(root, "tree_indent_guides"), s->tree_indent_guides);
    read_keystrokes(json_get(root, "keystrokes"), &s->keystrokes);
    read_review(json_get(root, "review"), &s->review);
    JsonValue *font = json_get(root, "font");
    if (font && font->type == JSON_STRING) copy_str(s->font, sizeof s->font, font->string);
    JsonValue *fallbacks = json_get(root, "font_fallbacks");
    if (fallbacks && fallbacks->type == JSON_ARRAY) {
        memset(s->font_fallbacks, 0, sizeof s->font_fallbacks);
        for (u32 i = 0, n = 0; i < fallbacks->item_count && n < ARRAY_LEN(s->font_fallbacks); i++)
            if (fallbacks->items[i]->type == JSON_STRING && fallbacks->items[i]->string.len)
                copy_str(s->font_fallbacks[n++], sizeof s->font_fallbacks[0],
                         fallbacks->items[i]->string);
    }
    read_features(json_get(root, "font_features"), json_get(root, "ligatures"), s->font_features,
                  sizeof s->font_features);
    read_features(json_get(root, "ui_font_features"), NULL, s->ui_font_features,
                  sizeof s->ui_font_features);
    JsonValue *line_height = json_get(root, "line_height");
    if (line_height && line_height->type == JSON_STRING &&
        str_eq(line_height->string, S("comfortable")))
        s->line_height = 0;
    else if (line_height && line_height->type == JSON_STRING &&
             str_eq(line_height->string, S("compact")))
        s->line_height = 1.25f;
    else if (line_height && line_height->type == JSON_NUMBER)
        s->line_height = (f32)CLAMP(line_height->number, 1.0, 3.0);
    JsonValue *ui_font = json_get(root, "ui_font");
    if (ui_font && ui_font->type == JSON_STRING)
        copy_str(s->ui_font, sizeof s->ui_font, ui_font->string);
    JsonValue *ui_size = json_get(root, "ui_font_size");
    if (ui_size && ui_size->type == JSON_NUMBER)
        s->ui_font_size = (f32)CLAMP(ui_size->number, 6, 48);
    // "cursor": "block", or { "shape": "block", "blink": false, "width": 2 }
    JsonValue *cursor = json_get(root, "cursor");
    JsonValue *shape = cursor && cursor->type == JSON_OBJECT ? json_get(cursor, "shape") : cursor;
    static const char *const shapes[] = {"bar", "block", "underline", "hollow"};
    for (u8 i = 0; shape && shape->type == JSON_STRING && i < ARRAY_LEN(shapes); i++)
        if (str_eq(shape->string, str_from_cstr(shapes[i]))) s->cursor_shape = i;
    if (cursor && cursor->type == JSON_OBJECT) {
        s->cursor_blink = json_bool(json_get(cursor, "blink"), s->cursor_blink);
        s->cursor_width = (f32)CLAMP(json_num(json_get(cursor, "width"), s->cursor_width), 1, 8);
    }
    s->cursor_blink = json_bool(json_get(root, "cursor_blink"), s->cursor_blink);
    JsonValue *side = json_get(root, "sidebar_position");
    if (side && side->type == JSON_STRING) s->sidebar_right = str_eq(side->string, S("right"));
    read_panel_positions(json_get(root, "panel_positions"), s->panel_dock);
    s->line_numbers = json_bool(json_get(root, "line_numbers"), s->line_numbers);
    s->highlight_current_line =
        json_bool(json_get(root, "highlight_current_line"), s->highlight_current_line);
    // "show_whitespace": "none", "selection", "boundary", "trailing" or "all"; true is "all".
    JsonValue *ws = json_get(root, "show_whitespace");
    static const char *const ws_modes[] = {"none", "selection", "boundary", "trailing", "all"};
    if (ws && ws->type == JSON_BOOL)
        s->show_whitespace = ws->boolean ? WHITESPACE_ALL : WHITESPACE_NONE;
    for (u8 i = 0; ws && ws->type == JSON_STRING && i < ARRAY_LEN(ws_modes); i++)
        if (str_eq(ws->string, str_from_cstr(ws_modes[i]))) s->show_whitespace = i;
    s->show_tab_bar = json_bool(json_get(root, "show_tab_bar"), s->show_tab_bar);
    s->breadcrumbs = json_bool(json_get(root, "breadcrumbs"), s->breadcrumbs);
    s->sticky_scroll = json_bool(json_get(root, "sticky_scroll"), s->sticky_scroll);
    s->show_status_bar = json_bool(json_get(root, "show_status_bar"), s->show_status_bar);
    // "ui": { "row_padding": 6, "radius": 0, "scrollbar_width": 10 }
    JsonValue *ui = json_get(root, "ui");
    if (ui && ui->type == JSON_OBJECT) {
        s->ui_row_padding =
            (f32)CLAMP(json_num(json_get(ui, "row_padding"), s->ui_row_padding), 0, 24);
        s->ui_radius = (f32)CLAMP(json_num(json_get(ui, "radius"), s->ui_radius), 0, 16);
        s->scrollbar_width =
            (f32)CLAMP(json_num(json_get(ui, "scrollbar_width"), s->scrollbar_width), 0, 24);
    }
    // "scroll": { "invert_vertical": true, "invert_horizontal": true }, or "invert": true for both.
    JsonValue *scroll = json_get(root, "scroll");
    if (scroll && scroll->type == JSON_OBJECT) {
        JsonValue *invert = json_get(scroll, "invert");
        if (invert && invert->type == JSON_BOOL)
            s->scroll_invert_vertical = s->scroll_invert_horizontal = invert->boolean;
        s->scroll_invert_vertical =
            json_bool(json_get(scroll, "invert_vertical"), s->scroll_invert_vertical);
        s->scroll_invert_horizontal =
            json_bool(json_get(scroll, "invert_horizontal"), s->scroll_invert_horizontal);
    }
    JsonValue *theme = json_get(root, "theme");
    if (theme && theme->type == JSON_STRING && theme->string.len)
        copy_str(s->theme, sizeof s->theme, theme->string);
    return true;
}

bool keymap_load(Keymap *km, Str json, Arena *arena, Str *error) {
    JsonValue *root = json_parse(arena, json, error);
    if (!root) return false;
    if (root->type != JSON_ARRAY) {
        if (error) *error = S("the keymap must be a JSON array of { context, bindings }");
        return false;
    }
    for (u32 i = 0; i < root->item_count; i++) {
        JsonValue *group = root->items[i];
        JsonValue *bindings = json_get(group, "bindings");
        if (!bindings || bindings->type != JSON_OBJECT) continue;
        Str context = json_str(json_get(group, "context"), S(""));
        for (u32 k = 0; k < bindings->member_count; k++) {
            KeyBinding b = {0};
            copy_str(b.keys, sizeof b.keys, bindings->members[k].key);
            copy_str(b.context, sizeof b.context, context);
            // null unbinds: the entry stays, with an empty action.
            copy_str(b.action, sizeof b.action, json_str(bindings->members[k].value, S("")));
            array_push(km, b);
        }
    }
    return true;
}

static const char *const k_color_names[THEME_COLOR_COUNT] = {
#define X(name) #name,
    THEME_COLORS(X)
#undef X
};

const char *theme_color_name(u32 index) {
    return index < THEME_COLOR_COUNT ? k_color_names[index] : "";
}

// Zed's One Dark, mapped onto Wye's colors.
static const u32 k_dark[THEME_COLOR_COUNT] = {
    [THEME_background] = 0x282c33ff,
    [THEME_text] = 0xacb2beff,
    [THEME_dim] = 0x878a98ff,
    [THEME_gutter_line] = 0x363c46ff,
    [THEME_scrollbar] = 0xc8ccd44c,
    [THEME_panel] = 0x2f343eff,
    [THEME_panel_border] = 0x464b57ff,
    [THEME_good] = 0xa1c181ff,
    [THEME_warn] = 0xdec184ff,
    [THEME_bad] = 0xd07277ff,
    [THEME_selection] = 0x74ade83d,
    [THEME_cursor] = 0x74ade8ff,
    [THEME_line_highlight] = 0x2f343ebf,
    [THEME_find_match] = 0x74ade866,
    [THEME_find_current] = 0xe8af7466,
    [THEME_bracket] = 0x555a6366,
    [THEME_inlay] = 0x788ca6ff,
    [THEME_sidebar] = 0x2f343eff,
    [THEME_tab_active] = 0x282c33ff,
    [THEME_tab_inactive] = 0x2f343eff,
    [THEME_accent] = 0x74ade8ff,
    [THEME_remote0] = 0xbe5046ff,
    [THEME_remote1] = 0xa1c181ff,
    [THEME_remote2] = 0xbf956aff,
    [THEME_remote3] = 0xb477cfff,
    [THEME_remote4] = 0x6eb4bfff,
    [THEME_remote5] = 0xdec184ff,
    [THEME_prediction_added] = 0xa1c18140,
    [THEME_prediction_removed] = 0xd0727740,
    [THEME_diff_word_added] = 0x2ea04859,
    [THEME_diff_word_removed] = 0x78081bcc,
    [THEME_syn_keyword] = 0xb477cfff,
    [THEME_syn_string] = 0xa1c181ff,
    [THEME_syn_comment] = 0x5d636fff,
    [THEME_syn_number] = 0xbf956aff,
    [THEME_syn_function] = 0x73ade9ff,
    [THEME_syn_type] = 0x6eb4bfff,
    [THEME_syn_constant] = 0xdfc184ff,
    [THEME_syn_property] = 0xd07277ff,
    [THEME_syn_operator] = 0x6eb4bfff,
    [THEME_syn_punctuation] = 0xacb2beff,
    [THEME_syn_escape] = 0x878e98ff,
    [THEME_syn_label] = 0x74ade8ff,
    [THEME_syn_tag] = 0x74ade8ff,
    [THEME_syn_attribute] = 0x74ade8ff,
    [THEME_syn_title] = 0xd07277ff,
    [THEME_syn_emphasis] = 0x74ade8ff,
    [THEME_syn_strong] = 0xbf956aff,
    [THEME_syn_link] = 0x73ade9ff,
    [THEME_syn_literal] = 0xa1c181ff,
};

static const u32 k_light[THEME_COLOR_COUNT] = {
    [THEME_background] = 0xfafafaff,
    [THEME_text] = 0x24292eff,
    [THEME_dim] = 0x8a929bff,
    [THEME_gutter_line] = 0x00000014,
    [THEME_scrollbar] = 0x00000038,
    [THEME_panel] = 0xeceef1f8,
    [THEME_panel_border] = 0x00000026,
    [THEME_good] = 0x2a9d4aff,
    [THEME_warn] = 0xb7791fff,
    [THEME_bad] = 0xd03a3aff,
    [THEME_selection] = 0x3b82f640,
    [THEME_cursor] = 0x1d6fe0ff,
    [THEME_line_highlight] = 0x0000000a,
    [THEME_find_match] = 0xf5c84266,
    [THEME_find_current] = 0xf59e0bb3,
    [THEME_bracket] = 0x00000024,
    [THEME_inlay] = 0x8a929bff,
    [THEME_sidebar] = 0xf0f1f3ff,
    [THEME_tab_active] = 0xfafafaff,
    [THEME_tab_inactive] = 0xe6e8ebff,
    [THEME_accent] = 0x1d6fe0ff,
    [THEME_remote0] = 0xd6336cff,
    [THEME_remote1] = 0x2f9e44ff,
    [THEME_remote2] = 0xe67700ff,
    [THEME_remote3] = 0x7048e8ff,
    [THEME_remote4] = 0x1098adff,
    [THEME_remote5] = 0x937a00ff,
    [THEME_prediction_added] = 0x2a9d4a38,
    [THEME_prediction_removed] = 0xd03a3a38,
    [THEME_diff_word_added] = 0x2a9d4a4d,
    [THEME_diff_word_removed] = 0xd03a3a4d,
    [THEME_syn_keyword] = 0xa626a4ff,
    [THEME_syn_string] = 0x50a14fff,
    [THEME_syn_comment] = 0x9ca0a8ff,
    [THEME_syn_number] = 0x986801ff,
    [THEME_syn_function] = 0x4078f2ff,
    [THEME_syn_type] = 0xc18401ff,
    [THEME_syn_constant] = 0x986801ff,
    [THEME_syn_property] = 0xe45649ff,
    [THEME_syn_operator] = 0x0184bcff,
    [THEME_syn_punctuation] = 0x50545cff,
    [THEME_syn_escape] = 0x0184bcff,
    [THEME_syn_label] = 0xe45649ff,
    [THEME_syn_tag] = 0xe45649ff,
    [THEME_syn_attribute] = 0x986801ff,
    [THEME_syn_title] = 0x4078f2ff,
    [THEME_syn_emphasis] = 0xa626a4ff,
    [THEME_syn_strong] = 0xc18401ff,
    [THEME_syn_link] = 0x0184bcff,
    [THEME_syn_literal] = 0x50a14fff,
};

bool theme_builtin(ThemeSpec *t, Str name) {
    const u32 *src = NULL;
    if (str_eq(name, S("wye-dark")))
        src = k_dark;
    else if (str_eq(name, S("wye-light")))
        src = k_light;
    if (!src) return false;
    memset(t, 0, sizeof *t);
    copy_str(t->name, sizeof t->name, name);
    memcpy(t->colors, src, sizeof t->colors);
    return true;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_color(Str s, u32 *out) {
    if (s.len < 2 || s.ptr[0] != '#') return false;
    s = str_sub(s, 1, s.len);
    if (s.len != 3 && s.len != 6 && s.len != 8) return false;
    u32 digits[8];
    for (usize i = 0; i < s.len; i++) {
        int d = hex_digit(s.ptr[i]);
        if (d < 0) return false;
        digits[i] = (u32)d;
    }
    u32 v = 0;
    if (s.len == 3) {
        for (int i = 0; i < 3; i++) v = (v << 8) | (digits[i] * 17);
        v = (v << 8) | 0xff;
    } else {
        for (usize i = 0; i < s.len; i++) v = (v << 4) | digits[i];
        if (s.len == 6) v = (v << 8) | 0xff;
    }
    *out = v;
    return true;
}

static bool parse_style(Str s, u8 *out) {
    u8 v = THEME_STYLE_SET;
    bool ok = true;
    for (usize i = 0; i < s.len;) {
        while (i < s.len && s.ptr[i] == ' ') i++;
        usize j = i;
        while (j < s.len && s.ptr[j] != ' ') j++;
        Str word = str_sub(s, i, j);
        if (str_eq(word, S("bold")))
            v |= THEME_STYLE_BOLD;
        else if (str_eq(word, S("italic")))
            v |= THEME_STYLE_ITALIC;
        else if (word.len && !str_eq(word, S("normal")))
            ok = false;
        i = j;
    }
    if (ok) *out = v;
    return ok;
}

// Applies "styles", "icons" and "colors" of root on top of *next, and, when flat is set,
// color names written directly in root as well ("dim": "#808080").
static bool theme_apply_json(ThemeSpec *next, const JsonValue *root, bool flat, Arena *arena,
                             Str *error) {
    JsonValue *colors = json_get(root, "colors");
    JsonValue *styles = json_get(root, "styles"), *icons = json_get(root, "icons");
    for (u32 i = 0; styles && styles->type == JSON_OBJECT && i < styles->member_count; i++) {
        Str key = styles->members[i].key;
        u8 style;
        if (!parse_style(json_str(styles->members[i].value, S("?")), &style)) {
            if (error)
                *error = str_fmt(arena,
                                 "style \"%.*s\" must be \"normal\", \"bold\", "
                                 "\"italic\" or \"bold italic\"",
                                 STR_ARG(key));
            return false;
        }
        for (u32 c = 0; c < THEME_COLOR_COUNT; c++)
            if (str_eq(key, str_from_cstr(k_color_names[c]))) next->styles[c] = style;
    }
    for (u32 i = 0; icons && icons->type == JSON_OBJECT && i < icons->member_count; i++) {
        Str key = icons->members[i].key;
        u32 value;
        if (!parse_color(json_str(icons->members[i].value, S("")), &value)) {
            if (error)
                *error = str_fmt(arena, "icon color \"%.*s\" must be \"#rrggbb\"", STR_ARG(key));
            return false;
        }
        u32 k = 0;
        while (k < next->icon_count && !str_eq(key, str_from_cstr(next->icons[k].name))) k++;
        if (k == THEME_MAX_ICONS || !key.len || key.len >= sizeof next->icons[0].name) continue;
        copy_str(next->icons[k].name, sizeof next->icons[0].name, key);
        next->icons[k].color = value;
        if (k == next->icon_count) next->icon_count++;
    }
    for (int pass = 0; pass < 2; pass++) {
        const JsonValue *from = pass == 0 ? colors : flat ? root : NULL;
        for (u32 i = 0; from && from->type == JSON_OBJECT && i < from->member_count; i++) {
            Str key = from->members[i].key;
            u32 c = 0;
            while (c < THEME_COLOR_COUNT && !str_eq(key, str_from_cstr(k_color_names[c]))) c++;
            // In a flat object only the color names count; the rest is other keys.
            if (pass == 1 && c == THEME_COLOR_COUNT) continue;
            u32 value;
            if (!parse_color(json_str(from->members[i].value, S("")), &value)) {
                if (error)
                    *error = str_fmt(arena,
                                     "color \"%.*s\" must be \"#rgb\", \"#rrggbb\" or "
                                     "\"#rrggbbaa\"",
                                     STR_ARG(key));
                return false;
            }
            if (c < THEME_COLOR_COUNT) next->colors[c] = value;
        }
    }
    return true;
}

bool theme_load(ThemeSpec *t, Str json, Arena *arena, Str *error) {
    JsonValue *root = json_parse(arena, json, error);
    if (!root) return false;
    JsonValue *colors = json_get(root, "colors");
    JsonValue *styles = json_get(root, "styles"), *icons = json_get(root, "icons");
    bool any = (colors && colors->type == JSON_OBJECT) || (styles && styles->type == JSON_OBJECT) ||
               (icons && icons->type == JSON_OBJECT);
    if (root->type != JSON_OBJECT || !any) {
        if (error) *error = S("a theme must be an object with \"colors\", \"styles\" or \"icons\"");
        return false;
    }
    ThemeSpec next = *t;
    if (!theme_apply_json(&next, root, false, arena, error)) return false;
    JsonValue *name = json_get(root, "name");
    if (name && name->type == JSON_STRING) copy_str(next.name, sizeof next.name, name->string);
    *t = next;
    return true;
}

bool theme_apply_overrides(ThemeSpec *t, const JsonValue *over, Str theme, Arena *arena,
                           Str *error) {
    if (!over) return true;
    if (over->type != JSON_OBJECT) {
        if (error) *error = S("must be an object");
        return false;
    }
    ThemeSpec next = *t;
    if (!theme_apply_json(&next, over, true, arena, error)) return false;
    for (u32 i = 0; i < over->member_count; i++) {
        Str key = over->members[i].key;
        const JsonValue *part = over->members[i].value;
        if (part->type != JSON_OBJECT || str_eq(key, S("colors")) || str_eq(key, S("styles")) ||
            str_eq(key, S("icons")))
            continue;
        // Another theme's part is checked too, so a mistake shows before switching to it.
        ThemeSpec scratch = next;
        bool mine = str_eq(key, theme);
        if (!theme_apply_json(mine ? &next : &scratch, part, true, arena, error)) {
            if (error) *error = str_fmt(arena, "%.*s: %.*s", STR_ARG(key), STR_ARG(*error));
            return false;
        }
    }
    *t = next;
    return true;
}

Str config_dir(Arena *arena) {
    const char *dir = getenv("WYE_CONFIG_DIR");
    if (dir && *dir) return str_dup(arena, str_from_cstr(dir));
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) return str_fmt(arena, "%s/wye", xdg);
    const char *home = getenv("HOME");
    return str_fmt(arena, "%s/.config/wye", home && *home ? home : ".");
}

Str config_session_path(Arena *arena, Str project_root) {
    Str dir = config_dir(arena);
    return str_fmt(arena, "%.*s/sessions/%016llx.json", STR_ARG(dir),
                   (unsigned long long)str_hash(project_root));
}

Str config_data_dir(Arena *arena) {
    const char *own = getenv("WYE_DATA_DIR"), *config = getenv("WYE_CONFIG_DIR");
    const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    if (own && *own) return str_dup(arena, str_from_cstr(own));
    if (config && *config) return str_fmt(arena, "%s/data", config);
    if (xdg && *xdg) return str_fmt(arena, "%s/wye", xdg);
    return str_fmt(arena, "%s/.local/share/wye", home && *home ? home : "/tmp");
}

// trusted.json: a list of folders.
static char *trust_file(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%.*s/trusted.json", STR_ARG(config_dir(arena))));
}

bool config_is_trusted(Str folder) {
    ArenaMark scratch = scratch_begin(NULL);
    Str json;
    bool found = false;
    const JsonValue *list = os_read_file(scratch.arena, trust_file(scratch.arena), &json)
                                ? json_parse(scratch.arena, json, NULL)
                                : NULL;
    for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count; i++) {
        Str t = json_str(list->items[i], S(""));
        found |= t.len > 1 && str_starts_with(folder, t) &&
                 (folder.len == t.len || folder.ptr[t.len] == '/');
    }
    scratch_end(scratch);
    return found;
}

void config_trust(Str folder) {
    if (config_is_trusted(folder)) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *path = trust_file(scratch.arena);
    Str json;
    const JsonValue *list =
        os_read_file(scratch.arena, path, &json) ? json_parse(scratch.arena, json, NULL) : NULL;
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_array(&w);
    for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count; i++)
        json_write_value(&w, list->items[i]);
    json_write_str(&w, folder);
    json_end_array(&w);
    mkdir(str_cstr(scratch.arena, config_dir(scratch.arena)), 0755);
    os_write_file(path, (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
}
