// term: escape sequence parser and cell grid.
//
// The parser follows Paul Williams' DEC-compatible state machine, simplified:
// 8-bit C1 controls are not recognised because the stream is UTF-8, and the
// CSI sub-states are folded into one state with an "ignore" flag.
#include "term/term.h"
#include "term/sixel.h"

#include "base/arena.h"
#include "base/base64.h"
#include "base/inflate.h"
#include "base/png.h"
#include "base/regex.h"
#include "base/utf8.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#define TERM_MAX_DIM 4096u
#define TERM_MAX_SCROLLBACK (1u << 20)
#define TERM_MAX_PARAMS 32u
#define TERM_PARAM_LIMIT 65535u
#define TERM_OSC_MAX 1024u
#define TERM_TAB 8u
#define TERM_STRING_MAX MB(32)     // of a DCS or APC string: a sixel picture, a kitty chunk
#define TERM_KITTY_MAX MB(96)      // of a kitty picture's data sent in chunks
#define TERM_IMAGE_MEMORY MB(256)  // the pixels of every picture together
#define TERM_IMAGE_TIDY MB(32)     // past this, or after TERM_IMAGE_TIDY_EVERY pictures, what
#define TERM_IMAGE_TIDY_EVERY 64u  // no cell names any more is looked for and let go
#define TERM_IMAGE_MAX_SIDE 4096u  // of one picture, in pixels
#define TERM_IMAGE_SLOTS 4096u     // pictures kept at once
#define TERM_PLACEMENTS 65535u     // pictures shown at once: TermCell.image is 16 bits
#define TERM_IMAGE_MAX_CELLS 1024u // of a picture's side, in cells
#define TERM_NONE UINT32_MAX

// The pixels of a picture. A kitty picture keeps its id, by which it is shown again.
typedef struct Image {
    u8 *rgba; // NULL for a free slot
    u32 w, h;
    u64 serial;
    u32 kitty_id;
    bool live; // named by a cell, when last looked
} Image;

// A picture laid over cells, which name it by its index + 1. Its cells may scroll far away
// from the picture's slot being reused: the serial says whether it is still the same.
typedef struct Placement {
    u32 image; // TERM_NONE for a free slot
    u64 serial;
    f32 cols, rows;
    bool live;
} Placement;

// What a kitty graphics command says, its keys with their defaults.
typedef struct KittyCmd {
    char action, medium, compression, del;
    u32 format, id, placement, width, height, cols, rows, quiet;
    bool more, stay; // m=1; C=1, the cursor does not move
} KittyCmd;

typedef struct Line {
    TermCell *cells;
    bool wrapped; // autowrap continued this line on the next one
} Line;

typedef struct Pen {
    TermColor fg, bg;
    u8 attrs;
} Pen;

typedef struct SavedCursor {
    u32 x, y;
    Pen pen;
    u8 g[2];
    u8 gl;
    bool origin, wrap_pending;
} SavedCursor;

enum {
    ST_GROUND,
    ST_ESC,
    ST_CSI,
    ST_OSC,
    ST_STR,     // DCS, SOS, PM, APC: skipped up to the terminator
    ST_STR_ESC, // ESC seen inside a string, maybe the start of ST
};

struct Term {
    u32 cols, rows;
    Line *screen[2]; // 0 main, 1 alternate
    Line *lines;     // the active screen
    bool on_alt;

    // Ring of lines scrolled off the main screen; sb_head is the oldest.
    Line *sb;
    u32 sb_cap, sb_head, sb_count;

    u32 cx, cy;
    // The cursor sits on the last column after printing there; the wrap only
    // happens when the next character arrives.
    bool wrap_pending;
    Pen pen;
    u8 g[2]; // 1 when the set is DEC special graphics
    u8 gl;
    SavedCursor saved[2]; // one per screen
    u32 top, bot;         // scroll region, rows [top, bot)
    bool origin, autowrap, insert, cursor_visible;
    bool app_cursor, bracketed, mouse_sgr, focus_events;
    u32 paste_asks; // how many times bracketed paste was asked for
    u32 mouse_mode;
    u32 cursor_shape;
    u8 *tabs; // one flag per column

    u8 state;
    bool str_is_osc;
    bool csi_ignore;
    u8 priv; // CSI private marker (< = > ?) or 0
    u8 inter;
    u8 n_inter;
    u16 params[TERM_MAX_PARAMS];
    bool is_sub[TERM_MAX_PARAMS]; // parameter was introduced by ':'
    u32 np;
    u8 osc[TERM_OSC_MAX];
    u32 osc_len;

    // Streaming UTF-8 decoder: bytes still expected and the range allowed for
    // the next one (which is what rejects overlongs and surrogates).
    u32 u_cp;
    u8 u_need, u_lo, u_hi;

    u32 last_cp; // for REP
    u64 generation;
    TermCallbacks cb;

    // DCS and APC strings, kept for pictures: 'P' or '_', 0 for one skipped.
    u8 str_kind;
    bool str_full; // longer than TERM_STRING_MAX: dropped whole
    ByteBuf str;
    Array(Image) images;
    Array(Placement) placements;
    usize image_bytes;
    u64 image_serial;
    u32 images_untidy; // pictures added since what is unused was last let go
    u32 cell_w, cell_h;
    // A kitty picture sent in chunks: the keys of its first, and the data so far.
    bool kitty_more;
    KittyCmd kitty_first;
    ByteBuf kitty_data;
};

// ---------------------------------------------------------------------------
// Character widths

typedef struct Range {
    u32 lo, hi;
} Range;

// Combining marks, zero-width format characters and variation selectors.
static const Range k_zero[] = {
    {0x0300, 0x036F}, {0x0483, 0x0489}, {0x0591, 0x05BD},   {0x05BF, 0x05BF},   {0x05C1, 0x05C2},
    {0x05C4, 0x05C5}, {0x05C7, 0x05C7}, {0x0610, 0x061A},   {0x064B, 0x065F},   {0x0670, 0x0670},
    {0x06D6, 0x06DC}, {0x06DF, 0x06E4}, {0x06E7, 0x06E8},   {0x06EA, 0x06ED},   {0x0711, 0x0711},
    {0x0730, 0x074A}, {0x07A6, 0x07B0}, {0x07EB, 0x07F3},   {0x0816, 0x082D},   {0x0859, 0x085B},
    {0x08D3, 0x08E1}, {0x08E3, 0x0902}, {0x093A, 0x093A},   {0x093C, 0x093C},   {0x0941, 0x0948},
    {0x094D, 0x094D}, {0x0951, 0x0957}, {0x0962, 0x0963},   {0x0981, 0x0981},   {0x09BC, 0x09BC},
    {0x09C1, 0x09C4}, {0x09CD, 0x09CD}, {0x0A01, 0x0A02},   {0x0A3C, 0x0A3C},   {0x0A41, 0x0A4D},
    {0x0A81, 0x0A82}, {0x0ABC, 0x0ABC}, {0x0AC1, 0x0AC8},   {0x0ACD, 0x0ACD},   {0x0B3C, 0x0B3C},
    {0x0B41, 0x0B44}, {0x0B4D, 0x0B4D}, {0x0BCD, 0x0BCD},   {0x0C3E, 0x0C40},   {0x0C46, 0x0C4D},
    {0x0CBC, 0x0CBC}, {0x0CCC, 0x0CCD}, {0x0D41, 0x0D44},   {0x0D4D, 0x0D4D},   {0x0DCA, 0x0DCA},
    {0x0DD2, 0x0DD6}, {0x0E31, 0x0E31}, {0x0E34, 0x0E3A},   {0x0E47, 0x0E4E},   {0x0EB1, 0x0EB1},
    {0x0EB4, 0x0EBC}, {0x0EC8, 0x0ECD}, {0x0F18, 0x0F19},   {0x0F35, 0x0F35},   {0x0F37, 0x0F37},
    {0x0F39, 0x0F39}, {0x0F71, 0x0F7E}, {0x0F80, 0x0F84},   {0x0F86, 0x0F87},   {0x0F8D, 0x0FBC},
    {0x102D, 0x1030}, {0x1032, 0x1037}, {0x1039, 0x103A},   {0x103D, 0x103E},   {0x135D, 0x135F},
    {0x17B4, 0x17B5}, {0x17B7, 0x17BD}, {0x17C6, 0x17C6},   {0x17C9, 0x17D3},   {0x180B, 0x180F},
    {0x1AB0, 0x1ACE}, {0x1B00, 0x1B03}, {0x1B34, 0x1B34},   {0x1B36, 0x1B3A},   {0x1DC0, 0x1DFF},
    {0x200B, 0x200F}, {0x202A, 0x202E}, {0x2060, 0x2064},   {0x20D0, 0x20F0},   {0x2CEF, 0x2CF1},
    {0x2DE0, 0x2DFF}, {0x302A, 0x302D}, {0x3099, 0x309A},   {0xA66F, 0xA672},   {0xA674, 0xA67D},
    {0xA69E, 0xA69F}, {0xA6F0, 0xA6F1}, {0xA8E0, 0xA8F1},   {0xFB1E, 0xFB1E},   {0xFE00, 0xFE0F},
    {0xFE20, 0xFE2F}, {0xFEFF, 0xFEFF}, {0x1F3FB, 0x1F3FF}, {0xE0001, 0xE007F}, {0xE0100, 0xE01EF},
};

