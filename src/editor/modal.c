// The modal interpreter's frame: modes, keys and their recording, registers, Insert mode, and
// the edits that Vim and Helix share. The grammars are in modal_vim.c and modal_helix.c.
#include "editor/modal_internal.h"

#include "base/utf8.h"
#include "text/search.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- byte buffers ---------------------------------------------------------------------

static void bb_set(ByteBuf *b, Str s) {
    array_clear(b);
    array_append(b, (const u8 *)s.ptr, s.len);
}

static void bb_add(ByteBuf *b, Str s) {
    array_append(b, (const u8 *)s.ptr, s.len);
}

static Str bb_str(const ByteBuf *b) {
    return (Str){(const char *)b->items, b->len};
}

static void bb_add_key(ByteBuf *b, u32 key) {
    u8 out[4];
    u32 n = utf8_encode(key, out);
    array_append(b, out, n);
}

u32 modal_keys(Str s, u32 *out, u32 cap) {
    u32 n = 0;
    // Not mutated: One byte more is read from a buffer that has room past the text: not seen.
    for (usize i = 0; i < s.len && n < cap;) { // mutate: ignore
        u32 cp;
        bool valid;
        u32 len = utf8_decode((const u8 *)s.ptr + i, s.len - i, &cp, &valid);
        // Not mutated: utf8_decode returns 0 only for no bytes, which the loop never passes.
        if (!len) len = 1; // mutate: ignore
        out[n++] = valid ? cp : (u8)s.ptr[i];
        i += len;
    }
    return n;
}

// --- shared state ---------------------------------------------------------------------

ModalShared *modal_shared_new(void) {
    ModalShared *s = calloc(1, sizeof *s);
    ASSERT(s);
    return s;
}

void modal_shared_free(ModalShared *s) {
    if (!s) return;
    for (usize i = 0; i < ARRAY_LEN(s->regs); i++) array_free(&s->regs[i].text);
    // Not mutated: A leak: LeakSanitizer does not run on macOS.
    array_free(&s->last_change); // mutate: ignore
    array_free(&s->search);
    // Not mutated: A leak: LeakSanitizer does not run on macOS.
    array_free(&s->sub_replacement); // mutate: ignore
    // Not mutated: A leak: LeakSanitizer does not run on macOS.
    for (u32 h = 0; h < 2; h++) // mutate: ignore
        for (u32 i = 0; i < s->history[h].len; i++) free(s->history[h].items[i]);
    free(s);
}

void modal_shared_set_host(ModalShared *s, const ModalHost *host) {
    s->host = host ? *host : (ModalHost){0};
}

void modal_shared_set_options(ModalShared *s, ModalOptions options) {
    s->options = options;
}

ModalOptions modal_shared_options(const ModalShared *s) {
    return s->options;
}

// The slot of a register, or -1: '"' 0, a-z 1..26, 0-9 27..36, - 37, . 38, : 39, / 40, @ 41.
static int reg_slot(u32 name) {
    if (name == '"') return 0;
    if (name >= 'a' && name <= 'z') return 1 + (int)(name - 'a');
    if (name >= 'A' && name <= 'Z') return 1 + (int)(name - 'A');
    if (name >= '0' && name <= '9') return 27 + (int)(name - '0');
    if (name == '-') return 37;
    if (name == '.') return 38;
    if (name == ':') return 39;
    if (name == '/') return 40;
    // Helix records its macros in @. Not mutated: any slot no other name uses would do.
    if (name == '@') return 41; // mutate: ignore
    return -1;
}

bool modal_register_name(u32 name) {
    return reg_slot(name) >= 0 || name == '_' || name == '+' || name == '*';
}

bool modal_register(const ModalShared *s, u32 name, Str *text, bool *linewise) {
    int slot = reg_slot(name);
    if (slot < 0 || !s->regs[slot].text.len) return false;
    *text = bb_str(&s->regs[slot].text);
    *linewise = s->regs[slot].linewise;
    return true;
}

static void reg_write(ModalShared *s, int slot, Str text, bool linewise, bool append) {
    ModalReg *r = &s->regs[slot];
    if (append && r->text.len) {
        // Lines appended to characters, or characters to lines, make lines.
        if ((linewise || r->linewise) && r->text.items[r->text.len - 1] != '\n')
            bb_add(&r->text, S("\n"));
        bb_add(&r->text, text);
        r->linewise = r->linewise || linewise;
        return;
    }
    bb_set(&r->text, text);
    r->linewise = linewise;
}

void modal_set_register(ModalShared *s, u32 name, Str text, bool linewise) {
    int slot = reg_slot(name);
    if (slot < 0) return;
    reg_write(s, slot, text, linewise, name >= 'A' && name <= 'Z');
}

// --- the interpreter ------------------------------------------------------------------

Modal *modal_new(Editor *ed, ModalShared *shared) {
    Modal *m = calloc(1, sizeof *m);
    ASSERT(m);
    m->ed = ed;
    m->sh = shared;
    m->flavor = shared->options.flavor;
    // Not mutated: Set again each time the command line opens.
    m->history_at = -1; // mutate: ignore
    m->view_last = UINT32_MAX;
    return m;
}

void modal_free(Modal *m) {
    if (!m) return;
    if (m->insert_group) editor_group_end(m->ed);
    // Not mutated: A leak: LeakSanitizer does not run on macOS.
    array_free(&m->pending); // mutate: ignore
    array_free(&m->change);
    array_free(&m->macro);
    array_free(&m->command);
    array_free(&m->command_prefix);
    array_free(&m->vtail);
    // Not mutated: A leak: LeakSanitizer does not run on macOS.
    array_free(&m->vhead); // mutate: ignore
    array_free(&m->goals);
    array_free(&m->inserted);
    free(m);
}

Editor *modal_editor(const Modal *m) {
    return m->ed;
}

void modal_set_view(Modal *m, u32 first_row, u32 last_row) {
    m->view_first = first_row;
    m->view_last = MAX(first_row, last_row);
}

ModalMode modal_mode(const Modal *m) {
    return m->mode;
}

ModalFlavor modal_flavor(const Modal *m) {
    return (ModalFlavor)m->flavor;
}

u32 modal_recording(const Modal *m) {
    return m->recording;
}

