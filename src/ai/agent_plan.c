#include "ai/agent_plan.h"

#include "base/utf8.h"

#include <stdlib.h>
#include <string.h>

static char *dup_str(Str s) {
    char *out = malloc(s.len + 1);
    ASSERT(out);
    memcpy(out, s.ptr, s.len);
    out[s.len] = 0;
    return out;
}

// A free left out is a leak, which LeakSanitizer does not see on macOS: hence the markers.
static void comment_free(AgentPlanComment *c) {
    free(c->quote); // mutate: ignore (a leak)
    free(c->text);  // mutate: ignore (a leak)
}

void agent_plan_free(AgentPlan *p) {
    for (usize i = 0; i < p->comments.len; i++) // mutate: ignore (a leak)
        comment_free(&p->comments.items[i]);    // mutate: ignore (a leak)
    array_free(&p->comments);                   // mutate: ignore (a leak)
    free(p->text);                              // mutate: ignore (a leak)
    *p = (AgentPlan){0};
}

// --- steps -------------------------------------------------------------------------------------

// The width of the marker a line begins a step with: "## " is a heading (1, any width above
// 0 says so), "12. " an item of a numbered list (4). 0 when it begins none.
static u32 step_marker(Str line, bool *heading) {
    usize i = 0;
    *heading = false;
    while (i < line.len && line.ptr[i] == '#' && i < 6) i++;
    // With i == 0 it returns 0 either way, so i >= 0 is the same.
    bool hashes = i > 0; // mutate: ignore (see above)
    if (hashes && (i == line.len || line.ptr[i] == ' ' || line.ptr[i] == '\t')) {
        *heading = true;
        return (u32)i;
    }
    i = 0;
    while (i < line.len && i < 9 && line.ptr[i] >= '0' && line.ptr[i] <= '9') i++;
    if (i == 0 || i + 1 >= line.len || (line.ptr[i] != '.' && line.ptr[i] != ')')) return 0;
    if (line.ptr[i + 1] != ' ' && line.ptr[i + 1] != '\t') return 0;
    return (u32)i + 2;
}

// The fence a line opens or closes: its character, '`' or '~', and how many there are; 0 when
// it is none. Up to three spaces may come first, as in CommonMark.
static u32 fence_of(Str line, char *ch) {
    usize i = 0;
    while (i < line.len && i < 3 && line.ptr[i] == ' ') i++;
    if (i >= line.len || (line.ptr[i] != '`' && line.ptr[i] != '~')) return 0;
    char c = line.ptr[i];
    usize n = 0; // mutate: ignore (1 is the same: line.ptr[i] is c)
    while (i + n < line.len && line.ptr[i + n] == c) n++;
    if (n < 3) return 0;
    *ch = c;
    return (u32)n;
}

u32 agent_plan_steps(Str text, AgentPlanStep *out, u32 cap) {
    u32 n = 0;
    char fence_ch = 0; // mutate: ignore (set before it is read)
    u32 fence_len = 0;
    for (usize at = 0; at < text.len;) { // mutate: ignore (<= adds an empty line, no step)
        usize eol = at;
        while (eol < text.len && text.ptr[eol] != '\n') eol++;
        Str line = str_sub(text, at, eol);
        char ch;
        u32 fence = fence_of(line, &ch);
        if (fence_len) {
            if (fence >= fence_len && ch == fence_ch) fence_len = 0;
        } else if (fence) {
            fence_ch = ch;
            fence_len = fence;
        } else {
            bool heading;
            u32 marker = step_marker(line, &heading);
            if (marker && n < cap) {
                if (n) out[n - 1].end = (u32)at;
                out[n++] = (AgentPlanStep){(u32)at, (u32)text.len, heading ? 0 : marker};
            }
        }
        at = eol + 1;
    }
    return n;
}

Str agent_plan_step_title(Str text, AgentPlanStep step) {
    Str s = str_sub(text, step.start, step.end);
    s = str_sub(s, 0, MIN(str_find_char(s, '\n'), s.len));
    bool heading;
    u32 marker = step_marker(s, &heading);
    s = str_trim(str_sub(s, marker, s.len));
    if (s.len > AGENT_PLAN_QUOTE_MAX) {
        usize n = AGENT_PLAN_QUOTE_MAX;
        while (n && !utf8_is_boundary((u8)s.ptr[n])) n--;
        s.len = n;
    }
    return s;
}

// --- writing and commenting --------------------------------------------------------------------

