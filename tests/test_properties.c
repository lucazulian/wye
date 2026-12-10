// Properties of the core modules, checked on generated input (see prop.h). Each name starts
// with its area, so `wye_tests rope_` runs the rope's examples and properties together, and
// `wye_tests _prop_` runs every property.
#include "prop.h"

#include "base/array.h"
#include "base/base64.h"
#include "base/json.h"
#include "base/utf8.h"
#include "text/buffer.h"
#include "text/diff.h"
#include "text/rope.h"
#include "workspace/conflict.h"
#include "workspace/git.h"

#include <stdlib.h>
#include <string.h>

// --- UTF-8 ----------------------------------------------------------------------------------

PROP(utf8_prop_sanitize_gives_valid_text, 300) {
    Str s = prop_chance(p, 50) ? prop_bytes(p, 40) : prop_utf8(p, 40);
    bool valid = utf8_valid(s);
    prop_label(p, valid ? "valid input" : "invalid input");
    usize prefix = utf8_valid_prefix(s);
    PROP_CHECK(prefix <= s.len);
    PROP_CHECK(utf8_valid(str_sub(s, 0, prefix)));
    PROP_CHECK_EQ(valid, prefix == s.len);
    Str clean = utf8_sanitize(prop_arena(p), s);
    PROP_CHECK(utf8_valid(clean));
    if (valid) PROP_CHECK_STR(clean, s);
}

PROP(utf8_prop_decode_walks_the_whole_text, 300) {
    Str s = prop_chance(p, 70) ? prop_utf8(p, 60) : prop_bytes(p, 60);
    usize at = 0, points = 0, units = 0;
    bool all_valid = true;
    while (at < s.len) {
        u32 cp;
        bool ok;
        u32 n = utf8_decode((const u8 *)s.ptr + at, s.len - at, &cp, &ok);
        PROP_CHECK(n >= 1 && n <= 4 && at + n <= s.len);
        if (n == 0) break;
        PROP_CHECK(cp <= 0x10FFFF);
        if (ok) {
            u8 enc[4];
            PROP_CHECK_EQ(utf8_encode(cp, enc), n); // shortest form only
            PROP_CHECK(memcmp(enc, s.ptr + at, n) == 0);
        } else {
            PROP_CHECK_EQ(cp, UTF8_REPLACEMENT);
            PROP_CHECK_EQ(n, 1);
        }
        all_valid &= ok;
        points++;
        units += cp > 0xFFFF ? 2 : 1;
        at += n;
    }
    PROP_CHECK_EQ(all_valid, utf8_valid(s));
    if (all_valid) {
        PROP_CHECK_EQ(utf8_count(s), points);
        PROP_CHECK_EQ(utf8_utf16_len(s), units);
    }
}

// --- Base64 ---------------------------------------------------------------------------------

PROP(base64_prop_roundtrip, 300) {
    Str data = prop_bytes(p, 64);
    Str enc = base64_encode(prop_arena(p), data);
    PROP_CHECK_EQ(enc.len, (data.len + 2) / 3 * 4);
    Str dec = {0};
    PROP_CHECK(base64_decode(prop_arena(p), enc, &dec));
    PROP_CHECK_STR(dec, data);
    // A length that is not a multiple of four is never canonical.
    Str longer = str_concat(prop_arena(p), enc, prop_chance(p, 50) ? S("A") : S("AAA"));
    PROP_CHECK(!base64_decode(prop_arena(p), longer, &dec));
}

PROP(base64_prop_decode_accepts_only_what_encode_makes, 300) {
    Str text = prop_from(p, S("AQgw+/=Zz09"), 16);
    Str dec = {0};
    if (!base64_decode(prop_arena(p), text, &dec)) return;
    prop_label(p, "decoded");
    PROP_CHECK_STR(base64_encode(prop_arena(p), dec), text);
}

// --- Strings --------------------------------------------------------------------------------

static usize naive_find(Str h, Str n) {
    if (n.len == 0) return 0;
    for (usize i = 0; i + n.len <= h.len; i++)
        if (memcmp(h.ptr + i, n.ptr, n.len) == 0) return i;
    return STR_NPOS;
}

PROP(str_prop_find_matches_naive_search, 400) {
    Str h = prop_from(p, S("ab"), 30), n = prop_from(p, S("ab"), 4);
    usize want = naive_find(h, n);
    prop_label(p, want != STR_NPOS ? "found" : "not found");
    PROP_CHECK_EQ(str_find(h, n), want);
}