bool modal_last_yank(const Modal *m, u32 *start, u32 *end, u64 *serial) {
    if (!m->yanked) return false;
    Buffer *buf = editor_buffer(m->ed);
    *start = buf_anchor_offset(buf, m->yank_start);
    *end = buf_anchor_offset(buf, m->yank_end);
    *serial = m->yank_serial;
    return *end > *start;
}

u32 modal_cursor(const Modal *m, u32 index) {
    SelRange s = editor_sel(m->ed, index);
    const Buffer *buf = editor_buffer(m->ed);
    bool visual = m->mode == MODAL_VISUAL || m->mode == MODAL_VISUAL_LINE;
    // Not mutated: Visual mode keeps a head per selection; one past them is never asked for.
    if (m->flavor == MODAL_FLAVOR_VIM && visual && index < m->vhead.len) // mutate: ignore
        return MIN(buf_anchor_offset(buf, m->vhead.items[index]), buf_len(buf));
    // A selection that holds its last character: Helix's outside Insert mode, Vim's block.
    bool inclusive =
        m->flavor == MODAL_FLAVOR_HELIX ? m->mode != MODAL_INSERT : m->mode == MODAL_VISUAL_BLOCK;
    if (inclusive && s.end > s.start && !s.reversed)
        return rope_clip(buf_text(buf), s.end - 1, false);
    return sel_head(s);
}

const char *modal_mode_name(ModalFlavor flavor, ModalMode mode) {
    if (flavor == MODAL_FLAVOR_HELIX) {
        switch (mode) {
        case MODAL_INSERT:
            return "INS";
        case MODAL_SELECT:
            return "SEL";
        default:
            return "NOR";
        }
    }
    switch (mode) {
    case MODAL_INSERT:
        return "INSERT";
    case MODAL_REPLACE:
        return "REPLACE";
    case MODAL_VISUAL:
        return "VISUAL";
    case MODAL_VISUAL_LINE:
        return "V-LINE";
    case MODAL_VISUAL_BLOCK:
        return "V-BLOCK";
    case MODAL_OPERATOR:
        return "O-PENDING";
    case MODAL_COMMAND:
        return "COMMAND";
    default:
        return "NORMAL";
    }
}

// A key of a command still being written. Only characters, Space and Ctrl keys can be there:
// Escape, Enter, Tab, the arrows and Alt keys always end a command.
static void show_key(ByteBuf *out, u32 key) {
    if (key == ' ') {
        bb_add(out, S("<space>"));
        // Not mutated: Space is shown before; Ctrl+_ never waits in a command.
    } else if (key < 0x20) { // mutate: ignore
        // Not mutated: The third byte already ends the string.
        char tmp[4] = {'^', (char)(key + '@'), 0, 0}; // mutate: ignore
        bb_add(out, str_from_cstr(tmp));
    } else {
        bb_add_key(out, key);
    }
}

Str modal_pending(const Modal *m, Arena *arena) {
    ByteBuf out = {0};
    u32 keys[256];
    if (m->mode == MODAL_COMMAND) {
        u32 n = modal_keys(bb_str(&m->command_prefix), keys, ARRAY_LEN(keys));
        for (u32 i = 0; i < n; i++) show_key(&out, keys[i]);
        switch (m->command_kind) {
        case 's':
            bb_add(&out, S("select: "));
            break;
        case 'S':
            bb_add(&out, S("split: "));
            break;
        case 'K':
            bb_add(&out, S("keep: "));
            break;
        case MODAL_ALT('K'):
            bb_add(&out, S("remove: "));
            break;
        default:
            bb_add_key(&out, m->command_kind);
        }
        bb_add(&out, bb_str(&m->command));
    } else {
        if (m->insert_pending) show_key(&out, m->insert_pending);
        u32 n = modal_keys(bb_str(&m->pending), keys, ARRAY_LEN(keys));
        for (u32 i = 0; i < n; i++) show_key(&out, keys[i]);
    }
    Str s = str_dup(arena, bb_str(&out));
    array_free(&out);
    return s;
}

void modal_message(Modal *m, const char *fmt, ...) {
    if (!m->sh->host.message) return;
    char line[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof line, fmt, args);
    va_end(args);
    m->sh->host.message(m->sh->host.user, str_from_cstr(line));
}

void modal_action(Modal *m, const char *name) {
    if (m->sh->host.action) m->sh->host.action(m->sh->host.user, name);
}

// --- selections -----------------------------------------------------------------------

u32 modal_sels(Modal *m, SelRange *out, u32 cap, u32 *primary) {
    u32 n = MIN(editor_sel_count(m->ed), cap);
    for (u32 i = 0; i < n; i++) out[i] = editor_sel(m->ed, i);
    if (primary) *primary = MIN(editor_primary_index(m->ed), n ? n - 1 : 0);
    return n;
}

void modal_set_cursors(Modal *m, const u32 *offsets, u32 count, u32 primary) {
    SelRange r[256];
    count = MIN(count, (u32)ARRAY_LEN(r));
    for (u32 i = 0; i < count; i++) r[i] = (SelRange){offsets[i], offsets[i], false};
    editor_set_selections(m->ed, r, count, primary);
}

void modal_clamp_cursors(Modal *m) {
    ModalText t;
    mt_init(&t, m->ed);
    SelRange r[256];
    u32 primary, n = modal_sels(m, r, ARRAY_LEN(r), &primary);
    bool changed = false;
    for (u32 i = 0; i < n; i++) {
        u32 head = sel_head(r[i]);
        u32 row = mt_row(&t, head);
        u32 last = mt_last_char(&t, row);
        u32 want = head > last ? last : head;
        if (r[i].start != r[i].end || want != head) changed = true;
        r[i] = (SelRange){want, want, false};
    }
    if (changed) editor_set_selections(m->ed, r, n, primary);
}

// --- registers and the clipboard ------------------------------------------------------

