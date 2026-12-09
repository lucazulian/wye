#include "telemetry/telemetry.h"
#include "telemetry/internal.h"
#include "base/array.h"
#include "base/json.h"
#include "base/utf8.h"
#include "platform/crash.h"
#include "platform/os.h"

#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static const char *const k_group_names[TEL_GROUP_COUNT] = {
#define X(id, name) name,
    TEL_GROUPS(X)
#undef X
};
static const char *const k_kind_names[TEL_KIND_COUNT] = {"latency", "counter", "gauge"};
static const char *const k_level_names[TEL_LEVEL_COUNT] = {"info", "warn", "error"};

const char *tel_group_name(TelGroup g) {
    return (u32)g < TEL_GROUP_COUNT ? k_group_names[g] : "?";
}
const char *tel_kind_name(TelKind k) {
    return (u32)k < TEL_KIND_COUNT ? k_kind_names[k] : "?";
}
const char *tel_level_name(TelLevel l) {
    return (u32)l < TEL_LEVEL_COUNT ? k_level_names[l] : "?";
}

// The smallest latency told apart from zero, and the ratio between buckets.
#define BUCKET_BASE_MS 0.01
#define BUCKET_RATIO 1.25
#define INDEX_SLOTS 1024 // open addressing over the series, at most half full

static atomic_bool g_metrics, g_diagnostics;
static atomic_ullong g_generation;
static _Atomic(const char *) g_activity;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
// Everything below is under g_lock, except that a crash report reads the events without it.
static TelSeries g_series[TEL_MAX_SERIES];
static u32 g_recent_head[TEL_MAX_SERIES]; // where each series' next recent sample goes
static u32 g_series_count;
static u16 g_index[INDEX_SLOTS]; // series index + 1, 0 for an empty slot
static TelEvent g_events[TEL_MAX_EVENTS];
static u32 g_event_head, g_event_count;
static u64 g_events_dropped;
static i64 g_started;
static u64 g_started_ns;

void tel_configure(bool metrics, bool diagnostics) {
    pthread_mutex_lock(&g_lock);
    if (!g_started) {
        g_started = (i64)time(NULL);
        g_started_ns = os_now_ns();
    }
    pthread_mutex_unlock(&g_lock);
    atomic_store(&g_metrics, metrics);
    atomic_store(&g_diagnostics, diagnostics);
    atomic_fetch_add(&g_generation, 1);
}

bool tel_metrics_on(void) {
    return atomic_load_explicit(&g_metrics, memory_order_relaxed);
}

bool tel_diagnostics_on(void) {
    return atomic_load_explicit(&g_diagnostics, memory_order_relaxed);
}

void tel_reset(void) {
    pthread_mutex_lock(&g_lock);
    memset(g_series, 0, sizeof g_series);
    memset(g_recent_head, 0, sizeof g_recent_head);
    memset(g_index, 0, sizeof g_index);
    memset(g_events, 0, sizeof g_events);
    g_series_count = g_event_head = g_event_count = 0;
    g_events_dropped = 0;
    g_started = (i64)time(NULL);
    g_started_ns = os_now_ns();
    pthread_mutex_unlock(&g_lock);
    atomic_fetch_add(&g_generation, 1);
}

u64 tel_generation(void) {
    return atomic_load(&g_generation);
}

void tel_set_activity(const char *what) {
    atomic_store_explicit(&g_activity, what, memory_order_relaxed);
}

const char *tel_activity(void) {
    const char *a = atomic_load_explicit(&g_activity, memory_order_relaxed);
    return a ? a : "";
}

u32 tel_bucket(f64 ms) {
    if (!(ms > BUCKET_BASE_MS)) return 0; // also NaN
    f64 b = floor(log(ms / BUCKET_BASE_MS) / log(BUCKET_RATIO)) + 1;
    return b >= TEL_BUCKETS - 1 ? TEL_BUCKETS - 1 : (u32)b;
}

static u32 hash_name(TelGroup g, const char *name) {
    u32 h = 2166136261u ^ (u32)g;
    for (const char *p = name; *p; p++) h = (h ^ (u8)*p) * 16777619u;
    return h;
}

