#include "predict/predict.h"

#include "net/http.h"
#include "base/array.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Hunk {
    Anchor start, end;
    char *old, *text;
    u32 cursor;
    bool done;
} Hunk;

typedef struct LogEntry {
    u32 first_ms, total_ms;
    u8 outcome, verdict;
    bool answered;
} LogEntry;

struct Predictor {
    void (*wake)(void *user);
    void *user;
    bool configured;
    PredictConfig config;
    History *history;

    // The frozen excerpt: the lines the prompt starts with stay the same while typing, so
    // that the server reads them once.
    bool ex_valid, warm_due;
    const void *ex_doc;
    u32 ex_first;
    char *ex_text;
    usize ex_edits;

    const void *last_doc;
    u32 last_cursor;
    u64 rest_since_ms, last_edit_ms;
    bool due;
    u64 due_ms;

    // The request in flight.
    HttpCall *call;
    SseParser sse;
    ByteBuf answer;
    bool warmup, cut, finished, stream_error, got_first;
    u64 started_ms, first_ms;
    const void *req_doc;
    Anchor req_start, req_end;
    Arena *req_arena;
    PredictInput req_in;
    PredictPrompt req_prompt;
    int req_log;

    // The prediction on screen.
    Array(Hunk) hunks;
    const void *shown_doc;
    int shown_log;
    char *shown_text; // what predictor_shown handed out last
    bool accepting;

    // The server.
    u32 backoff_s;
    u64 retry_ms;
    bool unreachable_new;
    char unreachable[160];

    LogEntry log[PREDICT_LOG_MAX];
    u32 log_count; // ever
    PredictStats totals;
    // The numbers of the answer arriving, and those of the last whole one, as shown.
    bool has_timings, has_usage;
    u32 n_in, n_new, n_out;
    f64 per_second;
    struct {
        bool valid, timings, usage;
        u32 n_in, n_new, n_out;
        f64 per_second, seconds;
    } last;
    u64 last_request_ms;
};

Predictor *predictor_new(void (*wake)(void *user), void *user) {
    Predictor *p = calloc(1, sizeof *p);
    ASSERT(p);
    p->wake = wake;
    p->user = user;
    p->history = history_new();
    p->req_arena = arena_new(0);
    p->req_log = p->shown_log = -1;
    return p;
}

static LogEntry *log_at(Predictor *p, int index) {
    if (index < 0 || (u32)index + PREDICT_LOG_MAX < p->log_count) return NULL; // overwritten
    return &p->log[(u32)index % PREDICT_LOG_MAX];
}

static void count_outcome(Predictor *p, PredictOutcome o, int delta) {
    u32 *n = o == PREDICT_SHOWN                              ? &p->totals.shown
             : o == PREDICT_ACCEPTED                         ? &p->totals.accepted
             : o == PREDICT_DISMISSED                        ? &p->totals.dismissed
             : o == PREDICT_REJECTED                         ? &p->totals.rejected
             : o == PREDICT_LATE                             ? &p->totals.late
             : o == PREDICT_CANCELLED                        ? &p->totals.cancelled
             : o == PREDICT_FAILED || o == PREDICT_TIMED_OUT ? &p->totals.failed
                                                             : NULL;
    if (n) *n = (u32)((int)*n + delta);
}

static void set_outcome(Predictor *p, int index, PredictOutcome o) {
    LogEntry *e = log_at(p, index);
    if (!e) return;
    count_outcome(p, e->outcome, -1);
    e->outcome = (u8)o;
    count_outcome(p, o, 1);
}

static void drop_shown(Predictor *p, PredictOutcome why) {
    if (!p->hunks.len) return;
    // A prediction of which a part was accepted stays accepted.
    LogEntry *e = log_at(p, p->shown_log);
    if (e && e->outcome == PREDICT_SHOWN) set_outcome(p, p->shown_log, why);
    for (usize i = 0; i < p->hunks.len; i++) {
        free(p->hunks.items[i].old);
        free(p->hunks.items[i].text);
    }
    array_clear(&p->hunks);
    p->shown_doc = NULL;
    p->shown_log = -1;
}