static bool usable_text(Str text, usize max) {
    return str_trim(text).len && text.len <= max && utf8_valid(text) &&
           !memchr(text.ptr, 0, text.len);
}

bool agent_plan_write(AgentPlan *p, Str text, Str call, const char **error) {
    if (!str_trim(text).len) {
        *error = "the plan is empty";
        return false;
    }
    if (text.len > AGENT_PLAN_MAX) {
        *error = "the plan is longer than 256 KB: keep it to what the person has to decide";
        return false;
    }
    if (!usable_text(text, AGENT_PLAN_MAX)) {
        *error = "the plan is not text";
        return false;
    }
    free(p->text); // mutate: ignore (a leak)
    p->text = dup_str(text);
    p->version++;
    p->approved = 0;
    usize n = MIN(call.len, sizeof p->call - 1);
    memcpy(p->call, call.ptr, n);
    p->call[n] = 0;
    return true;
}

bool agent_plan_comment(AgentPlan *p, u32 step, Str text, const char **error) {
    text = str_trim(text);
    if (!p->text) {
        *error = "there is no plan to comment on";
        return false;
    }
    if (!usable_text(text, AGENT_PLAN_COMMENT_MAX)) {
        *error = text.len ? "the comment is longer than 8 KB" : "the comment is empty";
        return false;
    }
    if (p->comments.len >= AGENT_PLAN_COMMENTS_MAX) {
        *error = "the plan has as many comments as it can keep: send them first";
        return false;
    }
    Str quote = S("");
    if (step != AGENT_PLAN_WHOLE) {
        AgentPlanStep steps[AGENT_PLAN_STEPS_MAX];
        Str plan = str_from_cstr(p->text);
        u32 n = agent_plan_steps(plan, steps, AGENT_PLAN_STEPS_MAX);
        if (step >= n) {
            *error = "the plan has no such step";
            return false;
        }
        quote = agent_plan_step_title(plan, steps[step]);
    }
    AgentPlanComment c = {.step = step, .quote = dup_str(quote), .text = dup_str(text)};
    array_push(&p->comments, c);
    return true;
}

bool agent_plan_uncomment(AgentPlan *p, u32 index) {
    if (index >= p->comments.len) return false;
    comment_free(&p->comments.items[index]); // mutate: ignore (a leak)
    array_remove(&p->comments, index);
    return true;
}

static i64 step_of(Str plan, const AgentPlanStep *steps, u32 n, const AgentPlanComment *c) {
    if (c->step == AGENT_PLAN_WHOLE) return AGENT_PLAN_WHOLE;
    Str quote = str_from_cstr(c->quote);
    if (c->step < n && str_eq(agent_plan_step_title(plan, steps[c->step]), quote)) return c->step;
    for (u32 i = 0; i < n; i++)
        if (str_eq(agent_plan_step_title(plan, steps[i]), quote)) return i;
    return -1;
}

i64 agent_plan_comment_step(const AgentPlan *p, u32 index) {
    if (index >= p->comments.len || !p->text) return -1;
    AgentPlanStep steps[AGENT_PLAN_STEPS_MAX];
    Str plan = str_from_cstr(p->text);
    u32 n = agent_plan_steps(plan, steps, AGENT_PLAN_STEPS_MAX);
    return step_of(plan, steps, n, &p->comments.items[index]);
}

// --- what is sent and shown --------------------------------------------------------------------

// Every line of text, each after `prefix`.
static Str prefixed(Arena *arena, Str out, Str prefix, Str text) {
    for (;;) {
        usize eol = MIN(str_find_char(text, '\n'), text.len);
        out = str_fmt(arena, "%.*s%.*s%.*s\n", STR_ARG(out), STR_ARG(prefix), (int)eol, text.ptr);
        if (eol == text.len) return out;
        text = str_sub(text, eol + 1, text.len);
    }
}