// --- JSON -----------------------------------------------------------------------------------

static void gen_json(Prop *p, JsonWriter *w, u32 depth) {
    u32 kind = prop_weighted(p, (const u32[]){5, 5, 15, 15, depth ? 6 : 0, depth ? 6 : 0}, 6);
    switch (kind) {
    case 0:
        json_write_null(w);
        break;
    case 1:
        json_write_bool(w, prop_bool(p));
        break;
    case 2:
        if (prop_bool(p))
            json_write_int(w, prop_i64(p, INT64_MIN / 2, INT64_MAX / 2));
        else
            json_write_num(w, prop_f64(p));
        break;
    case 3:
        json_write_str(w, prop_chance(p, 80) ? prop_utf8(p, 20) : prop_bytes(p, 10));
        break;
    case 4: {
        json_begin_array(w);
        u32 n = 0;
        while (prop_more(p, &n, 3, 8)) gen_json(p, w, depth - 1);
        json_end_array(w);
        break;
    }
    default: {
        json_begin_object(w);
        u32 n = 0;
        while (prop_more(p, &n, 3, 8)) {
            json_key(w, str_cstr(prop_arena(p), prop_utf8(p, 8)));
            gen_json(p, w, depth - 1);
        }
        json_end_object(w);
        break;
    }
    }
}

static bool json_same(const JsonValue *a, const JsonValue *b) {
    if (a->type != b->type) return false;
    switch (a->type) {
    case JSON_NULL:
        return true;
    case JSON_BOOL:
        return a->boolean == b->boolean;
    case JSON_NUMBER:
        return a->number == b->number;
    case JSON_STRING:
        return str_eq(a->string, b->string);
    case JSON_ARRAY:
        if (a->item_count != b->item_count) return false;
        for (u32 i = 0; i < a->item_count; i++)
            if (!json_same(a->items[i], b->items[i])) return false;
        return true;
    case JSON_OBJECT:
        if (a->member_count != b->member_count) return false;
        for (u32 i = 0; i < a->member_count; i++)
            if (!str_eq(a->members[i].key, b->members[i].key) ||
                !json_same(a->members[i].value, b->members[i].value))
                return false;
        return true;
    }
    return false;
}

PROP(json_prop_written_values_parse_back, 300) {
    ByteBuf first = {0}, second = {0};
    JsonWriter w = json_writer(&first);
    gen_json(p, &w, 4);
    Str text = {(const char *)first.items, first.len};
    prop_note(p, "json %.*s", STR_ARG(text));
    Str error = {0};
    JsonValue *v = json_parse(prop_arena(p), text, &error);
    PROP_CHECK(v != NULL);
    if (v) {
        prop_label(p, v->type == JSON_OBJECT || v->type == JSON_ARRAY ? "container" : "scalar");
        JsonWriter w2 = json_writer(&second);
        json_write_value(&w2, v);
        Str again = {(const char *)second.items, second.len};
        JsonValue *v2 = json_parse(prop_arena(p), again, NULL);
        PROP_CHECK(v2 != NULL && json_same(v, v2));
        // The text may change once (an integer from json_write_int can come back in the form
        // json_write_num gives it), but writing what was read is then a fixed point.
        if (v2) {
            ByteBuf third = {0};
            JsonWriter w3 = json_writer(&third);
            json_write_value(&w3, v2);
            PROP_CHECK_STR(((Str){(const char *)third.items, third.len}), again);
            array_free(&third);
        }
    }
    array_free(&first);
    array_free(&second);
}

PROP(json_prop_damaged_text_parses_or_fails_cleanly, 300) {
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    gen_json(p, &w, 3);
    u32 damage = 0;
    while (buf.len && prop_more(p, &damage, 2, 4)) {
        u32 at = prop_u32(p, (u32)buf.len - 1);
        buf.items[at] = (u8)prop_from(p, S("{}[]\",:01e-.ntf\\ /*"), 1).ptr[0];
    }
    Str text = {(const char *)buf.items, buf.len};
    Str error = {0};
    JsonValue *v = json_parse(prop_arena(p), text, &error);
    prop_label(p, v ? "still parses" : "rejected");
    if (v) {
        PROP_CHECK(error.len == 0);
        ByteBuf again = {0};
        JsonWriter w2 = json_writer(&again);
        json_write_value(&w2, v);
        JsonValue *v2 =
            json_parse(prop_arena(p), (Str){(const char *)again.items, again.len}, NULL);
        PROP_CHECK(v2 != NULL && json_same(v, v2));
        array_free(&again);
    } else {
        PROP_CHECK(error.len > 0);
    }
    array_free(&buf);
}