// Copies at most TEL_NAME_MAX - 1 bytes, not cutting a UTF-8 sequence in two.
static void copy_name(char *out, const char *name, usize len) {
    if (len >= TEL_NAME_MAX) {
        len = TEL_NAME_MAX - 1;
        while (len > 0 && ((u8)name[len] & 0xC0) == 0x80) len--;
    }
    memcpy(out, name, len);
    out[len] = 0;
}

// Under g_lock. NULL when the table is full.
static TelSeries *series_for(TelGroup g, TelKind kind, const char *name) {
    char key[TEL_NAME_MAX];
    copy_name(key, name, strlen(name));
    u32 slot = hash_name(g, key) & (INDEX_SLOTS - 1);
    for (;; slot = (slot + 1) & (INDEX_SLOTS - 1)) {
        u16 at = g_index[slot];
        if (!at) break;
        TelSeries *s = &g_series[at - 1];
        if (s->group == g && !strcmp(s->name, key)) return s;
    }
    if (g_series_count >= TEL_MAX_SERIES) return NULL;
    TelSeries *s = &g_series[g_series_count];
    memset(s, 0, sizeof *s);
    s->group = (u8)g;
    s->kind = (u8)kind;
    memcpy(s->name, key, sizeof key);
    g_index[slot] = (u16)(++g_series_count);
    return s;
}

static void push_recent(TelSeries *s, f64 v) {
    u32 i = (u32)(s - g_series);
    s->recent[g_recent_head[i]] = (f32)v;
    g_recent_head[i] = (g_recent_head[i] + 1) % TEL_RECENT;
    if (s->recent_count < TEL_RECENT) s->recent_count++;
}

static void add_sample(TelSeries *s, f64 v) {
    s->min = s->count ? MIN(s->min, v) : v;
    s->max = s->count ? MAX(s->max, v) : v;
    s->count++;
    s->sum += v;
    s->last = v;
    push_recent(s, v);
}

u64 tel_now(void) {
    return tel_metrics_on() ? os_now_ns() : 0;
}

void tel_record_ms(TelGroup g, const char *name, f64 ms) {
    if (!tel_metrics_on() || (u32)g >= TEL_GROUP_COUNT || !isfinite(ms)) return;
    if (ms < 0) ms = 0;
    pthread_mutex_lock(&g_lock);
    TelSeries *s = series_for(g, TEL_LATENCY, name);
    if (s && s->kind == TEL_LATENCY) {
        add_sample(s, ms);
        s->buckets[tel_bucket(ms)]++;
    }
    pthread_mutex_unlock(&g_lock);
    atomic_fetch_add_explicit(&g_generation, 1, memory_order_relaxed);
}

void tel_record_since(TelGroup g, const char *name, u64 start_ns) {
    if (!start_ns) return;
    u64 now = os_now_ns();
    tel_record_ms(g, name, now > start_ns ? (f64)(now - start_ns) / 1e6 : 0);
}

void tel_count(TelGroup g, const char *name, i64 delta) {
    if (!tel_metrics_on() || (u32)g >= TEL_GROUP_COUNT) return;
    pthread_mutex_lock(&g_lock);
    TelSeries *s = series_for(g, TEL_COUNTER, name);
    if (s && s->kind == TEL_COUNTER) {
        s->count++;
        s->sum += (f64)delta;
        s->last = s->sum;
        s->min = s->count == 1 ? s->sum : MIN(s->min, s->sum);
        s->max = s->count == 1 ? s->sum : MAX(s->max, s->sum);
        push_recent(s, s->sum);
    }
    pthread_mutex_unlock(&g_lock);
    atomic_fetch_add_explicit(&g_generation, 1, memory_order_relaxed);
}

void tel_gauge(TelGroup g, const char *name, f64 value) {
    if (!tel_metrics_on() || (u32)g >= TEL_GROUP_COUNT || !isfinite(value)) return;
    pthread_mutex_lock(&g_lock);
    TelSeries *s = series_for(g, TEL_GAUGE, name);
    if (s && s->kind == TEL_GAUGE) add_sample(s, value);
    pthread_mutex_unlock(&g_lock);
    atomic_fetch_add_explicit(&g_generation, 1, memory_order_relaxed);
}

