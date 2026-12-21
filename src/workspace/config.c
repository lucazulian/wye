#include "workspace/config.h"

#include "base/json.h"
#include "platform/os.h"
#include "platform/serial.h"
#include "workspace/icon_theme.h"
#include "workspace/settings_schema.h"
#include "workspace/project.h"
#include "workspace/theme_palettes.h"

#include <dirent.h>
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
// "left", "right", "top" or "bottom" ("up" and "down" work too), or "default": where
// "sidebar_position" puts a side panel, below the editors for the terminal.
static void read_panel_positions(const JsonValue *v, u8 *dock) {
    if (!v || v->type != JSON_OBJECT) return;
    static const struct {
        const char *name;
        u8 dock;
    } sides[] = {
        {"left", DOCK_LEFT},     {"right", DOCK_RIGHT}, {"top", DOCK_TOP},         {"up", DOCK_TOP},
        {"bottom", DOCK_BOTTOM}, {"down", DOCK_BOTTOM}, {"default", DOCK_DEFAULT},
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
    // Asked only when the person asks, or when a branch reviewed may have a pull request.
    s->git.hosting = GIT_HOSTING_GITHUB;
    s->font_size = 13;
    s->tab_width = 4;
    s->indent_width = 4;
    s->fallback_encoding = ENCODING_FALLBACK_DEFAULT;
    s->show_sidebar = true;
    s->sidebar_width = 240;
    s->restore_session = true;
    s->hot_exit = true;
    s->windows = (WindowsSettings){.open_in = WINDOWS_OPEN_EXISTING,
                                   .restore = WINDOWS_RESTORE_ALL,
                                   .quit_when_last_window_closes = WINDOWS_QUIT_AUTO,
                                   .single_instance = true};
    s->local_history.enabled = true;
    s->local_history.max_age_days = 30;
    s->local_history.max_size_mb = 512;
    s->local_history.keep_undo = true;
    s->local_history.undo_max_kb = 8192;
    // Reading and building the buffer takes about 8 ms a MB: under 2 MB it fits in a frame.
    s->large_files.background_kb = 2048;
    s->large_files.plain_kb = 16384; // the limit language servers always had
    s->large_files.read_only_kb = 1048576;
    s->control_socket = true;
    s->semantic_highlighting = true;
    s->document_highlights = true;
    s->code_lens = true;
    s->format_on_type = true;
    s->spell.enabled = true;
    s->spell.english_endings = true;
    s->download_language_servers = true;
    s->file_icons = true;
    s->file_icon_colors = true;
    copy_str(s->icon_theme, sizeof s->icon_theme, S(ICON_THEME_BUILTIN));
    s->inline_blame = true;
    s->tree_indent_guides = true;
    s->tree_auto_fold = true;
    keycast_settings_default(&s->keystrokes);
    for (u32 i = 0; i < ANNOUNCE_COUNT; i++) s->accessibility.announce[i] = true;
    s->accessibility.sound_volume = 50;
    for (u32 i = 0; i < LINE_SOUND_COUNT; i++) s->accessibility.sound[i] = true;
    // Field by field: a compound literal may bring its padding from the stack, over the zeros
    // above, and settings are compared whole.
    s->modal.highlight_yank_ms = 200;
    s->modal.cursor[MODAL_CURSOR_NORMAL] = CURSOR_BLOCK;
    s->modal.cursor[MODAL_CURSOR_INSERT] = CURSOR_BAR;
    s->modal.cursor[MODAL_CURSOR_VISUAL] = CURSOR_BLOCK;
    s->modal.cursor[MODAL_CURSOR_REPLACE] = CURSOR_UNDERLINE;
    s->modal.cursor[MODAL_CURSOR_OPERATOR] = CURSOR_UNDERLINE;
    s->modal.ctrl_keys = true;
    s->zen.hide_tab_bar = true;
    s->zen.hide_status_bar = true;
    s->zen.hide_line_numbers = true;
    s->zen.center_layout = true;
    s->zen.max_width = 100;
    s->record.fps = 30;
    s->record.audio = true;
    s->record.cursor = true;
    s->record.button = true;
    copy_str(s->review.base, sizeof s->review.base, S("head"));
    s->review.context = 3;
    s->review.word_diff = true;
    s->review.collapse_reviewed = true;
    s->review.file_list = true;
    s->review.comments = true;
    s->compare.layout = COMPARE_UNIFIED; // mutate: ignore, 0 as the memset left it
    s->compare.context = 3;
    s->compare.word_diff = true;
    s->telemetry.hang_ms = 2000;
    s->telemetry.status_bar = true;
    s->http_client.timeout_ms = 30000;
    s->http_client.max_response_mb = 16;
    copy_str(s->remote.ssh, sizeof s->remote.ssh, S("ssh"));
    copy_str(s->remote.docker, sizeof s->remote.docker, S("docker"));
    copy_str(s->remote.host_command, sizeof s->remote.host_command, S("wye-host"));
    s->remote.servers = true;
    s->python.activate_in_terminal = true;
    s->python.inspect_unused_import = s->python.inspect_unused_variable = true;
    s->python.inspect_unreachable_code = s->python.inspect_redeclared = true;
    s->python.inspect_mutable_default = s->python.inspect_none_comparison = true;
    s->python.inspect_shadowed_builtin = s->python.inspect_undefined_name = true;
    s->containers.stats = true;
    s->containers.stats_interval_ms = 2000;
    s->containers.show_stopped = true;
    static const char *const masks[] = {"PASSWORD", "PASSWD", "SECRET",     "TOKEN",
                                        "KEY",      "AUTH",   "CREDENTIAL", "PRIVATE"};
    for (u32 i = 0; i < ARRAY_LEN(masks); i++)
        copy_str(s->containers.mask_env[s->containers.mask_count++], 64, str_from_cstr(masks[i]));
    s->cursor_blink = true;
    s->cursor_width = 1.5f;
    s->ui_row_padding = 4;
    s->ui_radius = 4;
    s->border_width = 1;
    s->inactive_pane_opacity = 1;
    s->show_wrap_guides = true;
    s->line_numbers = true;
    s->min_line_number_digits = 3;
    s->gutter_folds = true;
    s->gutter_runnables = true;
    s->git_gutter = true;
    s->gutter_coverage = true;
    s->coverage = (CoverageSettings){.show = true,
                                     .status_bar = true,
                                     .branches = true,
                                     .warn = 80,
                                     .bad = 50,
                                     .stale = COVERAGE_STALE_DIM};
    s->scrollbar_git_diff = true;
    s->scrollbar_diagnostics = SCROLLBAR_DIAG_ALL;
    s->scrollbar_search_results = true;
    s->indent_guides = true;
    s->color_swatches = true;
    s->preview_tabs = true;
    s->markdown_mermaid = true;
    s->spreadsheet_max_rows = 100000;
    s->hex_bytes_per_row = 16;
    s->autosave_delay_ms = 1000;
    s->extension_save_timeout_ms = 1500;
    s->editorconfig = true;
    s->auto_close_brackets = true;
    s->paragraph_width = 80;
    s->auto_close_tags = true;
    s->linked_edits = true;
    s->emmet_tab = true;
    s->snippets_tab = true;
    s->problems_include_warnings = true;
    s->window_opacity = 1;
    s->vertical_scroll_margin = 3;
    s->horizontal_scroll_margin = 4;
    s->terminal_scrollback = 10000;
    s->serial_baud = 115200;
    s->current_line_highlight = LINE_HIGHLIGHT_ALL;
    s->show_tab_bar = true;
    s->tab_close_button = TAB_CLOSE_HOVER;
    s->tab_icons = true;
    s->breadcrumbs = true;
    s->sticky_scroll = true;
    s->show_status_bar = true;
    s->status_meters = true;
    s->tab_nav_buttons = true;
    s->tab_bar_buttons = true;
    s->tree_diagnostics = TREE_DIAG_ALL;
    s->scrollbar_width = 0;
    copy_str(s->theme, sizeof s->theme, S("wye-dark"));
    copy_str(s->theme_light, sizeof s->theme_light, S("wye-light"));
    copy_str(s->theme_dark, sizeof s->theme_dark, S("wye-dark"));
    copy_str(s->file_scan_exclusions, sizeof s->file_scan_exclusions,
             S(PROJECT_DEFAULT_EXCLUSIONS));
}

// "file_scan_exclusions": ["**/.git", "node_modules/"], replacing the whole list, and
// "file_scan_inclusions" the same way. A pattern
// that does not fit is dropped rather than cut, since a shorter one would match other paths.
static void read_exclusions(const JsonValue *v, char *out, usize cap) {
    if (!v || v->type != JSON_ARRAY) return;
    usize n = 0;
    for (u32 i = 0; i < v->item_count; i++) {
        const JsonValue *item = v->items[i];
        if (item->type != JSON_STRING || !item->string.len) continue;
        Str p = item->string;
        if (str_find_char(p, '\n') != STR_NPOS || str_find_char(p, '\r') != STR_NPOS) continue;
        if (n + p.len + 2 > cap) continue;
        memcpy(out + n, p.ptr, p.len);
        n += p.len;
        out[n++] = '\n';
    }
    out[n] = 0;
}

static bool parse_color(Str s, u32 *out);

static void read_spell(const JsonValue *v, SpellSettings *sp) {
    if (v && v->type == JSON_BOOL) sp->enabled = v->boolean;
    if (!v || v->type != JSON_OBJECT) return;
    sp->enabled = json_bool(json_get(v, "enabled"), sp->enabled);
    sp->names = json_bool(json_get(v, "names"), sp->names);
    sp->english_endings = json_bool(json_get(v, "english_endings"), sp->english_endings);
    const JsonValue *list = json_get(v, "dictionaries");
    if (!list || list->type != JSON_ARRAY) return;
    sp->dictionary_count = 0;
    for (u32 i = 0; i < list->item_count && sp->dictionary_count < SPELL_DICTIONARIES_MAX; i++) {
        Str path = json_str(list->items[i], S(""));
        if (!path.len || path.len >= sizeof sp->dictionaries[0]) continue;
        copy_str(sp->dictionaries[sp->dictionary_count++], sizeof sp->dictionaries[0], path);
    }
}

u8 large_file_flags(const LargeFileSettings *l, u64 bytes) {
    u8 flags = 0;
    if (bytes >= (u64)l->plain_kb * 1024) flags |= LARGE_FILE_PLAIN;
    if (bytes >= (u64)l->read_only_kb * 1024) flags |= LARGE_FILE_READ_ONLY;
    return flags;
}

bool large_file_background(const LargeFileSettings *l, u64 bytes) {
    return bytes >= (u64)l->background_kb * 1024;
}

static void read_large_files(const JsonValue *v, LargeFileSettings *l) {
    if (!v || v->type != JSON_OBJECT) return;
    l->background_kb =
        (u32)setting_read(SETTING_large_background, json_get(v, "background_kb"), l->background_kb);
    l->plain_kb = (u32)setting_read(SETTING_large_plain, json_get(v, "plain_kb"), l->plain_kb);
    l->read_only_kb =
        (u32)setting_read(SETTING_large_read_only, json_get(v, "read_only_kb"), l->read_only_kb);
}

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
    k->margin_x = (f32)setting_read(SETTING_keys_margin_x, json_get(v, "margin_x"), k->margin_x);
    k->margin_y = (f32)setting_read(SETTING_keys_margin_y, json_get(v, "margin_y"), k->margin_y);
    k->font_size =
        (f32)setting_read(SETTING_keys_font_size, json_get(v, "font_size"), k->font_size);
    k->fade_delay =
        (f32)setting_read(SETTING_keys_fade_delay, json_get(v, "fade_delay"), k->fade_delay);
    k->fade_duration = (f32)setting_read(SETTING_keys_fade_duration, json_get(v, "fade_duration"),
                                         k->fade_duration);
    k->keystroke_delay =
        (f32)setting_read(SETTING_keys_delay, json_get(v, "keystroke_delay"), k->keystroke_delay);
    u32 color;
    if (parse_color(json_str(json_get(v, "background"), S("")), &color)) k->background = color;
    if (parse_color(json_str(json_get(v, "text"), S("")), &color)) k->text = color;
    const JsonValue *font = json_get(v, "font");
    if (font && font->type == JSON_STRING) copy_str(k->font, sizeof k->font, font->string);
}