// --- Rope -----------------------------------------------------------------------------------

static Str model_str(const ByteBuf *m) {
    return (Str){(const char *)m->items, m->len};
}

PROP(rope_prop_edits_match_model, 200) {
    Rope rope = rope_new();
    ByteBuf model = {0};
    u32 steps = 0;
    while (prop_more(p, &steps, 12, 60)) {
        u32 a = prop_u32(p, (u32)model.len);
        u32 b = prop_range_u32(p, a, MIN((u32)model.len, a + 16));
        Str text = prop_chance(p, 20) ? prop_utf8(p, 400) : prop_utf8(p, 12);
        prop_note(p, "replace %u..%u with %zu bytes", a, b, text.len);
        rope_replace(&rope, a, b, text);
        ByteBuf next = {0};
        array_append(&next, model.items, a);
        array_append(&next, (const u8 *)text.ptr, text.len);
        array_append(&next, model.items + b, model.len - b);
        array_free(&model);
        model = next;
    }
    rope_check(&rope);
    PROP_CHECK_EQ(rope_len(&rope), model.len);
    PROP_CHECK_STR(rope_to_str(&rope, prop_arena(p)), model_str(&model));
    TextSummary s1 = rope_summary(&rope), s2 = text_summarize(model_str(&model));
    PROP_CHECK(memcmp(&s1, &s2, sizeof s1) == 0);
    rope_free(&rope);
    array_free(&model);
}

PROP(rope_prop_split_and_join_restore_the_text, 200) {
    Str text = prop_chance(p, 30) ? prop_utf8(p, 3000) : prop_utf8(p, 80);
    Rope rope = rope_from_str(text);
    u32 at = prop_u32(p, (u32)text.len);
    Rope left = rope_new(), right = rope_new();
    rope_split(&rope, at, &left, &right);
    rope_check(&left);
    rope_check(&right);
    PROP_CHECK_STR(rope_to_str(&left, prop_arena(p)), str_sub(text, 0, at));
    PROP_CHECK_STR(rope_to_str(&right, prop_arena(p)), str_sub(text, at, text.len));
    rope_append_rope(&left, right);
    rope_check(&left);
    Rope whole = rope_from_str(text);
    PROP_CHECK(rope_eq(&left, &whole));
    u32 a = prop_u32(p, (u32)text.len), b = prop_range_u32(p, a, (u32)text.len);
    Rope slice = rope_slice(&whole, a, b);
    PROP_CHECK_STR(rope_to_str(&slice, prop_arena(p)), str_sub(text, a, b));
    rope_free(&slice);
    rope_free(&whole);
    rope_free(&left);
    rope_free(&rope);
}

PROP(rope_prop_points_and_offsets_agree, 200) {
    Str text = prop_utf8(p, 400);
    Rope rope = rope_from_str(text);
    u32 off = prop_u32(p, (u32)text.len);
    while (off > 0 && off < text.len && !utf8_is_boundary((u8)text.ptr[off])) off--;
    TextPoint pt = rope_offset_to_point(&rope, off);
    PROP_CHECK_EQ(rope_point_to_offset(&rope, pt), off);
    // The same, counted by hand.
    u32 row = 0, line_start = 0;
    for (u32 i = 0; i < off; i++)
        if (text.ptr[i] == '\n') row++, line_start = i + 1;
    PROP_CHECK_EQ(pt.row, row);
    PROP_CHECK_EQ(pt.col, off - line_start);
    PROP_CHECK_EQ(rope_line_start(&rope, row), line_start);
    TextPointUtf16 p16 = rope_offset_to_point_utf16(&rope, off);
    PROP_CHECK_EQ(p16.row, row);
    PROP_CHECK_EQ(p16.col, utf8_utf16_len(str_sub(text, line_start, off)));
    PROP_CHECK_EQ(rope_point_utf16_to_offset(&rope, p16), off);
    rope_free(&rope);
}

// --- Buffer and operations -------------------------------------------------------------------

static const char *const k_words[] = {"a", "bc", "\n", "\xC3\xA9", "\xF0\x9F\x99\x82", "wxyz ", ""};