// East Asian wide and fullwidth characters, and emoji drawn double width.
static const Range k_wide[] = {
    {0x1100, 0x115F},   {0x231A, 0x231B},   {0x2329, 0x232A},   {0x23E9, 0x23EC},
    {0x23F0, 0x23F0},   {0x23F3, 0x23F3},   {0x25FD, 0x25FE},   {0x2614, 0x2615},
    {0x2648, 0x2653},   {0x267F, 0x267F},   {0x2693, 0x2693},   {0x26A1, 0x26A1},
    {0x26AA, 0x26AB},   {0x26BD, 0x26BE},   {0x26C4, 0x26C5},   {0x26CE, 0x26CE},
    {0x26D4, 0x26D4},   {0x26EA, 0x26EA},   {0x26F2, 0x26F3},   {0x26F5, 0x26F5},
    {0x26FA, 0x26FA},   {0x26FD, 0x26FD},   {0x2705, 0x2705},   {0x270A, 0x270B},
    {0x2728, 0x2728},   {0x274C, 0x274C},   {0x274E, 0x274E},   {0x2753, 0x2755},
    {0x2757, 0x2757},   {0x2795, 0x2797},   {0x27B0, 0x27B0},   {0x27BF, 0x27BF},
    {0x2B1B, 0x2B1C},   {0x2B50, 0x2B50},   {0x2B55, 0x2B55},   {0x2E80, 0x303E},
    {0x3041, 0x33FF},   {0x3400, 0x4DBF},   {0x4E00, 0x9FFF},   {0xA000, 0xA4CF},
    {0xA960, 0xA97F},   {0xAC00, 0xD7A3},   {0xF900, 0xFAFF},   {0xFE10, 0xFE19},
    {0xFE30, 0xFE6F},   {0xFF00, 0xFF60},   {0xFFE0, 0xFFE6},   {0x16FE0, 0x16FE4},
    {0x17000, 0x18AFF}, {0x1B000, 0x1B2FF}, {0x1F004, 0x1F004}, {0x1F0CF, 0x1F0CF},
    {0x1F18E, 0x1F18E}, {0x1F191, 0x1F19A}, {0x1F200, 0x1F202}, {0x1F210, 0x1F23B},
    {0x1F240, 0x1F248}, {0x1F250, 0x1F251}, {0x1F260, 0x1F265}, {0x1F300, 0x1F320},
    {0x1F32D, 0x1F335}, {0x1F337, 0x1F37C}, {0x1F37E, 0x1F393}, {0x1F3A0, 0x1F3CA},
    {0x1F3CF, 0x1F3D3}, {0x1F3E0, 0x1F3F0}, {0x1F3F4, 0x1F3F4}, {0x1F3F8, 0x1F43E},
    {0x1F440, 0x1F440}, {0x1F442, 0x1F4FC}, {0x1F4FF, 0x1F53D}, {0x1F54B, 0x1F54E},
    {0x1F550, 0x1F567}, {0x1F57A, 0x1F57A}, {0x1F595, 0x1F596}, {0x1F5A4, 0x1F5A4},
    {0x1F5FB, 0x1F64F}, {0x1F680, 0x1F6C5}, {0x1F6CC, 0x1F6CC}, {0x1F6D0, 0x1F6D2},
    {0x1F6D5, 0x1F6D7}, {0x1F6DC, 0x1F6DF}, {0x1F6EB, 0x1F6EC}, {0x1F6F4, 0x1F6FC},
    {0x1F7E0, 0x1F7EB}, {0x1F7F0, 0x1F7F0}, {0x1F90C, 0x1F93A}, {0x1F93C, 0x1F945},
    {0x1F947, 0x1F9FF}, {0x1FA70, 0x1FAFF}, {0x20000, 0x2FFFD}, {0x30000, 0x3FFFD},
};

static bool in_ranges(const Range *ranges, usize count, u32 cp) {
    usize lo = 0, hi = count;
    while (lo < hi) {
        usize mid = (lo + hi) / 2;
        if (cp > ranges[mid].hi)
            lo = mid + 1;
        else if (cp < ranges[mid].lo)
            hi = mid;
        else
            return true;
    }
    return false;
}

// Cells a code point occupies: 0 for marks that attach to the previous cell.
static u32 cp_width(u32 cp) {
    if (cp < 0x300) return 1;
    // Zero width is checked first: a few marks live inside wide blocks.
    if (in_ranges(k_zero, ARRAY_LEN(k_zero), cp)) return 0;
    if (cp >= 0x1100 && in_ranges(k_wide, ARRAY_LEN(k_wide), cp)) return 2;
    return 1;
}

// ---------------------------------------------------------------------------
// Lines and scrollback

static void *xalloc(usize count, usize size) {
    void *p = calloc(count ? count : 1, size);
    ASSERT(p);
    return p;
}

static void *xrealloc(void *p, usize count, usize size) {
    p = realloc(p, (count ? count : 1) * size);
    ASSERT(p);
    return p;
}

static void cells_blank(TermCell *cells, u32 from, u32 to, TermColor bg) {
    TermCell blank = {0};
    blank.bg = bg;
    for (u32 i = from; i < to; i++) cells[i] = blank;
}

static Line line_new(u32 cols) {
    // calloc already gives blank cells with default colours.
    return (Line){xalloc(cols, sizeof(TermCell)), false};
}

// Erased cells take the current background, as xterm does (and as full-screen
// programs that paint coloured bars with EL rely on).
static void line_blank(Term *t, Line *l) {
    cells_blank(l->cells, 0, t->cols, t->pen.bg);
    l->wrapped = false;
}

// Makes sure no wide character straddles the boundary before column x, so the
// cells on either side can be changed independently.
static void wide_break(Term *t, Line *l, u32 x) {
    if (x == 0 || x >= t->cols || !(l->cells[x].attrs & TERM_WIDE_TAIL)) return;
    for (u32 i = x - 1; i <= x; i++) {
        l->cells[i].cp = 0;
        l->cells[i].combining[0] = l->cells[i].combining[1] = 0;
        l->cells[i].attrs = 0;
    }
}

static void erase(Term *t, u32 y, u32 x0, u32 x1) {
    Line *l = &t->lines[y];
    x1 = MIN(x1, t->cols);
    if (x0 >= x1) return;
    wide_break(t, l, x0);
    wide_break(t, l, x1);
    cells_blank(l->cells, x0, x1, t->pen.bg);
    if (x1 == t->cols) l->wrapped = false;
}

// Appends a line to the scrollback. Returns the line that fell off the far end
// so its cells can be reused, or an empty Line while the ring is filling.
static Line sb_push(Term *t, Line l) {
    if (t->sb_count < t->sb_cap) {
        t->sb[(t->sb_head + t->sb_count++) % t->sb_cap] = l;
        return (Line){0};
    }
    Line old = t->sb[t->sb_head];
    t->sb[t->sb_head] = l;
    t->sb_head = (t->sb_head + 1) % t->sb_cap;
    return old;
}

static Line sb_pop_newest(Term *t) {
    ASSERT(t->sb_count > 0);
    t->sb_count--;
    u32 i = (t->sb_head + t->sb_count) % t->sb_cap;
    Line l = t->sb[i];
    t->sb[i] = (Line){0};
    return l;
}

static void sb_clear(Term *t) {
    for (u32 i = 0; i < t->sb_count; i++) {
        u32 at = (t->sb_head + i) % t->sb_cap;
        free(t->sb[at].cells);
        t->sb[at] = (Line){0};
    }
    t->sb_head = t->sb_count = 0;
}

static const Line *line_at(const Term *t, i32 row) {
    if (row >= 0) return (u32)row < t->rows ? &t->lines[row] : NULL;
    u32 back = (u32)(-(i64)row);
    if (t->on_alt || back > t->sb_count) return NULL;
    return &t->sb[(t->sb_head + t->sb_count - back) % t->sb_cap];
}

// Scrolls rows [top, bot) up by n. Only a scroll of the whole main screen
// feeds the scrollback: lines leaving a partial region are status-bar style
// content that never was part of the history.
static void scroll_up(Term *t, u32 top, u32 bot, u32 n, bool keep) {
    n = MIN(n, bot - top);
    bool save = keep && !t->on_alt && top == 0 && bot == t->rows && t->sb_cap > 0;
    for (u32 i = 0; i < n; i++) {
        Line l = t->lines[top];
        if (save) l = sb_push(t, l);
        if (!l.cells) l = line_new(t->cols);
        memmove(&t->lines[top], &t->lines[top + 1], (bot - top - 1) * sizeof(Line));
        t->lines[bot - 1] = l;
        line_blank(t, &t->lines[bot - 1]);
    }
}

static void scroll_down(Term *t, u32 top, u32 bot, u32 n) {
    n = MIN(n, bot - top);
    for (u32 i = 0; i < n; i++) {
        Line l = t->lines[bot - 1];
        memmove(&t->lines[top + 1], &t->lines[top], (bot - top - 1) * sizeof(Line));
        t->lines[top] = l;
        line_blank(t, &t->lines[top]);
    }
}

// ---------------------------------------------------------------------------
// Cursor and state

static void tabs_default(u8 *tabs, u32 from, u32 to) {
    for (u32 i = from; i < to; i++) tabs[i] = i % TERM_TAB == 0;
}

// Absolute move; the row is relative to the scroll region in origin mode.
static void cursor_to(Term *t, u32 x, u32 y) {
    if (t->origin)
        y = MIN(y + t->top, t->bot - 1);
    else
        y = MIN(y, t->rows - 1);
    t->cx = MIN(x, t->cols - 1);
    t->cy = y;
    t->wrap_pending = false;
}

static void index_down(Term *t) {
    if (t->cy + 1 == t->bot)
        scroll_up(t, t->top, t->bot, 1, true);
    else if (t->cy + 1 < t->rows)
        t->cy++;
}

static void index_up(Term *t) {
    if (t->cy == t->top)
        scroll_down(t, t->top, t->bot, 1);
    else if (t->cy > 0)
        t->cy--;
}

static void save_cursor(Term *t) {
    SavedCursor *s = &t->saved[t->on_alt];
    s->x = t->cx;
    s->y = t->cy;
    s->pen = t->pen;
    s->g[0] = t->g[0];
    s->g[1] = t->g[1];
    s->gl = t->gl;
    s->origin = t->origin;
    s->wrap_pending = t->wrap_pending;
}

static void restore_cursor(Term *t) {
    const SavedCursor *s = &t->saved[t->on_alt];
    t->cx = MIN(s->x, t->cols - 1);
    t->cy = MIN(s->y, t->rows - 1);
    t->pen = s->pen;
    t->g[0] = s->g[0];
    t->g[1] = s->g[1];
    t->gl = s->gl;
    t->origin = s->origin;
    t->wrap_pending = s->wrap_pending && t->cx == t->cols - 1;
}

static void set_alt(Term *t, bool on, bool clear) {
    if (t->on_alt == on) return;
    t->on_alt = on;
    t->lines = t->screen[on];
    t->wrap_pending = false;
    if (on && clear)
        for (u32 y = 0; y < t->rows; y++) line_blank(t, &t->lines[y]);
}

// DECSTR: back to sane modes without touching the screen contents.
static void soft_reset(Term *t) {
    t->pen = (Pen){0};
    t->g[0] = t->g[1] = t->gl = 0;
    memset(t->saved, 0, sizeof t->saved);
    t->top = 0;
    t->bot = t->rows;
    t->origin = false;
    t->autowrap = true;
    t->insert = false;
    t->cursor_visible = true;
    t->app_cursor = false;
    t->wrap_pending = false;
}

static void images_clear(Term *t);

// RIS.
static void hard_reset(Term *t) {
    soft_reset(t);
    t->on_alt = false;
    t->lines = t->screen[0];
    for (u32 s = 0; s < 2; s++)
        for (u32 y = 0; y < t->rows; y++) line_blank(t, &t->screen[s][y]);
    sb_clear(t);
    images_clear(t);
    t->cx = t->cy = 0;
    t->bracketed = t->mouse_sgr = t->focus_events = false;
    t->mouse_mode = 0;
    t->cursor_shape = 0;
    tabs_default(t->tabs, 0, t->cols);
    t->state = ST_GROUND;
    t->u_need = 0;
    t->last_cp = 0;
}