void tel_event(TelLevel level, TelGroup g, const char *fmt, ...) {
    if (!tel_diagnostics_on()) return;
    char text[TEL_EVENT_MAX];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    // vsnprintf may have cut a UTF-8 sequence in two.
    usize len = utf8_valid_prefix(str_from_cstr(text));
    text[len] = 0;
    pthread_mutex_lock(&g_lock);
    TelEvent *e = &g_events[g_event_head];
    e->time = (i64)time(NULL);
    e->uptime = os_now_ns() - g_started_ns;
    e->level = (u8)level;
    e->group = (u8)g;
    memcpy(e->text, text, len + 1);
    g_event_head = (g_event_head + 1) % TEL_MAX_EVENTS;
    if (g_event_count < TEL_MAX_EVENTS)
        g_event_count++;
    else
        g_events_dropped++;
    pthread_mutex_unlock(&g_lock);
    atomic_fetch_add_explicit(&g_generation, 1, memory_order_relaxed);
}

void tel_write_recent_events(int fd, u32 max) {
    u32 count = g_event_count, head = g_event_head;
    if (count > TEL_MAX_EVENTS || head >= TEL_MAX_EVENTS) return; // torn: give up
    u32 n = MIN(count, max);
    for (u32 i = 0; i < n; i++) {
        const TelEvent *e = &g_events[(head + TEL_MAX_EVENTS - n + i) % TEL_MAX_EVENTS];
        os_fd_puts(fd, "  ");
        os_fd_put_u64(fd, (u64)e->time);
        os_fd_puts(fd, " ");
        os_fd_puts(fd, tel_level_name((TelLevel)e->level));
        os_fd_puts(fd, " ");
        os_fd_puts(fd, tel_group_name((TelGroup)e->group));
        os_fd_puts(fd, ": ");
        os_fd_putn(fd, e->text, strnlen(e->text, sizeof e->text));
        os_fd_puts(fd, "\n");
    }
}

// --- reading --------------------------------------------------------------------

static int series_cmp(const void *a, const void *b) {
    const TelSeries *x = a, *y = b;
    if (x->group != y->group) return x->group < y->group ? -1 : 1;
    return strcmp(x->name, y->name);
}

TelSnapshot *tel_snapshot(Arena *arena) {
    TelSnapshot *snap = arena_push_zero(arena, sizeof *snap, _Alignof(TelSnapshot));
    snap->metrics = tel_metrics_on();
    snap->diagnostics = tel_diagnostics_on();
    pthread_mutex_lock(&g_lock);
    snap->started = g_started;
    snap->series_count = g_series_count;
    snap->series = arena_push(arena, sizeof(TelSeries) * MAX(1, g_series_count), _Alignof(TelSeries));
    for (u32 i = 0; i < g_series_count; i++) {
        TelSeries *s = &snap->series[i];
        *s = g_series[i];
        // Unroll the ring, oldest first.
        u32 n = s->recent_count, start = (g_recent_head[i] + TEL_RECENT - n) % TEL_RECENT;
        for (u32 k = 0; k < n; k++) s->recent[k] = g_series[i].recent[(start + k) % TEL_RECENT];
    }
    snap->event_count = g_event_count;
    snap->events_dropped = g_events_dropped;
    snap->events = arena_push(arena, sizeof(TelEvent) * MAX(1, g_event_count), _Alignof(TelEvent));
    for (u32 i = 0; i < g_event_count; i++)
        snap->events[i] =
            g_events[(g_event_head + TEL_MAX_EVENTS - g_event_count + i) % TEL_MAX_EVENTS];
    pthread_mutex_unlock(&g_lock);
    qsort(snap->series, snap->series_count, sizeof(TelSeries), series_cmp);
    return snap;
}

f64 tel_percentile(const TelSeries *s, f64 p) {
    u64 total = 0;
    for (u32 i = 0; i < TEL_BUCKETS; i++) total += s->buckets[i];
    if (!total) return s->count ? s->last : 0;
    p = CLAMP(p, 0, 1);
    u64 target = (u64)ceil(p * (f64)total);
    if (target == 0) target = 1;
    u64 seen = 0;
    u32 b = 0;
    for (; b < TEL_BUCKETS; b++) {
        seen += s->buckets[b];
        if (seen >= target) break;
    }
    f64 v;
    if (b == 0) {
        v = BUCKET_BASE_MS / 2;
    } else {
        f64 hi = BUCKET_BASE_MS * pow(BUCKET_RATIO, b), lo = hi / BUCKET_RATIO;
        v = sqrt(lo * hi);
    }
    return CLAMP(v, s->min, s->max);
}