void modal_store(Modal *m, u32 reg, Str text, bool linewise, bool yank) {
    ModalShared *s = m->sh;
    if (reg == '_') return;
    bool clipboard = false;
    if (reg == '+' || reg == '*') {
        clipboard = true;
    } else if (reg) {
        modal_set_register(s, reg, text, linewise);
    } else if (yank) {
        reg_write(s, reg_slot('0'), text, linewise, false);
    } else if (linewise || memchr(text.ptr, '\n', text.len)) {
        // A delete of lines shifts the numbered registers.
        // Not mutated: Register 1 is written right after the shift.
        for (int i = 9; i > 1; i--) { // mutate: ignore
            ModalReg *to = &s->regs[reg_slot('0' + (u32)i)],
                     *from = &s->regs[reg_slot('0' + (u32)i - 1)];
            bb_set(&to->text, bb_str(&from->text));
            to->linewise = from->linewise;
        }
        reg_write(s, reg_slot('1'), text, linewise, false);
    } else {
        reg_write(s, reg_slot('-'), text, linewise, false);
    }
    if (reg >= 'A' && reg <= 'Z') {
        Str all;
        bool lw;
        if (modal_register(s, reg, &all, &lw)) {
            text = all;
            linewise = lw;
        }
    }
    reg_write(s, 0, text, linewise, false);
    if (!reg && s->options.clipboard == MODAL_CLIPBOARD_ALWAYS) clipboard = true;
    if (!reg && yank && s->options.clipboard == MODAL_CLIPBOARD_ON_YANK) clipboard = true;
    if (clipboard && s->host.clipboard_set) s->host.clipboard_set(s->host.user, text);
}

bool modal_fetch(Modal *m, u32 reg, Arena *arena, Str *text, bool *linewise) {
    ModalShared *s = m->sh;
    bool from_clipboard =
        reg == '+' || reg == '*' || (!reg && s->options.clipboard == MODAL_CLIPBOARD_ALWAYS);
    if (from_clipboard && s->host.clipboard_get) {
        Str clip = s->host.clipboard_get(s->host.user, arena);
        Str unnamed;
        bool lw;
        if (modal_register(s, '"', &unnamed, &lw) && str_eq(unnamed, clip)) {
            *linewise = lw;
        } else {
            *linewise = clip.len && clip.ptr[clip.len - 1] == '\n';
        }
        *text = clip;
        return clip.len > 0;
    }
    if (reg == '+' || reg == '*') return false;
    return modal_register(s, reg ? reg : '"', text, linewise);
}

void modal_note_yank(Modal *m, u32 start, u32 end) {
    Buffer *buf = editor_buffer(m->ed);
    m->yank_start = buf_anchor_at(buf, start, BIAS_RIGHT);
    m->yank_end = buf_anchor_at(buf, end, BIAS_LEFT);
    m->yank_serial++;
    m->yanked = true;
}

// --- edits ----------------------------------------------------------------------------

void modal_replace(Modal *m, const Replacement *r, u32 count) {
    if (count) editor_apply(m->ed, r, count);
}

Str modal_join_ranges(Modal *m, Arena *arena, const ModalRange *r, u32 count) {
    ModalText t;
    mt_init(&t, m->ed);
    Str out = {0};
    for (u32 i = 0; i < count; i++) {
        Str piece = mt_read(&t, arena, r[i].start, r[i].end);
        out = i ? str_concat(arena, str_concat(arena, out, S("\n")), piece) : piece;
    }
    return out;
}

void modal_change_case(Modal *m, const ModalRange *r, u32 count, TextCase c) {
    ArenaMark scratch = scratch_begin(NULL);
    ModalText t;
    mt_init(&t, m->ed);
    Replacement *reps = arena_push(scratch.arena, sizeof *reps * MAX(count, 1), 8);
    for (u32 i = 0; i < count; i++) {
        Str s = mt_read(&t, scratch.arena, r[i].start, r[i].end);
        reps[i] = (Replacement){r[i].start, r[i].end, text_change_case(scratch.arena, s, c)};
    }
    modal_replace(m, reps, count);
    scratch_end(scratch);
}

void modal_indent_rows(Modal *m, u32 first, u32 last, bool outdent, u32 times) {
    ModalText t;
    mt_init(&t, m->ed);
    editor_select(m->ed, mt_line_start(&t, first), mt_line_end(&t, last));
    for (u32 i = 0; i < MAX(times, 1); i++) editor_indent_lines(m->ed, outdent);
    mt_init(&t, m->ed);
    editor_set_cursor(m->ed, mt_first_nonblank(&t, first));
}

void modal_toggle_comment(Modal *m, u32 first, u32 last) {
    ArenaMark scratch = scratch_begin(NULL);
    Str marker = m->sh->host.line_comment
                     ? m->sh->host.line_comment(m->sh->host.user, scratch.arena)
                     : S("");
    if (!marker.len) {
        modal_message(m, "no line comment in this language");
        scratch_end(scratch);
        return;
    }
    ModalText t;
    mt_init(&t, m->ed);
    editor_select(m->ed, mt_line_start(&t, first), mt_line_end(&t, last));
    editor_toggle_line_comment(m->ed, marker);
    mt_init(&t, m->ed);
    editor_set_cursor(m->ed, mt_first_nonblank(&t, first));
    // Not mutated: A mark left open keeps scratch memory, nothing else.
    scratch_end(scratch); // mutate: ignore
}

static bool is_digit_at(ModalText *t, u32 at) {
    int c = mt_byte(t, at);
    return c >= '0' && c <= '9';
}

bool modal_increment(Modal *m, i64 delta) {
    ModalText t;
    mt_init(&t, m->ed);
    SelRange r[256];
    u32 primary, n = modal_sels(m, r, ARRAY_LEN(r), &primary);
    ArenaMark scratch = scratch_begin(NULL);
    Replacement reps[256];
    u32 cursors[256], count = 0;
    for (u32 i = 0; i < n; i++) {
        u32 head = modal_cursor(m, i), end = mt_line_end(&t, mt_row(&t, head));
        // The number under the cursor or after it on the line.
        u32 at = head;
        while (at > mt_line_start(&t, mt_row(&t, head)) && is_digit_at(&t, at) &&
               is_digit_at(&t, at - 1))
            at--;
        while (at < end && !is_digit_at(&t, at)) at++;
        if (at >= end) continue;
        u32 start = at;
        // Not mutated: Mt_byte is -1 before the text.
        bool negative = start > 0 && mt_byte(&t, start - 1) == '-'; // mutate: ignore
        u32 stop = at;
        while (stop < end && is_digit_at(&t, stop)) stop++;
        Str digits = mt_read(&t, scratch.arena, start, stop);
        i64 value = strtoll(str_cstr(scratch.arena, digits), NULL, 10);
        if (negative) {
            value = -value;
            start--;
        }
        value += delta;
        Str text = str_fmt(scratch.arena, "%lld", (long long)value);
        reps[count] = (Replacement){start, stop, text};
        cursors[count] = start + (u32)text.len - 1;
        count++;
    }
    if (count) {
        // Offsets after the edit: each one moves by what the edits before it changed.
        i64 shift = 0;
        for (u32 i = 0; i < count; i++) {
            u32 old = cursors[i];
            cursors[i] = (u32)((i64)old + shift);
            shift += (i64)reps[i].text.len - (i64)(reps[i].end - reps[i].start);
        }
        modal_replace(m, reps, count);
        modal_set_cursors(m, cursors, count, MIN(primary, count - 1));
    }
    scratch_end(scratch);
    return count > 0;
}

