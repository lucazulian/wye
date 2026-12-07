#include "base/grapheme.h"

#include "base/utf8.h"

// Property values; must match tools/gen_unicode.py.
enum {
    GCB_OTHER,
    GCB_CR,
    GCB_LF,
    GCB_CONTROL,
    GCB_EXTEND,
    GCB_ZWJ,
    GCB_RI,
    GCB_PREPEND,
    GCB_SPACING_MARK,
    GCB_L,
    GCB_V,
    GCB_T,
    GCB_LV,
    GCB_LVT,
};
#define PROP_GCB(p) ((p) & 0x0F)
#define PROP_EXT_PICT 0x10
#define PROP_INCB(p) (((p) >> 5) & 3)
enum { INCB_NONE, INCB_CONSONANT, INCB_EXTEND, INCB_LINKER };

// Sorted change points: (first code point << 8) | properties.
static const u32 k_table[] = {
#include "base/grapheme_table.inc"
};

static u8 props_of(u32 cp) {
    if (cp < 0x80) {
        if (cp == '\r') return GCB_CR;
        if (cp == '\n') return GCB_LF;
        return (cp < 0x20 || cp == 0x7F) ? GCB_CONTROL : GCB_OTHER;
    }
    usize lo = 0, hi = ARRAY_LEN(k_table);
    while (hi - lo > 1) {
        usize mid = (lo + hi) / 2;
        if ((k_table[mid] >> 8) <= cp)
            lo = mid;
        else
            hi = mid;
    }
    return (u8)(k_table[lo] & 0xFF);
}

static bool is_control(u8 g) {
    return g == GCB_CONTROL || g == GCB_CR || g == GCB_LF;
}

bool grapheme_break(GraphemeState *st, u32 cp) {
    u8 p = props_of(cp);
    u8 b = PROP_GCB(p);
    u8 incb = PROP_INCB(p);
    bool ext_pict = (p & PROP_EXT_PICT) != 0;
    bool brk;
    if (!st->started) {
        brk = true; // GB1
    } else {
        u8 a = st->prev;
        if (a == GCB_CR && b == GCB_LF)
            brk = false; // GB3
        else if (is_control(a) || is_control(b))
            brk = true; // GB4, GB5
        else if (a == GCB_L && (b == GCB_L || b == GCB_V || b == GCB_LV || b == GCB_LVT))
            brk = false; // GB6
        else if ((a == GCB_LV || a == GCB_V) && (b == GCB_V || b == GCB_T))
            brk = false; // GB7
        else if ((a == GCB_LVT || a == GCB_T) && b == GCB_T)
            brk = false; // GB8
        else if (b == GCB_EXTEND || b == GCB_ZWJ)
            brk = false; // GB9
        else if (b == GCB_SPACING_MARK)
            brk = false; // GB9a
        else if (a == GCB_PREPEND)
            brk = false; // GB9b
        else if (incb == INCB_CONSONANT && st->cb_cons && st->cb_link)
            brk = false; // GB9c
        else if (st->ep_zwj && ext_pict)
            brk = false; // GB11
        else if (a == GCB_RI && b == GCB_RI && st->ri_odd)
            brk = false; // GB12, GB13
        else
            brk = true; // GB999
    }

    st->started = true;
    st->ri_odd = (b == GCB_RI) ? !st->ri_odd : false;
    if (ext_pict) {
        st->ep_seq = true;
        st->ep_zwj = false;
    } else if (st->ep_seq && b == GCB_EXTEND) {
        st->ep_zwj = false;
    } else if (st->ep_seq && b == GCB_ZWJ) {
        st->ep_seq = false;
        st->ep_zwj = true;
    } else {
        st->ep_seq = false;
        st->ep_zwj = false;
    }
    if (incb == INCB_CONSONANT) {
        st->cb_cons = true;
        st->cb_link = false;
    } else if (st->cb_cons && incb == INCB_LINKER) {
        st->cb_link = true;
    } else if (!(st->cb_cons && incb == INCB_EXTEND)) {
        st->cb_cons = false;
        st->cb_link = false;
    }
    st->prev = b;
    return brk;
}

usize grapheme_next(Str s, usize offset) {
    if (offset >= s.len) return s.len;
    const u8 *p = (const u8 *)s.ptr;
    GraphemeState st = {0};
    usize i = offset;
    u32 cp;
    i += utf8_decode(p + i, s.len - i, &cp, NULL);
    grapheme_break(&st, cp);
    while (i < s.len) {
        u32 n = utf8_decode(p + i, s.len - i, &cp, NULL);
        if (grapheme_break(&st, cp)) break;
        i += n;
    }
    return i;
}

usize grapheme_prev(Str s, usize offset) {
    if (offset > s.len) offset = s.len;
    usize start = 0;
    while (start < offset) {
        usize next = grapheme_next(s, start);
        if (next >= offset) break;
        start = next;
    }
    return start;
}

usize grapheme_count(Str s) {
    usize n = 0;
    for (usize i = 0; i < s.len; i = grapheme_next(s, i)) n++;
    return n;
}

static const struct {
    u32 first, last;
} k_wide[] = {
#include "base/width_table.inc"
};

u32 grapheme_width(Str cluster) {
    if (cluster.len == 0) return 0;
    u8 b0 = (u8)cluster.ptr[0];
    if (b0 < 0x80 && cluster.len == 1) return 1;
    u32 cp;
    utf8_decode((const u8 *)cluster.ptr, cluster.len, &cp, NULL);
    if (cp < 0x1100) return 1;
    usize lo = 0, hi = ARRAY_LEN(k_wide);
    while (lo < hi) {
        usize mid = (lo + hi) / 2;
        if (cp > k_wide[mid].last)
            lo = mid + 1;
        else if (cp < k_wide[mid].first)
            hi = mid;
        else
            return 2;
    }
    u8 p = props_of(cp);
    if (PROP_GCB(p) == GCB_RI) return 2; // flags
    // Emoji presentation: pictographs in the emoji planes, or anything
    // followed by the emoji variation selector.
    if ((p & PROP_EXT_PICT) && (cp >= 0x1F000 || str_find(cluster, S("\xEF\xB8\x8F")) != STR_NPOS))
        return 2;
    return 1;
}