static u8 pick(const JsonValue *v, const char *const *names, u8 count, u8 fallback);

static const char *const k_cursor_shapes[] = {"bar", "block", "underline", "hollow"};
static const char *const k_modal_cursor_modes[] = {"normal", "insert", "visual", "replace",
                                                   "operator"};
static const char *const k_modal_clipboard[] = {"always", "never", "on_yank"};

// "modal": { "default_mode": "normal", "system_clipboard": "always", "cursor": { ... }, ... }
static void read_modal(const JsonValue *v, ModalSettings *m) {
    if (!v || v->type != JSON_OBJECT) return;
    static const char *const modes[] = {"normal", "insert"};
    m->start_in_insert = pick(json_get(v, "default_mode"), modes, 2, m->start_in_insert) == 1;
    m->system_clipboard =
        pick(json_get(v, "system_clipboard"), k_modal_clipboard, 3, m->system_clipboard);
    m->smartcase_find = json_bool(json_get(v, "smartcase_find"), m->smartcase_find);
    static const char *const searches[] = {"regex", "literal"};
    m->literal_search = pick(json_get(v, "search"), searches, 2, m->literal_search) == 1;
    m->substitute_global = json_bool(json_get(v, "substitute_global"), m->substitute_global);
    m->relative_numbers_in_normal =
        json_bool(json_get(v, "relative_numbers_in_normal"), m->relative_numbers_in_normal);
    m->highlight_yank_ms = (u32)setting_read(
        SETTING_modal_highlight_yank_ms, json_get(v, "highlight_yank_ms"), m->highlight_yank_ms);
    const JsonValue *cursor = json_get(v, "cursor");
    for (u32 i = 0; cursor && cursor->type == JSON_OBJECT && i < MODAL_CURSOR_MODES; i++)
        m->cursor[i] =
            pick(json_get(cursor, k_modal_cursor_modes[i]), k_cursor_shapes, 4, m->cursor[i]);
    m->ctrl_keys = json_bool(json_get(v, "ctrl_keys"), m->ctrl_keys);
}

// "zen_mode": { "hide_tab_bar": true, "center_layout": true, "max_width": 100, ... }
static void read_zen(const JsonValue *v, ZenSettings *z) {
    if (!v || v->type != JSON_OBJECT) return;
    z->hide_tab_bar = json_bool(json_get(v, "hide_tab_bar"), z->hide_tab_bar);
    z->hide_status_bar = json_bool(json_get(v, "hide_status_bar"), z->hide_status_bar);
    z->hide_line_numbers = json_bool(json_get(v, "hide_line_numbers"), z->hide_line_numbers);
    z->center_layout = json_bool(json_get(v, "center_layout"), z->center_layout);
    z->max_width = (u32)setting_read(SETTING_zen_max_width, json_get(v, "max_width"), z->max_width);
    z->full_screen = json_bool(json_get(v, "full_screen"), z->full_screen);
}

const char *const k_announce_names[ANNOUNCE_COUNT] = {
#define X(name, key) key,
    ANNOUNCE_CATEGORIES(X)
#undef X
};

const char *const k_line_sound_names[LINE_SOUND_COUNT] = {
#define X(name, key) key,
    LINE_SOUNDS(X)
#undef X
};

// The values of "screen_reader" and of "sounds.play", in the order of their enums.
static const char *const k_auto_on_off[] = {"auto", "on", "off"};

// "accessibility": { "screen_reader": "auto", "tab_moves_focus": false, "announce": { ... },
//                    "sounds": { "play": "auto", "volume": 50, "error": true, ... } }
static void read_accessibility(const JsonValue *v, AccessibilitySettings *a) {
    if (!v || v->type != JSON_OBJECT) return;
    a->screen_reader = pick(json_get(v, "screen_reader"), k_auto_on_off, 3, a->screen_reader);
    a->tab_moves_focus = json_bool(json_get(v, "tab_moves_focus"), a->tab_moves_focus);
    const JsonValue *announce = json_get(v, "announce");
    for (u32 i = 0; announce && announce->type == JSON_OBJECT && i < ANNOUNCE_COUNT; i++)
        a->announce[i] = json_bool(json_get(announce, k_announce_names[i]), a->announce[i]);
    const JsonValue *sounds = json_get(v, "sounds");
    if (!sounds || sounds->type != JSON_OBJECT) return;
    a->sounds = pick(json_get(sounds, "play"), k_auto_on_off, 3, a->sounds);
    a->sound_volume =
        (u32)setting_read(SETTING_a11y_sounds_volume, json_get(sounds, "volume"), a->sound_volume);
    for (u32 i = 0; i < LINE_SOUND_COUNT; i++)
        a->sound[i] = json_bool(json_get(sounds, k_line_sound_names[i]), a->sound[i]);
}

// "record": { "fps": 30, "audio": true, "device": "", "folder": "", "cursor": true, ... }
static void read_record(const JsonValue *v, RecordSettings *r) {
    if (!v || v->type != JSON_OBJECT) return;
    r->fps = (u32)setting_read(SETTING_record_fps, json_get(v, "fps"), r->fps);
    r->audio = json_bool(json_get(v, "audio"), r->audio);
    r->cursor = json_bool(json_get(v, "cursor"), r->cursor);
    r->button = json_bool(json_get(v, "button"), r->button);
    Str encoder = json_str(json_get(v, "encoder"), S(""));
    if (str_eq(encoder, S("auto"))) r->encoder = RECORD_ENCODER_AUTO;
    if (str_eq(encoder, S("ffmpeg"))) r->encoder = RECORD_ENCODER_FFMPEG;
    const JsonValue *device = json_get(v, "device"), *folder = json_get(v, "folder"),
                    *ffmpeg = json_get(v, "ffmpeg");
    if (device && device->type == JSON_STRING && device->string.len < sizeof r->device)
        copy_str(r->device, sizeof r->device, device->string);
    if (folder && folder->type == JSON_STRING && folder->string.len < sizeof r->folder)
        copy_str(r->folder, sizeof r->folder, folder->string);
    if (ffmpeg && ffmpeg->type == JSON_STRING && ffmpeg->string.len < sizeof r->ffmpeg)
        copy_str(r->ffmpeg, sizeof r->ffmpeg, ffmpeg->string);
}

// "local_history": false, or { "enabled": true, "max_age_days": 30, "keep_undo": true, ... }
static void read_local_history(const JsonValue *v, LocalHistorySettings *h) {
    if (v && v->type == JSON_BOOL) h->enabled = h->keep_undo = v->boolean;
    if (!v || v->type != JSON_OBJECT) return;
    h->enabled = json_bool(json_get(v, "enabled"), h->enabled);
    h->keep_undo = json_bool(json_get(v, "keep_undo"), h->keep_undo);
    h->max_age_days = (u32)setting_read(SETTING_local_history_max_age, json_get(v, "max_age_days"),
                                        h->max_age_days);
    h->max_size_mb = (u32)setting_read(SETTING_local_history_max_size, json_get(v, "max_size_mb"),
                                       h->max_size_mb);
    h->undo_max_kb = (u32)setting_read(SETTING_local_history_undo_max, json_get(v, "undo_max_kb"),
                                       h->undo_max_kb);
}

// "telemetry": true, or { "metrics": true, "diagnostics": true, "hang_ms": 2000, ... }
static void read_telemetry(const JsonValue *v, TelemetrySettings *t) {
    if (v && v->type == JSON_BOOL) t->metrics = t->diagnostics = v->boolean;
    if (!v || v->type != JSON_OBJECT) return;
    t->metrics = json_bool(json_get(v, "metrics"), t->metrics);
    t->diagnostics = json_bool(json_get(v, "diagnostics"), t->diagnostics);
    t->status_bar = json_bool(json_get(v, "status_bar"), t->status_bar);
    t->hang_ms = (u32)setting_read(SETTING_telemetry_hang, json_get(v, "hang_ms"), t->hang_ms);
}

static u8 pick(const JsonValue *v, const char *const *names, u8 count, u8 fallback);

// An Ed25519 public key as it is written: 64 hexadecimal digits.
static bool hex_key_ok(Str s) {
    if (s.len != 64) return false;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'f') && !(c >= 'A' && c <= 'F'))
            return false;
    }
    return true;
}

// "kubernetes": { "kubectl": "", "context": "", "system_namespaces": false }
static void read_kubernetes(const JsonValue *v, KubernetesSettings *k) {
    if (!v || v->type != JSON_OBJECT) return;
    const JsonValue *kubectl = json_get(v, "kubectl"), *context = json_get(v, "context");
    if (kubectl && kubectl->type == JSON_STRING && kubectl->string.len < sizeof k->kubectl)
        copy_str(k->kubectl, sizeof k->kubectl, str_trim(kubectl->string));
    if (context && context->type == JSON_STRING && context->string.len < sizeof k->context)
        copy_str(k->context, sizeof k->context, str_trim(context->string));
    k->system_namespaces = json_bool(json_get(v, "system_namespaces"), k->system_namespaces);
}

// "podman": { "program": "", "host": "" }
static void read_podman(const JsonValue *v, PodmanSettings *p) {
    if (!v || v->type != JSON_OBJECT) return;
    const JsonValue *program = json_get(v, "program"), *host = json_get(v, "host");
    if (program && program->type == JSON_STRING && program->string.len < sizeof p->program)
        copy_str(p->program, sizeof p->program, str_trim(program->string));
    if (host && host->type == JSON_STRING) {
        Str h = str_trim(host->string);
        // As "containers": only a Unix socket; another host is refused and the previous kept.
        p->host_refused = h.len && !str_starts_with(h, S("unix://"));
        if (!p->host_refused && h.len < sizeof p->host) copy_str(p->host, sizeof p->host, h);
    }
}

// "containers": { "host": "", "stats": true, "stats_interval_ms": 2000, "actions": "all", ... }
static void read_containers(const JsonValue *v, ContainersSettings *c) {
    if (!v || v->type != JSON_OBJECT) return;
    const JsonValue *host = json_get(v, "host");
    if (host && host->type == JSON_STRING) {
        Str h = str_trim(host->string);
        // Only a Unix socket: a host that is not one is refused and the previous one kept, so
        // that a mistake never points Wye at a daemon over the network.
        c->host_refused = h.len && !str_starts_with(h, S("unix://"));
        if (!c->host_refused && h.len < sizeof c->host) copy_str(c->host, sizeof c->host, h);
    }
    c->stats = json_bool(json_get(v, "stats"), c->stats);
    c->stats_interval_ms = (u32)setting_read(
        SETTING_containers_interval, json_get(v, "stats_interval_ms"), c->stats_interval_ms);
    const JsonValue *actions = json_get(v, "actions");
    if (actions && actions->type == JSON_STRING) {
        // An unknown value counts as the most careful one.
        static const char *const names[] = {"all", "project", "none"};
        c->actions = pick(actions, names, 3, CONTAINER_ACTIONS_NONE);
    }
    c->show_stopped = json_bool(json_get(v, "show_stopped"), c->show_stopped);
    const JsonValue *mask = json_get(v, "mask_env");
    if (mask && mask->type == JSON_ARRAY) {
        c->mask_count = 0;
        for (u32 i = 0; i < mask->item_count && c->mask_count < CONTAINERS_MASK_MAX; i++) {
            const JsonValue *m = mask->items[i];
            if (m->type != JSON_STRING || !m->string.len || m->string.len >= 64) continue;
            copy_str(c->mask_env[c->mask_count++], 64, m->string);
        }
    }
}

// "http_client": { "timeout_ms": 30000, "max_response_mb": 16, "environment": "" }
static void read_http_client(const JsonValue *v, HttpClientSettings *h) {
    if (!v || v->type != JSON_OBJECT) return;
    h->timeout_ms =
        (u32)setting_read(SETTING_http_timeout, json_get(v, "timeout_ms"), h->timeout_ms);
    h->max_response_mb = (u32)setting_read(SETTING_http_max_response,
                                           json_get(v, "max_response_mb"), h->max_response_mb);
    const JsonValue *env = json_get(v, "environment");
    if (env && env->type == JSON_STRING && env->string.len < sizeof h->environment)
        copy_str(h->environment, sizeof h->environment, str_trim(env->string));
}