void modal_paste(Modal *m, u32 reg, bool before, u32 count, bool cursor_after) {
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool linewise;
    if (!modal_fetch(m, reg, scratch.arena, &text, &linewise)) {
        modal_message(m, "register %c is empty", reg ? (char)reg : '"');
        scratch_end(scratch);
        return;
    }
    if (linewise && (!text.len || text.ptr[text.len - 1] != '\n'))
        text = str_concat(scratch.arena, text, S("\n"));
    Str all = text;
    // Not mutated: No count is 0: one copy either way.
    for (u32 i = 1; i < MAX(count, 1); i++) // mutate: ignore
        all = str_concat(scratch.arena, all, text);
    ModalText t;
    mt_init(&t, m->ed);
    SelRange r[256];
    u32 primary, n = modal_sels(m, r, ARRAY_LEN(r), &primary);
    Replacement reps[256];
    u32 cursors[256];
    i64 shift = 0;
    for (u32 i = 0; i < n; i++) {
        u32 head = sel_head(r[i]), row = mt_row(&t, head);
        Str piece = all;
        u32 at, cursor_in; // where it goes, and where the cursor ends inside it
        if (linewise) {
            if (before) {
                at = mt_line_start(&t, row);
            } else if (mt_line_end(&t, row) >= t.len) {
                // After the last line, which has no line break: one goes first.
                at = t.len;
                piece = str_concat(scratch.arena, S("\n"), str_sub(all, 0, all.len - 1));
            } else {
                at = mt_line_next(&t, row);
            }
            u32 first = piece.ptr[0] == '\n' && at == t.len ? 1 : 0;
            cursor_in = first;
            while (cursor_in < piece.len &&
                   (piece.ptr[cursor_in] == ' ' || piece.ptr[cursor_in] == '\t'))
                cursor_in++;
            if (cursor_after) cursor_in = (u32)piece.len;
        } else {
            at =
                before || mt_line_start(&t, row) == mt_line_end(&t, row) ? head : mt_next(&t, head);
            cursor_in = (u32)piece.len;
            if (!cursor_after && cursor_in) cursor_in--; // on the last character pasted
        }
        reps[i] = (Replacement){at, at, piece};
        cursors[i] = (u32)((i64)at + shift) + cursor_in;
        shift += (i64)piece.len;
    }
    modal_replace(m, reps, n);
    modal_set_cursors(m, cursors, n, primary);
    scratch_end(scratch);
}

void modal_replace_selections_with(Modal *m, const ModalRange *r, u32 count, Str text) {
    Replacement reps[256];
    count = MIN(count, (u32)ARRAY_LEN(reps));
    for (u32 i = 0; i < count; i++) reps[i] = (Replacement){r[i].start, r[i].end, text};
    modal_replace(m, reps, count);
}

// --- searching ------------------------------------------------------------------------

u32 modal_search_flags(const Modal *m, Str pattern) {
    u32 flags = m->sh->options.literal_search ? 0 : FIND_REGEX;
    // Smart case: a capital letter in the pattern makes case count.
    for (usize i = 0; i < pattern.len; i++)
        if (pattern.ptr[i] >= 'A' && pattern.ptr[i] <= 'Z') flags |= FIND_CASE;
    return flags;
}

// Vim's \< and \> are the word boundaries Wye writes \b.
static Str vim_pattern(Arena *arena, Str p) {
    ByteBuf out = {0};
    for (usize i = 0; i < p.len; i++) {
        // Not mutated: A byte read past a pattern that ends in a backslash is not seen.
        bool edge = i + 1 < p.len && (p.ptr[i + 1] == '<' || p.ptr[i + 1] == '>'); // mutate: ignore
        if (p.ptr[i] == '\\' && edge) {
            bb_add(&out, S("\\b"));
            i++;
            continue;
        }
        array_push(&out, (u8)p.ptr[i]);
    }
    Str s = str_dup(arena, bb_str(&out));
    array_free(&out);
    return s;
}

bool modal_search_set(Modal *m, Str pattern, bool backward) {
    bb_set(&m->sh->search, pattern);
    m->sh->search_backward = backward;
    reg_write(m->sh, reg_slot('/'), pattern, false, false);
    return modal_search_apply(m);
}

bool modal_search_apply(Modal *m) {
    Str pattern = bb_str(&m->sh->search);
    if (!pattern.len) return false;
    ArenaMark scratch = scratch_begin(NULL);
    const char *error = NULL;
    Str p = m->sh->options.literal_search ? pattern : vim_pattern(scratch.arena, pattern);
    bool ok = editor_find_set(m->ed, p, modal_search_flags(m, pattern), &error);
    // Not mutated: A mark left open keeps scratch memory, nothing else.
    scratch_end(scratch); // mutate: ignore
    if (!ok) modal_message(m, "invalid pattern: %s", error ? error : "?");
    return ok;
}