Str agent_plan_feedback(const AgentPlan *p, Arena *arena, AgentPlanVerdict verdict) {
    Str out;
    if (verdict == PLAN_VERDICT_REVISE)
        out = str_fmt(arena,
                      "Do not carry out your plan (version %u) yet. Revise it with my comments "
                      "below, and write it again with write_plan.",
                      p->version);
    else if (verdict == PLAN_VERDICT_DELEGATE)
        out = str_fmt(arena,
                      "I approve your plan (version %u). Carry it out now: give each step that "
                      "does not depend on the others to a thread of its own with the delegate "
                      "tool, all those calls in one answer so that they run at once; then do "
                      "what is left yourself and check the result.",
                      p->version);
    else
        out = str_fmt(arena, "I approve your plan (version %u). Carry it out now.", p->version);
    if (!p->comments.len) return out;
    out = str_fmt(arena, "%.*s\n\nMy comments on it:\n", STR_ARG(out));
    AgentPlanStep steps[AGENT_PLAN_STEPS_MAX];
    Str plan = str_from_cstr(p->text ? p->text : "");
    u32 n = agent_plan_steps(plan, steps, AGENT_PLAN_STEPS_MAX);
    for (usize i = 0; i < p->comments.len; i++) {
        const AgentPlanComment *c = &p->comments.items[i];
        i64 step = step_of(plan, steps, n, c);
        if (step == AGENT_PLAN_WHOLE)
            out = str_fmt(arena, "%.*s\nOn the whole plan:\n", STR_ARG(out));
        else if (step < 0)
            out = str_fmt(arena, "%.*s\nOn a step of an earlier version, \"%s\":\n", STR_ARG(out),
                          c->quote);
        else
            out = str_fmt(arena, "%.*s\nOn step %lld, \"%s\":\n", STR_ARG(out), (long long)step + 1,
                          c->quote);
        out = prefixed(arena, out, S("> "), str_from_cstr(c->text));
    }
    return out;
}

void agent_plan_sent(AgentPlan *p, AgentPlanVerdict verdict) {
    for (usize i = 0; i < p->comments.len; i++) // mutate: ignore (a leak)
        comment_free(&p->comments.items[i]);    // mutate: ignore (a leak)
    array_clear(&p->comments);
    if (verdict != PLAN_VERDICT_REVISE) p->approved = p->version;
}

// The comments that `step` holds now, as quotes under it, each with a link that removes it
// while the plan is open. `indent` spaces before each line keep them inside a list item.
static Str card_comments(const AgentPlan *p, Arena *arena, Str out, i64 step, const i64 *where,
                         u32 indent, bool open) {
    // With <=, one more is read past both arrays: ASan sees it only where an allocation ends.
    for (usize i = 0; i < p->comments.len; i++) { // mutate: ignore (see above)
        if (where[i] != step) continue;
        const AgentPlanComment *c = &p->comments.items[i];
        if (step < 0) out = str_fmt(arena, "%.*s> *On \"%s\":*\n", STR_ARG(out), c->quote);
        out =
            prefixed(arena, out, str_fmt(arena, "%*s> ", (int)indent, ""), str_from_cstr(c->text));
        if (open)
            out = str_fmt(arena, "%.*s%*s> [Remove](wye-plan:remove:%zu)\n", STR_ARG(out),
                          (int)indent, "", i + 1);
        out = str_fmt(arena, "%.*s\n", STR_ARG(out));
    }
    return out;
}

Str agent_plan_card(const AgentPlan *p, Arena *arena, bool open, bool delegate) {
    if (!p->text) return S("");
    Str plan = str_from_cstr(p->text);
    AgentPlanStep steps[AGENT_PLAN_STEPS_MAX];
    u32 n = agent_plan_steps(plan, steps, AGENT_PLAN_STEPS_MAX);
    i64 *where = arena_alloc_n(arena, i64, p->comments.len);
    bool whole = false, earlier = false;
    for (usize i = 0; i < p->comments.len; i++) {
        where[i] = step_of(plan, steps, n, &p->comments.items[i]);
        whole |= where[i] == AGENT_PLAN_WHOLE;
        earlier |= where[i] < 0;
    }
    Str out =
        str_fmt(arena, "**Plan, version %u**%s \xc2\xb7 [Open as a document](wye-plan:open)\n\n",
                p->version, p->approved == p->version ? ", approved" : "");
    out = str_concat(arena, out, str_sub(plan, 0, n ? steps[0].start : plan.len));
    for (u32 s = 0; s < n; s++) {
        Str body = str_sub(plan, steps[s].start, steps[s].end);
        while (body.len && (body.ptr[body.len - 1] == '\n' || body.ptr[body.len - 1] == ' '))
            body.len--;
        out = str_fmt(arena, "%.*s%.*s\n\n", STR_ARG(out), STR_ARG(body));
        out = card_comments(p, arena, out, s, where, steps[s].indent, open);
        if (open)
            out = str_fmt(arena, "%.*s%*s[Comment](wye-plan:comment:%u)\n\n", STR_ARG(out),
                          (int)steps[s].indent, "", s + 1);
    }
    if (whole) {
        out = str_fmt(arena, "%.*s**On the whole plan**\n\n", STR_ARG(out));
        out = card_comments(p, arena, out, AGENT_PLAN_WHOLE, where, 0, open);
    }
    if (earlier) {
        out = str_fmt(arena, "%.*s**On an earlier version**\n\n", STR_ARG(out));
        out = card_comments(p, arena, out, -1, where, 0, open);
    }
    if (!open) return out;
    out = str_fmt(arena, "%.*s[Comment on the plan](wye-plan:comment:all)", STR_ARG(out));
    if (p->comments.len)
        out = str_fmt(arena, "%.*s \xc2\xb7 [Revise](wye-plan:revise)", STR_ARG(out));
    out = str_fmt(arena, "%.*s \xc2\xb7 [Proceed](wye-plan:proceed)", STR_ARG(out));
    if (delegate)
        out = str_fmt(arena, "%.*s \xc2\xb7 [Proceed in threads](wye-plan:delegate)", STR_ARG(out));
    return str_fmt(arena, "%.*s\n", STR_ARG(out));
}