// "python": { "interpreter": "", "activate_in_terminal": true, "inspections": { "unused_import":
// true, ... } }
static void read_python(const JsonValue *v, PythonSettings *p) {
    if (!v || v->type != JSON_OBJECT) return;
    const JsonValue *path = json_get(v, "interpreter");
    Str t = path && path->type == JSON_STRING ? str_trim(path->string) : S("-");
    // One that could be read as an option, that has a control character in it or that does
    // not fit keeps the previous value; "" goes back to detecting.
    bool ok = t.len < sizeof p->interpreter && (!t.len || t.ptr[0] != '-');
    for (usize i = 0; i < t.len; i++) ok = ok && (u8)t.ptr[i] >= 0x20 && t.ptr[i] != 0x7f;
    if (ok) copy_str(p->interpreter, sizeof p->interpreter, t);
    p->activate_in_terminal =
        json_bool(json_get(v, "activate_in_terminal"), p->activate_in_terminal);
    const JsonValue *in = json_get(v, "inspections");
    p->inspect_unused_import = json_bool(json_get(in, "unused_import"), p->inspect_unused_import);
    p->inspect_unused_variable =
        json_bool(json_get(in, "unused_variable"), p->inspect_unused_variable);
    p->inspect_unreachable_code =
        json_bool(json_get(in, "unreachable_code"), p->inspect_unreachable_code);
    p->inspect_redeclared = json_bool(json_get(in, "redeclared"), p->inspect_redeclared);
    p->inspect_mutable_default =
        json_bool(json_get(in, "mutable_default"), p->inspect_mutable_default);
    p->inspect_none_comparison =
        json_bool(json_get(in, "none_comparison"), p->inspect_none_comparison);
    p->inspect_shadowed_builtin =
        json_bool(json_get(in, "shadowed_builtin"), p->inspect_shadowed_builtin);
    p->inspect_undefined_name =
        json_bool(json_get(in, "undefined_name"), p->inspect_undefined_name);
}

// "remote": { "ssh": "ssh", "docker": "docker", "host_command": "wye-host", "servers": true }
static void read_remote(const JsonValue *v, RemoteSettings *r) {
    if (!v || v->type != JSON_OBJECT) return;
    struct {
        const char *key;
        char *out;
    } programs[] = {{"ssh", r->ssh}, {"docker", r->docker}, {"host_command", r->host_command}};
    for (u32 i = 0; i < ARRAY_LEN(programs); i++) {
        const JsonValue *p = json_get(v, programs[i].key);
        Str t = p && p->type == JSON_STRING ? str_trim(p->string) : S("");
        // An empty one, or one that could be read as an option, keeps the previous value.
        if (t.len && t.len < sizeof r->ssh && t.ptr[0] != '-')
            copy_str(programs[i].out, sizeof r->ssh, t);
    }
    r->servers = json_bool(json_get(v, "servers"), r->servers);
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
    r->context = (u32)setting_read(SETTING_review_context, json_get(v, "context"), r->context);
    r->word_diff = json_bool(json_get(v, "word_diff"), r->word_diff);
    r->ignore_whitespace = json_bool(json_get(v, "ignore_whitespace"), r->ignore_whitespace);
    r->collapse_reviewed = json_bool(json_get(v, "collapse_reviewed"), r->collapse_reviewed);
    r->file_list = json_bool(json_get(v, "file_list"), r->file_list);
    r->comments = json_bool(json_get(v, "comments"), r->comments);
    r->guide = json_bool(json_get(v, "guide"), r->guide);
    static const char *const layouts[] = {"unified", "split"};
    r->split = pick(json_get(v, "layout"), layouts, 2, r->split) != 0;
}

// "coverage": { "show": true, "files": [], "thresholds": { "warn": 80, "bad": 50 }, ... }
static void read_coverage(const JsonValue *v, CoverageSettings *c) {
    if (!v || v->type != JSON_OBJECT) return;
    c->show = json_bool(json_get(v, "show"), c->show);
    c->highlight_lines = json_bool(json_get(v, "highlight_lines"), c->highlight_lines);
    c->show_in_tree = json_bool(json_get(v, "show_in_tree"), c->show_in_tree);
    c->status_bar = json_bool(json_get(v, "status_bar"), c->status_bar);
    c->branches = json_bool(json_get(v, "branches"), c->branches);
    const JsonValue *thresholds = json_get(v, "thresholds");
    c->warn = (u32)setting_read(SETTING_coverage_warn, json_get(thresholds, "warn"), c->warn);
    c->bad = (u32)setting_read(SETTING_coverage_bad, json_get(thresholds, "bad"), c->bad);
    static const char *const stale[] = {"dim", "hide", "show"};
    c->stale = pick(json_get(v, "stale"), stale, 3, c->stale);
    const JsonValue *files = json_get(v, "files");
    if (files && files->type == JSON_ARRAY) {
        c->file_count = 0;
        for (u32 i = 0; i < files->item_count && c->file_count < COVERAGE_FILES_MAX; i++) {
            const JsonValue *f = files->items[i];
            Str t = f->type == JSON_STRING ? str_trim(f->string) : S("");
            if (t.len && t.len < sizeof c->files[0])
                copy_str(c->files[c->file_count++], sizeof c->files[0], t);
        }
    }
    // [["/home/ci/work/", ""], ...]: a pair that is not two strings that fit is left out.
    const JsonValue *map = json_get(v, "path_map");
    if (map && map->type == JSON_ARRAY) {
        c->path_map_count = 0;
        for (u32 i = 0; i < map->item_count && c->path_map_count < COVERAGE_PATH_MAP_MAX; i++) {
            const JsonValue *pair = map->items[i];
            if (pair->type != JSON_ARRAY || pair->item_count != 2) continue;
            const JsonValue *from = pair->items[0], *to = pair->items[1];
            if (from->type != JSON_STRING || to->type != JSON_STRING || !from->string.len ||
                from->string.len >= sizeof c->path_map[0][0] ||
                to->string.len >= sizeof c->path_map[0][0])
                continue;
            copy_str(c->path_map[c->path_map_count][0], sizeof c->path_map[0][0], from->string);
            copy_str(c->path_map[c->path_map_count][1], sizeof c->path_map[0][0], to->string);
            c->path_map_count++;
        }
    }
}

// An address of a service's API that may be asked, with a token or without: https anywhere,
// plain http to this machine only.
static bool api_address_ok(Str url) {
    if (!url.len) return true;
    for (usize i = 0; i < url.len; i++) // mutate: ignore (a bad first byte fails below too)
        if ((u8)url.ptr[i] <= ' ' || (u8)url.ptr[i] == 0x7f) return false;
    // The final slashes were dropped: "https://" alone cannot reach here.
    if (str_starts_with(url, S("https://"))) return true;
    static const char *const local[] = {"http://127.0.0.1", "http://localhost"};
    for (usize i = 0; i < ARRAY_LEN(local); i++) {
        Str prefix = str_from_cstr(local[i]);
        if (!str_starts_with(url, prefix)) continue;
        // Then the port or the path, not more of a host name ("localhost.example.com").
        if (url.len == prefix.len) return true;
        char next = url.ptr[prefix.len];
        return next == ':' || next == '/';
    }
    return false;
}

// The address of a service's API, without its final slashes. One that is not a string, does
// not fit or may not be asked leaves what was there.
static void read_api(const JsonValue *api, char *out, usize cap) {
    if (!api || api->type != JSON_STRING) return;
    Str url = str_trim(api->string);
    while (url.len && url.ptr[url.len - 1] == '/') url.len--;
    if (url.len < cap && api_address_ok(url)) copy_str(out, cap, url);
}

// The keys of "git" beside "git_gutter".
static void read_git(const JsonValue *v, GitSettings *g) {
    if (!v || v->type != JSON_OBJECT) return;
    g->blame_gutter = json_bool(json_get(v, "blame_gutter"), g->blame_gutter);
    g->commit_message_ai = json_bool(json_get(v, "commit_message_ai"), g->commit_message_ai);
    g->sign_off = json_bool(json_get(v, "sign_off"), g->sign_off);
    static const char *const pulls[] = {"ff-only", "rebase", "merge"};
    g->pull = pick(json_get(v, "pull"), pulls, 3, g->pull);
    static const char *const hostings[] = {"none", "github", "gitlab"};
    g->hosting = pick(json_get(v, "hosting"), hostings, 3, g->hosting);
    read_api(json_get(v, "hosting_api"), g->hosting_api, sizeof g->hosting_api);
}

// "updates": { "channel": "stable", "api": "" }
static void read_updates(const JsonValue *v, UpdateSettings *u) {
    if (!v || v->type != JSON_OBJECT) return;
    static const char *const channels[] = {"stable", "unstable", "off"};
    u->channel = pick(json_get(v, "channel"), channels, 3, u->channel);
    read_api(json_get(v, "api"), u->api, sizeof u->api);
}

// "compare": { "layout": "split", "context": 3, ... }
static void read_compare(const JsonValue *v, CompareSettings *c) {
    if (!v || v->type != JSON_OBJECT) return;
    const JsonValue *layout = json_get(v, "layout");
    if (layout && layout->type == JSON_STRING) {
        if (str_eq(layout->string, S("unified"))) c->layout = COMPARE_UNIFIED;
        if (str_eq(layout->string, S("split"))) c->layout = COMPARE_SPLIT;
    }
    c->context = (u32)setting_read(SETTING_compare_context, json_get(v, "context"), c->context);
    c->word_diff = json_bool(json_get(v, "word_diff"), c->word_diff);
    c->ignore_whitespace = json_bool(json_get(v, "ignore_whitespace"), c->ignore_whitespace);
}

// { "font": "Inter", "font_size": 12 }: a font of its own for one part of the window.
static void read_area_font(const JsonValue *v, AreaFont *f, SettingId size) {
    const JsonValue *font = json_get(v, "font");
    if (font && font->type == JSON_STRING) copy_str(f->font, sizeof f->font, font->string);
    f->size = (f32)setting_read(size, json_get(v, "font_size"), f->size);
}

// The index of s in names, or fallback.
static u8 pick(const JsonValue *v, const char *const *names, u8 count, u8 fallback) {
    for (u8 i = 0; v && v->type == JSON_STRING && i < count; i++)
        if (str_eq(v->string, str_from_cstr(names[i]))) return i;
    return fallback;
}

// "fallback_encoding": the name of a single-byte encoding, or "utf-8". UTF-16 cannot be one:
// bytes that are UTF-16 are told by their mark or their zeros, not assumed.
static void read_fallback_encoding(const JsonValue *v, Settings *s) {
    Encoding e;
    if (!v || v->type != JSON_STRING || !encoding_from_name(v->string, &e)) return;
    if (encoding_is_single_byte(e) || e == ENCODING_UTF8) s->fallback_encoding = (u8)e;
}

// "autosave": "off", "on_focus_change", "on_window_change", "after_delay", or
// { "after_delay": { "milliseconds": 1000 } }, the form with the delay inside it.
static void read_autosave(const JsonValue *v, Settings *s) {
    static const char *const modes[] = {"off", "on_focus_change", "on_window_change",
                                        "after_delay"};
    if (!v) return;
    if (v->type == JSON_STRING) {
        s->autosave = pick(v, modes, 4, s->autosave);
        return;
    }
    const JsonValue *delay = json_get(v, "after_delay");
    if (v->type != JSON_OBJECT || !delay) return;
    s->autosave = AUTOSAVE_AFTER_DELAY;
    const JsonValue *ms = json_get(delay, "milliseconds");
    s->autosave_delay_ms = (u32)setting_read(SETTING_autosave_delay, ms, s->autosave_delay_ms);
}

// "windows": { "open_in", "restore", "quit_when_last_window_closes", "single_instance" }
static void read_windows(const JsonValue *v, WindowsSettings *out) {
    if (!v || v->type != JSON_OBJECT) return;
    static const char *const open_in[] = {"existing", "new"};
    out->open_in = pick(json_get(v, "open_in"), open_in, 2, out->open_in);
    static const char *const restore[] = {"all", "last", "none"};
    out->restore = pick(json_get(v, "restore"), restore, 3, out->restore);
    // "auto", or true or false.
    const JsonValue *quit = json_get(v, "quit_when_last_window_closes");
    if (quit && quit->type == JSON_BOOL)
        out->quit_when_last_window_closes = quit->boolean ? WINDOWS_QUIT_YES : WINDOWS_QUIT_NO;
    else if (quit && quit->type == JSON_STRING && str_eq(quit->string, S("auto")))
        out->quit_when_last_window_closes = WINDOWS_QUIT_AUTO;
    out->single_instance = json_bool(json_get(v, "single_instance"), out->single_instance);
}