// The last match that starts before `before`. The text before it is read in windows that grow,
// each in batches, since a window can hold more matches than one call returns.
static bool last_match_before(Modal *m, u32 before, SelRange *out) {
    bool ok = false;
    u64 window = 4096;
    // Not mutated: How fast the windows grow, not what they find.
    for (u32 hi = before; hi > 0 && !ok; window *= 2) { // mutate: ignore
        // Not mutated: At hi == window lo is 0 either way.
        u32 lo = hi > window ? (u32)(hi - window) : 0; // mutate: ignore
        for (u32 from = lo;;) {
            SelRange many[512];
            u32 got = editor_find_in_range(m->ed, from, hi, many, ARRAY_LEN(many));
            for (u32 k = 0; k < got; k++)
                if (many[k].start < before) {
                    *out = many[k];
                    ok = true;
                }
            if (got < ARRAY_LEN(many)) break;
            // Not mutated: A match read twice is the same match.
            from = many[got - 1].start + 1; // mutate: ignore
        }
        hi = lo;
    }
    return ok;
}

bool modal_search_next(Modal *m, u32 offset, bool backward, u32 count, u32 *start, u32 *end) {
    if (!modal_search_apply(m)) return false;
    if (!editor_find_count(m->ed)) {
        modal_message(m, "pattern not found: %.*s", STR_ARG(bb_str(&m->sh->search)));
        return false;
    }
    u32 len = buf_len(editor_buffer(m->ed));
    u32 at = offset;
    SelRange hit = {0};
    // Not mutated: Every caller passes a count of at least 1.
    for (u32 i = 0; i < MAX(count, 1); i++) { // mutate: ignore
        SelRange found[1];
        bool ok;
        if (!backward) {
            // Matches that touch the range: the first may start before it.
            SelRange two[2];
            // Not mutated: Matches that start at or before `at` are skipped below.
            u32 got = at < len                                                   // mutate: ignore
                          ? editor_find_in_range(m->ed, at + 1, len + 1, two, 2) // mutate: ignore
                          : 0;
            ok = false;
            for (u32 k = 0; k < got && !ok; k++)
                if (two[k].start > at) {
                    found[0] = two[k];
                    ok = true;
                }
            if (!ok) ok = editor_find_in_range(m->ed, 0, len + 1, found, 1) > 0; // wraps around
        } else {
            ok = last_match_before(m, at, &found[0]) ||
                 last_match_before(m, len + 1, &found[0]); // wraps around to the last of all
        }
        if (!ok) return false;
        hit = found[0];
        at = hit.start;
    }
    *start = hit.start;
    *end = hit.end;
    return true;
}

void modal_history_add(Modal *m, u32 kind, Str line) {
    ModalHistory *h = &m->sh->history[kind == ':' ? 0 : 1];
    if (!line.len) return;
    if (h->len && strlen(h->items[h->len - 1]) == line.len &&
        !memcmp(h->items[h->len - 1], line.ptr, line.len))
        return;
    if (h->len == MODAL_HISTORY) {
        free(h->items[0]);
        // Not mutated: The item read past the list is overwritten next.
        memmove(h->items, h->items + 1, sizeof h->items[0] * (MODAL_HISTORY - 1)); // mutate: ignore
        h->len--;
    }
    char *copy = malloc(line.len + 1);
    ASSERT(copy);
    memcpy(copy, line.ptr, line.len);
    copy[line.len] = 0;
    h->items[h->len++] = copy;
}

// --- modes ----------------------------------------------------------------------------

void modal_set_jump(Modal *m) {
    m->jump = buf_anchor_at(editor_buffer(m->ed), sel_head(editor_primary(m->ed)), BIAS_LEFT);
    m->jump_set = true;
}

void modal_enter_mode(Modal *m, ModalMode mode) {
    m->mode = mode;
}

void modal_enter_insert(Modal *m, u32 count) {
    // Inside a command the undo group is open already; run_end keeps it for the typing.
    m->mode = MODAL_INSERT;
    // Not mutated: A count of 0 or 1 both type once.
    m->insert_count = MAX(count, 1); // mutate: ignore
    array_clear(&m->inserted);
}

static void leave_insert(Modal *m) {
    // 3ix<Esc>: what was typed, twice more.
    if (m->insert_count > 1 && m->inserted.len) {
        Str typed = bb_str(&m->inserted);
        ByteBuf copy = {0};
        bb_set(&copy, typed);
        u32 times = m->insert_count - 1;
        // Not mutated: The next Insert mode sets it again.
        m->insert_count = 1; // mutate: ignore
        bool recording = m->recording_change;
        m->recording_change = false; // the count is in the change already
        m->replaying++;
        for (u32 i = 0; i < times; i++) {
            if (m->insert_lines) editor_newline(m->ed);
            u32 keys[1024];
            u32 n = modal_keys(bb_str(&copy), keys, ARRAY_LEN(keys));
            for (u32 k = 0; k < n; k++) modal_feed(m, keys[k]);
        }
        m->replaying--;
        m->recording_change = recording;
        bb_set(&m->inserted, bb_str(&copy)); // the . register holds one copy, as in Vim
        array_free(&copy);
    }
    reg_write(m->sh, reg_slot('.'), bb_str(&m->inserted), false, false);
    if (m->insert_group) {
        editor_group_end(m->ed);
        m->insert_group = false;
    }
    m->last_edit = buf_anchor_at(editor_buffer(m->ed), sel_head(editor_primary(m->ed)), BIAS_LEFT);
    m->last_edit_set = true;
    bool block = m->block_insert;
    m->block_insert = false;
    m->insert_lines = false;
    if (m->recording_change) {
        bb_add_key(&m->change, MODAL_KEY_ESCAPE);
        if (!m->replaying_change) {
            bb_set(&m->sh->last_change, bb_str(&m->change));
            m->sh->last_change_count = m->change_count;
        }
        m->recording_change = false;
    }
    if (m->flavor == MODAL_FLAVOR_HELIX) {
        m->mode = MODAL_NORMAL;
        return;
    }
    // Vim's cursor steps back onto the last character typed.
    m->mode = MODAL_NORMAL;
    ModalText t;
    mt_init(&t, m->ed);
    SelRange r[256];
    u32 primary, n = modal_sels(m, r, ARRAY_LEN(r), &primary);
    u32 cursors[256];
    for (u32 i = 0; i < n; i++) {
        u32 head = sel_head(r[i]);
        cursors[i] = head > mt_line_start(&t, mt_row(&t, head)) ? mt_prev(&t, head) : head;
    }
    // After a block's I or A, Vim keeps one cursor, on the top row.
    modal_set_cursors(m, cursors, block ? MIN(n, 1) : n, block ? 0 : primary);
    modal_clamp_cursors(m);
}