static void reply(Term *t, const char *fmt, ...) WYE_PRINTF(2, 3);
static void reply(Term *t, const char *fmt, ...) {
    if (!t->cb.write) return;
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n > 0) t->cb.write(t->cb.user, (const u8 *)buf, MIN((usize)n, sizeof buf - 1));
}

// ---------------------------------------------------------------------------
// Printing

static void insert_cells(Term *t, u32 n) {
    Line *l = &t->lines[t->cy];
    n = MIN(n, t->cols - t->cx);
    wide_break(t, l, t->cx);
    wide_break(t, l, t->cols - n);
    memmove(&l->cells[t->cx + n], &l->cells[t->cx], (t->cols - t->cx - n) * sizeof(TermCell));
    cells_blank(l->cells, t->cx, t->cx + n, t->pen.bg);
}

static void delete_cells(Term *t, u32 n) {
    Line *l = &t->lines[t->cy];
    n = MIN(n, t->cols - t->cx);
    wide_break(t, l, t->cx);
    wide_break(t, l, t->cx + n);
    memmove(&l->cells[t->cx], &l->cells[t->cx + n], (t->cols - t->cx - n) * sizeof(TermCell));
    cells_blank(l->cells, t->cols - n, t->cols, t->pen.bg);
    l->wrapped = false;
}

static void wrap_line(Term *t) {
    t->lines[t->cy].wrapped = true;
    t->cx = 0;
    t->wrap_pending = false;
    index_down(t);
}

static void put_combining(Term *t, u32 cp) {
    // With a wrap pending the cursor is still on the character just printed.
    u32 x = t->cx;
    if (!t->wrap_pending) {
        if (x == 0) return;
        x--;
    }
    TermCell *cells = t->lines[t->cy].cells;
    if (x > 0 && (cells[x].attrs & TERM_WIDE_TAIL)) x--;
    TermCell *c = &cells[x];
    if (c->cp == 0) return;
    if (!c->combining[0])
        c->combining[0] = cp;
    else if (!c->combining[1])
        c->combining[1] = cp;
}

static void put_char(Term *t, u32 cp) {
    if (cp >= 0x80 && cp < 0xA0) return; // C1 controls are not printable
    u32 w = cp_width(cp);
    if (w == 0) {
        put_combining(t, cp);
        return;
    }
    if (w == 2 && t->cols < 2) w = 1; // no room for a pair at all
    if (t->wrap_pending) {
        if (t->autowrap)
            wrap_line(t);
        else
            t->wrap_pending = false;
    }
    if (t->cx + w > t->cols) {
        // A wide character never splits: it moves to the next line whole.
        if (t->autowrap) {
            erase(t, t->cy, t->cx, t->cols);
            wrap_line(t);
        } else {
            t->cx = t->cols - w;
        }
    }
    if (t->insert) insert_cells(t, w);
    Line *l = &t->lines[t->cy];
    wide_break(t, l, t->cx);
    wide_break(t, l, t->cx + w);
    TermCell c = {0};
    c.cp = cp;
    c.fg = t->pen.fg;
    c.bg = t->pen.bg;
    c.attrs = t->pen.attrs;
    if (w == 2) {
        c.attrs |= TERM_WIDE;
        l->cells[t->cx] = c;
        c.cp = 0;
        c.attrs = (u8)(t->pen.attrs | TERM_WIDE_TAIL);
        l->cells[t->cx + 1] = c;
    } else {
        l->cells[t->cx] = c;
    }
    t->last_cp = cp;
    t->cx += w;
    if (t->cx >= t->cols) {
        t->cx = t->cols - 1;
        t->wrap_pending = t->autowrap;
    }
}

// DEC special graphics, for 0x60..0x7E.
static const u16 k_graphics[31] = {
    0x25C6, 0x2592, 0x2409, 0x240C, 0x240D, 0x240A, 0x00B0, 0x00B1, 0x2424, 0x240B, 0x2518,
    0x2510, 0x250C, 0x2514, 0x253C, 0x23BA, 0x23BB, 0x2500, 0x23BC, 0x23BD, 0x251C, 0x2524,
    0x2534, 0x252C, 0x2502, 0x2264, 0x2265, 0x03C0, 0x2260, 0x00A3, 0x00B7,
};

static void put_ascii(Term *t, u8 b) {
    u32 cp = b;
    if (t->g[t->gl] && b >= 0x60 && b <= 0x7E) cp = k_graphics[b - 0x60];
    put_char(t, cp);
}

static void tab_forward(Term *t, u32 n) {
    for (; n > 0 && t->cx + 1 < t->cols; n--) {
        u32 x = t->cx + 1;
        while (x + 1 < t->cols && !t->tabs[x]) x++;
        t->cx = x;
    }
}

static void tab_backward(Term *t, u32 n) {
    t->wrap_pending = false;
    for (; n > 0 && t->cx > 0; n--) {
        u32 x = t->cx - 1;
        while (x > 0 && !t->tabs[x]) x--;
        t->cx = x;
    }
}