// One random action on a buffer: an edit, an undo, a redo or a selection change.
static void random_action(Prop *p, Buffer *b) {
    switch (prop_weighted(p, (const u32[]){70, 12, 8, 10}, 4)) {
    case 0: {
        u32 len = buf_len(b);
        u32 start = prop_u32(p, len);
        u32 end = prop_range_u32(p, start, MIN(len, start + 8));
        Str text =
            prop_chance(p, 85) ? prop_one_of(p, k_words, ARRAY_LEN(k_words)) : prop_utf8(p, 30);
        prop_note(p, "replica %u: edit %u..%u \"%.*s\"", buf_replica(b), start, end, STR_ARG(text));
        buf_edit(b, start, end, text);
        break;
    }
    case 1:
        prop_note(p, "replica %u: undo", buf_replica(b));
        buf_undo(b);
        break;
    case 2:
        prop_note(p, "replica %u: redo", buf_replica(b));
        buf_redo(b);
        break;
    default: {
        u32 len = buf_len(b), a = prop_u32(p, len), z = prop_range_u32(p, a, len);
        Selection sel = {buf_anchor_at(b, a, BIAS_RIGHT), buf_anchor_at(b, z, BIAS_LEFT),
                         prop_bool(p)};
        buf_set_selections(b, &sel, 1);
        break;
    }
    }
}

PROP(buffer_prop_operations_survive_the_wire, 150) {
    Buffer *b = buf_new(1 + prop_u32(p, 100), S("base\ntext"));
    u32 steps = 0;
    while (prop_more(p, &steps, 15, 80)) random_action(p, b);
    for (usize i = 0; i < buf_op_count(b); i++) {
        const Operation *op = buf_op(b, i);
        ByteBuf enc = {0};
        op_encode(op, &enc);
        usize used = 0;
        Operation *dec = op_decode(enc.items, enc.len, &used);
        PROP_CHECK(dec != NULL);
        PROP_CHECK_EQ(used, enc.len);
        if (dec) PROP_CHECK(op_eq(op, dec));
        op_free(dec);
        array_free(&enc);
    }
    buf_check(b);
    buf_free(b);
}

PROP(buffer_prop_undo_all_and_redo_all, 150) {
    Str base = prop_utf8(p, 30);
    Buffer *b = buf_new(1, base);
    u32 steps = 0;
    while (prop_more(p, &steps, 15, 60)) random_action(p, b);
    // Undos among the actions may have left something to redo: the furthest state is the one
    // with every redo done.
    while (buf_redo(b)) {
    }
    Str final = rope_to_str(buf_text(b), prop_arena(p));
    u32 undone = 0;
    while (buf_undo(b)) undone++;
    PROP_CHECK_STR(rope_to_str(buf_text(b), prop_arena(p)), base);
    for (u32 i = 0; i < undone; i++) PROP_CHECK(buf_redo(b) != NULL);
    PROP_CHECK(buf_redo(b) == NULL);
    PROP_CHECK_STR(rope_to_str(buf_text(b), prop_arena(p)), final);
    buf_check(b);
    buf_free(b);
}

typedef Array(ByteBuf) Wire;

// Three replicas edit at once; operations reach each of the others late, out of order and
// sometimes twice. Once everything is delivered the texts are equal.
PROP(buffer_prop_replicas_converge, 150) {
    enum { N = 3 };
    Buffer *bufs[N];
    Wire inbox[N] = {{0}};
    usize sent[N] = {0}; // operations of replica i already put on the wire
    for (u32 i = 0; i < N; i++) bufs[i] = buf_new(i + 1, S("shared\n"));

    u32 steps = 0;
    while (prop_more(p, &steps, 25, 120)) {
        u32 r = prop_pick(p, N);
        if (prop_chance(p, 60)) {
            random_action(p, bufs[r]);
        } else if (inbox[r].len) {
            u32 k = prop_u32(p, (u32)inbox[r].len - 1);
            ByteBuf msg = inbox[r].items[k];
            Operation *op = op_decode(msg.items, msg.len, NULL);
            PROP_CHECK(op != NULL);
            if (op) buf_apply(bufs[r], op);
            op_free(op);
            prop_note(p, "replica %u: receives a message", r + 1);
            if (prop_chance(p, 85)) { // otherwise kept, to be delivered again
                array_free(&inbox[r].items[k]);
                array_remove(&inbox[r], k);
            }
        }
        // New operations of every replica go on the wire to the others.
        for (u32 i = 0; i < N; i++) {
            for (; sent[i] < buf_op_count(bufs[i]); sent[i]++) {
                const Operation *op = buf_op(bufs[i], sent[i]);
                if (op->id.replica != i + 1) continue; // only its own operations
                for (u32 j = 0; j < N; j++) {
                    if (j == i) continue;
                    ByteBuf enc = {0};
                    op_encode(op, &enc);
                    array_push(&inbox[j], enc);
                }
            }
        }
    }
    // Deliver what is left, in order; deferred operations wait for what they depend on.
    for (u32 j = 0; j < N; j++) {
        for (usize k = 0; k < inbox[j].len; k++) {
            Operation *op = op_decode(inbox[j].items[k].items, inbox[j].items[k].len, NULL);
            if (op) buf_apply(bufs[j], op);
            op_free(op);
            array_free(&inbox[j].items[k]);
        }
        array_free(&inbox[j]);
    }
    Str first = rope_to_str(buf_text(bufs[0]), prop_arena(p));
    for (u32 i = 0; i < N; i++) {
        buf_check(bufs[i]);
        PROP_CHECK_EQ(buf_deferred_count(bufs[i]), 0);
        if (i) PROP_CHECK_STR(rope_to_str(buf_text(bufs[i]), prop_arena(p)), first);
        buf_free(bufs[i]);
    }
}