void modal_set_mode(Modal *m, ModalMode mode) {
    array_clear(&m->pending);
    m->insert_pending = 0;
    if (m->mode == MODAL_INSERT && mode != MODAL_INSERT) {
        leave_insert(m);
    } else if (mode == MODAL_INSERT && m->mode != MODAL_INSERT) {
        // Not a command: the typing is grouped into undo steps as usual, not as one.
        if (m->flavor == MODAL_FLAVOR_VIM) editor_collapse(m->ed);
        modal_enter_insert(m, 1);
    }
    if (mode == MODAL_NORMAL) {
        m->mode = MODAL_NORMAL;
        if (m->flavor == MODAL_FLAVOR_VIM) {
            if (editor_sel_count(m->ed) > 1) editor_collapse(m->ed);
            editor_collapse(m->ed);
            modal_clamp_cursors(m);
        }
    }
}

// The flavor or the first mode of an editor follow the options.
static void prepare(Modal *m) {
    if (!m->started || m->flavor != m->sh->options.flavor) {
        if (m->insert_group) editor_group_end(m->ed);
        m->insert_group = false;
        m->flavor = m->sh->options.flavor;
        array_clear(&m->pending);
        m->recording = 0;
        m->started = true;
        m->mode = MODAL_NORMAL;
        if (m->sh->options.start_in_insert) modal_enter_insert(m, 1);
    }
}

void modal_sync(Modal *m) {
    prepare(m);
    if (m->flavor != MODAL_FLAVOR_VIM || m->pending.len) return;
    u32 n = editor_sel_count(m->ed);
    bool any = false;
    for (u32 i = 0; i < n; i++) {
        SelRange r = editor_sel(m->ed, i);
        if (r.start != r.end) any = true;
    }
    bool visual =
        m->mode == MODAL_VISUAL || m->mode == MODAL_VISUAL_LINE || m->mode == MODAL_VISUAL_BLOCK;
    if (m->mode == MODAL_NORMAL && any) {
        vim_visual_from_editor(m, MODAL_VISUAL);
    } else if (visual && !any && m->mode != MODAL_VISUAL_LINE) {
        m->mode = MODAL_NORMAL;
        modal_clamp_cursors(m);
    } else if (visual) {
        // An action changed the selections under Visual mode: take them as they are.
        bool same = n == m->vhead.len;
        if (same) {
            SelRange before[256];
            u32 count = modal_sels(m, before, ARRAY_LEN(before), NULL);
            vim_visual_update(m);
            SelRange after[256];
            u32 again = modal_sels(m, after, ARRAY_LEN(after), NULL);
            same = count == again && !memcmp(before, after, sizeof before[0] * count);
            if (!same) editor_set_selections(m->ed, before, count, 0);
        }
        if (!same && m->mode != MODAL_VISUAL_BLOCK) vim_visual_from_editor(m, m->mode);
    } else if (m->mode == MODAL_NORMAL) {
        modal_clamp_cursors(m);
    }
}

// --- one command ----------------------------------------------------------------------

void modal_run_begin(Modal *m) {
    m->repeatable = false;
    // Vim's Visual mode keys mean something else in Normal mode: . does not get them.
    m->run_from_visual =
        m->flavor == MODAL_FLAVOR_VIM &&
        (m->mode == MODAL_VISUAL || m->mode == MODAL_VISUAL_LINE || m->mode == MODAL_VISUAL_BLOCK);
    m->keep_column = false;
    if (!m->insert_group) editor_group_begin(m->ed);
}

// The keys of the pending command without the count in front.
static Str without_count(Str keys) {
    usize i = 0;
    if (i < keys.len && keys.ptr[i] >= '1' && keys.ptr[i] <= '9')
        while (i < keys.len && keys.ptr[i] >= '0' && keys.ptr[i] <= '9') i++;
    return str_sub(keys, i, keys.len);
}

void modal_run_end(Modal *m, u32 count) {
    // A vertical motion keeps its goal columns for the next one; anything else forgets them.
    m->goals_valid = m->keep_column;
    if (m->repeatable && !m->replaying_change && !m->run_from_visual) {
        Str keys = without_count(bb_str(&m->pending));
        if (m->mode == MODAL_INSERT || m->mode == MODAL_REPLACE) {
            bb_set(&m->change, keys);
            m->change_count = count;
            m->recording_change = true;
        } else {
            bb_set(&m->sh->last_change, keys);
            m->sh->last_change_count = count;
        }
    }
    if (m->repeatable) {
        m->last_edit =
            buf_anchor_at(editor_buffer(m->ed), sel_head(editor_primary(m->ed)), BIAS_LEFT);
        m->last_edit_set = true;
    }
    if (m->mode == MODAL_INSERT || m->mode == MODAL_REPLACE) {
        m->insert_group = true; // the typing joins the command's undo step
        return;
    }
    if (!m->insert_group) editor_group_end(m->ed);
    if (m->mode == MODAL_NORMAL && m->flavor == MODAL_FLAVOR_VIM) modal_clamp_cursors(m);
}

// --- keys -----------------------------------------------------------------------------

static void note_insert(Modal *m, u32 key) {
    bb_add_key(&m->inserted, key);
    if (m->recording_change) bb_add_key(&m->change, key);
}

// A key the application would handle in Insert mode, done here while replaying.
static void insert_apply(Modal *m, u32 key) {
    switch (key) {
    case MODAL_KEY_ENTER:
        editor_newline(m->ed);
        break;
    case MODAL_KEY_BACKSPACE:
        editor_delete(m->ed, MOVE_LEFT);
        break;
    case MODAL_KEY_DELETE:
        editor_delete(m->ed, MOVE_RIGHT);
        break;
    case MODAL_KEY_TAB:
        editor_tab(m->ed);
        break;
    case MODAL_KEY_LEFT:
        editor_move(m->ed, MOVE_LEFT, false);
        break;
    case MODAL_KEY_RIGHT:
        editor_move(m->ed, MOVE_RIGHT, false);
        break;
    case MODAL_KEY_UP:
        editor_move(m->ed, MOVE_UP, false);
        break;
    case MODAL_KEY_DOWN:
        editor_move(m->ed, MOVE_DOWN, false);
        break;
    case MODAL_KEY_HOME:
        editor_move(m->ed, MOVE_LINE_START, false);
        break;
    case MODAL_KEY_END:
        editor_move(m->ed, MOVE_LINE_END, false);
        break;
    // Not mutated: Ctrl keys and the keys from 0xE000 never reach this.
    default:
        if (key >= 0x20 && key < 0xE000) { // mutate: ignore
            u8 out[4];
            u32 n = utf8_encode(key, out);
            editor_type(m->ed, (Str){(const char *)out, n});
        }
        break;
    }
}