static void cancel_call(Predictor *p, PredictOutcome why) {
    if (!p->call) return;
    http_free(p->call);
    p->call = NULL;
    sse_free(&p->sse);
    if (!p->warmup) set_outcome(p, p->req_log, why);
    p->req_log = -1;
}

void predictor_free(Predictor *p) {
    if (!p) return;
    cancel_call(p, PREDICT_CANCELLED);
    drop_shown(p, PREDICT_DISMISSED);
    array_free(&p->hunks);
    array_free(&p->answer);
    history_free(p->history);
    arena_free(p->req_arena);
    free(p->ex_text);
    free(p->shown_text);
    free(p);
}

void predictor_configure(Predictor *p, const PredictConfig *config) {
    if (config && p->configured && !memcmp(config, &p->config, sizeof *config)) return;
    cancel_call(p, PREDICT_CANCELLED);
    drop_shown(p, PREDICT_DISMISSED);
    p->configured = config != NULL;
    if (config) p->config = *config;
    p->ex_valid = p->warm_due = p->due = false;
    p->backoff_s = 0;
    p->retry_ms = 0;
    p->last.valid = false;
}

const PredictConfig *predictor_config(const Predictor *p) {
    return p->configured ? &p->config : NULL;
}

bool predictor_busy(const Predictor *p) {
    return p->call != NULL && !p->warmup;
}

bool predictor_take_unreachable(Predictor *p, char *why, usize cap) {
    if (!p->unreachable_new) return false;
    p->unreachable_new = false;
    snprintf(why, cap, "%s", p->unreachable);
    return true;
}

// --- the excerpt ----------------------------------------------------------------------------

static Str rows_text(const Rope *rope, u32 first, u32 count, Arena *arena) {
    u32 lines = rope_line_count(rope);
    if (first >= lines || count == 0) return S("");
    u32 last = MIN(first + count, lines) - 1;
    Rope part = rope_slice(rope, rope_line_start(rope, first), rope_line_end(rope, last));
    Str text = rope_to_str(&part, arena);
    rope_free(&part);
    return text;
}

static void take_excerpt(Predictor *p, const PredictDoc *doc) {
    const Rope *rope = buf_text(doc->buf);
    ArenaMark scratch = scratch_begin(NULL);
    u32 row = rope_offset_to_point(rope, MIN(doc->cursor, rope_len(rope))).row;
    p->ex_first = predict_excerpt_start(row);
    Str text = rows_text(rope, p->ex_first, PREDICT_EXCERPT_ROWS, scratch.arena);
    free(p->ex_text);
    p->ex_text = strndup(text.ptr ? text.ptr : "", text.len);
    ASSERT(p->ex_text);
    p->ex_doc = doc->id;
    p->ex_edits = buf_text_edit_count(doc->buf);
    p->ex_valid = true;
    scratch_end(scratch);
}

static bool excerpt_holds(const Predictor *p, const PredictDoc *doc, const PredictWindow *w) {
    return p->ex_valid && p->ex_doc == doc->id && w->first_row >= p->ex_first &&
           w->first_row + w->rows <= p->ex_first + PREDICT_EXCERPT_ROWS;
}

// --- asking ---------------------------------------------------------------------------------