// --- Diff -----------------------------------------------------------------------------------

typedef Array(Str) Lines;

static void split_lines(Str text, Lines *out) {
    usize start = 0;
    for (usize i = 0; i < text.len; i++) {
        if (text.ptr[i] != '\n') continue;
        array_push(out, str_sub(text, start, i));
        start = i + 1;
    }
    if (start < text.len) array_push(out, str_sub(text, start, text.len));
}

static usize lcs_len(const Lines *a, const Lines *b) {
    usize *row = calloc(b->len + 1, sizeof *row);
    for (usize i = 0; i < a->len; i++) {
        usize diag = 0;
        for (usize j = 0; j < b->len; j++) {
            usize up = row[j + 1];
            row[j + 1] = str_eq(a->items[i], b->items[j]) ? diag + 1 : MAX(up, row[j]);
            diag = up;
        }
    }
    usize len = row[b->len];
    free(row);
    return len;
}

// A text and a variation of it: some of its lines removed, changed or added.
static Str vary(Prop *p, Str text) {
    if (prop_chance(p, 20)) return prop_lines(p, 12, 6);
    Lines lines = {0};
    split_lines(text, &lines);
    ByteBuf out = {0};
    for (usize i = 0; i <= lines.len; i++) {
        while (prop_chance(p, 15)) {
            Str extra = prop_lines(p, 1, 6);
            array_append(&out, extra.ptr, extra.len);
            if (!extra.len || extra.ptr[extra.len - 1] != '\n') array_push(&out, '\n');
        }
        if (i == lines.len) break;
        u32 what = prop_weighted(p, (const u32[]){80, 10, 10}, 3);
        if (what == 1) continue; // removed
        Str line = what == 2 ? prop_one_of(p, (const char *const[]){"changed", "x;", ""}, 3)
                             : lines.items[i];
        array_append(&out, line.ptr, line.len);
        array_push(&out, '\n');
    }
    array_free(&lines);
    Str s = str_dup(prop_arena(p), (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

PROP(diff_prop_hunks_rebuild_the_new_text, 300) {
    Str a = prop_lines(p, 14, 6), b = vary(p, a);
    prop_note(p, "old \"%.*s\"", STR_ARG(a));
    prop_note(p, "new \"%.*s\"", STR_ARG(b));
    DiffHunks hunks = {0};
    diff_lines(a, b, &hunks);
    Lines la = {0}, lb = {0};
    split_lines(a, &la);
    split_lines(b, &lb);
    usize i = 0, j = 0, edits = 0;
    for (usize h = 0; h < hunks.len && !prop_failed(p); h++) {
        DiffHunk k = hunks.items[h];
        PROP_CHECK(k.old_count + k.new_count > 0);
        PROP_CHECK(k.old_start >= i && k.new_start >= j);
        PROP_CHECK(h == 0 || k.old_start > i); // maximal: hunks never touch
        PROP_CHECK(k.old_start + k.old_count <= la.len && k.new_start + k.new_count <= lb.len);
        PROP_CHECK_EQ(k.old_start - i, k.new_start - j);
        if (prop_failed(p)) break;
        for (; i < k.old_start; i++, j++) PROP_CHECK_STR(la.items[i], lb.items[j]);
        i += k.old_count;
        j += k.new_count;
        edits += k.old_count + k.new_count;
    }
    if (!prop_failed(p)) {
        PROP_CHECK_EQ(la.len - i, lb.len - j);
        for (; i < la.len && j < lb.len; i++, j++) PROP_CHECK_STR(la.items[i], lb.items[j]);
        // Small inputs are far below the coarse-hunk limit, so the script is the shortest.
        PROP_CHECK_EQ(edits, la.len + lb.len - 2 * lcs_len(&la, &lb));
    }
    prop_label(p, hunks.len == 0 ? "no change" : hunks.len == 1 ? "one hunk" : "several hunks");
    array_free(&la);
    array_free(&lb);
    array_free(&hunks);
}

PROP(diff_prop_words_are_ordered_ranges, 300) {
    Str alphabet = S("abc xyz_();=\t");
    Str a = prop_from(p, alphabet, 40);
    Str b = prop_chance(p, 50) ? prop_from(p, alphabet, 40) : a;
    if (b.len && prop_chance(p, 70)) { // a small change of a
        ByteBuf m = {0};
        u32 at = prop_u32(p, (u32)a.len);
        Str ins = prop_from(p, S("xy _(;"), 5);
        array_append(&m, a.ptr, at);
        array_append(&m, ins.ptr, ins.len);
        array_append(&m, a.ptr + at, a.len - at);
        b = str_dup(prop_arena(p), (Str){(const char *)m.items, m.len});
        array_free(&m);
    }
    DiffSpans sa = {0}, sb = {0};
    if (diff_words(a, b, &sa, &sb)) {
        prop_label(p, "compared word by word");
        const DiffSpans *spans[2] = {&sa, &sb};
        const usize lens[2] = {a.len, b.len};
        for (u32 side = 0; side < 2; side++) {
            u32 prev = 0;
            for (usize i = 0; i < spans[side]->len; i++) {
                DiffSpan s = spans[side]->items[i];
                PROP_CHECK(s.start < s.end && s.end <= lens[side]);
                PROP_CHECK(i == 0 || s.start > prev); // apart
                prev = s.end;
            }
        }
        if (str_eq(a, b)) PROP_CHECK(sa.len == 0 && sb.len == 0);
    } else {
        PROP_CHECK(sa.len == 0 && sb.len == 0);
    }
    array_free(&sa);
    array_free(&sb);
}

// --- Git branches and stashes ---------------------------------------------------------------

static void put_fields(ByteBuf *out, const Str *fields, u32 n) {
    for (u32 i = 0; i < n; i++) {
        if (i) array_push(out, 0);
        array_append(out, (const u8 *)fields[i].ptr, fields[i].len);
    }
    array_push(out, '\n');
}

// What git writes for a list of branches, with lines of the wrong shape among them, parses
// back to the same branches, in the same order.
PROP(git_prop_branches_written_parse_back, 300) {
    Arena *a = prop_arena(p);
    Str chars = S("ab /-_'*.:{}@ \t");
    GitBranch want[16];
    u32 lines = 0, count = 0;
    ByteBuf text = {0};
    while (prop_more(p, &lines, 6, ARRAY_LEN(want))) {
        if (prop_chance(p, 20)) {
            // A line with another number of fields than five.
            Str junk[8];
            u32 n = prop_u32(p, 7);
            if (n >= 5) n++;
            for (u32 i = 0; i < n; i++) junk[i] = prop_from(p, chars, 4);
            put_fields(&text, junk, n);
            continue;
        }
        GitBranch *b = &want[count++];
        b->head = prop_bool(p);
        b->name = str_concat(a, S("b"), prop_from(p, chars, 8));
        b->author = prop_from(p, chars, 8);
        b->when = prop_from(p, chars, 8);
        b->subject = prop_from(p, chars, 12);
        Str fields[5] = {b->head ? S("*") : S(" "), b->name, b->author, b->when, b->subject};
        put_fields(&text, fields, 5);
    }
    if (text.len && prop_bool(p)) text.len--; // the last newline is optional
    GitBranch *got;
    u32 n = git_parse_branches((Str){(const char *)text.items, text.len}, a, &got);
    PROP_CHECK_EQ(n, count);
    for (u32 i = 0; i < MIN(n, count); i++) {
        PROP_CHECK_STR(got[i].name, want[i].name);
        PROP_CHECK_STR(got[i].author, want[i].author);
        PROP_CHECK_STR(got[i].when, want[i].when);
        PROP_CHECK_STR(got[i].subject, want[i].subject);
        PROP_CHECK(got[i].head == want[i].head);
    }
    array_free(&text);
}

// --- Merge conflicts ------------------------------------------------------------------------

// Lines that look like markers and are not: too short, too long, indented, glued to a label.
static const char *const k_near_markers[] = {
    "x",         "",         "<<<<<< six", "<<<<<<<< eight", " <<<<<<< in", "<<<<<<<glued",
    "======= x", "========", "|||||| six", ">>>>>>>> eight", "a =======",   ">>>>>>>b",
};

static void put_line(ByteBuf *out, Str line) {
    array_append(out, (const u8 *)line.ptr, line.len);
    array_push(out, '\n');
}

static Str put_side(Prop *p, ByteBuf *out) {
    usize from = out->len;
    u32 lines = 0;
    while (prop_more(p, &lines, 2, 5)) put_line(out, prop_one_of(p, k_near_markers, 12));
    return (Str){(const char *)out->items + from, out->len - from}; // valid until out grows
}

// A text of plain lines and regions git could have written parses to exactly those regions,
// with their sides and labels; resolving each one, from the last, gives the text the choices
// stand for.
PROP(conflict_prop_written_regions_parse_back, 300) {
    Arena *a = prop_arena(p);
    ByteBuf text = {0}, want = {0};
    typedef struct {
        usize ours, base, theirs, ours_len, base_len, theirs_len; // offsets into text
        Str ours_label, base_label, theirs_label;
        bool has_base;
        ConflictChoice choice;
    } Expected;
    Expected regions[8];
    u32 count = 0, parts = 0;
    Str label_chars = S("ab/-_.0");
    bool last_is_region = false;
    usize last_chosen_len = 0;
    while (prop_more(p, &parts, 5, 12)) {
        if (count == ARRAY_LEN(regions) || prop_chance(p, 50)) {
            Str line = prop_one_of(p, k_near_markers, 12);
            put_line(&text, line);
            put_line(&want, line);
            last_is_region = false;
            continue;
        }
        Expected *e = &regions[count++];
        e->ours_label = prop_from(p, label_chars, 6);
        e->theirs_label = prop_from(p, label_chars, 6);
        e->base_label = prop_from(p, label_chars, 6);
        e->has_base = prop_chance(p, 40);
        e->choice = (ConflictChoice)prop_pick(p, 4);
        put_line(&text, str_concat(a, S("<<<<<<< "), e->ours_label));
        e->ours = text.len;
        e->ours_len = put_side(p, &text).len;
        if (e->has_base) {
            put_line(&text, e->base_label.len ? str_concat(a, S("||||||| "), e->base_label)
                                              : S("|||||||"));
            e->base = text.len;
            e->base_len = put_side(p, &text).len;
        }
        put_line(&text, S("======="));
        e->theirs = text.len;
        e->theirs_len = put_side(p, &text).len;
        put_line(&text, str_concat(a, S(">>>>>>> "), e->theirs_label));
        Str t = {(const char *)text.items, text.len};
        Str ours = str_sub(t, e->ours, e->ours + e->ours_len),
            theirs = str_sub(t, e->theirs, e->theirs + e->theirs_len);
        Str chosen = e->choice == CONFLICT_OURS     ? ours
                     : e->choice == CONFLICT_THEIRS ? theirs
                     : e->choice == CONFLICT_BOTH   ? str_concat(a, ours, theirs)
                     : e->has_base                  ? str_sub(t, e->base, e->base + e->base_len)
                                                    : ours;
        array_append(&want, (const u8 *)chosen.ptr, chosen.len);
        last_is_region = true;
        last_chosen_len = chosen.len;
    }
    // The file may end without a newline, after its last marker or its last line.
    if (text.len && prop_chance(p, 30)) {
        text.len--;
        if (!last_is_region || last_chosen_len) want.len--;
        prop_label(p, "no final newline");
    }
    Str t = {(const char *)text.items, text.len};
    prop_note(p, "text: %.*s", STR_ARG(t));
    ConflictRegions got = {0};
    conflict_parse(t, &got);
    PROP_CHECK_EQ(got.len, count);
    for (u32 i = 0; i < MIN(got.len, count); i++) {
        const ConflictRegion *g = &got.items[i];
        Expected *e = &regions[i];
        PROP_CHECK_EQ(g->ours.start, e->ours);
        PROP_CHECK_EQ(g->ours.end - g->ours.start, e->ours_len);
        PROP_CHECK_EQ(g->theirs.start, e->theirs);
        PROP_CHECK_EQ(g->theirs.end - g->theirs.start, e->theirs_len);
        PROP_CHECK_EQ(g->has_base, e->has_base);
        if (e->has_base) {
            PROP_CHECK_EQ(g->base.start, e->base);
            PROP_CHECK_EQ(g->base.end - g->base.start, e->base_len);
            PROP_CHECK_STR(str_sub(t, g->base_label.start, g->base_label.end), e->base_label);
        }
        PROP_CHECK_STR(str_sub(t, g->ours_label.start, g->ours_label.end), e->ours_label);
        PROP_CHECK_STR(str_sub(t, g->theirs_label.start, g->theirs_label.end), e->theirs_label);
    }
    if (got.len == count) {
        ByteBuf out = {0};
        array_append(&out, (const u8 *)t.ptr, t.len);
        for (u32 i = count; i-- > 0;) {
            const ConflictRegion *g = &got.items[i];
            Str with = conflict_resolve(t, g, regions[i].choice, a);
            ByteBuf next = {0};
            array_append(&next, out.items, g->whole.start);
            array_append(&next, (const u8 *)with.ptr, with.len);
            array_append(&next, out.items + g->whole.end, out.len - g->whole.end);
            array_free(&out);
            out = next;
        }
        PROP_CHECK_STR(((Str){(const char *)out.items, out.len}),
                       ((Str){(const char *)want.items, want.len}));
        array_free(&out);
    }
    array_free(&got);
    array_free(&text);
    array_free(&want);
}

// Whatever the lines, the regions found are ordered and apart, their parts nested in them and
// each opened by a marker; the region of an offset is the one a plain search finds.
PROP(conflict_prop_regions_are_well_formed, 300) {
    static const char *const vocabulary[] = {
        "<<<<<<< a", "=======", ">>>>>>> b",   "||||||| o", "x",       "",
        "<<<<<<<",   ">>>>>>>", "<<<<<<<< no", "=======  ", "|||||||",
    };
    ByteBuf text = {0};
    u32 lines = 0;
    while (prop_more(p, &lines, 12, 40)) put_line(&text, prop_one_of(p, vocabulary, 11));
    if (text.len && prop_bool(p)) text.len--;
    Str t = {(const char *)text.items, text.len};
    ConflictRegions got = {0};
    conflict_parse(t, &got);
    if (got.len) prop_label(p, "has regions");
    u32 previous_end = 0;
    for (usize i = 0; i < got.len; i++) {
        const ConflictRegion *g = &got.items[i];
        PROP_CHECK(g->whole.start >= previous_end);
        PROP_CHECK(g->whole.start < g->ours.start && g->ours.start <= g->ours.end);
        u32 after_ours = g->has_base ? g->base.end : g->ours.end;
        if (g->has_base) PROP_CHECK(g->ours.end < g->base.start && g->base.start <= g->base.end);
        PROP_CHECK(after_ours < g->theirs.start && g->theirs.start <= g->theirs.end);
        PROP_CHECK(g->theirs.end < g->whole.end && g->whole.end <= t.len);
        PROP_CHECK(str_starts_with(str_sub(t, g->whole.start, t.len), S("<<<<<<<")));
        PROP_CHECK(str_starts_with(str_sub(t, g->theirs.end, t.len), S(">>>>>>>")));
        u32 sep = g->theirs.start - 1; // the separator's line ends there
        while (sep > 0 && t.ptr[sep - 1] != '\n') sep--;
        PROP_CHECK(str_starts_with(str_sub(t, sep, t.len), S("=======")));
        PROP_CHECK_EQ(g->open_end, t.ptr[g->whole.end - 1] != '\n');
        previous_end = g->whole.end;
    }
    for (u32 at = 0; at <= t.len; at++) {
        i32 want = -1;
        for (usize i = 0; i < got.len; i++) {
            const ConflictRegion *g = &got.items[i];
            if ((at >= g->whole.start && at < g->whole.end) || (g->open_end && at == g->whole.end))
                want = (i32)i;
        }
        PROP_CHECK_EQ(conflict_index_at(got.items, (u32)got.len, at), want);
    }
    array_free(&got);
    array_free(&text);
}