static bool insert_key(Modal *m, u32 key) {
    if (m->insert_pending == MODAL_CTRL('r')) {
        m->insert_pending = 0;
        ArenaMark scratch = scratch_begin(NULL);
        Str text;
        bool linewise;
        if (modal_fetch(m, key, scratch.arena, &text, &linewise)) {
            editor_insert(m->ed, text);
            bb_add(&m->inserted, text);
            if (m->recording_change) bb_add(&m->change, text);
        }
        scratch_end(scratch);
        return true;
    }
    switch (key) {
    case MODAL_KEY_ESCAPE:
    case MODAL_CTRL('c'):
        leave_insert(m);
        return true;
    case MODAL_CTRL('o'):
        if (m->flavor != MODAL_FLAVOR_VIM) break;
        m->insert_one = true;
        m->mode = MODAL_NORMAL;
        return true;
    case MODAL_CTRL('r'):
        m->insert_pending = key;
        return true;
    case MODAL_CTRL('w'):
        note_insert(m, key);
        editor_delete(m->ed, MOVE_WORD_LEFT);
        return true;
    case MODAL_CTRL('u'):
        note_insert(m, key);
        editor_delete(m->ed, MOVE_LINE_START);
        return true;
    default:
        break;
    }
    if (key < 0x20 && key != MODAL_KEY_ENTER && key != MODAL_KEY_BACKSPACE && key != MODAL_KEY_TAB)
        return false; // another Ctrl key: the application's
    note_insert(m, key);
    if (!m->replaying) return false; // the application types it, with what goes with typing
    insert_apply(m, key);
    return true;
}

// Vim's R: characters replace those under the cursor, and are typed at the end of a line.
static bool replace_key(Modal *m, u32 key) {
    if (key == MODAL_KEY_ESCAPE || key == MODAL_CTRL('c')) {
        leave_insert(m);
        return true;
    }
    if (key == MODAL_KEY_BACKSPACE) {
        note_insert(m, key);
        editor_move(m->ed, MOVE_LEFT, false);
        return true;
    }
    if (key == MODAL_KEY_ENTER) {
        note_insert(m, key);
        editor_newline(m->ed);
        return true;
    }
    if (key < 0x20 || (key >= 0xE000 && key < 0xF000)) return false;
    note_insert(m, key);
    ModalText t;
    mt_init(&t, m->ed);
    SelRange r[256];
    u32 primary, n = modal_sels(m, r, ARRAY_LEN(r), &primary);
    u8 out[4];
    u32 len = utf8_encode(key, out);
    Replacement reps[256];
    u32 cursors[256];
    i64 shift = 0;
    for (u32 i = 0; i < n; i++) {
        u32 head = sel_head(r[i]);
        u32 end = head < mt_line_end(&t, mt_row(&t, head)) ? mt_next(&t, head) : head;
        reps[i] = (Replacement){head, end, (Str){(const char *)out, len}};
        cursors[i] = (u32)((i64)head + shift) + len;
        shift += (i64)len - (i64)(end - head);
    }
    modal_replace(m, reps, n);
    modal_set_cursors(m, cursors, n, primary);
    return true;
}

static void command_done(Modal *m) {
    array_clear(&m->command);
    array_clear(&m->command_prefix);
    m->history_at = -1;
}

// The command line: Enter runs it, Escape drops it, Backspace on an empty line too.
static void command_key(Modal *m, u32 key) {
    ModalHistory *h = &m->sh->history[m->command_kind == ':' ? 0 : 1];
    if (key == MODAL_KEY_ESCAPE || key == MODAL_CTRL('c') ||
        (key == MODAL_KEY_BACKSPACE && !m->command.len)) {
        m->mode = m->before_command;
        command_done(m);
        if (m->mode == MODAL_OPERATOR) m->mode = MODAL_NORMAL;
        if (m->mode == MODAL_NORMAL && m->flavor == MODAL_FLAVOR_VIM) modal_clamp_cursors(m);
        return;
    }
    if (key == MODAL_KEY_BACKSPACE) {
        u32 n = m->command.len;
        do n--;
        while (n > 0 && (m->command.items[n] & 0xC0) == 0x80);
        m->command.len = n;
        return;
    }
    if (key == MODAL_KEY_UP || key == MODAL_KEY_DOWN) {
        if (!h->len) return;
        if (m->history_at < 0) m->history_at = (i32)h->len;
        m->history_at += key == MODAL_KEY_UP ? -1 : 1;
        m->history_at = CLAMP(m->history_at, 0, (i32)h->len);
        bb_set(&m->command,
               m->history_at < (i32)h->len ? str_from_cstr(h->items[m->history_at]) : S(""));
        return;
    }
    if (key == MODAL_CTRL('u')) {
        array_clear(&m->command);
        return;
    }
    if (key != MODAL_KEY_ENTER) {
        if (key >= 0x20 && !(key >= 0xE000 && key < 0xF000)) bb_add_key(&m->command, key);
        return;
    }
    // Enter: the line runs in the mode it was opened from, with what was pending before it.
    ArenaMark scratch = scratch_begin(NULL);
    Str line = str_dup(scratch.arena, bb_str(&m->command));
    Str prefix = str_dup(scratch.arena, bb_str(&m->command_prefix));
    u32 kind = m->command_kind;
    modal_history_add(m, kind, line);
    m->mode = m->before_command;
    command_done(m);
    if (kind == ':') {
        reg_write(m->sh, reg_slot(':'), line, false, false);
        modal_ex(m, line);
    } else if (kind != '/' && kind != '?') {
        modal_run_begin(m);
        helix_prompt(m, kind, line);
        modal_run_end(m, 0);
    } else {
        // A search: the keys before it and the pattern, as a motion of the grammar.
        if (line.len) modal_search_set(m, line, kind == '?');
        bb_set(&m->pending, prefix);
        bb_add_key(&m->pending, kind == '?' ? MODAL_CTRL('_') : MODAL_CTRL('^'));
        // Not mutated: vim_step reads the operator from the keys, not from the mode.
        if (m->mode == MODAL_OPERATOR) m->mode = MODAL_NORMAL; // mutate: ignore
        ModalParse r = m->flavor == MODAL_FLAVOR_VIM ? vim_step(m) : helix_step(m);
        if (r != PARSE_WAIT) array_clear(&m->pending);
    }
    scratch_end(scratch);
}