static void execute(Term *t, u8 b) {
    switch (b) {
    case 0x07:
        if (t->cb.bell) t->cb.bell(t->cb.user);
        break;
    case 0x08:
        t->wrap_pending = false;
        if (t->cx > 0) t->cx--;
        break;
    case 0x09:
        tab_forward(t, 1);
        break;
    case 0x0A:
    case 0x0B:
    case 0x0C:
        // An explicit newline ends the logical line, whatever wrapped before.
        t->lines[t->cy].wrapped = false;
        t->wrap_pending = false;
        index_down(t);
        break;
    case 0x0D:
        t->cx = 0;
        t->wrap_pending = false;
        break;
    case 0x0E:
        t->gl = 1;
        break;
    case 0x0F:
        t->gl = 0;
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// CSI

static u32 arg(const Term *t, u32 i, u32 def) {
    return i < t->np && t->params[i] ? t->params[i] : def;
}

static TermColor palette(u32 index) {
    return (TermColor){1, (u8)MIN(index, 255u), 0, 0};
}

// Parses the colour after SGR 38/48/58 at params[*pi], in either the
// semicolon or the colon form, and leaves *pi on the last parameter used.
static bool sgr_color(const Term *t, u32 *pi, TermColor *out) {
    u32 i = *pi, n = t->np;
    u32 sub = 0;
    while (i + 1 + sub < n && t->is_sub[i + 1 + sub]) sub++;
    const u16 *p = &t->params[i + 1];
    if (sub > 0) {
        *pi = i + sub;
        if (p[0] == 5 && sub >= 2) {
            *out = palette(p[1]);
            return true;
        }
        if (p[0] == 2 && sub >= 4) {
            // 38:2:<colour space>:r:g:b, with the colour space often omitted.
            const u16 *c = sub >= 5 ? p + 2 : p + 1;
            *out = (TermColor){2, (u8)MIN(c[0], 255), (u8)MIN(c[1], 255), (u8)MIN(c[2], 255)};
            return true;
        }
        return false;
    }
    if (i + 2 < n && p[0] == 5) {
        *pi = i + 2;
        *out = palette(p[1]);
        return true;
    }
    if (i + 4 < n && p[0] == 2) {
        *pi = i + 4;
        *out = (TermColor){2, (u8)MIN(p[1], 255), (u8)MIN(p[2], 255), (u8)MIN(p[3], 255)};
        return true;
    }
    // Malformed: stop here rather than read the rest as unrelated attributes.
    *pi = n;
    return false;
}

static void sgr(Term *t) {
    Pen *pen = &t->pen;
    for (u32 i = 0; i < t->np; i++) {
        u32 p = t->params[i];
        bool has_sub = i + 1 < t->np && t->is_sub[i + 1];
        TermColor color;
        switch (p) {
        case 0:
            *pen = (Pen){0};
            break;
        case 1:
            pen->attrs |= TERM_BOLD;
            break;
        case 2:
            pen->attrs |= TERM_DIM;
            break;
        case 3:
            pen->attrs |= TERM_ITALIC;
            break;
        case 4:
            // 4:0 is "no underline"; the other styles all draw as a plain one.
            if (has_sub && t->params[i + 1] == 0)
                pen->attrs &= (u8)~TERM_UNDERLINE;
            else
                pen->attrs |= TERM_UNDERLINE;
            break;
        case 7:
            pen->attrs |= TERM_INVERSE;
            break;
        case 9:
            pen->attrs |= TERM_STRIKE;
            break;
        case 21:
            pen->attrs |= TERM_UNDERLINE;
            break;
        case 22:
            pen->attrs &= (u8) ~(TERM_BOLD | TERM_DIM);
            break;
        case 23:
            pen->attrs &= (u8)~TERM_ITALIC;
            break;
        case 24:
            pen->attrs &= (u8)~TERM_UNDERLINE;
            break;
        case 27:
            pen->attrs &= (u8)~TERM_INVERSE;
            break;
        case 29:
            pen->attrs &= (u8)~TERM_STRIKE;
            break;
        case 38:
            if (sgr_color(t, &i, &color)) pen->fg = color;
            continue;
        case 48:
            if (sgr_color(t, &i, &color)) pen->bg = color;
            continue;
        case 58: // underline colour: parsed only to skip its arguments
            sgr_color(t, &i, &color);
            continue;
        case 39:
            pen->fg = (TermColor){0};
            break;
        case 49:
            pen->bg = (TermColor){0};
            break;
        default:
            if (p >= 30 && p <= 37)
                pen->fg = palette(p - 30);
            else if (p >= 40 && p <= 47)
                pen->bg = palette(p - 40);
            else if (p >= 90 && p <= 97)
                pen->fg = palette(p - 90 + 8);
            else if (p >= 100 && p <= 107)
                pen->bg = palette(p - 100 + 8);
            break;
        }
        while (i + 1 < t->np && t->is_sub[i + 1]) i++;
    }
}

static void set_private_mode(Term *t, u32 mode, bool on) {
    switch (mode) {
    case 1:
        t->app_cursor = on;
        break;
    case 6:
        t->origin = on;
        cursor_to(t, 0, 0);
        break;
    case 7:
        t->autowrap = on;
        if (!on) t->wrap_pending = false;
        break;
    case 25:
        t->cursor_visible = on;
        break;
    case 47:
        set_alt(t, on, false);
        break;
    case 1047:
        set_alt(t, on, true);
        break;
    case 1048:
        if (on)
            save_cursor(t);
        else
            restore_cursor(t);
        break;
    case 1049:
        // Guarded so a repeated request cannot clobber the saved main cursor.
        if (on && !t->on_alt) {
            save_cursor(t);
            set_alt(t, true, true);
        } else if (!on && t->on_alt) {
            set_alt(t, false, false);
            restore_cursor(t);
        }
        break;
    case 1000:
    case 1002:
    case 1003:
        if (on)
            t->mouse_mode = mode;
        else if (t->mouse_mode == mode)
            t->mouse_mode = 0;
        break;
    case 1004:
        t->focus_events = on;
        break;
    case 1006:
        t->mouse_sgr = on;
        break;
    case 2004:
        t->bracketed = on;
        t->paste_asks += on;
        break;
    default:
        break;
    }
}

static void erase_display(Term *t, u32 mode) {
    switch (mode) {
    case 0:
        erase(t, t->cy, t->cx, t->cols);
        for (u32 y = t->cy + 1; y < t->rows; y++) line_blank(t, &t->lines[y]);
        break;
    case 1:
        for (u32 y = 0; y < t->cy; y++) line_blank(t, &t->lines[y]);
        erase(t, t->cy, 0, t->cx + 1);
        break;
    case 2:
        for (u32 y = 0; y < t->rows; y++) line_blank(t, &t->lines[y]);
        break;
    case 3:
        sb_clear(t);
        break;
    default:
        break;
    }
}

static void csi_dispatch(Term *t, u8 final) {
    // Every count is clamped to the screen, so no parameter can buy more than
    // one screenful of work.
    u32 n = arg(t, 0, 1);
    u32 nx = MIN(n, t->cols), ny = MIN(n, t->rows);
    bool in_region = t->cy >= t->top && t->cy < t->bot;

    if (t->priv == '?' && t->n_inter == 0) {
        switch (final) {
        case 'h':
        case 'l':
            for (u32 i = 0; i < t->np; i++) set_private_mode(t, t->params[i], final == 'h');
            break;
        case 'n':
            if (t->params[0] == 6) reply(t, "\x1b[?%u;%uR", t->cy + 1, t->cx + 1);
            break;
        case 'S': // XTSMGRAPHICS: what sixel pictures may use; nothing can be changed
            if (t->params[0] == 1 && t->params[1] >= 1 && t->params[1] <= 4)
                reply(t, "\x1b[?1;0;%uS", 256u);
            else if (t->params[0] == 2 && (t->params[1] == 1 || t->params[1] == 4))
                reply(t, "\x1b[?2;0;%u;%uS",
                      t->params[1] == 4 ? TERM_IMAGE_MAX_SIDE
                                        : MIN(t->cols * t->cell_w, TERM_IMAGE_MAX_SIDE),
                      t->params[1] == 4 ? TERM_IMAGE_MAX_SIDE
                                        : MIN(t->rows * t->cell_h, TERM_IMAGE_MAX_SIDE));
            else if (t->params[0] == 2 && (t->params[1] == 2 || t->params[1] == 3))
                reply(t, "\x1b[?2;3;0;0S");
            else
                reply(t, "\x1b[?%u;1;0S", (u32)t->params[0]);
            break;
        default:
            break;
        }
        return;
    }
    if (t->priv == '>' && t->n_inter == 0) {
        if (final == 'c' && t->params[0] == 0) reply(t, "\x1b[>0;10;1c");
        return;
    }
    if (t->priv) return;
    if (t->n_inter) {
        if (t->n_inter != 1) return;
        if (t->inter == ' ' && final == 'q') t->cursor_shape = MIN(t->params[0], 6u);
        if (t->inter == '!' && final == 'p') soft_reset(t);
        return;
    }

    switch (final) {
    case '@':
        insert_cells(t, nx);
        break;
    case 'A': {
        u32 limit = t->cy >= t->top ? t->top : 0;
        t->cy = t->cy - limit > ny ? t->cy - ny : limit;
        t->wrap_pending = false;
        break;
    }
    case 'B':
    case 'e': {
        u32 limit = t->cy < t->bot ? t->bot - 1 : t->rows - 1;
        t->cy = MIN(t->cy + ny, limit);
        t->wrap_pending = false;
        break;
    }
    case 'C':
    case 'a':
        t->cx = MIN(t->cx + nx, t->cols - 1);
        t->wrap_pending = false;
        break;
    case 'D':
        t->cx = t->cx > nx ? t->cx - nx : 0;
        t->wrap_pending = false;
        break;
    case 'E': {
        u32 limit = t->cy < t->bot ? t->bot - 1 : t->rows - 1;
        t->cy = MIN(t->cy + ny, limit);
        t->cx = 0;
        t->wrap_pending = false;
        break;
    }
    case 'F': {
        u32 limit = t->cy >= t->top ? t->top : 0;
        t->cy = t->cy - limit > ny ? t->cy - ny : limit;
        t->cx = 0;
        t->wrap_pending = false;
        break;
    }
    case 'G':
    case '`':
        t->cx = MIN(n - 1, t->cols - 1);
        t->wrap_pending = false;
        break;
    case 'H':
    case 'f':
        cursor_to(t, arg(t, 1, 1) - 1, n - 1);
        break;
    case 'I':
        tab_forward(t, nx);
        break;
    case 'J':
        erase_display(t, t->params[0]);
        break;
    case 'K':
        switch (t->params[0]) {
        case 0:
            erase(t, t->cy, t->cx, t->cols);
            break;
        case 1:
            erase(t, t->cy, 0, t->cx + 1);
            break;
        case 2:
            erase(t, t->cy, 0, t->cols);
            break;
        default:
            break;
        }
        break;
    case 'L':
        if (in_region) scroll_down(t, t->cy, t->bot, ny);
        break;
    case 'M':
        if (in_region) scroll_up(t, t->cy, t->bot, ny, false);
        break;
    case 'P':
        delete_cells(t, nx);
        break;
    case 'S':
        scroll_up(t, t->top, t->bot, ny, true);
        break;
    case 'T':
        // With more parameters this is a mouse tracking request, not SD.
        if (t->np <= 1) scroll_down(t, t->top, t->bot, ny);
        break;
    case 'X':
        erase(t, t->cy, t->cx, t->cx + nx);
        break;
    case 'Z':
        tab_backward(t, nx);
        break;
    case 'b':
        if (t->last_cp) {
            u32 count = MIN(n, t->cols * t->rows);
            for (u32 i = 0; i < count; i++) put_char(t, t->last_cp);
        }
        break;
    case 'c':
        // A VT220 with sixel graphics (4) and ANSI color (22), as xterm and foot answer:
        // programs look for the 4 before they send pictures.
        if (t->params[0] == 0) reply(t, "\x1b[?62;4;22c");
        break;
    case 'd':
        cursor_to(t, t->cx, n - 1);
        break;
    case 't': // window reports, in pixels for pictures and in cells
        if (t->params[0] == 14) reply(t, "\x1b[4;%u;%ut", t->rows * t->cell_h, t->cols * t->cell_w);
        if (t->params[0] == 16) reply(t, "\x1b[6;%u;%ut", t->cell_h, t->cell_w);
        if (t->params[0] == 18) reply(t, "\x1b[8;%u;%ut", t->rows, t->cols);
        break;
    case 'g':
        if (t->params[0] == 0)
            t->tabs[t->cx] = 0;
        else if (t->params[0] == 3)
            memset(t->tabs, 0, t->cols);
        break;
    case 'h':
    case 'l':
        for (u32 i = 0; i < t->np; i++)
            if (t->params[i] == 4) t->insert = final == 'h';
        break;
    case 'm':
        sgr(t);
        break;
    case 'n':
        if (t->params[0] == 5) {
            reply(t, "\x1b[0n");
        } else if (t->params[0] == 6) {
            u32 row = t->origin && t->cy >= t->top ? t->cy - t->top : t->cy;
            reply(t, "\x1b[%u;%uR", row + 1, t->cx + 1);
        }
        break;
    case 'r': {
        u32 top = arg(t, 0, 1), bot = MIN(arg(t, 1, t->rows), t->rows);
        if (top < bot) {
            t->top = top - 1;
            t->bot = bot;
            cursor_to(t, 0, 0);
        }
        break;
    }
    case 's':
        save_cursor(t);
        break;
    case 'u':
        restore_cursor(t);
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// Parser

// ---------------------------------------------------------------------------
// Pictures

static void image_free(Term *t, u32 index) {
    Image *im = &t->images.items[index];
    if (!im->rgba) return;
    t->image_bytes -= (usize)im->w * im->h * 4;
    free(im->rgba);
    im->rgba = NULL;
    im->kitty_id = 0;
}

static void images_clear(Term *t) {
    for (u32 i = 0; i < t->images.len; i++) image_free(t, i);
    array_clear(&t->images);
    array_clear(&t->placements);
    array_clear(&t->kitty_data);
    t->kitty_more = false;
}

// The placement a cell names, while its picture is still the one it was made of.
static Placement *placement_of(const Term *t, u16 id) {
    if (!id || id > t->placements.len) return NULL;
    Placement *p = &t->placements.items[id - 1];
    if (p->image == TERM_NONE) return NULL;
    const Image *im = &t->images.items[p->image];
    return im->rgba && im->serial == p->serial ? p : NULL;
}

// Every line of both screens and the scrollback, in no particular order.
static Line *line_any(Term *t, u32 i) {
    if (i < t->rows) return &t->screen[0][i];
    if (i < 2 * t->rows) return &t->screen[1][i - t->rows];
    return &t->sb[(t->sb_head + i - 2 * t->rows) % t->sb_cap];
}

// Notes which placements and pictures some cell still names.
static void images_mark(Term *t) {
    for (u32 i = 0; i < t->placements.len; i++) t->placements.items[i].live = false;
    for (u32 i = 0; i < t->images.len; i++) t->images.items[i].live = false;
    for (u32 i = 0; i < 2 * t->rows + t->sb_count; i++) {
        const TermCell *cells = line_any(t, i)->cells;
        for (u32 x = 0; x < t->cols; x++) {
            Placement *p = placement_of(t, cells[x].image);
            if (p) p->live = true;
        }
    }
    for (u32 i = 0; i < t->placements.len; i++) {
        Placement *p = &t->placements.items[i];
        if (p->live) t->images.items[p->image].live = true;
    }
}

// Cells that show a picture become blank.
static void cells_unpicture(Term *t, u32 first_line, u32 lines, u32 image, u32 kitty_id) {
    for (u32 i = first_line; i < first_line + lines; i++) {
        TermCell *cells = line_any(t, i)->cells;
        for (u32 x = 0; x < t->cols; x++) {
            const Placement *p = placement_of(t, cells[x].image);
            if (!cells[x].image) continue;
            bool chosen = image == TERM_NONE && !kitty_id;
            chosen |= p && image != TERM_NONE && p->image == image;
            chosen |= p && kitty_id && t->images.items[p->image].kitty_id == kitty_id;
            chosen |= !p; // names nothing any more
            if (chosen) cells[x].image = cells[x].image_col = cells[x].image_row = 0;
        }
    }
}

// Lets go of what no cell names; then, while `need` more bytes would be too many, of kitty
// pictures kept for later, and at last of the oldest pictures shown, their cells blanked.
static void images_collect(Term *t, usize need) {
    t->images_untidy = 0;
    images_mark(t);
    for (u32 i = 0; i < t->placements.len; i++)
        if (!t->placements.items[i].live) t->placements.items[i].image = TERM_NONE;
    for (u32 i = 0; i < t->images.len; i++)
        if (!t->images.items[i].live && !t->images.items[i].kitty_id) image_free(t, i);
    for (int pass = 0; pass < 2; pass++) {
        while (t->image_bytes + need > TERM_IMAGE_MEMORY) {
            u32 oldest = TERM_NONE;
            for (u32 i = 0; i < t->images.len; i++) {
                const Image *im = &t->images.items[i];
                if (!im->rgba || im->live != (pass == 1)) continue;
                if (oldest == TERM_NONE || im->serial < t->images.items[oldest].serial) oldest = i;
            }
            if (oldest == TERM_NONE) break;
            if (pass == 1) cells_unpicture(t, 0, 2 * t->rows + t->sb_count, oldest, 0);
            image_free(t, oldest);
        }
    }
}

// Keeps a picture's pixels (taking rgba); TERM_NONE when there is no room for it.
static u32 image_add(Term *t, u8 *rgba, u32 w, u32 h, u32 kitty_id) {
    usize bytes = (usize)w * h * 4;
    u32 slot = TERM_NONE;
    if (bytes <= TERM_IMAGE_MEMORY) {
        // Looking costs a pass over every line: not at every picture of an animation.
        if (t->image_bytes + bytes > TERM_IMAGE_TIDY || ++t->images_untidy >= TERM_IMAGE_TIDY_EVERY)
            images_collect(t, bytes);
        for (u32 i = 0; i < t->images.len && slot == TERM_NONE; i++)
            if (!t->images.items[i].rgba) slot = i;
        if (slot == TERM_NONE && t->images.len >= TERM_IMAGE_SLOTS) {
            images_collect(t, bytes);
            for (u32 i = 0; i < t->images.len && slot == TERM_NONE; i++)
                if (!t->images.items[i].rgba) slot = i;
        }
        if (slot == TERM_NONE && t->images.len < TERM_IMAGE_SLOTS) {
            array_push(&t->images, (Image){0});
            slot = (u32)t->images.len - 1;
        }
    }
    if (slot == TERM_NONE || t->image_bytes + bytes > TERM_IMAGE_MEMORY) {
        free(rgba);
        return TERM_NONE;
    }
    // Another picture with this kitty id is replaced: it is no longer shown by that id.
    for (u32 i = 0; kitty_id && i < t->images.len; i++)
        if (t->images.items[i].kitty_id == kitty_id) t->images.items[i].kitty_id = 0;
    t->images.items[slot] = (Image){rgba, w, h, ++t->image_serial, kitty_id, false};
    t->image_bytes += bytes;
    return slot;
}

static u16 placement_add(Term *t, u32 image, f32 cols, f32 rows) {
    u32 slot = TERM_NONE;
    for (int pass = 0; pass < 2 && slot == TERM_NONE; pass++) {
        if (pass) images_collect(t, 0);
        for (u32 i = 0; i < t->placements.len && slot == TERM_NONE; i++)
            if (t->placements.items[i].image == TERM_NONE) slot = i;
        if (slot == TERM_NONE && t->placements.len < TERM_PLACEMENTS) {
            array_push(&t->placements, (Placement){0});
            slot = (u32)t->placements.len - 1;
        }
    }
    // The picture may have gone to make room for its placement.
    if (slot == TERM_NONE || !t->images.items[image].rgba) return 0;
    t->placements.items[slot] =
        (Placement){image, t->images.items[image].serial, cols, rows, false};
    return (u16)(slot + 1);
}

// Shows a picture from the cursor, over `cols` by `rows` cells (0 for its own size). Sixel
// leaves the cursor on the line below, at the column it began; kitty to the right of the
// picture on its last row, or where it was when told to stay. Rows that do not fit below
// scroll the screen, except for a picture that stays, which is cut at the bottom.
static void picture_show(Term *t, u32 image, u32 cols, u32 rows, bool kitty, bool stay) {
    const Image *im = &t->images.items[image];
    f32 fc = (f32)im->w / (f32)t->cell_w, fr = (f32)im->h / (f32)t->cell_h;
    if (cols && rows) {
        fc = (f32)cols, fr = (f32)rows;
    } else if (cols) { // the other side keeps the picture's proportions
        fr = (f32)cols * (f32)t->cell_w * (f32)im->h / (f32)im->w / (f32)t->cell_h;
        fc = (f32)cols;
    } else if (rows) {
        fc = (f32)rows * (f32)t->cell_h * (f32)im->w / (f32)im->h / (f32)t->cell_w;
        fr = (f32)rows;
    }
    fc = CLAMP(fc, 1.0f / (f32)t->cell_w, (f32)TERM_IMAGE_MAX_CELLS);
    fr = CLAMP(fr, 1.0f / (f32)t->cell_h, (f32)TERM_IMAGE_MAX_CELLS);
    u16 id = placement_add(t, image, fc, fr);
    if (!id) return;
    u32 wide = (u32)fc, high = (u32)fr, x0 = t->cx, y0 = t->cy;
    wide += (f32)wide < fc; // a part of a cell takes the cell
    high += (f32)high < fr;
    t->wrap_pending = false;
    if (stay) high = MIN(high, t->rows - y0);
    for (u32 r = 0; r < high; r++) {
        if (r && !stay) index_down(t);
        Line *l = &t->lines[stay ? y0 + r : t->cy];
        u32 n = MIN(wide, t->cols - x0);
        wide_break(t, l, x0);
        wide_break(t, l, x0 + n);
        for (u32 c = 0; c < n; c++)
            l->cells[x0 + c] = (TermCell){.image = id, .image_col = (u16)c, .image_row = (u16)r};
    }
    if (stay) {
        t->cx = x0;
        t->cy = y0;
    } else if (kitty) {
        t->cx = MIN(x0 + wide, t->cols - 1);
        t->wrap_pending = x0 + wide >= t->cols && t->autowrap;
    } else {
        index_down(t);
        t->cx = x0;
    }
}

// DCS: "P1;P2;P3 q" and sixel data is a picture; any other is ignored.
static void dcs_end(Term *t) {
    Str s = {(const char *)t->str.items, t->str.len};
    u32 p[3] = {0}, n = 0;
    usize i = 0;
    for (; i < s.len && ((s.ptr[i] >= '0' && s.ptr[i] <= '9') || s.ptr[i] == ';'); i++) {
        if (s.ptr[i] == ';')
            n++;
        else if (n < 3)
            p[n] = MIN(p[n] * 10 + (u32)(s.ptr[i] - '0'), 65535u);
    }
    if (i >= s.len || s.ptr[i] != 'q') return;
    u32 w, h;
    u8 *rgba = sixel_decode(str_sub(s, i + 1, s.len), p[1] == 1, &w, &h);
    if (!rgba) return;
    u32 image = image_add(t, rgba, w, h, 0);
    if (image != TERM_NONE) picture_show(t, image, 0, 0, false, false);
}

// "k=v,k=v;payload": numbers, or one letter for the action, medium, compression and what
// to delete. False for anything else.
static bool kitty_parse(Str s, KittyCmd *k, Str *payload) {
    *k = (KittyCmd){.format = 32};
    usize i = 0;
    while (i < s.len && s.ptr[i] != ';') {
        if (i + 2 > s.len || s.ptr[i + 1] != '=') return false;
        char key = s.ptr[i];
        i += 2;
        usize from = i;
        while (i < s.len && s.ptr[i] != ',' && s.ptr[i] != ';') i++;
        Str v = str_sub(s, from, i);
        if (i < s.len && s.ptr[i] == ',') i++;
        if (!v.len) return false;
        u64 number = 0;
        bool numeric = true;
        for (usize d = v.ptr[0] == '-'; d < v.len; d++) {
            if (v.ptr[d] < '0' || v.ptr[d] > '9') numeric = false;
            number = MIN(number * 10 + (u64)(v.ptr[d] - '0'), (u64)UINT32_MAX);
        }
        u32 value = numeric && v.ptr[0] != '-' ? (u32)number : 0;
        bool letter = v.len == 1 && ((v.ptr[0] | 0x20) >= 'a' && (v.ptr[0] | 0x20) <= 'z');
        switch (key) {
        case 'a':
        case 't':
        case 'o':
        case 'd':
            if (!letter) return false;
            *(key == 'a'   ? &k->action
              : key == 't' ? &k->medium
              : key == 'o' ? &k->compression
                           : &k->del) = v.ptr[0];
            break;
        default:
            if (!numeric) return false;
            if (key == 'f') k->format = value;
            if (key == 'i') k->id = value;
            if (key == 'p') k->placement = value;
            if (key == 's') k->width = value;
            if (key == 'v') k->height = value;
            if (key == 'c') k->cols = value;
            if (key == 'r') k->rows = value;
            if (key == 'q') k->quiet = value;
            if (key == 'm') k->more = value == 1;
            if (key == 'C') k->stay = value == 1;
            break; // the others (offsets, cropping, z-index) are not used
        }
    }
    *payload = i < s.len ? str_sub(s, i + 1, s.len) : S("");
    return true;
}

// Kitty answers a command that names its picture, unless told to be quiet.
static void kitty_reply(Term *t, const KittyCmd *k, const char *message) {
    bool ok = !strcmp(message, "OK");
    if (!k->id || (ok && k->quiet >= 1) || k->quiet >= 2) return;
    if (k->placement)
        reply(t, "\x1b_Gi=%u,p=%u;%s\x1b\\", k->id, k->placement, message);
    else
        reply(t, "\x1b_Gi=%u;%s\x1b\\", k->id, message);
}

// The pixels of a transmission, as RGBA with premultiplied alpha; NULL with the reason.
static u8 *kitty_pixels(const KittyCmd *k, Str payload, u32 *w, u32 *h, const char **why) {
    ArenaMark scratch = scratch_begin(NULL);
    Str data;
    u8 *rgba = NULL;
    *why = "EINVAL:bad image data";
    usize channels = k->format == 24 ? 3 : 4;
    usize raw = (usize)k->width * k->height * channels;
    if (k->format != 24 && k->format != 32 && k->format != 100) {
        *why = "EINVAL:unknown format";
    } else if (k->compression && (k->compression != 'z' || k->format == 100)) {
        *why = "ENOTSUP:compression";
    } else if (!base64_decode(scratch.arena, payload, &data)) {
        *why = "EINVAL:bad base64";
    } else if (k->format == 100) {
        int pw, ph;
        rgba = png_decode(data, &pw, &ph);
        *w = (u32)pw;
        *h = (u32)ph;
    } else if (k->width && k->height && k->width <= TERM_IMAGE_MAX_SIDE &&
               k->height <= TERM_IMAGE_MAX_SIDE) {
        u8 *bytes = (u8 *)data.ptr;
        bool whole = data.len >= raw;
        if (k->compression == 'z') {
            bytes = arena_push(scratch.arena, raw, 1);
            whole = zlib_inflate(data, bytes, raw);
        }
        rgba = whole ? malloc((usize)k->width * k->height * 4) : NULL;
        for (usize i = 0; rgba && i < (usize)k->width * k->height; i++) {
            const u8 *in = bytes + i * channels;
            u32 a = channels == 4 ? in[3] : 255;
            for (int c = 0; c < 3; c++) rgba[i * 4 + c] = (u8)((in[c] * a + 127) / 255);
            rgba[i * 4 + 3] = (u8)a;
        }
        *w = k->width;
        *h = k->height;
    }
    if (rgba && (*w > TERM_IMAGE_MAX_SIDE || *h > TERM_IMAGE_MAX_SIDE)) {
        free(rgba);
        rgba = NULL;
        *why = "EFBIG:too large";
    }
    scratch_end(scratch);
    return rgba;
}

static u32 kitty_find(const Term *t, u32 id) {
    for (u32 i = 0; id && i < t->images.len; i++)
        if (t->images.items[i].rgba && t->images.items[i].kitty_id == id) return i;
    return TERM_NONE;
}

static void kitty_run(Term *t, const KittyCmd *k, Str payload) {
    char action = k->action ? k->action : 't';
    if (action == 'd') {
        // On the screen in front; the upper-case kinds also forget the pictures.
        char what = k->del ? k->del : 'a';
        u32 first = t->on_alt ? t->rows : 0;
        bool by_id = (what | 0x20) == 'i';
        if (!by_id && (what | 0x20) != 'a') return; // other kinds are not done
        if (by_id && !k->id) return;
        cells_unpicture(t, first, t->rows, TERM_NONE, by_id ? k->id : 0);
        u32 forget = by_id ? kitty_find(t, k->id) : TERM_NONE;
        if (what == 'I' && forget != TERM_NONE) t->images.items[forget].kitty_id = 0;
        for (u32 i = 0; what == 'A' && i < t->images.len; i++) t->images.items[i].kitty_id = 0;
        if (what == 'A' || what == 'I') images_collect(t, 0);
        return;
    }
    if (action == 'p') {
        u32 image = kitty_find(t, k->id);
        if (image == TERM_NONE) {
            kitty_reply(t, k, "ENOENT:no such image");
            return;
        }
        picture_show(t, image, k->cols, k->rows, true, k->stay);
        kitty_reply(t, k, "OK");
        return;
    }
    if (action != 't' && action != 'T' && action != 'q') {
        kitty_reply(t, k, "EINVAL:unknown action");
        return;
    }
    if (k->medium && k->medium != 'd') {
        kitty_reply(t, k, "EBADF:direct data only");
        return;
    }
    const char *why;
    u32 w = 0, h = 0;
    u8 *rgba = kitty_pixels(k, payload, &w, &h, &why);
    if (!rgba) {
        kitty_reply(t, k, why);
        return;
    }
    if (action == 'q') {
        free(rgba);
        kitty_reply(t, k, "OK");
        return;
    }
    u32 image = image_add(t, rgba, w, h, k->id);
    if (image == TERM_NONE) {
        kitty_reply(t, k, "ENOSPC:no room for the image");
        return;
    }
    if (action == 'T') picture_show(t, image, k->cols, k->rows, true, k->stay);
    kitty_reply(t, k, "OK");
}

// APC: "G" and a kitty graphics command; any other is ignored. A picture may come in chunks,
// the keys with the first, until one without m=1.
static void apc_end(Term *t) {
    Str s = {(const char *)t->str.items, t->str.len};
    KittyCmd k;
    Str payload;
    if (!s.len || s.ptr[0] != 'G' || !kitty_parse(str_sub(s, 1, s.len), &k, &payload)) return;
    if (!t->kitty_more && !k.more) {
        kitty_run(t, &k, payload);
        return;
    }
    if (!t->kitty_more) {
        t->kitty_first = k;
        t->kitty_more = true;
        array_clear(&t->kitty_data);
    }
    if (t->kitty_data.len + payload.len > TERM_KITTY_MAX) {
        t->kitty_more = false;
        array_free(&t->kitty_data);
        kitty_reply(t, &t->kitty_first, "EFBIG:too much data");
        return;
    }
    array_append(&t->kitty_data, (const u8 *)payload.ptr, payload.len);
    if (k.more) return;
    t->kitty_more = false;
    KittyCmd first = t->kitty_first;
    kitty_run(t, &first, (Str){(const char *)t->kitty_data.items, t->kitty_data.len});
    if (t->kitty_data.cap > MB(1)) array_free(&t->kitty_data);
    array_clear(&t->kitty_data);
}

static void esc_enter(Term *t) {
    t->state = ST_ESC;
    t->n_inter = 0;
    t->inter = 0;
}

static void csi_enter(Term *t) {
    t->state = ST_CSI;
    t->csi_ignore = false;
    t->priv = 0;
    t->n_inter = 0;
    t->inter = 0;
    t->np = 0;
    memset(t->params, 0, sizeof t->params);
    memset(t->is_sub, 0, sizeof t->is_sub);
}

static void string_enter(Term *t, bool osc, u8 kind) {
    t->state = osc ? ST_OSC : ST_STR;
    t->str_is_osc = osc;
    t->osc_len = 0;
    t->str_kind = kind;
    t->str_full = false;
    array_clear(&t->str);
}

static void dcs_end(Term *t);
static void apc_end(Term *t);

static void string_end(Term *t) {
    t->state = ST_GROUND;
    if (!t->str_is_osc) {
        if (t->str_kind == 'P' && !t->str_full) dcs_end(t);
        if (t->str_kind == '_' && !t->str_full) apc_end(t);
        // A large picture's bytes are not kept for the next string.
        if (t->str.cap > MB(1)) array_free(&t->str);
        array_clear(&t->str);
        return;
    }
    // "<number>;<text>": 0 sets icon name and title, 2 the title alone.
    u32 i = 0, code = 0;
    while (i < t->osc_len && t->osc[i] >= '0' && t->osc[i] <= '9' && i < 6)
        code = code * 10 + (t->osc[i++] - '0');
    if (i == 0 || i >= t->osc_len || t->osc[i] != ';') return;
    i++;
    if ((code != 0 && code != 2) || !t->cb.title) return;
    // The text may be cut mid-character or simply not be UTF-8.
    char title[TERM_OSC_MAX * 3];
    usize len = 0;
    while (i < t->osc_len) {
        u32 cp;
        i += utf8_decode(&t->osc[i], t->osc_len - i, &cp, NULL);
        len += utf8_encode(cp, (u8 *)title + len);
    }
    t->cb.title(t->cb.user, (Str){title, len});
}

static void esc_dispatch(Term *t, u8 b) {
    t->state = ST_GROUND;
    if (t->n_inter == 0) {
        switch (b) {
        case '[':
            csi_enter(t);
            break;
        case ']':
            string_enter(t, true, 0);
            break;
        case 'P':
        case '_':
            string_enter(t, false, b);
            break;
        case 'X':
        case '^':
            string_enter(t, false, 0);
            break;
        case '7':
            save_cursor(t);
            break;
        case '8':
            restore_cursor(t);
            break;
        case 'D':
            t->wrap_pending = false;
            index_down(t);
            break;
        case 'E':
            t->cx = 0;
            t->wrap_pending = false;
            index_down(t);
            break;
        case 'H':
            t->tabs[t->cx] = 1;
            break;
        case 'M':
            t->wrap_pending = false;
            index_up(t);
            break;
        case 'c':
            hard_reset(t);
            break;
        default:
            break;
        }
        return;
    }
    if (t->n_inter != 1) return;
    switch (t->inter) {
    case '(':
        t->g[0] = b == '0';
        break;
    case ')':
        t->g[1] = b == '0';
        break;
    case '#':
        if (b == '8') { // DECALN: screen alignment pattern
            Pen pen = t->pen;
            t->pen = (Pen){0};
            for (u32 y = 0; y < t->rows; y++) {
                line_blank(t, &t->lines[y]);
                for (u32 x = 0; x < t->cols; x++) t->lines[y].cells[x].cp = 'E';
            }
            t->pen = pen;
            t->top = 0;
            t->bot = t->rows;
            t->cx = t->cy = 0;
            t->wrap_pending = false;
        }
        break;
    default:
        break;
    }
}

static void csi_byte(Term *t, u8 b) {
    if (b >= 0x80) return;
    if (b >= '0' && b <= '9') {
        if (t->n_inter) t->csi_ignore = true;
        // Values saturate and parameters past the limit are dropped.
        if (t->np < TERM_MAX_PARAMS) {
            u32 v = t->params[t->np] * 10u + (u32)(b - '0');
            t->params[t->np] = (u16)MIN(v, TERM_PARAM_LIMIT);
        }
    } else if (b == ';' || b == ':') {
        if (t->n_inter) t->csi_ignore = true;
        if (t->np < TERM_MAX_PARAMS) {
            t->np++;
            if (t->np < TERM_MAX_PARAMS) t->is_sub[t->np] = b == ':';
        }
    } else if (b >= 0x3C && b <= 0x3F) {
        // Private markers are only valid right after the introducer.
        if (t->np == 0 && t->params[0] == 0 && !t->priv && !t->n_inter)
            t->priv = b;
        else
            t->csi_ignore = true;
    } else if (b < 0x30) {
        if (t->n_inter == 0) t->inter = b;
        t->n_inter = (u8)MIN(t->n_inter + 1, 3);
    } else {
        t->state = ST_GROUND;
        if (t->csi_ignore) return;
        // np becomes the parameter count; "CSI m" counts as one default.
        t->np = MIN(t->np + 1, TERM_MAX_PARAMS);
        csi_dispatch(t, b);
    }
}

static void utf8_start(Term *t, u8 b) {
    t->u_lo = 0x80;
    t->u_hi = 0xBF;
    if (b >= 0xC2 && b <= 0xDF) {
        t->u_need = 1;
        t->u_cp = b & 0x1F;
    } else if (b >= 0xE0 && b <= 0xEF) {
        t->u_need = 2;
        t->u_cp = b & 0x0F;
        if (b == 0xE0) t->u_lo = 0xA0; // overlong
        if (b == 0xED) t->u_hi = 0x9F; // surrogates
    } else if (b >= 0xF0 && b <= 0xF4) {
        t->u_need = 3;
        t->u_cp = b & 0x07;
        if (b == 0xF0) t->u_lo = 0x90; // overlong
        if (b == 0xF4) t->u_hi = 0x8F; // above U+10FFFF
    } else {
        put_char(t, UTF8_REPLACEMENT);
    }
}

static void feed_byte(Term *t, u8 b) {
    switch (t->state) {
    case ST_OSC:
    case ST_STR:
        if (b == 0x1B)
            t->state = ST_STR_ESC;
        else if (b == 0x07)
            string_end(t);
        else if (b == 0x18 || b == 0x1A)
            t->state = ST_GROUND;
        else if (t->str_is_osc && b >= 0x20 && t->osc_len < TERM_OSC_MAX)
            t->osc[t->osc_len++] = b; // anything past the bound is dropped
        else if (t->str_kind && b >= 0x20 && b < 0x7F && t->str.len < TERM_STRING_MAX)
            array_push(&t->str, b);
        else if (t->str_kind && b >= 0x20 && b < 0x7F)
            t->str_full = true;
        return;
    case ST_STR_ESC:
        if (b == '\\') {
            string_end(t);
            return;
        }
        // Not ST: the string is abandoned and b belongs to a new sequence.
        esc_enter(t);
        break;
    default:
        break;
    }

    if (t->u_need) {
        if (b >= t->u_lo && b <= t->u_hi) {
            t->u_cp = (t->u_cp << 6) | (b & 0x3F);
            t->u_lo = 0x80;
            t->u_hi = 0xBF;
            if (--t->u_need == 0) put_char(t, t->u_cp);
            return;
        }
        // Truncated character: replace it, then handle b on its own.
        t->u_need = 0;
        put_char(t, UTF8_REPLACEMENT);
    }

    if (b < 0x20) {
        // C0 controls act immediately, even in the middle of a sequence.
        if (b == 0x1B)
            esc_enter(t);
        else if (b == 0x18 || b == 0x1A)
            t->state = ST_GROUND;
        else
            execute(t, b);
        return;
    }
    if (b == 0x7F) return;

    switch (t->state) {
    case ST_GROUND:
        if (b >= 0x80)
            utf8_start(t, b);
        else
            put_ascii(t, b);
        break;
    case ST_ESC:
        if (b >= 0x80) break;
        if (b < 0x30) {
            if (t->n_inter == 0) t->inter = b;
            t->n_inter = (u8)MIN(t->n_inter + 1, 3);
        } else {
            esc_dispatch(t, b);
        }
        break;
    case ST_CSI:
        csi_byte(t, b);
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// Public API

Term *term_new(u32 cols, u32 rows, u32 scrollback_lines, TermCallbacks callbacks) {
    Term *t = xalloc(1, sizeof *t);
    t->cols = CLAMP(cols, 1u, TERM_MAX_DIM);
    t->rows = CLAMP(rows, 1u, TERM_MAX_DIM);
    t->cb = callbacks;
    for (u32 s = 0; s < 2; s++) {
        t->screen[s] = xalloc(t->rows, sizeof(Line));
        for (u32 y = 0; y < t->rows; y++) t->screen[s][y] = line_new(t->cols);
    }
    t->sb_cap = MIN(scrollback_lines, TERM_MAX_SCROLLBACK);
    t->sb = xalloc(t->sb_cap, sizeof(Line));
    t->tabs = xalloc(t->cols, 1);
    t->cell_w = 10;
    t->cell_h = 20;
    hard_reset(t);
    return t;
}

void term_free(Term *t) {
    if (!t) return;
    sb_clear(t);
    for (u32 s = 0; s < 2; s++) {
        for (u32 y = 0; y < t->rows; y++) free(t->screen[s][y].cells);
        free(t->screen[s]);
    }
    free(t->sb);
    free(t->tabs);
    images_clear(t);
    array_free(&t->images);
    array_free(&t->placements);
    array_free(&t->kitty_data);
    array_free(&t->str);
    free(t);
}

void term_feed(Term *t, const u8 *data, usize len) {
    if (len == 0) return;
    for (usize i = 0; i < len; i++) feed_byte(t, data[i]);
    // Coarse on purpose: a redraw too many is cheap, a missed one is a bug.
    t->generation++;
}

static void line_set_cols(Term *t, Line *l, u32 cols) {
    if (cols < t->cols) wide_break(t, l, cols);
    l->cells = xrealloc(l->cells, cols, sizeof(TermCell));
    if (cols > t->cols) cells_blank(l->cells, t->cols, cols, (TermColor){0});
}

// Changes the height of one screen. *cy is that screen's cursor row: lines
// above it are the ones worth keeping, so they leave through the top (into
// scrollback on the main screen) and blank lines below it are dropped first.
static void screen_set_rows(Term *t, u32 s, u32 rows, u32 *cy) {
    Line *lines = t->screen[s];
    u32 old = t->rows;
    bool history = s == 0 && t->sb_cap > 0;
    *cy = MIN(*cy, old - 1);
    if (rows < old) {
        u32 shift = *cy + 1 > rows ? *cy + 1 - rows : 0;
        for (u32 i = 0; i < shift; i++) {
            Line l = lines[i];
            if (history) l = sb_push(t, l);
            free(l.cells);
        }
        memmove(lines, lines + shift, (old - shift) * sizeof(Line));
        for (u32 i = rows; i < old - shift; i++) free(lines[i].cells);
        lines = xrealloc(lines, rows, sizeof(Line));
        *cy -= shift;
    } else {
        lines = xrealloc(lines, rows, sizeof(Line));
        u32 pull = history ? MIN(rows - old, t->sb_count) : 0;
        memmove(lines + pull, lines, old * sizeof(Line));
        for (u32 i = 0; i < pull; i++) lines[pull - 1 - i] = sb_pop_newest(t);
        for (u32 i = old + pull; i < rows; i++) lines[i] = line_new(t->cols);
        *cy += pull;
    }
    t->screen[s] = lines;
}

// Reflow: the main screen and its scrollback laid out again for a new width. Rows joined by
// autowrap form one logical line, which is cut again at the new width; rows that ended with a
// real line break stay separate. Lines are rebuilt one at a time into `out`.
typedef struct Reflow {
    Line *out;
    u32 len, cap;
    u32 cols; // the new width
    u32 x;    // where the next cell goes in the last row of out
} Reflow;

static bool cell_pristine(const TermCell *c) {
    return c->cp == 0 && c->combining[0] == 0 && c->attrs == 0 && c->image == 0;
}

static void reflow_row(Reflow *rf) {
    if (rf->len == rf->cap) {
        rf->cap = rf->cap ? rf->cap * 2 : 64; // mutate: ignore (any growth that grows will do)
        rf->out = xrealloc(rf->out, rf->cap, sizeof(Line));
    }
    rf->out[rf->len++] = line_new(rf->cols);
    rf->x = 0;
}

// Where a logical offset of the line being laid out ended up.
typedef struct ReflowMark {
    i64 offset; // in cells of the logical line; negative when not in this line
    u32 row, col;
    bool found;
    bool past_edge; // the offset is beyond the last column: col is the last one
} ReflowMark;

// Lays out one logical line of n cells, starting a new row. Marks at an offset past the
// cells stay on the line's last row, as far right as fits.
static void reflow_line(Reflow *rf, const TermCell *cells, u32 n, ReflowMark *marks, u32 nmarks) {
    reflow_row(rf);
    for (u32 i = 0; i < n; i++) {
        TermCell c = cells[i];
        u32 w = 1;
        if (c.attrs & TERM_WIDE_TAIL) continue; // placed with its head
        if (c.attrs & TERM_WIDE) {
            if (i + 1 < n && (cells[i + 1].attrs & TERM_WIDE_TAIL))
                w = 2;
            else
                c.attrs &= (u8)~TERM_WIDE;
        }
        if (w > rf->cols) continue; // a wide character has no room in one column
        if (rf->x + w > rf->cols) {
            rf->out[rf->len - 1].wrapped = true;
            reflow_row(rf);
        }
        for (u32 m = 0; m < nmarks; m++)
            if (!marks[m].found && marks[m].offset >= 0 && (u64)marks[m].offset <= i) {
                marks[m] = (ReflowMark){marks[m].offset, rf->len - 1, rf->x, true, false};
            }
        Line *l = &rf->out[rf->len - 1];
        l->cells[rf->x] = c;
        if (w == 2) l->cells[rf->x + 1] = cells[i + 1];
        rf->x += w;
    }
    for (u32 m = 0; m < nmarks; m++) {
        if (marks[m].found || marks[m].offset < 0) continue;
        u64 col = rf->x + ((u64)marks[m].offset - MIN((u64)marks[m].offset, n));
        marks[m] = (ReflowMark){marks[m].offset, rf->len - 1, (u32)MIN(col, (u64)rf->cols - 1),
                                true, col >= rf->cols};
    }
}

static Line *main_line(Term *t, u32 i) {
    return i < t->sb_count ? &t->sb[(t->sb_head + i) % t->sb_cap] : &t->screen[0][i - t->sb_count];
}

// Re-wraps the main screen and the scrollback to `cols`. *cx, *cy, *pending is the main screen's
// cursor, which stays on the character it was on (or just after it, for a pending wrap). The
// screen keeps the line that was at its top at its top, unless the cursor would leave it.
static void reflow_main(Term *t, u32 cols, u32 *cx, u32 *cy, bool *pending) {
    u32 old = t->cols, rows = t->rows, total = t->sb_count + rows;
    u32 cursor = t->sb_count + MIN(*cy, rows - 1), top = t->sb_count;
    Reflow rf = {.cols = cols};
    TermCell *logical = NULL;
    u32 lcap = 0;
    u32 cur_row = 0, cur_col = 0, top_row = 0;
    bool cur_past = false;
    for (u32 i = 0; i < total;) {
        u32 j = i;
        while (j + 1 < total && main_line(t, j)->wrapped) j++;
        u32 n = 0;
        ReflowMark marks[2] = {{-1, 0, 0, false, false}, {-1, 0, 0, false, false}};
        for (u32 k = i; k <= j; k++) {
            Line *l = main_line(t, k);
            u32 len = old;
            if (k == j) {
                while (len > 0 && cell_pristine(&l->cells[len - 1])) len--;
            } else if (cell_pristine(&l->cells[old - 1]) &&
                       (main_line(t, k + 1)->cells[0].attrs & TERM_WIDE)) {
                len--; // the cell a wide character did not fit in, at the edge
            }
            if (k == cursor) marks[0].offset = (i64)n + MIN(*cx, old - 1) + (*pending ? 1 : 0);
            if (k == top) marks[1].offset = n;
            if (n + len > lcap) {
                lcap = MAX(n + len, lcap * 2);
                logical = xrealloc(logical, lcap, sizeof(TermCell));
            }
            // Before the first line, logical has no memory: no offset is applied to NULL.
            if (len) memcpy(logical + n, l->cells, len * sizeof(TermCell));
            n += len;
            free(l->cells);
            l->cells = NULL;
        }
        reflow_line(&rf, logical, n, marks, 2);
        if (marks[0].found)
            cur_row = marks[0].row, cur_col = marks[0].col, cur_past = marks[0].past_edge;
        if (marks[1].found) top_row = marks[1].row;
        i = j + 1;
    }
    free(logical);
    // Blank rows below the cursor are dropped.
    u32 end = rf.len;
    while (end > cur_row + 1) {
        const Line *l = &rf.out[end - 1];
        bool blank = !l->wrapped;
        for (u32 x = 0; blank && x < cols; x++) blank = cell_pristine(&l->cells[x]);
        if (!blank) break;
        free(rf.out[--end].cells);
    }
    u32 start = MIN(top_row, cur_row);
    if (cur_row - start >= rows) start = cur_row - rows + 1;
    // The screen, then what is left below it (only text after the cursor, when the screen
    // cannot hold it all).
    for (u32 y = 0; y < rows; y++)
        t->screen[0][y] = start + y < end ? rf.out[start + y] : line_new(cols);
    for (u32 i = start + rows; i < end; i++) free(rf.out[i].cells);
    // The rows above become the scrollback, the newest ones if they do not all fit.
    u32 keep = MIN(start, t->sb_cap);
    for (u32 i = 0; i < start - keep; i++) free(rf.out[i].cells);
    for (u32 i = 0; i < t->sb_cap; i++) t->sb[i] = (Line){0};
    for (u32 i = 0; i < keep; i++) t->sb[i] = rf.out[start - keep + i];
    t->sb_head = 0;
    t->sb_count = keep;
    free(rf.out); // mutate: ignore (a leak, seen by ASan only)
    *cx = cur_col;
    *cy = cur_row - start;
    *pending = cur_past;
}

void term_resize(Term *t, u32 cols, u32 rows) {
    cols = CLAMP(cols, 1u, TERM_MAX_DIM);
    rows = CLAMP(rows, 1u, TERM_MAX_DIM);
    if (cols == t->cols && rows == t->rows) return;
    bool alt_width = t->on_alt && cols != t->cols;
    if (cols != t->cols) {
        // The main screen and its history are laid out again; the alternate screen belongs to
        // a full-screen program, which draws it again for the new size, so it is only cut or
        // extended.
        if (t->on_alt)
            reflow_main(t, cols, &t->saved[0].x, &t->saved[0].y, &t->saved[0].wrap_pending);
        else
            reflow_main(t, cols, &t->cx, &t->cy, &t->wrap_pending);
        for (u32 y = 0; y < t->rows; y++) line_set_cols(t, &t->screen[1][y], cols);
        t->tabs = xrealloc(t->tabs, cols, 1);
        if (cols > t->cols) tabs_default(t->tabs, t->cols, cols);
        t->cols = cols;
    }
    if (rows != t->rows) {
        // The inactive screen's cursor is the one saved when it was left.
        screen_set_rows(t, 0, rows, t->on_alt ? &t->saved[0].y : &t->cy);
        screen_set_rows(t, 1, rows, t->on_alt ? &t->cy : &t->saved[1].y);
        t->rows = rows;
    }
    t->lines = t->screen[t->on_alt];
    t->top = 0;
    t->bot = t->rows;
    // A pending wrap survives where the cursor is still just after the last column's character:
    // the main screen's reflow says so, and the alternate screen keeps it only at the same width.
    t->wrap_pending &= !alt_width && t->cx == t->cols - 1;
    t->cx = MIN(t->cx, t->cols - 1);
    t->cy = MIN(t->cy, t->rows - 1);
    t->generation++;
}

void term_set_cell_size(Term *t, u32 width, u32 height) {
    t->cell_w = CLAMP(width, 1u, 1000u);
    t->cell_h = CLAMP(height, 1u, 1000u);
}

bool term_image(const Term *t, u16 id, TermImage *out) {
    const Placement *p = placement_of(t, id);
    if (!p) return false;
    const Image *im = &t->images.items[p->image];
    *out = (TermImage){im->rgba, im->w, im->h, im->serial, p->cols, p->rows};
    return true;
}

u32 term_cols(const Term *t) {
    return t->cols;
}

u32 term_rows(const Term *t) {
    return t->rows;
}

const TermCell *term_row(const Term *t, i32 row) {
    const Line *l = line_at(t, row);
    return l ? l->cells : NULL;
}

bool term_row_wrapped(const Term *t, i32 row) {
    const Line *l = line_at(t, row);
    return l && l->wrapped;
}

u32 term_scrollback_count(const Term *t) {
    return t->on_alt ? 0 : t->sb_count;
}

usize term_memory(const Term *t) {
    usize lines = (usize)t->sb_count + 2 * (usize)t->rows;
    return sizeof *t + lines * t->cols * sizeof(TermCell) +
           ((usize)t->sb_cap + 2 * (usize)t->rows) * sizeof(Line) + t->cols + t->image_bytes +
           t->str.cap + t->kitty_data.cap;
}

void term_cursor(const Term *t, u32 *col, u32 *row, bool *visible) {
    if (col) *col = t->cx;
    if (row) *row = t->cy;
    if (visible) *visible = t->cursor_visible;
}

u32 term_cursor_shape(const Term *t) {
    return t->cursor_shape;
}

bool term_alt_screen(const Term *t) {
    return t->on_alt;
}

bool term_app_cursor_keys(const Term *t) {
    return t->app_cursor;
}

bool term_bracketed_paste(const Term *t) {
    return t->bracketed;
}

u32 term_paste_asks(const Term *t) {
    return t->paste_asks;
}

u32 term_mouse_mode(const Term *t) {
    return t->mouse_mode;
}

bool term_mouse_sgr(const Term *t) {
    return t->mouse_sgr;
}

bool term_focus_events(const Term *t) {
    return t->focus_events;
}

u64 term_generation(const Term *t) {
    return t->generation;
}

static void push_cp(ByteBuf *out, u32 cp) {
    u8 enc[4];
    u32 n = utf8_encode(cp, enc);
    array_append(out, enc, n);
}

void term_copy_text(const Term *t, i32 row0, u32 col0, i32 row1, u32 col1, ByteBuf *out) {
    if (row0 > row1 || (row0 == row1 && col0 > col1)) {
        i32 r = row0;
        u32 c = col0;
        row0 = row1, col0 = col1;
        row1 = r, col1 = c;
    }
    i32 lo = -(i32)term_scrollback_count(t), hi = (i32)t->rows - 1;
    if (row1 < lo || row0 > hi) return;
    if (row0 < lo) row0 = lo, col0 = 0;
    if (row1 > hi) row1 = hi, col1 = t->cols - 1;
    for (i32 r = row0; r <= row1; r++) {
        const Line *l = line_at(t, r);
        const TermCell *cells = l->cells;
        u32 a = r == row0 ? MIN(col0, t->cols) : 0;
        u32 b = r == row1 && col1 < t->cols ? col1 + 1 : t->cols;
        // A selection starting on the second half of a wide character takes it.
        if (a > 0 && a < b && (cells[a].attrs & TERM_WIDE_TAIL)) a--;
        // Spaces at the end of a wrapped row are in the middle of the logical
        // line, so only never-written cells are trimmed there.
        while (b > a && !cells[b - 1].combining[0] &&
               (cells[b - 1].cp == 0 || (cells[b - 1].cp == ' ' && !l->wrapped)))
            b--;
        for (u32 x = a; x < b; x++) {
            const TermCell *c = &cells[x];
            if (c->attrs & TERM_WIDE_TAIL) continue;
            push_cp(out, c->cp ? c->cp : ' ');
            if (c->combining[0]) push_cp(out, c->combining[0]);
            if (c->combining[1]) push_cp(out, c->combining[1]);
        }
        if (r < row1 && !l->wrapped) array_push(out, '\n');
    }
}

// ---------------------------------------------------------------------------
// Search

static bool word_byte(u8 c) {
    return c >= 0x80 || c == '_' || (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z');
}

// Each logical line is searched as UTF-8 text; `at` gives the cell of every byte of it.
typedef struct CellAt {
    i32 row;
    u32 col;
} CellAt;

bool term_search(const Term *t, Str needle, u32 flags, u32 max, TermMatches *out,
                 const char **error) {
    if (error) *error = NULL;
    if (!needle.len) return true;
    // A literal is a pattern with every punctuation character escaped.
    ByteBuf pattern = {0};
    if (flags & TERM_FIND_REGEX) {
        array_append(&pattern, (const u8 *)needle.ptr, needle.len);
    } else {
        for (usize i = 0; i < needle.len; i++) {
            u8 c = (u8)needle.ptr[i];
            if (c < 0x80 && c > ' ' && !word_byte(c)) array_push(&pattern, '\\');
            array_push(&pattern, c);
        }
    }
    Regex *re = regex_compile((Str){(const char *)pattern.items, pattern.len},
                              flags & TERM_FIND_CASE ? 0 : REGEX_ICASE, error);
    array_free(&pattern);
    if (!re) return false;
    ByteBuf text = {0};
    Array(CellAt) at = {0};
    i32 lo = -(i32)term_scrollback_count(t), hi = (i32)t->rows;
    for (i32 r = lo; r < hi && out->len < max;) {
        array_clear(&text);
        array_clear(&at);
        for (;; r++) {
            const Line *l = line_at(t, r);
            u32 len = t->cols;
            // As copied: blanks at the end of the line are not part of it.
            if (!l->wrapped)
                while (len > 0 && (l->cells[len - 1].cp == 0 || l->cells[len - 1].cp == ' ') &&
                       !l->cells[len - 1].combining[0])
                    len--;
            for (u32 x = 0; x < len; x++) {
                const TermCell *c = &l->cells[x];
                if (c->attrs & TERM_WIDE_TAIL) continue;
                u32 cps[3] = {c->cp ? c->cp : ' ', c->combining[0], c->combining[1]};
                for (u32 k = 0; k < 3 && cps[k]; k++) {
                    u8 enc[4];
                    u32 n = utf8_encode(cps[k], enc);
                    array_append(&text, enc, n);
                    for (u32 b = 0; b < n; b++) array_push(&at, ((CellAt){r, x}));
                }
            }
            if (!l->wrapped || r + 1 >= hi) break;
        }
        r++;
        Str line = {(const char *)text.items, text.len};
        RegexMatch m;
        for (usize from = 0;
             from <= line.len && out->len < max && regex_search(re, line, from, &m, 1);) {
            bool word = !(flags & TERM_FIND_WORD) ||
                        ((m.start == 0 || !word_byte((u8)line.ptr[m.start - 1])) &&
                         (m.end >= line.len || !word_byte((u8)line.ptr[m.end])));
            if (m.end > m.start && word) {
                CellAt a = at.items[m.start], b = at.items[m.end - 1];
                const TermCell *last = &line_at(t, b.row)->cells[b.col];
                u32 end_col = (last->attrs & TERM_WIDE) && b.col + 1 < t->cols ? b.col + 1 : b.col;
                TermMatch hit = {a.row, a.col, b.row, end_col};
                array_push(out, hit);
            }
            from = m.end > m.start ? m.end : m.end + 1;
            while (from < line.len && !utf8_is_boundary((u8)line.ptr[from])) from++;
        }
    }
    array_free(&text);
    array_free(&at); // mutate: ignore (a leak, seen by ASan only)
    regex_free(re);
    return true;
}