static void on_event(void *user, Str event, Str data) {
    Predictor *p = user;
    UNUSED(event);
    if (str_eq(str_trim(data), S("[DONE]"))) {
        p->finished = true;
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *v = json_parse(scratch.arena, data, NULL);
    if (!v || v->type != JSON_OBJECT) {
        p->stream_error = true;
        scratch_end(scratch);
        return;
    }
    if (json_get(v, "error")) p->stream_error = true;
    const JsonValue *choices = json_get(v, "choices");
    const JsonValue *choice =
        choices && choices->type == JSON_ARRAY && choices->item_count ? choices->items[0] : NULL;
    Str text = json_str(json_get(choice ? choice : v, choice ? "text" : "content"), S(""));
    if (text.len && p->answer.len + text.len <= KB(64))
        array_append(&p->answer, (const u8 *)text.ptr, text.len);
    else if (text.len)
        p->cut = true;
    Str reason = json_str(json_get(choice, "finish_reason"), S(""));
    if (str_eq(reason, S("length"))) p->cut = true;
    if (reason.len) p->finished = true;
    const JsonValue *t = json_get(v, "timings"), *u = json_get(v, "usage");
    if (t && t->type == JSON_OBJECT) {
        p->has_timings = true;
        p->n_new = (u32)CLAMP(json_int(json_get(t, "prompt_n"), 0), 0, 10000000);
        p->n_in = p->n_new + (u32)CLAMP(json_int(json_get(t, "cache_n"), 0), 0, 10000000);
        p->n_out = (u32)CLAMP(json_int(json_get(t, "predicted_n"), 0), 0, 10000000);
        p->per_second = CLAMP(json_num(json_get(t, "predicted_per_second"), 0), 0, 1e6);
    } else if (u && u->type == JSON_OBJECT && !p->has_timings) {
        p->has_usage = true;
        p->n_in = (u32)CLAMP(json_int(json_get(u, "prompt_tokens"), 0), 0, 10000000);
        p->n_out = (u32)CLAMP(json_int(json_get(u, "completion_tokens"), 0), 0, 10000000);
    }
    scratch_end(scratch);
}

static void on_body(void *user, Str bytes) {
    Predictor *p = user;
    if (!sse_feed(&p->sse, bytes, on_event, p)) p->stream_error = true;
}

static bool start(Predictor *p, const PredictDoc *doc, u64 now_ms, bool warmup) {
    const Rope *rope = buf_text(doc->buf);
    PredictWindow w;
    if (rope_len(rope) > PREDICT_MAX_FILE_BYTES || !predict_window(rope, doc->cursor, &w))
        return false;
    if (!excerpt_holds(p, doc, &w)) take_excerpt(p, doc);
    arena_clear(p->req_arena);
    Arena *a = p->req_arena;
    PredictInput *in = &p->req_in;
    *in = (PredictInput){.format = p->config.format,
                         .path = str_dup(a, doc->path),
                         .cursor = MIN(doc->cursor, w.end) - w.start,
                         .max_tokens = p->config.max_prompt_tokens};
    Rope part = rope_slice(rope, w.start, w.end);
    in->window = rope_to_str(&part, a);
    rope_free(&part);
    // The same lines before the burst being typed: what the last edit was made on.
    const Rope *before = history_before(p->history, doc->path);
    in->original = before ? rows_text(before, w.first_row, w.rows, a) : in->window;
    if (in->original.len > 2 * PREDICT_WINDOW_BYTES) in->original = in->window;
    if (in->format == PREDICT_SWEEP) {
        in->excerpt = str_from_cstr(p->ex_text);
    } else {
        Rope above =
            rope_slice(rope, rope_line_start(rope, MIN(p->ex_first, w.first_row)), w.start);
        in->before = rope_to_str(&above, a);
        rope_free(&above);
        in->after = rows_text(rope, w.first_row + w.rows,
                              p->ex_first + PREDICT_EXCERPT_ROWS > w.first_row + w.rows
                                  ? p->ex_first + PREDICT_EXCERPT_ROWS - w.first_row - w.rows
                                  : 0,
                              a);
    }
    HistoryEdit *edits = arena_alloc_n(a, HistoryEdit, HISTORY_MAX);
    in->edit_count = history_edits(p->history, a, edits, HISTORY_MAX);
    in->edits = edits;
    if (!predict_prompt(a, in, &p->req_prompt)) return false;

    ByteBuf body = {0};
    JsonWriter jw = json_writer(&body);
    json_begin_object(&jw);
    if (p->config.model[0]) {
        json_key(&jw, "model");
        json_write_str(&jw, str_from_cstr(p->config.model));
    }
    json_key(&jw, "prompt");
    json_write_str(&jw, p->req_prompt.text);
    json_key(&jw, "temperature");
    json_write_int(&jw, 0);
    json_key(&jw, "stream");
    json_write_bool(&jw, true);
    json_key(&jw, "max_tokens");
    json_write_int(&jw, warmup ? 1 : PREDICT_MAX_OUTPUT_TOKENS);
    json_key(&jw, "cache_prompt");
    json_write_bool(&jw, true);
    json_key(&jw, "stop");
    json_begin_array(&jw);
    for (u32 i = 0; i < p->req_prompt.stop_count; i++)
        json_write_str(&jw, str_from_cstr(p->req_prompt.stops[i]));
    json_end_array(&jw);
    json_end_object(&jw);

    ArenaMark scratch = scratch_begin(NULL);
    HttpHeader headers[] = {{S("Content-Type"), S("application/json")},
                            {S("Accept"), S("text/event-stream")}};
    HttpRequest req = {.method = "POST",
                       .url = str_fmt(scratch.arena, "%s/v1/completions", p->config.url),
                       .headers = headers,
                       .header_count = ARRAY_LEN(headers),
                       .body = {(const char *)body.items, body.len},
                       .body_limit = MB(4),
                       .idle_timeout_ms = PREDICT_TIMEOUT_MS,
                       .unix_socket = p->config.unix_socket};
    p->call = http_start(&req, p->wake, p->user);
    scratch_end(scratch);
    array_free(&body);
    sse_init(&p->sse, KB(256));
    array_clear(&p->answer);
    p->warmup = warmup;
    p->cut = p->finished = p->stream_error = p->got_first = false;
    p->has_timings = p->has_usage = false;
    p->started_ms = p->last_request_ms = now_ms;
    p->req_doc = doc->id;
    p->req_start = buf_anchor_at(doc->buf, w.start, BIAS_LEFT);
    p->req_end = buf_anchor_at(doc->buf, w.end, BIAS_RIGHT);
    p->req_log = -1;
    if (!warmup) {
        p->req_log = (int)p->log_count;
        p->log[p->log_count++ % PREDICT_LOG_MAX] = (LogEntry){.outcome = PREDICT_PENDING};
        p->totals.requests++;
    }
    return true;
}

static void server_failed(Predictor *p, u64 now_ms, const char *why) {
    p->backoff_s = p->backoff_s ? MIN(p->backoff_s * 2, 60) : 1;
    p->retry_ms = now_ms + (u64)p->backoff_s * 1000;
    snprintf(p->unreachable, sizeof p->unreachable, "%s", why);
    p->unreachable_new = true;
    // What was asked for is still wanted once the server is back.
    if (!p->warmup) p->due = true, p->due_ms = p->retry_ms;
}

static Str buffer_text(const Buffer *buf, u32 start, u32 end, Arena *arena) {
    Rope part = rope_slice(buf_text(buf), start, end);
    Str text = rope_to_str(&part, arena);
    rope_free(&part);
    return text;
}

// The answer is whole: is it a prediction for the text as it is now?
static void finish(Predictor *p, const PredictDoc *doc) {
    if (!doc || doc->id != p->req_doc) {
        set_outcome(p, p->req_log, PREDICT_LATE);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    u32 start = buf_anchor_offset(doc->buf, p->req_start),
        end = buf_anchor_offset(doc->buf, p->req_end);
    Str now = start <= end ? buffer_text(doc->buf, start, end, scratch.arena) : S("");
    if (start > end || !str_eq(now, p->req_in.window) || doc->cursor < start || doc->cursor > end) {
        set_outcome(p, p->req_log, PREDICT_LATE);
        scratch_end(scratch);
        return;
    }
    PredictResult r;
    PredictVerdict verdict =
        predict_parse(scratch.arena, &p->req_in, &p->req_prompt,
                      (Str){(const char *)p->answer.items, p->answer.len}, p->cut, &r);
    LogEntry *e = log_at(p, p->req_log);
    if (e) e->verdict = (u8)verdict;
    p->totals.last_verdict = verdict;
    if (verdict != PREDICT_OK) {
        set_outcome(p, p->req_log, PREDICT_REJECTED);
        scratch_end(scratch);
        return;
    }
    drop_shown(p, PREDICT_DISMISSED);
    i64 shift = 0; // of the window after the changes so far
    for (u32 i = 0; i < r.count; i++) {
        const Replacement *edit = &r.edits[i];
        Hunk h = {0};
        h.start = buf_anchor_at(doc->buf, start + edit->start, BIAS_LEFT);
        h.end = buf_anchor_at(doc->buf, start + edit->end, BIAS_RIGHT);
        h.old = strndup(now.ptr + edit->start, edit->end - edit->start);
        h.text = strndup(edit->text.ptr ? edit->text.ptr : "", edit->text.len);
        ASSERT(h.old && h.text);
        i64 at = (i64)edit->start + shift; // where its text starts in the new window
        h.cursor = (u32)edit->text.len;
        if (r.cursor != PREDICT_NO_CURSOR && (i64)r.cursor >= at &&
            (i64)r.cursor <= at + (i64)edit->text.len)
            h.cursor = (u32)((i64)r.cursor - at);
        shift += (i64)edit->text.len - (i64)(edit->end - edit->start);
        array_push(&p->hunks, h);
    }
    p->shown_doc = doc->id;
    p->shown_log = p->req_log;
    set_outcome(p, p->req_log, PREDICT_SHOWN);
    scratch_end(scratch);
}

// The change nearest to the cursor that is still to do, checked against the text as it is.
// Returns its index, -1 when there is none, -2 when the text has moved on.
static int active_hunk(Predictor *p, const PredictDoc *doc, Arena *arena, PredictShown *out) {
    if (!p->hunks.len || p->shown_doc != doc->id) return -1;
    int best = -1;
    u32 best_distance = 0, left = 0;
    for (usize i = 0; i < p->hunks.len; i++) {
        Hunk *h = &p->hunks.items[i];
        if (h->done) continue;
        u32 s = buf_anchor_offset(doc->buf, h->start), e = buf_anchor_offset(doc->buf, h->end);
        if (s > e) return -2;
        Str cur = buffer_text(doc->buf, s, e, arena);
        usize old_len = strlen(h->old), text_len = strlen(h->text);
        if (old_len) {
            if (cur.len != old_len || memcmp(cur.ptr, h->old, old_len) != 0) return -2;
        } else if (cur.len) {
            // Typed along: what is there must be how the predicted text begins.
            if (cur.len > text_len || memcmp(cur.ptr, h->text, cur.len) != 0) return -2;
            if (cur.len == text_len) {
                h->done = true;
                continue;
            }
        }
        left++;
        u32 d = doc->cursor < s ? s - doc->cursor : doc->cursor > e ? doc->cursor - e : 0;
        if (best >= 0 && d >= best_distance) continue;
        best = (int)i;
        best_distance = d;
        if (out) {
            usize typed = old_len ? 0 : cur.len;
            out->start = old_len ? s : e;
            out->end = e;
            out->text = str_from_cstr(h->text + typed);
            out->cursor = h->cursor > typed ? h->cursor - (u32)typed : 0;
        }
    }
    if (out) out->remaining = left;
    return best;
}

bool predictor_shown(Predictor *p, const PredictDoc *doc, PredictShown *out) {
    if (!doc) return false;
    ArenaMark scratch = scratch_begin(NULL);
    PredictShown shown = {0};
    int index = active_hunk(p, doc, scratch.arena, &shown);
    scratch_end(scratch);
    if (index == -2 || (index == -1 && p->hunks.len && p->shown_doc == doc->id)) {
        drop_shown(p, index == -2 ? PREDICT_DISMISSED : PREDICT_ACCEPTED);
        return false;
    }
    if (index < 0) return false;
    free(p->shown_text);
    p->shown_text = strndup(shown.text.ptr, shown.text.len);
    ASSERT(p->shown_text);
    shown.text = str_from_cstr(p->shown_text);
    *out = shown;
    return true;
}

PredictLayout predict_layout(const Rope *text, u32 start, u32 end, Str with) {
    PredictLayout box = {0};
    if (start != end || !with.len || start > rope_len(text)) return box;
    usize first = 0;
    while (first < with.len && with.ptr[first] != '\n') first++;
    if (first == with.len) return (PredictLayout){.ghost = true, .on_line = with};
    u32 row = rope_offset_to_point(text, start).row;
    PredictLayout out = {.ghost = true};
    if (start == rope_line_start(text, row) && with.ptr[with.len - 1] == '\n') {
        out.lines = str_sub(with, 0, with.len - 1);
        out.above = true;
    } else if (start == rope_line_end(text, row)) {
        out.on_line = str_sub(with, 0, first);
        out.lines = str_sub(with, first + 1, with.len);
    } else {
        return box;
    }
    out.line_count = 1;
    for (usize i = 0; i < out.lines.len; i++) out.line_count += out.lines.ptr[i] == '\n';
    return out;
}

void predictor_accept(Predictor *p, const PredictDoc *doc) {
    ArenaMark scratch = scratch_begin(NULL);
    int index = active_hunk(p, doc, scratch.arena, NULL);
    scratch_end(scratch);
    if (index < 0) return;
    p->hunks.items[index].done = true;
    p->accepting = true;
    set_outcome(p, p->shown_log, PREDICT_ACCEPTED);
}

void predictor_dismiss(Predictor *p) {
    drop_shown(p, PREDICT_DISMISSED);
}

void predictor_ask(Predictor *p, u64 now_ms) {
    p->due = true;
    p->due_ms = now_ms;
}

void predictor_interrupted(Predictor *p) {
    history_break(p->history);
}

void predictor_closed(Predictor *p, const void *doc_id, Str path) {
    history_forget(p->history, path);
    if (p->shown_doc == doc_id) drop_shown(p, PREDICT_DISMISSED);
    if (p->req_doc == doc_id) cancel_call(p, PREDICT_CANCELLED);
    if (p->ex_doc == doc_id) p->ex_valid = false;
    if (p->last_doc == doc_id) p->last_doc = NULL;
}

void predictor_edited(Predictor *p, const PredictDoc *doc, const Rope *before, u32 first_row,
                      u32 last_row, u64 now_ms) {
    history_edit(p->history, doc->path, before, buf_text(doc->buf), first_row, last_row, now_ms);
    p->last_edit_ms = now_ms;
    p->last_doc = doc->id;
    p->last_cursor = doc->cursor;
    p->rest_since_ms = now_ms;
    if (!p->configured) return;
    // A warm-up is left to end: what it makes the server read is still of use.
    if (p->call && !p->warmup) cancel_call(p, PREDICT_CANCELLED);
    bool accepted = p->accepting;
    p->accepting = false;
    if (p->hunks.len) {
        ArenaMark scratch = scratch_begin(NULL);
        int index = p->shown_doc == doc->id ? active_hunk(p, doc, scratch.arena, NULL) : -2;
        scratch_end(scratch);
        // Typing what was predicted, or accepting a part of it, asks nothing.
        if (index >= 0) return;
        drop_shown(p, index == -1 || accepted ? PREDICT_ACCEPTED : PREDICT_DISMISSED);
    }
    p->due = true;
    p->due_ms = now_ms + p->config.debounce_ms;
}

static void poll_call(Predictor *p, const PredictDoc *doc, u64 now_ms, bool *changed) {
    bool going = http_poll(p->call, on_body, p);
    if (p->answer.len && !p->got_first) {
        p->got_first = true;
        p->first_ms = now_ms;
    }
    // The last event ends the answer; the connection may take a moment more to close.
    if (going && !p->finished && now_ms < p->started_ms + PREDICT_TIMEOUT_MS) return;
    int status = http_status(p->call);
    // The call's own words go with it: copy them first.
    char why[160] = "";
    bool failed = !p->finished && (http_error(p->call) || status != 200 || p->stream_error);
    if (status && status != 200)
        snprintf(why, sizeof why, "the model's server answered %d", status);
    else
        snprintf(why, sizeof why, "%s",
                 http_error(p->call) ? http_error(p->call)
                                     : "the model's server sent a broken answer");
    LogEntry *e = log_at(p, p->req_log);
    if (e) {
        e->total_ms = (u32)MIN(now_ms - p->started_ms, UINT32_MAX);
        e->first_ms = p->got_first ? (u32)(p->first_ms - p->started_ms) : e->total_ms;
    }
    bool warmup = p->warmup;
    int log = p->req_log;
    http_free(p->call);
    p->call = NULL;
    sse_free(&p->sse);
    p->req_log = -1;
    if (going && !p->finished) { // it took too long
        if (!warmup) set_outcome(p, log, PREDICT_TIMED_OUT);
        return;
    }
    if (failed) {
        if (!warmup) set_outcome(p, log, PREDICT_FAILED);
        server_failed(p, now_ms, why);
        return;
    }
    p->backoff_s = 0;
    p->retry_ms = 0;
    if (warmup) return;
    if (!p->finished) { // closed half way
        p->cut = true;
    }
    if (e) e->answered = true;
    p->last.valid = true;
    p->last.timings = p->has_timings;
    p->last.usage = p->has_usage;
    p->last.n_in = p->n_in;
    p->last.n_new = p->n_new;
    p->last.n_out = p->n_out;
    p->last.per_second = p->per_second;
    p->last.seconds = (f64)(now_ms - p->started_ms) / 1000.0;
    p->totals.tokens_in += p->n_in;
    p->totals.tokens_out += p->n_out;
    p->req_log = log;
    finish(p, doc);
    p->req_log = -1;
    *changed = true;
}

bool predictor_poll(Predictor *p, const PredictDoc *doc, u64 now_ms) {
    bool changed = false;
    history_tick(p->history, now_ms);
    if (!p->configured) return false;
    if (p->call) poll_call(p, doc, now_ms, &changed);
    if (!doc) return changed;
    if (doc->id != p->last_doc || doc->cursor != p->last_cursor) {
        p->last_doc = doc->id;
        p->last_cursor = doc->cursor;
        p->rest_since_ms = now_ms;
    }
    if (p->hunks.len && p->shown_doc != doc->id) {
        drop_shown(p, PREDICT_DISMISSED);
        changed = true;
    }
    // The excerpt follows the cursor to another part of the file, and the text once the
    // typing has paused; the server then reads it before it is needed.
    PredictWindow w;
    const Rope *rope = buf_text(doc->buf);
    if (!p->call && rope_len(rope) <= PREDICT_MAX_FILE_BYTES &&
        predict_window(rope, doc->cursor, &w)) {
        bool stale = p->ex_valid && p->ex_doc == doc->id &&
                     p->ex_edits != buf_text_edit_count(doc->buf) &&
                     now_ms >= p->last_edit_ms + PREDICT_RETAKE_MS;
        if (stale || !excerpt_holds(p, doc, &w)) {
            take_excerpt(p, doc);
            p->warm_due = true;
        }
    }
    if (p->call || now_ms < p->retry_ms) return changed;
    if (p->due && now_ms >= p->due_ms) {
        p->due = false;
        if (start(p, doc, now_ms, false)) p->warm_due = false;
    } else if (p->warm_due && !p->due && now_ms >= p->rest_since_ms + PREDICT_REST_MS) {
        p->warm_due = false;
        start(p, doc, now_ms, true);
    }
    return changed;
}

u64 predictor_next_ms(const Predictor *p) {
    if (!p->configured) return 0;
    u64 next = 0;
    if (p->call) next = p->started_ms + PREDICT_TIMEOUT_MS;
    if (p->due && !p->call) next = MAX(p->due_ms, p->retry_ms);
    if (p->warm_due && !p->due && !p->call)
        next = MAX(p->rest_since_ms + PREDICT_REST_MS, p->retry_ms);
    return next;
}

static int cmp_u32(const void *a, const void *b) {
    u32 x = *(const u32 *)a, y = *(const u32 *)b;
    return x < y ? -1 : x > y;
}

void predictor_stats(const Predictor *p, PredictStats *out) {
    *out = p->totals;
    u32 total[PREDICT_LOG_MAX], first[PREDICT_LOG_MAX], n = 0;
    for (u32 i = 0; i < MIN(p->log_count, PREDICT_LOG_MAX); i++) {
        if (!p->log[i].answered) continue;
        total[n] = p->log[i].total_ms;
        first[n++] = p->log[i].first_ms;
    }
    if (!n) return;
    qsort(total, n, sizeof(u32), cmp_u32);
    qsort(first, n, sizeof(u32), cmp_u32);
    out->median_ms = total[n / 2];
    out->p90_ms = total[MIN(n - 1, (n * 9) / 10)];
    out->median_first_ms = first[n / 2];
}

// --- the status bar ------------------------------------------------------------------------

static void size_text(u64 bytes, char *out, usize cap) {
    if (bytes >= 1000000000ull)
        snprintf(out, cap, "%.1f GB", (f64)bytes / 1e9);
    else
        snprintf(out, cap, "%.0f MB", (f64)bytes / 1e6);
}

PredictStatusTone predict_status(const Predictor *p, const PredictSetup *setup, u64 now_ms,
                                 bool narrow, char *out, usize cap) {
    out[0] = 0;
    const char *name = setup->name;
    switch (setup->state) {
    case PREDICT_SETUP_OFF:
        return PREDICT_TONE_NORMAL;
    case PREDICT_SETUP_DOWNLOADING: {
        char size[32];
        size_text(setup->total_bytes, size, sizeof size);
        if (narrow)
            snprintf(out, cap, "%s  %u%%", name, setup->percent);
        else if (setup->total_bytes)
            snprintf(out, cap, "%s: downloading %u%% of %s", name, setup->percent, size);
        else
            snprintf(out, cap, "%s: downloading", name);
        return PREDICT_TONE_NORMAL;
    }
    case PREDICT_SETUP_STARTING:
        snprintf(out, cap, "%s: starting", name);
        return PREDICT_TONE_NORMAL;
    case PREDICT_SETUP_FAILED:
        snprintf(out, cap, "%s: %s", name, setup->message);
        return PREDICT_TONE_BAD;
    default:
        break;
    }
    if (!p || !p->last.valid) {
        bool asleep = p && setup->sleeps && p->last_request_ms &&
                      now_ms >= p->last_request_ms + PREDICT_SLEEP_MS;
        snprintf(out, cap, "%s: %s", name, asleep ? "asleep" : "ready");
        return p && predictor_busy(p) ? PREDICT_TONE_DIM : PREDICT_TONE_NORMAL;
    }
    if (setup->sleeps && now_ms >= p->last_request_ms + PREDICT_SLEEP_MS) {
        snprintf(out, cap, "%s: asleep", name);
        return PREDICT_TONE_NORMAL;
    }
    if (narrow || (!p->last.timings && !p->last.usage))
        snprintf(out, cap, "%s  %.1f s", name, p->last.seconds);
    else if (p->last.timings)
        snprintf(out, cap, "%s  in %u (%u new)  out %u  %.0f tok/s  %.1f s", name, p->last.n_in,
                 p->last.n_new, p->last.n_out, p->last.per_second, p->last.seconds);
    else
        snprintf(out, cap, "%s  in %u  out %u  %.1f s", name, p->last.n_in, p->last.n_out,
                 p->last.seconds);
    return predictor_busy(p) ? PREDICT_TONE_DIM : PREDICT_TONE_NORMAL;
}