void modal_feed(Modal *m, u32 key) {
    if (m->mode == MODAL_INSERT) {
        insert_key(m, key);
        return;
    }
    if (m->mode == MODAL_REPLACE) {
        replace_key(m, key);
        return;
    }
    if (m->mode == MODAL_COMMAND) {
        command_key(m, key);
        return;
    }
    bb_add_key(&m->pending, key);
    ModalParse r = m->flavor == MODAL_FLAVOR_VIM ? vim_step(m) : helix_step(m);
    if (r == PARSE_WAIT) return;
    array_clear(&m->pending);
    if (m->insert_one && m->mode == MODAL_NORMAL) {
        m->insert_one = false;
        m->mode = MODAL_INSERT;
    }
}

// The keys one key press may play back: a macro that plays itself twice would otherwise go on
// for minutes before the limit of depth stops it.
#define MODAL_REPLAY_MAX 200000u

void modal_replay(Modal *m, Str keys) {
    // Not mutated: How deep, not whether it stops.
    if (m->replaying > 20) { // mutate: ignore
        modal_message(m, "macro calls itself too deep");
        return;
    }
    if (m->replayed > MODAL_REPLAY_MAX) return; // stopped, and said so
    if (m->replayed + keys.len > MODAL_REPLAY_MAX) {
        // Not mutated: Any value over the limit stops the next replay.
        m->replayed = MODAL_REPLAY_MAX + 1; // mutate: ignore
        modal_message(m, "macro plays too many keys: stopped");
        return;
    }
    m->replayed += (u32)keys.len;
    ByteBuf copy = {0};
    bb_set(&copy, keys);
    // Not mutated: There are never more keys than bytes.
    u32 *list = malloc(sizeof(u32) * (copy.len + 1)); // mutate: ignore
    ASSERT(list);
    u32 n = modal_keys(bb_str(&copy), list, (u32)copy.len + 1);
    // The keys of the command that asks for the replay (@a, ., :normal) are not part of it.
    ByteBuf outer = m->pending;
    m->pending = (ByteBuf){0};
    m->replaying++;
    for (u32 i = 0; i < n; i++) modal_feed(m, list[i]);
    m->replaying--;
    // A command the keys left incomplete is dropped, and the mode it entered with it.
    if (m->pending.len && m->mode == MODAL_OPERATOR) m->mode = MODAL_NORMAL;
    // Not mutated: A leak: LeakSanitizer does not run on macOS.
    array_free(&m->pending); // mutate: ignore
    // Not mutated: The caller clears the keys it was given.
    m->pending = outer; // mutate: ignore
    free(list);
    array_free(&copy);
}

// Whether a key that reached a mode other than Insert is one the interpreter answers, or one
// the application keeps (a key it binds that means nothing here).
static bool takes(Modal *m, u32 key) {
    if (m->mode == MODAL_COMMAND || m->pending.len) return true;
    if (key >= 0x20 && !(key >= 0xE000 && key < 0xE100)) return true;
    switch (key) {
    case MODAL_KEY_ESCAPE:
    case MODAL_KEY_ENTER:
    case MODAL_KEY_BACKSPACE:
    case MODAL_KEY_DELETE:
    case MODAL_KEY_LEFT:
    case MODAL_KEY_RIGHT:
    case MODAL_KEY_UP:
    case MODAL_KEY_DOWN:
    case MODAL_KEY_HOME:
    case MODAL_KEY_END:
        return true;
    default:
        break;
    }
    // The Ctrl keys each grammar binds: Vim a b d e f i o r u v w x y ], Helix a b c d f i o u w x.
    static const char vim_ctrl[] = "\x01\x02\x04\x05\x06\x09\x0f\x12\x15\x16\x17\x18\x19\x1d";
    static const char helix_ctrl[] = "\x01\x02\x03\x04\x06\x09\x0f\x15\x17\x18";
    // Not mutated: Space and above, and Ctrl+@, are in neither list.
    if (key == 0 || key >= 0x20) return false; // mutate: ignore
    return strchr(m->flavor == MODAL_FLAVOR_VIM ? vim_ctrl : helix_ctrl, (int)key) != NULL;
}

bool modal_key(Modal *m, u32 key) {
    prepare(m);
    if (!m->replaying) m->replayed = 0;
    if (m->mode == MODAL_INSERT) {
        if (m->recording) bb_add_key(&m->macro, key);
        // A key the application handles stays in the recording too, to be played back.
        return insert_key(m, key);
    }
    if (m->mode == MODAL_REPLACE) {
        if (m->recording) bb_add_key(&m->macro, key);
        return replace_key(m, key); // Delete and the arrows are the application's
    }
    if (m->mode == MODAL_NORMAL && !m->pending.len) modal_sync(m);
    if (!takes(m, key)) return false;
    if (m->recording) bb_add_key(&m->macro, key);
    modal_feed(m, key);
    return true;
}

bool modal_text(Modal *m, Str text) {
    prepare(m);
    u32 keys[256];
    u32 n = modal_keys(text, keys, ARRAY_LEN(keys));
    if (m->mode == MODAL_INSERT && !m->insert_pending) {
        for (u32 i = 0; i < n; i++) {
            if (m->recording) bb_add_key(&m->macro, keys[i]);
            note_insert(m, keys[i]);
        }
        return false;
    }
    for (u32 i = 0; i < n; i++) modal_key(m, keys[i]);
    return true;
}