// --- persistence ----------------------------------------------------------------

Str tel_snapshot_encode(Arena *arena, const TelSnapshot *snap) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "format");
    json_write_str(&w, S("wye-telemetry"));
    json_key(&w, "version");
    json_write_int(&w, TEL_FORMAT_VERSION);
    json_key(&w, "started");
    json_write_int(&w, snap->started);
    json_key(&w, "metrics");
    json_write_bool(&w, snap->metrics);
    json_key(&w, "diagnostics");
    json_write_bool(&w, snap->diagnostics);
    json_key(&w, "events_dropped");
    json_write_int(&w, (i64)MIN(snap->events_dropped, (u64)INT64_MAX));
    json_key(&w, "series");
    json_begin_array(&w);
    for (u32 i = 0; i < snap->series_count; i++) {
        const TelSeries *s = &snap->series[i];
        json_begin_object(&w);
        json_key(&w, "group");
        json_write_str(&w, str_from_cstr(tel_group_name((TelGroup)s->group)));
        json_key(&w, "kind");
        json_write_str(&w, str_from_cstr(tel_kind_name((TelKind)s->kind)));
        json_key(&w, "name");
        json_write_str(&w, str_from_cstr(s->name));
        json_key(&w, "count");
        json_write_int(&w, (i64)MIN(s->count, (u64)INT64_MAX));
        json_key(&w, "sum");
        json_write_num(&w, s->sum);
        json_key(&w, "min");
        json_write_num(&w, s->min);
        json_key(&w, "max");
        json_write_num(&w, s->max);
        json_key(&w, "last");
        json_write_num(&w, s->last);
        if (s->kind == TEL_LATENCY) {
            json_key(&w, "buckets");
            json_begin_array(&w);
            for (u32 b = 0; b < TEL_BUCKETS; b++) json_write_int(&w, s->buckets[b]);
            json_end_array(&w);
        }
        json_key(&w, "recent");
        json_begin_array(&w);
        for (u32 k = 0; k < s->recent_count && k < TEL_RECENT; k++)
            json_write_num(&w, (f64)s->recent[k]);
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_key(&w, "events");
    json_begin_array(&w);
    for (u32 i = 0; i < snap->event_count; i++) {
        const TelEvent *e = &snap->events[i];
        json_begin_object(&w);
        json_key(&w, "time");
        json_write_int(&w, e->time);
        json_key(&w, "uptime_ns");
        json_write_int(&w, (i64)MIN(e->uptime, (u64)INT64_MAX));
        json_key(&w, "level");
        json_write_str(&w, str_from_cstr(tel_level_name((TelLevel)e->level)));
        json_key(&w, "group");
        json_write_str(&w, str_from_cstr(tel_group_name((TelGroup)e->group)));
        json_key(&w, "text");
        json_write_str(&w, str_from_cstr(e->text));
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    Str result = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return result;
}

static int name_index(Str name, const char *const *names, u32 count) {
    for (u32 i = 0; i < count; i++)
        if (str_eq(name, str_from_cstr(names[i]))) return (int)i;
    return -1;
}

// A finite number, clamped; the fallback for anything else.
static f64 finite_num(const JsonValue *v, f64 lo, f64 hi) {
    if (!v || v->type != JSON_NUMBER || !isfinite(v->number)) return 0;
    return CLAMP(v->number, lo, hi);
}

static void copy_text(char *out, usize cap, Str s) {
    usize len = MIN(s.len, cap - 1);
    // Strings from json_parse are valid UTF-8: back off to the start of a sequence.
    if (len < s.len)
        while (len > 0 && ((u8)s.ptr[len] & 0xC0) == 0x80) len--;
    memcpy(out, s.ptr, len);
    out[len] = 0;
}

TelSnapshot *tel_snapshot_decode(Arena *arena, Str json, Str *error) {
    JsonValue *root = json_parse(arena, json, error);
    if (!root) return NULL;
    if (root->type != JSON_OBJECT ||
        !str_eq(json_str(json_get(root, "format"), S("")), S("wye-telemetry"))) {
        if (error) *error = S("not a telemetry snapshot");
        return NULL;
    }
    if (json_num(json_get(root, "version"), 0) != TEL_FORMAT_VERSION) {
        if (error) *error = S("unsupported telemetry snapshot version");
        return NULL;
    }
    TelSnapshot *snap = arena_push_zero(arena, sizeof *snap, _Alignof(TelSnapshot));
    snap->started = (i64)finite_num(json_get(root, "started"), 0, 1e15);
    snap->metrics = json_bool(json_get(root, "metrics"), false);
    snap->diagnostics = json_bool(json_get(root, "diagnostics"), false);
    snap->events_dropped = (u64)finite_num(json_get(root, "events_dropped"), 0, 1e18);

    const JsonValue *series = json_get(root, "series");
    u32 n = series && series->type == JSON_ARRAY ? MIN(series->item_count, TEL_MAX_SERIES) : 0;
    snap->series = arena_push(arena, sizeof(TelSeries) * MAX(1, n), _Alignof(TelSeries));
    for (u32 i = 0; i < n; i++) {
        const JsonValue *v = series->items[i];
        if (v->type != JSON_OBJECT) continue;
        int group = name_index(json_str(json_get(v, "group"), S("")), k_group_names,
                               TEL_GROUP_COUNT);
        int kind =
            name_index(json_str(json_get(v, "kind"), S("")), k_kind_names, TEL_KIND_COUNT);
        Str name = json_str(json_get(v, "name"), S(""));
        if (group < 0 || kind < 0 || !name.len) continue; // from a later version, or broken
        TelSeries *s = &snap->series[snap->series_count++];
        memset(s, 0, sizeof *s);
        s->group = (u8)group;
        s->kind = (u8)kind;
        copy_text(s->name, sizeof s->name, name);
        s->count = (u64)finite_num(json_get(v, "count"), 0, 1e18);
        s->sum = finite_num(json_get(v, "sum"), -1e300, 1e300);
        s->min = finite_num(json_get(v, "min"), -1e300, 1e300);
        s->max = finite_num(json_get(v, "max"), -1e300, 1e300);
        s->last = finite_num(json_get(v, "last"), -1e300, 1e300);
        if (s->min > s->max) s->min = s->max;
        const JsonValue *buckets = json_get(v, "buckets");
        if (kind == TEL_LATENCY && buckets && buckets->type == JSON_ARRAY)
            for (u32 b = 0; b < buckets->item_count && b < TEL_BUCKETS; b++)
                s->buckets[b] = (u32)finite_num(buckets->items[b], 0, UINT32_MAX);
        const JsonValue *recent = json_get(v, "recent");
        if (recent && recent->type == JSON_ARRAY)
            for (u32 k = 0; k < recent->item_count && k < TEL_RECENT; k++)
                s->recent[s->recent_count++] = (f32)finite_num(recent->items[k], -1e30, 1e30);
    }

    const JsonValue *events = json_get(root, "events");
    n = events && events->type == JSON_ARRAY ? MIN(events->item_count, TEL_MAX_EVENTS) : 0;
    snap->events = arena_push(arena, sizeof(TelEvent) * MAX(1, n), _Alignof(TelEvent));
    for (u32 i = 0; i < n; i++) {
        const JsonValue *v = events->items[i];
        if (v->type != JSON_OBJECT) continue;
        TelEvent *e = &snap->events[snap->event_count++];
        memset(e, 0, sizeof *e);
        e->time = (i64)finite_num(json_get(v, "time"), 0, 1e15);
        e->uptime = (u64)finite_num(json_get(v, "uptime_ns"), 0, 1e18);
        int level =
            name_index(json_str(json_get(v, "level"), S("")), k_level_names, TEL_LEVEL_COUNT);
        int group = name_index(json_str(json_get(v, "group"), S("")), k_group_names,
                               TEL_GROUP_COUNT);
        e->level = (u8)(level < 0 ? TEL_INFO : level);
        e->group = (u8)(group < 0 ? TEL_APP : group);
        copy_text(e->text, sizeof e->text, json_str(json_get(v, "text"), S("")));
    }
    if (error) *error = (Str){0};
    return snap;
}