// The parts of the window that have settings of their own.
static void read_areas(const JsonValue *root, Settings *s) {
    // "tabs": { "font", "font_size", "file_icons", "git_status", "close_button", "indicator" }
    const JsonValue *tabs = json_get(root, "tabs");
    if (tabs && tabs->type == JSON_OBJECT) {
        read_area_font(tabs, &s->tab_font, SETTING_tabs_font_size);
        s->tab_icons = json_bool(json_get(tabs, "file_icons"), s->tab_icons);
        s->tab_git_status = json_bool(json_get(tabs, "git_status"), s->tab_git_status);
        static const char *const close[] = {"always", "hover", "hidden"};
        s->tab_close_button = pick(json_get(tabs, "close_button"), close, 3, s->tab_close_button);
        static const char *const close_side[] = {"right", "left"};
        s->tab_close_position =
            pick(json_get(tabs, "close_position"), close_side, 2, s->tab_close_position);
        static const char *const indicator[] = {"top", "bottom", "none"};
        s->tab_indicator = pick(json_get(tabs, "indicator"), indicator, 3, s->tab_indicator);
    }
    // "tab_bar": { "show": false }, another form of "show_tab_bar", and its buttons.
    const JsonValue *tab_bar = json_get(root, "tab_bar");
    if (tab_bar && tab_bar->type == JSON_OBJECT) {
        s->show_tab_bar = json_bool(json_get(tab_bar, "show"), s->show_tab_bar);
        s->tab_nav_buttons =
            json_bool(json_get(tab_bar, "show_nav_history_buttons"), s->tab_nav_buttons);
        s->tab_bar_buttons =
            json_bool(json_get(tab_bar, "show_tab_bar_buttons"), s->tab_bar_buttons);
    }
    // "gutter": { "line_numbers", "folds", "runnables", "min_line_number_digits" }
    const JsonValue *gutter = json_get(root, "gutter");
    if (gutter && gutter->type == JSON_OBJECT) {
        s->line_numbers = json_bool(json_get(gutter, "line_numbers"), s->line_numbers);
        s->gutter_folds = json_bool(json_get(gutter, "folds"), s->gutter_folds);
        s->gutter_runnables = json_bool(json_get(gutter, "runnables"), s->gutter_runnables);
        s->gutter_coverage = json_bool(json_get(gutter, "coverage"), s->gutter_coverage);
        s->min_line_number_digits =
            (u32)setting_read(SETTING_gutter_digits, json_get(gutter, "min_line_number_digits"),
                              s->min_line_number_digits);
    }
    // "git": { "git_gutter": "tracked_files" or "hide" }
    const JsonValue *git = json_get(root, "git");
    if (git && git->type == JSON_OBJECT) {
        static const char *const git_gutter[] = {"hide", "tracked_files"};
        s->git_gutter = pick(json_get(git, "git_gutter"), git_gutter, 2, s->git_gutter) != 0;
    }
    read_git(git, &s->git);
    // "scrollbar": { "show": "auto", "always" or "never", "git_diff": true }; "system" is
    // "auto".
    const JsonValue *scrollbar = json_get(root, "scrollbar");
    if (scrollbar && scrollbar->type == JSON_OBJECT) {
        static const char *const show[] = {"auto", "never", "always", "system"};
        u8 v = pick(json_get(scrollbar, "show"), show, 4, s->scrollbar_show);
        s->scrollbar_show = v == 3 ? SCROLLBAR_AUTO : v;
        s->scrollbar_git_diff = json_bool(json_get(scrollbar, "git_diff"), s->scrollbar_git_diff);
        static const char *const diagnostics[] = {"none", "error", "warning", "information", "all"};
        s->scrollbar_diagnostics =
            pick(json_get(scrollbar, "diagnostics"), diagnostics, 5, s->scrollbar_diagnostics);
        s->scrollbar_search_results =
            json_bool(json_get(scrollbar, "search_results"), s->scrollbar_search_results);
    }
    // "indent_guides": { "enabled": true }
    s->indent_guides = json_bool(json_path(root, "indent_guides.enabled"), s->indent_guides);
    s->colorize_brackets = json_bool(json_get(root, "colorize_brackets"), s->colorize_brackets);
    // "diagnostics": { "inline": { "enabled": false } }
    s->inline_diagnostics =
        json_bool(json_path(root, "diagnostics.inline.enabled"), s->inline_diagnostics);
    s->color_swatches = json_bool(json_get(root, "color_swatches"), s->color_swatches);
    // "minimap": { "show": "never" or "always" }
    static const char *const minimap[] = {"never", "always"};
    s->minimap_show = pick(json_path(root, "minimap.show"), minimap, 2, s->minimap_show);
    // "preview_tabs": { "enabled": true }
    s->preview_tabs = json_bool(json_path(root, "preview_tabs.enabled"), s->preview_tabs);
    // "markdown": { "mermaid": true }
    s->markdown_mermaid = json_bool(json_path(root, "markdown.mermaid"), s->markdown_mermaid);
    // "spreadsheet": { "max_rows": 100000 }
    s->spreadsheet_max_rows =
        (u32)setting_read(SETTING_spreadsheet_max_rows, json_path(root, "spreadsheet.max_rows"),
                          s->spreadsheet_max_rows);
    // "hex_editor": { "bytes_per_row": 16 }
    s->hex_bytes_per_row =
        (u32)setting_read(SETTING_hex_bytes_per_row, json_path(root, "hex_editor.bytes_per_row"),
                          s->hex_bytes_per_row);
    // "window": { "opacity": 1 }
    s->window_opacity = (f32)setting_read(SETTING_window_opacity, json_path(root, "window.opacity"),
                                          s->window_opacity);
    s->relative_line_numbers =
        json_bool(json_get(root, "relative_line_numbers"), s->relative_line_numbers);
    s->vertical_scroll_margin =
        (u32)setting_read(SETTING_vertical_scroll_margin, json_get(root, "vertical_scroll_margin"),
                          s->vertical_scroll_margin);
    s->horizontal_scroll_margin =
        (u32)setting_read(SETTING_horizontal_scroll_margin,
                          json_get(root, "horizontal_scroll_margin"), s->horizontal_scroll_margin);
    static const char *const beyond[] = {"one_page", "off", "vertical_scroll_margin"};
    s->scroll_beyond_last_line =
        pick(json_get(root, "scroll_beyond_last_line"), beyond, 3, s->scroll_beyond_last_line);
    // "file_tree": { "font", "font_size", "indent_size", "indent_guides", "auto_fold_dirs",
    // "sizes" }
    const JsonValue *tree = json_get(root, "file_tree");
    if (tree && tree->type == JSON_OBJECT) {
        read_area_font(tree, &s->tree_font, SETTING_tree_font_size);
        s->tree_indent =
            (f32)setting_read(SETTING_tree_indent, json_get(tree, "indent_size"), s->tree_indent);
        s->tree_indent_guides = json_bool(json_get(tree, "indent_guides"), s->tree_indent_guides);
        s->tree_auto_fold = json_bool(json_get(tree, "auto_fold_dirs"), s->tree_auto_fold);
        s->tree_sizes = json_bool(json_get(tree, "sizes"), s->tree_sizes);
        static const char *const marked[] = {"off", "errors", "all"};
        s->tree_diagnostics = pick(json_get(tree, "diagnostics"), marked, 3, s->tree_diagnostics);
    }
    // "status_bar": { "show", "meters", "font", "font_size" }
    const JsonValue *status = json_get(root, "status_bar");
    if (status && status->type == JSON_OBJECT) {
        read_area_font(status, &s->status_font, SETTING_status_font_size);
        s->show_status_bar = json_bool(json_get(status, "show"), s->show_status_bar);
        s->status_meters = json_bool(json_get(status, "meters"), s->status_meters);
    }
    // "terminal": { "font", "font_size", "line_height" }
    const JsonValue *term = json_get(root, "terminal");
    if (term && term->type == JSON_OBJECT) {
        read_area_font(term, &s->terminal_font, SETTING_terminal_font_size);
        s->terminal_line_height = (f32)setting_read(
            SETTING_terminal_line_height, json_get(term, "line_height"), s->terminal_line_height);
        static const char *const cursor[] = {"block", "bar", "underline", "hollow"};
        s->terminal_cursor = pick(json_get(term, "cursor_shape"), cursor, 4, s->terminal_cursor);
        s->terminal_scrollback =
            (u32)setting_read(SETTING_terminal_scrollback,
                              json_get(term, "max_scroll_history_lines"), s->terminal_scrollback);
    }
    // "serial": { "baud": 115200, "enter": "cr" }
    const JsonValue *serial = json_get(root, "serial");
    if (serial && serial->type == JSON_OBJECT) {
        // A speed no port takes is not kept: the monitor would never open.
        i64 baud = json_int(json_get(serial, "baud"), s->serial_baud);
        if (baud > 0 && baud <= UINT32_MAX && serial_baud_ok((u32)baud)) s->serial_baud = (u32)baud;
        static const char *const enter[] = {"cr", "lf", "crlf"};
        s->serial_enter = pick(json_get(serial, "enter"), enter, 3, s->serial_enter);
    }
    // "active_pane_modifiers": { "border_size": 2, "inactive_opacity": 0.6 }
    const JsonValue *pane = json_get(root, "active_pane_modifiers");
    if (pane && pane->type == JSON_OBJECT) {
        s->active_pane_border = (f32)setting_read(
            SETTING_active_pane_border, json_get(pane, "border_size"), s->active_pane_border);
        s->inactive_pane_opacity =
            (f32)setting_read(SETTING_inactive_pane_opacity, json_get(pane, "inactive_opacity"),
                              s->inactive_pane_opacity);
    }
    // "wrap_guides": [80, 100]: columns, in the order given; "show_wrap_guides": false hides them.
    const JsonValue *guides = json_get(root, "wrap_guides");
    if (guides && guides->type == JSON_ARRAY) {
        s->wrap_guide_count = 0;
        for (u32 i = 0; i < guides->item_count && s->wrap_guide_count < WRAP_GUIDES_MAX; i++) {
            bool in_range;
            const JsonValue *g = guides->items[i];
            f64 column = g->type == JSON_NUMBER
                             ? setting_clamp(setting_row(SETTING_wrap_guides), g->number, &in_range)
                             : 0;
            if (g->type == JSON_NUMBER && in_range)
                s->wrap_guides[s->wrap_guide_count++] = (u32)column;
        }
    }
    s->show_wrap_guides = json_bool(json_get(root, "show_wrap_guides"), s->show_wrap_guides);
    // "current_line_highlight": "none", "gutter", "line" or "all". The older
    // "highlight_current_line": false keeps the number lit and drops the band.
    const JsonValue *old = json_get(root, "highlight_current_line");
    if (old && old->type == JSON_BOOL)
        s->current_line_highlight = old->boolean ? LINE_HIGHLIGHT_ALL : LINE_HIGHLIGHT_GUTTER;
    static const char *const highlight[] = {"none", "gutter", "line", "all"};
    s->current_line_highlight =
        pick(json_get(root, "current_line_highlight"), highlight, 4, s->current_line_highlight);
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
            int len = snprintf(out + n, cap - n, "%s%.*s=%ld", n ? "," : "", STR_ARG(tag), value);
            // One that does not fit whole is left out, and ends the list.
            if (len < 0 || (usize)len >= cap - n) {
                out[n] = 0;
                break;
            }
            n += (usize)len;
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
    s->font_size = (f32)setting_read(SETTING_font_size, json_get(root, "font_size"), s->font_size);
    s->tab_width = (u32)setting_read(SETTING_tab_width, json_get(root, "tab_width"), s->tab_width);
    s->indent_width =
        (u32)setting_read(SETTING_indent_width, json_get(root, "indent_width"), s->indent_width);
    s->use_tabs = json_bool(json_get(root, "use_tabs"), s->use_tabs);
    s->soft_wrap = json_bool(json_get(root, "soft_wrap"), s->soft_wrap);
    s->show_sidebar = json_bool(json_get(root, "show_sidebar"), s->show_sidebar);
    s->sidebar_width =
        (f32)setting_read(SETTING_sidebar_width, json_get(root, "sidebar_width"), s->sidebar_width);
    s->restore_session = json_bool(json_get(root, "restore_session"), s->restore_session);
    s->hot_exit = json_bool(json_get(root, "hot_exit"), s->hot_exit);
    read_windows(json_get(root, "windows"), &s->windows);
    read_local_history(json_get(root, "local_history"), &s->local_history);
    read_large_files(json_get(root, "large_files"), &s->large_files);
    s->control_socket = json_bool(json_get(root, "control_socket"), s->control_socket);
    s->format_on_save = json_bool(json_get(root, "format_on_save"), s->format_on_save);
    s->remove_trailing_whitespace_on_save =
        json_bool(json_get(root, "remove_trailing_whitespace_on_save"),
                  s->remove_trailing_whitespace_on_save);
    s->ensure_final_newline_on_save =
        json_bool(json_get(root, "ensure_final_newline_on_save"), s->ensure_final_newline_on_save);
    read_autosave(json_get(root, "autosave"), s);
    read_fallback_encoding(json_get(root, "fallback_encoding"), s);
    s->editorconfig = json_bool(json_get(root, "editorconfig"), s->editorconfig);
    s->auto_close_brackets =
        json_bool(json_get(root, "auto_close_brackets"), s->auto_close_brackets);
    s->paragraph_width = (u32)setting_read(SETTING_paragraph_width,
                                           json_get(root, "paragraph_width"), s->paragraph_width);
    s->auto_close_tags = json_bool(json_get(root, "auto_close_tags"), s->auto_close_tags);
    s->linked_edits = json_bool(json_get(root, "linked_edits"), s->linked_edits);
    s->emmet_tab = json_bool(json_path(root, "emmet.expand_with_tab"), s->emmet_tab);
    s->snippets_tab = json_bool(json_path(root, "snippets.expand_with_tab"), s->snippets_tab);
    s->problems_include_warnings =
        json_bool(json_path(root, "diagnostics.include_warnings"), s->problems_include_warnings);
    s->inlay_hints = json_bool(json_get(root, "inlay_hints"), s->inlay_hints);
    s->semantic_highlighting =
        json_bool(json_get(root, "semantic_highlighting"), s->semantic_highlighting);
    s->document_highlights =
        json_bool(json_get(root, "document_highlights"), s->document_highlights);
    s->code_lens = json_bool(json_get(root, "code_lens"), s->code_lens);
    s->format_on_type = json_bool(json_get(root, "format_on_type"), s->format_on_type);
    s->download_language_servers =
        json_bool(json_get(root, "download_language_servers"), s->download_language_servers);
    s->file_icons = json_bool(json_get(root, "file_icons"), s->file_icons);
    s->file_icon_colors = json_bool(json_get(root, "file_icon_colors"), s->file_icon_colors);
    s->inline_blame = json_bool(json_get(root, "inline_blame"), s->inline_blame);
    s->tab_icons = json_bool(json_get(root, "tab_icons"), s->tab_icons);
    // A name, never a path: it is looked up as icon_themes/<name>.json.
    JsonValue *icon_theme = json_get(root, "icon_theme");
    if (icon_theme && icon_theme->type == JSON_STRING && icon_theme_name_ok(icon_theme->string))
        copy_str(s->icon_theme, sizeof s->icon_theme, icon_theme->string);
    s->tree_indent_guides = json_bool(json_get(root, "tree_indent_guides"), s->tree_indent_guides);
    read_keystrokes(json_get(root, "keystrokes"), &s->keystrokes);
    static const char *const modal_editing[] = {"off", "vim", "helix"};
    s->modal_editing = pick(json_get(root, "modal_editing"), modal_editing, 3, s->modal_editing);
    read_modal(json_get(root, "modal"), &s->modal);
    read_zen(json_get(root, "zen_mode"), &s->zen);
    read_accessibility(json_get(root, "accessibility"), &s->accessibility);
    read_record(json_get(root, "record"), &s->record);
    read_spell(json_get(root, "spell_check"), &s->spell);
    const JsonValue *registry = json_get(root, "extension_registry");
    if (registry && registry->type == JSON_STRING &&
        registry->string.len < sizeof s->extension_registry)
        copy_str(s->extension_registry, sizeof s->extension_registry, registry->string);
    // A key is 64 hexadecimal digits or nothing: anything else keeps what there was, so a slip
    // of the hand never turns the check of signatures off.
    const JsonValue *key = json_get(root, "extension_registry_key");
    if (key && key->type == JSON_STRING && (!key->string.len || hex_key_ok(key->string)))
        copy_str(s->extension_registry_key, sizeof s->extension_registry_key, key->string);
    static const char *const updates[] = {"notify", "install", "off"};
    s->extension_updates =
        pick(json_get(root, "extension_updates"), updates, 3, s->extension_updates);
    s->extension_save_timeout_ms = (u32)setting_read(SETTING_extension_save_timeout,
                                                     json_get(root, "extension_save_timeout_ms"),
                                                     s->extension_save_timeout_ms);
    read_review(json_get(root, "review"), &s->review);
    read_coverage(json_get(root, "coverage"), &s->coverage);
    read_compare(json_get(root, "compare"), &s->compare);
    read_telemetry(json_get(root, "telemetry"), &s->telemetry);
    read_updates(json_get(root, "updates"), &s->updates);
    read_containers(json_get(root, "containers"), &s->containers);
    read_kubernetes(json_get(root, "kubernetes"), &s->kubernetes);
    read_podman(json_get(root, "podman"), &s->podman);
    read_http_client(json_get(root, "http_client"), &s->http_client);
    read_remote(json_get(root, "remote"), &s->remote);
    read_python(json_get(root, "python"), &s->python);
    read_exclusions(json_get(root, "file_scan_exclusions"), s->file_scan_exclusions,
                    sizeof s->file_scan_exclusions);
    read_exclusions(json_get(root, "file_scan_inclusions"), s->file_scan_inclusions,
                    sizeof s->file_scan_inclusions);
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
        s->line_height = (f32)setting_read(SETTING_line_height, line_height, s->line_height);
    JsonValue *ui_font = json_get(root, "ui_font");
    if (ui_font && ui_font->type == JSON_STRING)
        copy_str(s->ui_font, sizeof s->ui_font, ui_font->string);
    s->ui_font_size =
        (f32)setting_read(SETTING_ui_font_size, json_get(root, "ui_font_size"), s->ui_font_size);
    // "cursor": "block", or { "shape": "block", "blink": false, "width": 2 }
    JsonValue *cursor = json_get(root, "cursor");
    JsonValue *shape = cursor && cursor->type == JSON_OBJECT ? json_get(cursor, "shape") : cursor;
    static const char *const shapes[] = {"bar", "block", "underline", "hollow"};
    for (u8 i = 0; shape && shape->type == JSON_STRING && i < ARRAY_LEN(shapes); i++)
        if (str_eq(shape->string, str_from_cstr(shapes[i]))) s->cursor_shape = i;
    if (cursor && cursor->type == JSON_OBJECT) {
        s->cursor_blink = json_bool(json_get(cursor, "blink"), s->cursor_blink);
        s->cursor_width =
            (f32)setting_read(SETTING_cursor_width, json_get(cursor, "width"), s->cursor_width);
    }
    s->cursor_blink = json_bool(json_get(root, "cursor_blink"), s->cursor_blink);
    JsonValue *side = json_get(root, "sidebar_position");
    if (side && side->type == JSON_STRING) s->sidebar_right = str_eq(side->string, S("right"));
    read_panel_positions(json_get(root, "panel_positions"), s->panel_dock);
    s->line_numbers = json_bool(json_get(root, "line_numbers"), s->line_numbers);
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
    read_areas(root, s);
    // "ui": { "row_padding": 6, "radius": 0, "scrollbar_width": 10, "border_width": 1 }
    JsonValue *ui = json_get(root, "ui");
    if (ui && ui->type == JSON_OBJECT) {
        s->ui_row_padding = (f32)setting_read(SETTING_ui_row_padding, json_get(ui, "row_padding"),
                                              s->ui_row_padding);
        s->ui_radius = (f32)setting_read(SETTING_ui_radius, json_get(ui, "radius"), s->ui_radius);
        s->scrollbar_width = (f32)setting_read(SETTING_ui_scrollbar_width,
                                               json_get(ui, "scrollbar_width"), s->scrollbar_width);
        s->border_width = (f32)setting_read(SETTING_ui_border_width, json_get(ui, "border_width"),
                                            s->border_width);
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
    // "theme": "name", or { "mode": "system", "light": "wye-light", "dark": "wye-dark" }.
    JsonValue *theme = json_get(root, "theme");
    if (theme && theme->type == JSON_STRING && theme->string.len) {
        copy_str(s->theme, sizeof s->theme, theme->string);
        s->theme_mode = THEME_MODE_FIXED;
    } else if (theme && theme->type == JSON_OBJECT) {
        const JsonValue *light = json_get(theme, "light"), *dark = json_get(theme, "dark");
        if (light && light->type == JSON_STRING && light->string.len)
            copy_str(s->theme_light, sizeof s->theme_light, light->string);
        if (dark && dark->type == JSON_STRING && dark->string.len)
            copy_str(s->theme_dark, sizeof s->theme_dark, dark->string);
        static const char *const modes[] = {"system", "light", "dark"};
        s->theme_mode = (u8)(pick(json_get(theme, "mode"), modes, 3, 0) + THEME_MODE_SYSTEM);
    }
    return true;
}

// The shortest decimal that reads back as the same f32: 0.2 rather than 0.200000003.
static void write_f32(JsonWriter *w, f32 v) {
    char buf[32];
    for (int digits = 6; digits <= 9; digits++) {
        snprintf(buf, sizeof buf, "%.*g", digits, (f64)v);
        if ((f32)strtod(buf, NULL) == v) break;
    }
    json_write_raw(w, str_from_cstr(buf));
}

static void key_f32(JsonWriter *w, const char *key, f32 v) {
    json_key(w, key);
    write_f32(w, v);
}

static void key_u32(JsonWriter *w, const char *key, u32 v) {
    json_key(w, key);
    json_write_int(w, v);
}

static void key_bool(JsonWriter *w, const char *key, bool v) {
    json_key(w, key);
    json_write_bool(w, v);
}

static void key_str(JsonWriter *w, const char *key, const char *v) {
    json_key(w, key);
    json_write_str(w, str_from_cstr(v));
}

// One of names, by index; the first when the index is out of range.
static void key_name(JsonWriter *w, const char *key, const char *const *names, u8 count, u8 v) {
    key_str(w, key, names[v < count ? v : 0]);
}

static void key_color(JsonWriter *w, const char *key, u32 rgba) {
    char hex[16];
    if ((rgba & 0xff) == 0xff)
        snprintf(hex, sizeof hex, "#%06x", rgba >> 8);
    else
        snprintf(hex, sizeof hex, "#%08x", rgba);
    key_str(w, key, hex);
}

// A list kept one pattern per line, as read_exclusions makes it.
static void key_lines(JsonWriter *w, const char *key, const char *lines) {
    json_key(w, key);
    json_begin_array(w);
    for (const char *p = lines; *p;) {
        const char *nl = strchr(p, '\n');
        usize n = nl ? (usize)(nl - p) : strlen(p);
        if (n) json_write_str(w, (Str){p, n});
        p += n + (nl != NULL);
    }
    json_end_array(w);
}

static void key_area_font(JsonWriter *w, const AreaFont *f) {
    key_str(w, "font", f->font);
    key_f32(w, "font_size", f->size);
}

void settings_write(JsonWriter *w, const Settings *s) {
    // Fonts
    key_f32(w, "font_size", s->font_size);
    key_str(w, "font", s->font);
    json_key(w, "font_fallbacks");
    json_begin_array(w);
    for (usize i = 0; i < ARRAY_LEN(s->font_fallbacks); i++)
        if (s->font_fallbacks[i][0]) json_write_str(w, str_from_cstr(s->font_fallbacks[i]));
    json_end_array(w);
    key_str(w, "font_features", s->font_features);
    key_bool(w, "ligatures", true); // false only adds features, which font_features holds
    json_key(w, "line_height");
    if (s->line_height == 0)
        json_write_str(w, S("comfortable"));
    else
        write_f32(w, s->line_height);
    key_str(w, "ui_font", s->ui_font);
    key_f32(w, "ui_font_size", s->ui_font_size);
    key_str(w, "ui_font_features", s->ui_font_features);

    // Cursor
    static const char *const shapes[] = {"bar", "block", "underline", "hollow"};
    json_key(w, "cursor");
    json_begin_object(w);
    key_name(w, "shape", shapes, 4, s->cursor_shape);
    key_bool(w, "blink", s->cursor_blink);
    key_f32(w, "width", s->cursor_width);
    json_end_object(w);

    // Editor
    key_u32(w, "tab_width", s->tab_width);
    key_u32(w, "indent_width", s->indent_width);
    key_bool(w, "use_tabs", s->use_tabs);
    key_bool(w, "soft_wrap", s->soft_wrap);
    key_bool(w, "line_numbers", s->line_numbers);
    key_bool(w, "relative_line_numbers", s->relative_line_numbers);
    json_key(w, "gutter");
    json_begin_object(w);
    key_bool(w, "line_numbers", s->line_numbers);
    key_bool(w, "folds", s->gutter_folds);
    key_bool(w, "runnables", s->gutter_runnables);
    key_bool(w, "coverage", s->gutter_coverage);
    key_u32(w, "min_line_number_digits", s->min_line_number_digits);
    json_end_object(w);
    json_key(w, "git");
    json_begin_object(w);
    key_str(w, "git_gutter", s->git_gutter ? "tracked_files" : "hide");
    key_bool(w, "blame_gutter", s->git.blame_gutter);
    key_bool(w, "commit_message_ai", s->git.commit_message_ai);
    key_bool(w, "sign_off", s->git.sign_off);
    static const char *const pulls[] = {"ff-only", "rebase", "merge"};
    key_str(w, "pull", pulls[MIN(s->git.pull, 2)]); // mutate: ignore (read_git keeps it below 3)
    static const char *const hostings[] = {"none", "github", "gitlab"};
    key_str(w, "hosting",
            hostings[MIN(s->git.hosting, 2)]); // mutate: ignore (read_git keeps it below 3)
    key_str(w, "hosting_api", s->git.hosting_api);
    json_end_object(w);
    key_u32(w, "vertical_scroll_margin", s->vertical_scroll_margin);
    key_u32(w, "horizontal_scroll_margin", s->horizontal_scroll_margin);
    static const char *const beyond[] = {"one_page", "off", "vertical_scroll_margin"};
    key_name(w, "scroll_beyond_last_line", beyond, 3, s->scroll_beyond_last_line);
    static const char *const scrollbar[] = {"auto", "never", "always"};
    json_key(w, "scrollbar");
    json_begin_object(w);
    key_name(w, "show", scrollbar, 3, s->scrollbar_show);
    key_bool(w, "git_diff", s->scrollbar_git_diff);
    static const char *const marked[] = {"none", "error", "warning", "information", "all"};
    key_name(w, "diagnostics", marked, 5, s->scrollbar_diagnostics);
    key_bool(w, "search_results", s->scrollbar_search_results);
    json_end_object(w);
    json_key(w, "indent_guides");
    json_begin_object(w);
    key_bool(w, "enabled", s->indent_guides);
    json_end_object(w);
    key_bool(w, "colorize_brackets", s->colorize_brackets);
    json_key(w, "diagnostics");
    json_begin_object(w);
    json_key(w, "inline");
    json_begin_object(w);
    key_bool(w, "enabled", s->inline_diagnostics);
    json_end_object(w);
    key_bool(w, "include_warnings", s->problems_include_warnings);
    json_end_object(w);
    key_bool(w, "color_swatches", s->color_swatches);
    static const char *const minimaps[] = {"never", "always"};
    json_key(w, "minimap");
    json_begin_object(w);
    key_name(w, "show", minimaps, 2, s->minimap_show);
    json_end_object(w);
    json_key(w, "preview_tabs");
    json_begin_object(w);
    key_bool(w, "enabled", s->preview_tabs);
    json_end_object(w);
    json_key(w, "markdown");
    json_begin_object(w);
    key_bool(w, "mermaid", s->markdown_mermaid);
    json_end_object(w);
    json_key(w, "spreadsheet");
    json_begin_object(w);
    key_u32(w, "max_rows", s->spreadsheet_max_rows);
    json_end_object(w);
    json_key(w, "hex_editor");
    json_begin_object(w);
    key_u32(w, "bytes_per_row", s->hex_bytes_per_row);
    json_end_object(w);
    json_key(w, "window");
    json_begin_object(w);
    key_f32(w, "opacity", s->window_opacity);
    json_end_object(w);
    static const char *const highlight[] = {"none", "gutter", "line", "all"};
    key_name(w, "current_line_highlight", highlight, 4, s->current_line_highlight);
    json_key(w, "wrap_guides");
    json_begin_array(w);
    for (u32 i = 0; i < s->wrap_guide_count && i < WRAP_GUIDES_MAX; i++)
        json_write_int(w, s->wrap_guides[i]);
    json_end_array(w);
    key_bool(w, "show_wrap_guides", s->show_wrap_guides);
    static const char *const ws[] = {"none", "selection", "boundary", "trailing", "all"};
    key_name(w, "show_whitespace", ws, 5, s->show_whitespace);
    key_bool(w, "format_on_save", s->format_on_save);
    key_bool(w, "remove_trailing_whitespace_on_save", s->remove_trailing_whitespace_on_save);
    key_bool(w, "ensure_final_newline_on_save", s->ensure_final_newline_on_save);
    if (s->autosave == AUTOSAVE_AFTER_DELAY) {
        json_key(w, "autosave");
        json_begin_object(w);
        json_key(w, "after_delay");
        json_begin_object(w);
        key_u32(w, "milliseconds", s->autosave_delay_ms);
        json_end_object(w);
        json_end_object(w);
    } else {
        static const char *const autosave[] = {"off", "on_focus_change", "on_window_change"};
        key_name(w, "autosave", autosave, 3, s->autosave);
    }
    key_str(w, "fallback_encoding", encoding_name((Encoding)s->fallback_encoding));
    key_bool(w, "editorconfig", s->editorconfig);
    key_bool(w, "auto_close_brackets", s->auto_close_brackets);
    key_u32(w, "paragraph_width", s->paragraph_width);
    key_bool(w, "auto_close_tags", s->auto_close_tags);
    key_bool(w, "linked_edits", s->linked_edits);
    json_key(w, "emmet");
    json_begin_object(w);
    key_bool(w, "expand_with_tab", s->emmet_tab);
    json_end_object(w);
    json_key(w, "snippets");
    json_begin_object(w);
    key_bool(w, "expand_with_tab", s->snippets_tab);
    json_end_object(w);
    key_bool(w, "inlay_hints", s->inlay_hints);
    key_bool(w, "semantic_highlighting", s->semantic_highlighting);
    key_bool(w, "document_highlights", s->document_highlights);
    key_bool(w, "code_lens", s->code_lens);
    key_bool(w, "format_on_type", s->format_on_type);
    key_str(w, "extension_registry", s->extension_registry);
    key_str(w, "extension_registry_key", s->extension_registry_key);
    static const char *const updates[] = {"notify", "install", "off"};
    key_str(
        w, "extension_updates",
        updates[MIN(s->extension_updates, 2)]); // mutate: ignore (settings_load keeps it below 3)
    key_u32(w, "extension_save_timeout_ms", s->extension_save_timeout_ms);
    json_key(w, "spell_check");
    json_begin_object(w);
    key_bool(w, "enabled", s->spell.enabled);
    key_bool(w, "names", s->spell.names);
    key_bool(w, "english_endings", s->spell.english_endings);
    json_key(w, "dictionaries");
    json_begin_array(w);
    for (u32 i = 0; i < s->spell.dictionary_count; i++)
        json_write_str(w, str_from_cstr(s->spell.dictionaries[i]));
    json_end_array(w);
    json_end_object(w);
    key_bool(w, "inline_blame", s->inline_blame);

    // Layout
    key_bool(w, "show_sidebar", s->show_sidebar);
    key_f32(w, "sidebar_width", s->sidebar_width);
    key_str(w, "sidebar_position", s->sidebar_right ? "right" : "left");
    static const char *const sides[] = {"default", "left", "right", "top", "bottom"};
    json_key(w, "panel_positions");
    json_begin_object(w);
    for (u32 i = 0; i < PANEL_COUNT; i++)
        key_name(w, k_panel_names[i], sides, ARRAY_LEN(sides), s->panel_dock[i]);
    json_end_object(w);
    key_bool(w, "show_tab_bar", s->show_tab_bar);
    key_bool(w, "breadcrumbs", s->breadcrumbs);
    key_bool(w, "sticky_scroll", s->sticky_scroll);
    key_bool(w, "show_status_bar", s->show_status_bar);
    json_key(w, "ui");
    json_begin_object(w);
    key_f32(w, "row_padding", s->ui_row_padding);
    key_f32(w, "radius", s->ui_radius);
    key_f32(w, "scrollbar_width", s->scrollbar_width);
    key_f32(w, "border_width", s->border_width);
    json_end_object(w);
    json_key(w, "active_pane_modifiers");
    json_begin_object(w);
    key_f32(w, "border_size", s->active_pane_border);
    key_f32(w, "inactive_opacity", s->inactive_pane_opacity);
    json_end_object(w);
    json_key(w, "scroll");
    json_begin_object(w);
    key_bool(w, "invert_vertical", s->scroll_invert_vertical);
    key_bool(w, "invert_horizontal", s->scroll_invert_horizontal);
    json_end_object(w);

    // Files
    key_bool(w, "file_icons", s->file_icons);
    key_bool(w, "file_icon_colors", s->file_icon_colors);
    key_str(w, "icon_theme", s->icon_theme);
    key_bool(w, "tab_icons", s->tab_icons);
    key_bool(w, "tree_indent_guides", s->tree_indent_guides);
    key_bool(w, "restore_session", s->restore_session);
    key_bool(w, "hot_exit", s->hot_exit);
    json_key(w, "windows");
    json_begin_object(w);
    static const char *const windows_open_in[] = {"existing", "new"};
    key_name(w, "open_in", windows_open_in, 2, s->windows.open_in);
    static const char *const windows_restore[] = {"all", "last", "none"};
    key_name(w, "restore", windows_restore, 3, s->windows.restore);
    if (s->windows.quit_when_last_window_closes == WINDOWS_QUIT_AUTO)
        key_str(w, "quit_when_last_window_closes", "auto");
    else
        key_bool(w, "quit_when_last_window_closes",
                 s->windows.quit_when_last_window_closes == WINDOWS_QUIT_YES);
    key_bool(w, "single_instance", s->windows.single_instance);
    json_end_object(w);
    json_key(w, "local_history");
    json_begin_object(w);
    key_bool(w, "enabled", s->local_history.enabled);
    key_u32(w, "max_age_days", s->local_history.max_age_days);
    key_u32(w, "max_size_mb", s->local_history.max_size_mb);
    key_bool(w, "keep_undo", s->local_history.keep_undo);
    key_u32(w, "undo_max_kb", s->local_history.undo_max_kb);
    json_end_object(w);
    json_key(w, "large_files");
    json_begin_object(w);
    key_u32(w, "background_kb", s->large_files.background_kb);
    key_u32(w, "plain_kb", s->large_files.plain_kb);
    key_u32(w, "read_only_kb", s->large_files.read_only_kb);
    json_end_object(w);
    key_bool(w, "control_socket", s->control_socket);
    key_lines(w, "file_scan_exclusions", s->file_scan_exclusions);
    key_lines(w, "file_scan_inclusions", s->file_scan_inclusions);

    // Parts of the window
    json_key(w, "tabs");
    json_begin_object(w);
    key_area_font(w, &s->tab_font);
    key_bool(w, "file_icons", s->tab_icons);
    key_bool(w, "git_status", s->tab_git_status);
    static const char *const close[] = {"always", "hover", "hidden"};
    key_name(w, "close_button", close, 3, s->tab_close_button);
    static const char *const close_side[] = {"right", "left"};
    key_name(w, "close_position", close_side, 2, s->tab_close_position);
    static const char *const indicator[] = {"top", "bottom", "none"};
    key_name(w, "indicator", indicator, 3, s->tab_indicator);
    json_end_object(w);
    json_key(w, "file_tree");
    json_begin_object(w);
    key_area_font(w, &s->tree_font);
    key_f32(w, "indent_size", s->tree_indent);
    key_bool(w, "indent_guides", s->tree_indent_guides);
    key_bool(w, "auto_fold_dirs", s->tree_auto_fold);
    key_bool(w, "sizes", s->tree_sizes);
    static const char *const tree_marked[] = {"off", "errors", "all"};
    key_name(w, "diagnostics", tree_marked, 3, s->tree_diagnostics);
    json_end_object(w);
    json_key(w, "tab_bar");
    json_begin_object(w);
    key_bool(w, "show", s->show_tab_bar);
    key_bool(w, "show_nav_history_buttons", s->tab_nav_buttons);
    key_bool(w, "show_tab_bar_buttons", s->tab_bar_buttons);
    json_end_object(w);
    json_key(w, "status_bar");
    json_begin_object(w);
    key_bool(w, "show", s->show_status_bar);
    key_bool(w, "meters", s->status_meters);
    key_area_font(w, &s->status_font);
    json_end_object(w);
    json_key(w, "terminal");
    json_begin_object(w);
    key_area_font(w, &s->terminal_font);
    key_f32(w, "line_height", s->terminal_line_height);
    static const char *const term_cursor[] = {"block", "bar", "underline", "hollow"};
    key_name(w, "cursor_shape", term_cursor, 4, s->terminal_cursor);
    key_u32(w, "max_scroll_history_lines", s->terminal_scrollback);
    json_end_object(w);
    json_key(w, "serial");
    json_begin_object(w);
    key_u32(w, "baud", s->serial_baud);
    static const char *const serial_enter[] = {"cr", "lf", "crlf"};
    key_name(w, "enter", serial_enter, 3, s->serial_enter);
    json_end_object(w);

    // Keystrokes
    const KeycastSettings *k = &s->keystrokes;
    static const char *const modes[] = {"commands", "modified", "all"};
    json_key(w, "keystrokes");
    json_begin_object(w);
    key_bool(w, "show", k->show);
    key_name(w, "mode", modes, 3, k->mode);
    key_name(w, "position", k_keycast_positions, KEYCAST_POSITION_COUNT, k->position);
    key_f32(w, "margin_x", k->margin_x);
    key_f32(w, "margin_y", k->margin_y);
    key_f32(w, "font_size", k->font_size);
    key_str(w, "font", k->font);
    key_f32(w, "fade_delay", k->fade_delay);
    key_f32(w, "fade_duration", k->fade_duration);
    key_f32(w, "keystroke_delay", k->keystroke_delay);
    key_bool(w, "mouse_clicks", k->mouse);
    key_color(w, "background", k->background);
    key_color(w, "text", k->text);
    json_end_object(w);

    // Modal editing
    static const char *const modal_editing[] = {"off", "vim", "helix"};
    key_name(w, "modal_editing", modal_editing, 3, s->modal_editing);
    const ModalSettings *md = &s->modal;
    json_key(w, "modal");
    json_begin_object(w);
    key_str(w, "default_mode", md->start_in_insert ? "insert" : "normal");
    key_name(w, "system_clipboard", k_modal_clipboard, 3, md->system_clipboard);
    key_bool(w, "smartcase_find", md->smartcase_find);
    key_str(w, "search", md->literal_search ? "literal" : "regex");
    key_bool(w, "substitute_global", md->substitute_global);
    key_bool(w, "relative_numbers_in_normal", md->relative_numbers_in_normal);
    key_u32(w, "highlight_yank_ms", md->highlight_yank_ms);
    json_key(w, "cursor");
    json_begin_object(w);
    for (u32 i = 0; i < MODAL_CURSOR_MODES; i++)
        key_name(w, k_modal_cursor_modes[i], k_cursor_shapes, 4, md->cursor[i]);
    json_end_object(w);
    key_bool(w, "ctrl_keys", md->ctrl_keys);
    json_end_object(w);

    // Zen mode
    const ZenSettings *z = &s->zen;
    json_key(w, "zen_mode");
    json_begin_object(w);
    key_bool(w, "hide_tab_bar", z->hide_tab_bar);
    key_bool(w, "hide_status_bar", z->hide_status_bar);
    key_bool(w, "hide_line_numbers", z->hide_line_numbers);
    key_bool(w, "center_layout", z->center_layout);
    key_u32(w, "max_width", z->max_width);
    key_bool(w, "full_screen", z->full_screen);
    json_end_object(w);

    // Accessibility
    const AccessibilitySettings *ax = &s->accessibility;
    json_key(w, "accessibility");
    json_begin_object(w);
    key_name(w, "screen_reader", k_auto_on_off, 3, ax->screen_reader);
    key_bool(w, "tab_moves_focus", ax->tab_moves_focus);
    json_key(w, "announce");
    json_begin_object(w);
    for (u32 i = 0; i < ANNOUNCE_COUNT; i++) key_bool(w, k_announce_names[i], ax->announce[i]);
    json_end_object(w);
    json_key(w, "sounds");
    json_begin_object(w);
    key_name(w, "play", k_auto_on_off, 3, ax->sounds);
    key_u32(w, "volume", ax->sound_volume);
    for (u32 i = 0; i < LINE_SOUND_COUNT; i++) key_bool(w, k_line_sound_names[i], ax->sound[i]);
    json_end_object(w);
    json_end_object(w);

    // Screen recording
    const RecordSettings *rec = &s->record;
    static const char *const encoders[] = {"auto", "ffmpeg"};
    json_key(w, "record");
    json_begin_object(w);
    key_u32(w, "fps", rec->fps);
    key_bool(w, "audio", rec->audio);
    key_str(w, "device", rec->device);
    key_str(w, "folder", rec->folder);
    key_bool(w, "cursor", rec->cursor);
    key_bool(w, "button", rec->button);
    key_name(w, "encoder", encoders, 2, rec->encoder);
    key_str(w, "ffmpeg", rec->ffmpeg);
    json_end_object(w);

    // Theme: a name, or the object of a mode.
    json_key(w, "theme");
    if (s->theme_mode == THEME_MODE_FIXED) {
        json_write_str(w, str_from_cstr(s->theme));
    } else {
        static const char *const theme_modes[] = {"system", "light", "dark"};
        json_begin_object(w);
        key_name(w, "mode", theme_modes, 3, (u8)(s->theme_mode - THEME_MODE_SYSTEM));
        key_str(w, "light", s->theme_light);
        key_str(w, "dark", s->theme_dark);
        json_end_object(w);
    }

    key_bool(w, "download_language_servers", s->download_language_servers);

    // Review
    const ReviewSettings *r = &s->review;
    json_key(w, "review");
    json_begin_object(w);
    key_str(w, "base", r->base);
    key_str(w, "base_branch", r->base_branch);
    key_u32(w, "context", r->context);
    key_bool(w, "word_diff", r->word_diff);
    key_bool(w, "ignore_whitespace", r->ignore_whitespace);
    key_bool(w, "collapse_reviewed", r->collapse_reviewed);
    key_bool(w, "file_list", r->file_list);
    key_bool(w, "comments", r->comments);
    key_bool(w, "guide", r->guide);
    key_str(w, "layout", r->split ? "split" : "unified");
    json_end_object(w);

    // Coverage
    const CoverageSettings *cov = &s->coverage;
    json_key(w, "coverage");
    json_begin_object(w);
    key_bool(w, "show", cov->show);
    json_key(w, "files");
    json_begin_array(w);
    for (u32 i = 0; i < cov->file_count && i < COVERAGE_FILES_MAX; i++)
        json_write_str(w, str_from_cstr(cov->files[i]));
    json_end_array(w);
    key_bool(w, "highlight_lines", cov->highlight_lines);
    key_bool(w, "show_in_tree", cov->show_in_tree);
    key_bool(w, "status_bar", cov->status_bar);
    key_bool(w, "branches", cov->branches);
    json_key(w, "thresholds");
    json_begin_object(w);
    key_u32(w, "warn", cov->warn);
    key_u32(w, "bad", cov->bad);
    json_end_object(w);
    json_key(w, "path_map");
    json_begin_array(w);
    for (u32 i = 0; i < cov->path_map_count && i < COVERAGE_PATH_MAP_MAX; i++) {
        json_begin_array(w);
        json_write_str(w, str_from_cstr(cov->path_map[i][0]));
        json_write_str(w, str_from_cstr(cov->path_map[i][1]));
        json_end_array(w);
    }
    json_end_array(w);
    static const char *const stale_names[] = {"dim", "hide", "show"};
    key_name(w, "stale", stale_names, 3, cov->stale);
    json_end_object(w);

    // Compare
    json_key(w, "compare");
    json_begin_object(w);
    static const char *const compare_layouts[] = {"unified", "split"};
    key_name(w, "layout", compare_layouts, ARRAY_LEN(compare_layouts), s->compare.layout);
    key_u32(w, "context", s->compare.context);
    key_bool(w, "word_diff", s->compare.word_diff);
    key_bool(w, "ignore_whitespace", s->compare.ignore_whitespace);
    json_end_object(w);

    // Telemetry
    json_key(w, "telemetry");
    json_begin_object(w);
    key_bool(w, "metrics", s->telemetry.metrics);
    key_bool(w, "diagnostics", s->telemetry.diagnostics);
    key_u32(w, "hang_ms", s->telemetry.hang_ms);
    key_bool(w, "status_bar", s->telemetry.status_bar);
    json_end_object(w);

    // Updates
    static const char *const channels[] = {"stable", "unstable", "off"};
    json_key(w, "updates");
    json_begin_object(w);
    key_name(w, "channel", channels, ARRAY_LEN(channels), s->updates.channel);
    key_str(w, "api", s->updates.api);
    json_end_object(w);

    // Containers
    const ContainersSettings *c = &s->containers;
    static const char *const actions[] = {"all", "project", "none"};
    json_key(w, "containers");
    json_begin_object(w);
    key_str(w, "host", c->host);
    key_bool(w, "stats", c->stats);
    key_u32(w, "stats_interval_ms", c->stats_interval_ms);
    key_name(w, "actions", actions, 3, c->actions);
    key_bool(w, "show_stopped", c->show_stopped);
    json_key(w, "mask_env");
    json_begin_array(w);
    for (u32 i = 0; i < c->mask_count && i < CONTAINERS_MASK_MAX; i++)
        json_write_str(w, str_from_cstr(c->mask_env[i]));
    json_end_array(w);
    json_end_object(w);

    // Kubernetes
    json_key(w, "kubernetes");
    json_begin_object(w);
    key_str(w, "kubectl", s->kubernetes.kubectl);
    key_str(w, "context", s->kubernetes.context);
    key_bool(w, "system_namespaces", s->kubernetes.system_namespaces);
    json_end_object(w);

    // Podman
    json_key(w, "podman");
    json_begin_object(w);
    key_str(w, "program", s->podman.program);
    key_str(w, "host", s->podman.host);
    json_end_object(w);

    // HTTP client
    json_key(w, "http_client");
    json_begin_object(w);
    key_u32(w, "timeout_ms", s->http_client.timeout_ms);
    key_u32(w, "max_response_mb", s->http_client.max_response_mb);
    key_str(w, "environment", s->http_client.environment);
    json_end_object(w);

    // Remote development
    json_key(w, "remote");
    json_begin_object(w);
    key_str(w, "ssh", s->remote.ssh);
    key_str(w, "docker", s->remote.docker);
    key_str(w, "host_command", s->remote.host_command);
    key_bool(w, "servers", s->remote.servers);
    json_end_object(w);

    // Python
    json_key(w, "python");
    json_begin_object(w);
    key_str(w, "interpreter", s->python.interpreter);
    key_bool(w, "activate_in_terminal", s->python.activate_in_terminal);
    json_key(w, "inspections");
    json_begin_object(w);
    key_bool(w, "unused_import", s->python.inspect_unused_import);
    key_bool(w, "unused_variable", s->python.inspect_unused_variable);
    key_bool(w, "unreachable_code", s->python.inspect_unreachable_code);
    key_bool(w, "redeclared", s->python.inspect_redeclared);
    key_bool(w, "mutable_default", s->python.inspect_mutable_default);
    key_bool(w, "none_comparison", s->python.inspect_none_comparison);
    key_bool(w, "shadowed_builtin", s->python.inspect_shadowed_builtin);
    key_bool(w, "undefined_name", s->python.inspect_undefined_name);
    json_end_object(w);
    json_end_object(w);
}

const char *settings_theme_name(const Settings *s, bool dark_system) {
    switch (s->theme_mode) {
    case THEME_MODE_SYSTEM:
        return dark_system ? s->theme_dark : s->theme_light;
    case THEME_MODE_LIGHT:
        return s->theme_light;
    case THEME_MODE_DARK:
        return s->theme_dark;
    default:
        return s->theme;
    }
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
            // null unbinds: the entry stays, with an empty action.
            Str keys = bindings->members[k].key;
            Str action = json_str(bindings->members[k].value, S(""));
            // Left out rather than cut: an action cut short is another action.
            if (keys.len >= sizeof b.keys || context.len >= sizeof b.context ||
                action.len >= sizeof b.action)
                continue;
            copy_str(b.keys, sizeof b.keys, keys);
            copy_str(b.context, sizeof b.context, context);
            copy_str(b.action, sizeof b.action, action);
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

// One Dark, mapped onto Wye's colors.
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
    [THEME_graph_background] = 0x1e2127ff,
    [THEME_graph_dot] = 0xffffff17,
    [THEME_graph_box0] = 0xe06c75ff,
    [THEME_graph_box1] = 0x98c379ff,
    [THEME_graph_box2] = 0x61afefff,
    [THEME_graph_box3] = 0xc678ddff,
    [THEME_graph_box4] = 0xe5c07bff,
    [THEME_graph_box5] = 0x56b6c2ff,
    [THEME_link_database] = 0x61afefff,
    [THEME_link_cache] = 0xf0a35eff,
    [THEME_link_broker] = 0xc678ddff,
    [THEME_link_proxy] = 0x98c379ff,
    [THEME_link_other] = 0x878a98ff,
    [THEME_container_running] = 0x98c379ff,
    [THEME_container_restarting] = 0xe5c07bff,
    [THEME_container_stopped] = 0xe06c75ff,
    [THEME_meter_cpu] = 0xe5c07bff,
    [THEME_meter_memory] = 0xc678ddff,
    // Derived, but named: tabs and the file tree brighter than the code.
    [THEME_ui_text] = 0xdce0e5ff,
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
    [THEME_graph_background] = 0xf3f4f6ff,
    [THEME_graph_dot] = 0x0000001f,
    [THEME_graph_box0] = 0xd03a3aff,
    [THEME_graph_box1] = 0x2a9d4aff,
    [THEME_graph_box2] = 0x1d6fe0ff,
    [THEME_graph_box3] = 0x7048e8ff,
    [THEME_graph_box4] = 0xb7791fff,
    [THEME_graph_box5] = 0x1098adff,
    [THEME_link_database] = 0x1d6fe0ff,
    [THEME_link_cache] = 0xe67700ff,
    [THEME_link_broker] = 0x7048e8ff,
    [THEME_link_proxy] = 0x2f9e44ff,
    [THEME_link_other] = 0x8a929bff,
    [THEME_container_running] = 0x2a9d4aff,
    [THEME_container_restarting] = 0xb7791fff,
    [THEME_container_stopped] = 0xd03a3aff,
    [THEME_meter_cpu] = 0xb7791fff,
    [THEME_meter_memory] = 0x7048e8ff,
};

// Derived colors and the color each follows, at alpha percent of its opacity. A parent comes
// before its children.
static const struct {
    u8 color, from, alpha;
} k_derived[] = {
    {THEME_ui_text, THEME_text, 100},
    {THEME_tab_bar, THEME_tab_inactive, 100},
    {THEME_tab_active_text, THEME_ui_text, 100},
    {THEME_tab_inactive_text, THEME_dim, 100},
    {THEME_tab_border, THEME_gutter_line, 100},
    {THEME_tab_indicator, THEME_accent, 100},
    {THEME_pane_divider, THEME_panel_border, 100},
    {THEME_pane_focused_border, THEME_accent, 100},
    {THEME_sidebar_border, THEME_panel_border, 100},
    {THEME_tree_indent_guide, THEME_panel_border, 100},
    {THEME_tree_selection, THEME_selection, 100},
    {THEME_tree_open_file, THEME_line_highlight, 100},
    {THEME_status_bar, THEME_panel, 100},
    {THEME_status_bar_border, THEME_gutter_line, 100},
    {THEME_status_bar_text, THEME_inlay, 100},
    {THEME_popup, THEME_panel, 100},
    {THEME_popup_border, THEME_panel_border, 100},
    {THEME_gutter_background, THEME_background, 100},
    {THEME_line_number, THEME_dim, 100},
    {THEME_line_number_active, THEME_text, 100},
    {THEME_whitespace, THEME_dim, 75},
    {THEME_wrap_guide, THEME_gutter_line, 100},
    {THEME_git_added, THEME_good, 100},
    {THEME_git_modified, THEME_warn, 100},
    {THEME_git_deleted, THEME_bad, 100},
    {THEME_coverage_covered, THEME_good, 100},
    {THEME_coverage_uncovered, THEME_bad, 100},
    {THEME_coverage_partial, THEME_warn, 100},
    {THEME_conflict_ours, THEME_good, 16},
    {THEME_conflict_theirs, THEME_accent, 16},
    {THEME_conflict_base, THEME_dim, 22},
    {THEME_diagnostic_error, THEME_bad, 100},
    {THEME_diagnostic_warning, THEME_warn, 100},
    {THEME_diagnostic_info, THEME_dim, 100},
    {THEME_diagnostic_hint, THEME_dim, 100},
    {THEME_terminal_background, THEME_background, 100},
    {THEME_terminal_foreground, THEME_text, 100},
    {THEME_terminal_ansi_black, THEME_tab_inactive, 100},
    {THEME_terminal_ansi_red, THEME_bad, 100},
    {THEME_terminal_ansi_green, THEME_good, 100},
    {THEME_terminal_ansi_yellow, THEME_warn, 100},
    {THEME_terminal_ansi_blue, THEME_accent, 100},
    {THEME_terminal_ansi_magenta, THEME_syn_keyword, 100},
    {THEME_terminal_ansi_cyan, THEME_syn_operator, 100},
    {THEME_terminal_ansi_white, THEME_text, 100},
    {THEME_terminal_ansi_bright_black, THEME_dim, 100},
    {THEME_terminal_ansi_bright_red, THEME_terminal_ansi_red, 100},
    {THEME_terminal_ansi_bright_green, THEME_terminal_ansi_green, 100},
    {THEME_terminal_ansi_bright_yellow, THEME_terminal_ansi_yellow, 100},
    {THEME_terminal_ansi_bright_blue, THEME_terminal_ansi_blue, 100},
    {THEME_terminal_ansi_bright_magenta, THEME_terminal_ansi_magenta, 100},
    {THEME_terminal_ansi_bright_cyan, THEME_terminal_ansi_cyan, 100},
    {THEME_terminal_ansi_bright_white, THEME_terminal_ansi_white, 100},
};

u32 theme_color_parent(u32 index) {
    for (usize i = 0; i < ARRAY_LEN(k_derived); i++)
        if (k_derived[i].color == index) return k_derived[i].from;
    return THEME_COLOR_COUNT;
}

void theme_resolve(ThemeSpec *t) {
    for (usize i = 0; i < ARRAY_LEN(k_derived); i++) {
        if (t->named[k_derived[i].color]) continue;
        u32 c = t->colors[k_derived[i].from];
        u32 alpha = (c & 0xff) * k_derived[i].alpha / 100;
        t->colors[k_derived[i].color] = (c & 0xffffff00u) | alpha;
    }
}

bool theme_is_dark(const ThemeSpec *t) {
    // The background's luma (Rec. 709), in thousandths of a channel: under half is dark.
    u32 c = t->colors[THEME_background];
    u32 luma = 2126 * (c >> 24) + 7152 * ((c >> 16) & 0xff) + 722 * ((c >> 8) & 0xff);
    return luma < 128 * 10000;
}

u32 theme_choices_find(const ThemeChoices *list, Str name) {
    u32 i = 0;
    while (i < list->len && !str_eq(str_from_cstr(list->items[i].name), name)) i++;
    return i;
}

bool theme_choices_add(ThemeChoices *list, Str name, ThemeOrigin origin) {
    ThemeChoice choice = {.origin = (u8)origin};
    if (!name.len || name.len >= sizeof choice.name) return false;
    // A name with a NUL in it would be another name once the settings hold it.
    if (memchr(name.ptr, 0, name.len)) return false;
    if (theme_choices_find(list, name) < list->len) return false;
    memcpy(choice.name, name.ptr, name.len);
    array_push(list, choice);
    return true;
}

void theme_choices_add_builtin(ThemeChoices *list) {
    for (u32 i = 0; theme_builtin_name(i); i++)
        theme_choices_add(list, str_from_cstr(theme_builtin_name(i)), THEME_ORIGIN_BUILTIN);
}

static int choice_by_name(const void *a, const void *b) {
    return strcmp(((const ThemeChoice *)a)->name, ((const ThemeChoice *)b)->name);
}

void theme_choices_add_files(ThemeChoices *list, const char *dir) {
    usize first = list->len;
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {
        Str name = str_from_cstr(e->d_name);
        if (e->d_name[0] == '.' || !str_ends_with(name, S(".json"))) continue;
        name.len -= 5;
        theme_choices_add(list, name, THEME_ORIGIN_FILE);
    }
    closedir(d); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    // A folder is read in no order one can count on.
    if (list->len > first) // mutate: ignore (sorting nothing changes nothing)
        qsort(list->items + first, list->len - first, sizeof *list->items, choice_by_name);
}

const char *theme_builtin_name(u32 index) {
    if (index == 0) return "wye-dark";
    if (index == 1) return "wye-light";
    return theme_palette_name(index - 2);
}

bool theme_builtin(ThemeSpec *t, Str name) {
    u32 colors[THEME_COLOR_COUNT];
    if (str_eq(name, S("wye-dark")))
        memcpy(colors, k_dark, sizeof colors);
    else if (str_eq(name, S("wye-light")))
        memcpy(colors, k_light, sizeof colors);
    else if (!theme_palette_colors(name, colors))
        return false;
    memset(t, 0, sizeof *t);
    copy_str(t->name, sizeof t->name, name);
    memcpy(t->colors, colors, sizeof t->colors);
    // The built-in tables give every color but the derived ones, which they leave at zero
    // unless they name one.
    memset(t->named, 1, sizeof t->named);
    for (usize i = 0; i < ARRAY_LEN(k_derived); i++)
        t->named[k_derived[i].color] = colors[k_derived[i].color] != 0;
    theme_resolve(t);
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
            if (c < THEME_COLOR_COUNT) {
                next->colors[c] = value;
                next->named[c] = true;
            }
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
    // What the theme a file starts from names among the derived colors is for that theme's own
    // colors: the file's derive from what it gives.
    for (usize i = 0; i < ARRAY_LEN(k_derived); i++) next.named[k_derived[i].color] = false;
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

Str config_threads_dir(Arena *arena, Str project_root) {
    Str dir = config_dir(arena);
    return str_fmt(arena, "%.*s/threads/%016llx", STR_ARG(dir),
                   (unsigned long long)str_hash(project_root));
}

Str config_extension_state_path(Arena *arena, Str extension_id, Str project_root) {
    Str dir = config_dir(arena);
    return str_fmt(arena, "%.*s/extension-state/%.*s/%016llx.json", STR_ARG(dir),
                   STR_ARG(extension_id), (unsigned long long)str_hash(project_root));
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