// --- the thread's file -------------------------------------------------------------------------

void agent_plan_encode(const AgentPlan *p, JsonWriter *w) {
    json_begin_object(w);
    json_key(w, "version");
    json_write_int(w, p->version);
    json_key(w, "approved");
    json_write_int(w, p->approved);
    json_key(w, "call");
    json_write_str(w, str_from_cstr(p->call));
    json_key(w, "text");
    json_write_str(w, str_from_cstr(p->text ? p->text : ""));
    json_key(w, "comments");
    json_begin_array(w);
    for (usize i = 0; i < p->comments.len; i++) {
        const AgentPlanComment *c = &p->comments.items[i];
        json_begin_object(w);
        json_key(w, "step");
        json_write_int(w, c->step == AGENT_PLAN_WHOLE ? -1 : (i64)c->step);
        json_key(w, "quote");
        json_write_str(w, str_from_cstr(c->quote));
        json_key(w, "text");
        json_write_str(w, str_from_cstr(c->text));
        json_end_object(w);
    }
    json_end_array(w);
    json_end_object(w);
}

static bool is_int(const JsonValue *v, f64 lo, f64 hi) {
    return v && v->type == JSON_NUMBER && v->number >= lo && v->number <= hi &&
           v->number == (f64)(i64)v->number;
}

static bool is_str(const JsonValue *v, usize max) {
    return v && v->type == JSON_STRING && v->string.len <= max &&
           !memchr(v->string.ptr, 0, v->string.len);
}

bool agent_plan_decode(const JsonValue *v, AgentPlan *out) {
    *out = (AgentPlan){0};
    const JsonValue *version = json_get(v, "version"), *approved = json_get(v, "approved");
    const JsonValue *call = json_get(v, "call"), *text = json_get(v, "text");
    const JsonValue *comments = json_get(v, "comments");
    if (!is_int(version, 1, 1e9) || !is_int(approved, 0, version->number) ||
        !is_str(call, sizeof out->call - 1) || !is_str(text, AGENT_PLAN_MAX) ||
        !str_trim(text->string).len || !comments || comments->type != JSON_ARRAY ||
        comments->item_count > AGENT_PLAN_COMMENTS_MAX)
        return false;
    for (u32 i = 0; i < comments->item_count; i++) {
        const JsonValue *c = comments->items[i];
        const JsonValue *step = json_get(c, "step");
        if (!is_int(step, -1, AGENT_PLAN_STEPS_MAX - 1) ||
            !is_str(json_get(c, "quote"), AGENT_PLAN_QUOTE_MAX) ||
            !is_str(json_get(c, "text"), AGENT_PLAN_COMMENT_MAX) ||
            !str_trim(json_get(c, "text")->string).len)
            return false;
    }
    out->version = (u32)version->number;
    out->approved = (u32)approved->number;
    memcpy(out->call, call->string.ptr, call->string.len);
    out->text = dup_str(text->string);
    for (u32 i = 0; i < comments->item_count; i++) {
        const JsonValue *c = comments->items[i];
        i64 step = (i64)json_get(c, "step")->number;
        AgentPlanComment k = {.step = step < 0 ? AGENT_PLAN_WHOLE : (u32)step,
                              .quote = dup_str(json_get(c, "quote")->string),
                              .text = dup_str(str_trim(json_get(c, "text")->string))};
        array_push(&out->comments, k);
    }
    return true;
}
