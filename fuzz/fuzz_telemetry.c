// Telemetry snapshots on arbitrary input: decoding never crashes, what it returns respects
// the limits, and a decoded snapshot survives an encode -> decode round trip unchanged.
#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/utf8.h"
#include "telemetry/telemetry.h"

#include <math.h>
#include <string.h>

static void check_snapshot(const TelSnapshot *s) {
    ASSERT(s->series_count <= TEL_MAX_SERIES && s->event_count <= TEL_MAX_EVENTS);
    for (u32 i = 0; i < s->series_count; i++) {
        const TelSeries *x = &s->series[i];
        ASSERT(x->group < TEL_GROUP_COUNT && x->kind < TEL_KIND_COUNT);
        ASSERT(x->name[0] && strlen(x->name) < TEL_NAME_MAX);
        ASSERT(isfinite(x->sum) && isfinite(x->min) && isfinite(x->max) && isfinite(x->last));
        ASSERT(x->min <= x->max);
        ASSERT(x->recent_count <= TEL_RECENT);
        for (u32 k = 0; k < x->recent_count; k++) ASSERT(isfinite(x->recent[k]));
        if (x->kind == TEL_LATENCY) {
            f64 p = tel_percentile(x, 0.95);
            ASSERT(isfinite(p));
        }
    }
    for (u32 i = 0; i < s->event_count; i++) {
        ASSERT(s->events[i].level < TEL_LEVEL_COUNT && s->events[i].group < TEL_GROUP_COUNT);
        ASSERT(strlen(s->events[i].text) < TEL_EVENT_MAX);
    }
}

static void check_text(Str text) {
    Arena *arena = arena_new(0);
    Str error = {0};
    TelSnapshot *first = tel_snapshot_decode(arena, text, &error);
    if (!first) {
        ASSERT(error.len);
        arena_free(arena);
        return;
    }
    check_snapshot(first);
    Str once = tel_snapshot_encode(arena, first);
    ASSERT(utf8_valid(once));
    TelSnapshot *second = tel_snapshot_decode(arena, once, &error);
    ASSERT(second);
    check_snapshot(second);
    ASSERT(second->series_count == first->series_count);
    ASSERT(second->event_count == first->event_count);
    ASSERT(str_eq(tel_snapshot_encode(arena, second), once));
    arena_free(arena);
}

static const char *const k_names[] = {"lsp",   "editor", "system", "latency", "counter",
                                      "gauge", "warn",   "error",  "nope",    ""};

// A snapshot shaped by the input: right in its form, anything in its values.
static void from_writer(const u8 *data, usize size, ByteBuf *out) {
    JsonWriter w = json_writer(out);
    json_begin_object(&w);
    json_key(&w, "format");
    json_write_str(&w, S("wye-telemetry"));
    json_key(&w, "version");
    json_write_int(&w, TEL_FORMAT_VERSION);
    json_key(&w, "series");
    json_begin_array(&w);
    usize i = 0;
    while (i + 12 <= size && data[i] % 8) {
        const u8 *p = data + i;
        i += 12;
        json_begin_object(&w);
        json_key(&w, "group");
        json_write_str(&w, str_from_cstr(k_names[p[0] % ARRAY_LEN(k_names)]));
        json_key(&w, "kind");
        json_write_str(&w, str_from_cstr(k_names[p[1] % ARRAY_LEN(k_names)]));
        json_key(&w, "name");
        json_write_str(&w, (Str){(const char *)p + 2, p[2] % 6});
        f64 number;
        memcpy(&number, p + 4, sizeof number);
        json_key(&w, p[3] & 1 ? "min" : "sum");
        json_write_num(&w, number);
        json_key(&w, "max");
        json_write_num(&w, -number);
        json_key(&w, p[3] & 2 ? "buckets" : "recent");
        json_begin_array(&w);
        for (u32 k = 0; k < (u32)(p[3] >> 2) * 3; k++) json_write_num(&w, number * k);
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_key(&w, "events");
    json_begin_array(&w);
    for (; i + 3 <= size; i += 3) {
        json_begin_object(&w);
        json_key(&w, "level");
        json_write_str(&w, str_from_cstr(k_names[data[i] % ARRAY_LEN(k_names)]));
        json_key(&w, "text");
        json_write_str(&w, (Str){(const char *)data + i + 1, 2});
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    check_text((Str){(const char *)data, size});
    ByteBuf text = {0};
    from_writer(data, size, &text);
    check_text((Str){(const char *)text.items, text.len});
    array_free(&text);
    return 0;
}
