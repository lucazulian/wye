// GitLab, behind net/hosting.h: its REST API, v4, on gitlab.com or an installation of one's own.
// A merge request's threads and conversation are its discussions; its checks are the jobs of
// the latest pipeline of a commit; a review is draft notes published at once.
#include "net/hosting_wire.h"

#include "base/array.h"
#include "base/json.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define MAX_ID 9007199254740992.0 // integers a JSON number holds exactly
#define MAX_LINE 100000000.0
#define DIFF_PAGE 100 // files of a diff asked for at a time

typedef Array(u64) IdList;

// --- requests ---------------------------------------------------------------------------

// "API/projects/GROUP%2FREPO/TAIL".
static bool req_project(Arena *arena, const HostClient *c, const char *method, Str tail,
                        HostRequest *out) {
    *out = (HostRequest){0};
    if (!host_client_ok(c, true)) return false;
    ArenaMark scratch = scratch_begin(arena);
    Str path = str_fmt(scratch.arena, "%.*s/%.*s", STR_ARG(c->owner), STR_ARG(c->repo));
    out->method = method;
    out->url = str_fmt(arena, "%.*s/projects/%.*s/%.*s", STR_ARG(c->api_base),
                       STR_ARG(host_escape(scratch.arena, path, false)), STR_ARG(tail));
    scratch_end(scratch);
    return true;
}

static bool req_fmt(Arena *arena, const HostClient *c, const char *method, HostRequest *out,
                    const char *fmt, ...) WYE_PRINTF(5, 6);
static bool req_fmt(Arena *arena, const HostClient *c, const char *method, HostRequest *out,
                    const char *fmt, ...) {
    char tail[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tail, sizeof tail, fmt, ap);
    va_end(ap);
    return req_project(arena, c, method, str_from_cstr(tail), out);
}

static u32 page_size(const HostClient *c) {
    return host_page_size(c, HOST_PAGE);
}

static Str body_of(Arena *arena, const char *key, Str text) {
    return host_json_strings(arena, &key, &text, 1);
}

bool gitlab_req_user(Arena *arena, const HostClient *c, HostRequest *out) {
    *out = (HostRequest){0};
    if (!host_client_ok(c, true)) return false;
    out->method = "GET";
    out->url = str_fmt(arena, "%.*s/user", STR_ARG(c->api_base));
    return true;
}

bool gitlab_parse_user(Arena *arena, Str json, Str *login, Str *error) {
    *login = S("");
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    if (v) *login = host_name_field(arena, v, "username");
    scratch_end(scratch);
    if (v && !login->len) return host_fail(arena, error, "the answer names no user");
    return v != NULL;
}

// --- merge requests ------------------------------------------------------------------------

static bool pull_from(Arena *arena, const JsonValue *v, HostPull *p) {
    *p = (HostPull){0};
    u64 number = host_whole(json_get(v, "iid"), (f64)UINT32_MAX);
    if (!number) return false;
    p->number = (u32)number;
    p->head_ref = host_name_field(arena, v, "source_branch");
    p->head_sha = host_name_field(arena, v, "sha");
    if (!p->head_ref.len || !p->head_sha.len) return false;
    p->title = host_name_field(arena, v, "title");
    p->author = host_name_field(arena, json_get(v, "author"), "username");
    p->base_ref = host_name_field(arena, v, "target_branch");
    p->url = host_url_field(arena, v, "web_url");
    p->body = host_text_field(arena, v, "description");
    // "work_in_progress" is what versions before 13.2 said.
    p->draft = json_bool(json_get(v, "draft"), json_bool(json_get(v, "work_in_progress"), false));
    p->updated = host_time_field(v, "updated_at");
    const JsonValue *reviewers = json_get(v, "reviewers");
    u32 n = reviewers && reviewers->type == JSON_ARRAY ? reviewers->item_count : 0;
    n = MIN(n, (u32)HOST_MAX_REVIEWERS);
    // mutate: ignore (an allocation of none, never read, is as good as one of one)
    p->reviewers = arena_alloc_n(arena, Str, n ? n : 1);
    for (u32 i = 0; i < n; i++) {
        Str login = host_name_field(arena, reviewers->items[i], "username");
        if (login.len) p->reviewers[p->reviewer_count++] = login;
    }
    return true;
}

bool gitlab_req_pulls(Arena *arena, const HostClient *c, u32 page, HostRequest *out) {
    return req_fmt(arena, c, "GET", out,
                   "merge_requests?state=opened&order_by=updated_at&sort=desc&per_page=%u&page=%u",
                   page_size(c), MAX(page, 1u));
}

bool gitlab_parse_pulls(Arena *arena, Str json, HostPull **out, u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_ARRAY, error);
    if (v) {
        u32 n = MIN(v->item_count, (u32)HOST_MAX_PULLS);
        *out = arena_alloc_n(arena, HostPull, n ? n : 1);
        for (u32 i = 0; i < n; i++)
            if (pull_from(arena, v->items[i], &(*out)[*count])) (*count)++;
    }
    scratch_end(scratch);
    return v != NULL;
}

bool gitlab_req_pull(Arena *arena, const HostClient *c, u32 number, HostRequest *out) {
    *out = (HostRequest){0};
    return number && req_fmt(arena, c, "GET", out, "merge_requests/%u", number);
}

bool gitlab_parse_pull(Arena *arena, Str json, HostPull *out, GitlabRefs *refs, Str *error) {
    *out = (HostPull){0};
    if (refs) *refs = (GitlabRefs){0};
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    bool ok = v && pull_from(arena, v, out);
    if (ok && refs) {
        const JsonValue *d = json_get(v, "diff_refs");
        refs->base_sha = host_name_field(arena, d, "base_sha");
        refs->start_sha = host_name_field(arena, d, "start_sha");
        refs->head_sha = host_name_field(arena, d, "head_sha");
    }
    scratch_end(scratch);
    if (v && !ok) {
        *out = (HostPull){0};
        return host_fail(arena, error, "the answer is not a merge request");
    }
    return ok;
}

// --- checks: the jobs of a pipeline ---------------------------------------------------------

bool gitlab_req_pipelines(Arena *arena, const HostClient *c, Str sha, HostRequest *out) {
    *out = (HostRequest){0};
    if (!host_sha_ok(sha)) return false;
    return req_fmt(arena, c, "GET", out, "pipelines?sha=%.*s&order_by=id&sort=desc&per_page=1",
                   STR_ARG(sha));
}

bool gitlab_parse_pipelines(Arena *arena, Str json, u64 *id, Str *error) {
    *id = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_ARRAY, error);
    if (v) *id = host_id_field(json_at(v, 0), "id");
    scratch_end(scratch);
    return v != NULL;
}

bool gitlab_req_jobs(Arena *arena, const HostClient *c, u64 pipeline, u32 page, HostRequest *out) {
    *out = (HostRequest){0};
    return pipeline && req_fmt(arena, c, "GET", out, "pipelines/%llu/jobs?per_page=%u&page=%u",
                               (unsigned long long)pipeline, page_size(c), MAX(page, 1u));
}

HostCheckState gitlab_job_state(Str status, bool allow_failure) {
    if (str_eq(status, S("success"))) return HOST_CHECK_PASSED;
    if (str_eq(status, S("skipped"))) return HOST_CHECK_SKIPPED;
    // A failure that is allowed does not hold the pipeline back, and neither does a job left
    // for someone to start that may be left.
    if (str_eq(status, S("failed")) || str_eq(status, S("canceled")) || str_eq(status, S("manual")))
        return allow_failure ? HOST_CHECK_SKIPPED : HOST_CHECK_FAILED;
    return HOST_CHECK_PENDING; // created, pending, running, preparing, scheduled, waiting...
}

static bool finished(Str status) {
    return str_eq(status, S("success")) || str_eq(status, S("failed")) ||
           str_eq(status, S("canceled")) || str_eq(status, S("skipped")) ||
           str_eq(status, S("manual"));
}

static bool job_from(Arena *arena, const JsonValue *v, HostCheck *k) {
    *k = (HostCheck){0};
    k->id = host_id_field(v, "id");
    k->name = host_name_field(arena, v, "name");
    if (!k->id || !k->name.len) return false;
    k->status = host_name_field(arena, v, "status");
    bool allowed = json_bool(json_get(v, "allow_failure"), false);
    k->state = gitlab_job_state(k->status, allowed);
    if (finished(k->status))
        k->conclusion =
            allowed && k->state == HOST_CHECK_SKIPPED && !str_eq(k->status, S("skipped"))
                ? str_fmt(arena, "%.*s, allowed to fail", STR_ARG(k->status))
                : k->status;
    k->started = host_time_field(v, "started_at");
    k->completed = host_time_field(v, "finished_at");
    k->url = host_url_field(arena, v, "web_url");
    k->job = str_fmt(arena, "%llu", (unsigned long long)k->id);
    return true;
}

bool gitlab_parse_jobs(Arena *arena, Str json, HostCheck **out, u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_ARRAY, error);
    if (v) {
        u32 n = MIN(v->item_count, (u32)HOST_MAX_CHECKS);
        *out = arena_alloc_n(arena, HostCheck, n ? n : 1);
        for (u32 i = 0; i < n; i++)
            if (job_from(arena, v->items[i], &(*out)[*count])) (*count)++;
    }
    scratch_end(scratch); // mutate: ignore (the scratch arena is only reused, never checked)
    return v != NULL;
}

bool gitlab_req_job_log(Arena *arena, const HostClient *c, u64 job, HostRequest *out) {
    *out = (HostRequest){0};
    if (!job || !req_fmt(arena, c, "GET", out, "jobs/%llu/trace", (unsigned long long)job))
        return false;
    out->text = true;
    return true;
}

bool gitlab_req_job_retry(Arena *arena, const HostClient *c, u64 job, HostRequest *out) {
    *out = (HostRequest){0};
    return job && req_fmt(arena, c, "POST", out, "jobs/%llu/retry", (unsigned long long)job);
}

// --- discussions ------------------------------------------------------------------------------

bool gitlab_req_discussions(Arena *arena, const HostClient *c, u32 number, u32 page,
                            HostRequest *out) {
    *out = (HostRequest){0};
    return number &&
           req_fmt(arena, c, "GET", out, "merge_requests/%u/discussions?per_page=%u&page=%u",
                   number, page_size(c), MAX(page, 1u));
}

// A note, with its place in a diff when it has one. A note on a head other than `head` (when
// it is known) was made on lines that have changed since.
static bool note_from(Arena *arena, const JsonValue *v, Str head, HostComment *c) {
    *c = (HostComment){0};
    c->id = host_id_field(v, "id");
    if (!c->id) return false;
    c->body = host_text_field(arena, v, "body");
    c->author = host_name_field(arena, json_get(v, "author"), "username");
    c->created = host_time_field(v, "created_at");
    const JsonValue *pos = json_get(v, "position");
    if (!pos || pos->type != JSON_OBJECT) return true;
    c->path = host_name_field(arena, pos, "new_path");
    if (!c->path.len) c->path = host_name_field(arena, pos, "old_path");
    c->commit_id = host_name_field(arena, pos, "head_sha");
    u32 new_line = host_line_field(pos, "new_line"), old_line = host_line_field(pos, "old_line");
    c->side = new_line ? HOST_SIDE_RIGHT : HOST_SIDE_LEFT;
    c->line = new_line ? new_line : old_line;
    const JsonValue *start = json_path(pos, "line_range.start");
    u32 first = host_line_field(start, new_line ? "new_line" : "old_line");
    if (first && first < c->line) c->start_line = first;
    if (head.len && !str_eq(c->commit_id, head)) c->line = c->start_line = 0;
    return true;
}

bool gitlab_parse_discussions(Arena *arena, Str json, Str head_sha, GitlabDiscussion **out,
                              u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_ARRAY, error);
    if (v) {
        u32 n = MIN(v->item_count, (u32)HOST_MAX_COMMENTS), notes_left = HOST_MAX_COMMENTS;
        *out = arena_alloc_n(arena, GitlabDiscussion, n ? n : 1);
        for (u32 i = 0; i < n && notes_left; i++) {
            const JsonValue *d = v->items[i];
            const JsonValue *notes = json_get(d, "notes");
            u32 m = notes && notes->type == JSON_ARRAY ? MIN(notes->item_count, notes_left) : 0;
            GitlabDiscussion g = {.id = host_name_field(arena, d, "id")};
            g.notes = arena_alloc_n(arena, HostComment, m ? m : 1);
            for (u32 k = 0; k < m; k++) {
                const JsonValue *note = notes->items[k];
                if (json_bool(json_get(note, "system"), false)) continue;
                HostComment *c = &g.notes[g.count];
                if (!note_from(arena, note, head_sha, c)) continue;
                if (!g.count) {
                    g.resolvable = json_bool(json_get(note, "resolvable"), false);
                    g.resolved = json_bool(json_get(note, "resolved"), false);
                } else {
                    // Replies belong where the first note is, whatever position they repeat.
                    c->in_reply_to = g.notes[0].id;
                    c->path = g.notes[0].path;
                    c->line = g.notes[0].line;
                    c->start_line = g.notes[0].start_line;
                    c->side = g.notes[0].side;
                }
                g.count++;
            }
            notes_left -= g.count;
            (*out)[(*count)++] = g;
        }
    }
    scratch_end(scratch);
    return v != NULL;
}

// A discussion's id goes into a URL: hexadecimal, as GitLab makes them.
static bool discussion_ok(Str id) {
    if (!id.len || id.len > 64) return false;
    for (usize i = 0; i < id.len; i++) {
        char c = id.ptr[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool gitlab_req_resolve(Arena *arena, const HostClient *c, u32 number, Str discussion,
                        bool resolved, HostRequest *out) {
    *out = (HostRequest){0};
    if (!number || !discussion_ok(discussion)) return false;
    return req_fmt(arena, c, "PUT", out, "merge_requests/%u/discussions/%.*s?resolved=%s", number,
                   STR_ARG(discussion), resolved ? "true" : "false");
}

bool gitlab_req_reply(Arena *arena, const HostClient *c, u32 number, Str discussion, Str body,
                      HostRequest *out) {
    *out = (HostRequest){0};
    if (!number || !discussion_ok(discussion) || !body.len || body.len > HOST_MAX_TEXT)
        return false;
    if (!req_fmt(arena, c, "POST", out, "merge_requests/%u/discussions/%.*s/notes", number,
                 STR_ARG(discussion)))
        return false;
    out->body = body_of(arena, "body", body);
    return true;
}

bool gitlab_parse_note(Arena *arena, Str json, HostComment *out, Str *error) {
    *out = (HostComment){0};
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    bool ok = v && note_from(arena, v, S(""), out);
    scratch_end(scratch);
    if (v && !ok) {
        *out = (HostComment){0};
        return host_fail(arena, error, "the answer is not a comment");
    }
    return ok;
}

bool gitlab_req_note(Arena *arena, const HostClient *c, u32 number, Str body, HostRequest *out) {
    *out = (HostRequest){0};
    if (!number || !body.len || body.len > HOST_MAX_TEXT) return false;
    if (!req_fmt(arena, c, "POST", out, "merge_requests/%u/notes", number)) return false;
    out->body = body_of(arena, "body", body);
    return true;
}

// --- where a comment goes in a diff ---------------------------------------------------------

bool gitlab_req_diffs(Arena *arena, const HostClient *c, u32 number, u32 page, HostRequest *out) {
    *out = (HostRequest){0};
    return number && req_fmt(arena, c, "GET", out, "merge_requests/%u/diffs?per_page=%u&page=%u",
                             number, host_page_size(c, DIFF_PAGE), MAX(page, 1u));
}

bool gitlab_parse_diffs(Arena *arena, Str json, GitlabFileDiff **out, u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_ARRAY, error);
    if (v) {
        u32 n = MIN(v->item_count, (u32)HOST_MAX_FILES);
        *out = arena_alloc_n(arena, GitlabFileDiff, n ? n : 1);
        for (u32 i = 0; i < n; i++) {
            const JsonValue *f = v->items[i];
            GitlabFileDiff d = {
                host_name_field(arena, f, "old_path"), host_name_field(arena, f, "new_path"),
                host_bounded(arena, json_str(json_get(f, "diff"), S("")), HOST_MAX_RESPONSE)};
            if (d.new_path.len || d.old_path.len) (*out)[(*count)++] = d;
        }
    }
    scratch_end(scratch);
    return v != NULL;
}

// "@@ -A[,B] +C[,D] @@": the next line of each side when the hunk starts. A side with no
// lines in the hunk (",0") names the line before it.
static bool hunk_header(Str line, u32 *old_start, u32 *new_start) {
    if (!str_starts_with(line, S("@@ -"))) return false;
    usize i = 4;
    u32 *into[2] = {old_start, new_start};
    for (u32 side = 0; side < 2; side++) {
        u32 n = 0, digits = 0;
        while (i < line.len && line.ptr[i] >= '0' && line.ptr[i] <= '9' && digits < 9)
            n = n * 10 + (u32)(line.ptr[i++] - '0'), digits++;
        if (!digits) return false;
        bool empty = i + 1 < line.len && line.ptr[i] == ',' && line.ptr[i + 1] == '0' &&
                     (i + 2 == line.len || line.ptr[i + 2] == ' ');
        *into[side] = empty ? n + 1 : n;
        while (i < line.len && line.ptr[i] != ' ') i++; // ",count"
        if (side == 0) {
            if (i + 2 > line.len || line.ptr[i + 1] != '+') return false;
            i += 2;
        }
    }
    return true;
}

bool gitlab_diff_line(Str diff, HostSide side, u32 line, GitlabLine *out) {
    *out = (GitlabLine){0};
    if (!line) return false;
    bool right = side == HOST_SIDE_RIGHT;
    // The next line of each side, and whether a hunk is open.
    u32 old_pos = 1, new_pos = 1;
    bool in_hunk = false;
    for (usize at = 0; at < diff.len;) {
        usize nl = str_find_char(str_sub(diff, at, diff.len), '\n');
        usize end = nl == STR_NPOS ? diff.len : at + nl;
        Str l = str_sub(diff, at, end);
        at = end + 1;
        u32 a, c;
        if (hunk_header(l, &a, &c)) {
            a = MAX(a, 1u), c = MAX(c, 1u); // "-0" without a count says the same as "-0,0"
            u32 target = right ? c : a;
            if (line < target) break; // in the unchanged lines before this hunk
            old_pos = a, new_pos = c;
            in_hunk = true;
            continue;
        }
        if (!in_hunk || !l.len) continue;
        char kind = l.ptr[0];
        if (kind == ' ') {
            if ((right ? new_pos : old_pos) == line) {
                *out = (GitlabLine){old_pos, new_pos, false, false};
                return true;
            }
            old_pos++, new_pos++;
        } else if (kind == '+') {
            if (right && new_pos == line) {
                *out = (GitlabLine){0, new_pos, true, false};
                return true;
            }
            new_pos++;
        } else if (kind == '-') {
            if (!right && old_pos == line) {
                *out = (GitlabLine){old_pos, 0, false, true};
                return true;
            }
            old_pos++;
        }
    }
    // An unchanged line outside the hunks: the other side is as far from its next line.
    u32 mine = right ? new_pos : old_pos, other = right ? old_pos : new_pos;
    if (line < mine) return false; // inside a hunk, on text the side does not have
    u32 there = other + (line - mine);
    if (!there) return false;
    *out =
        right ? (GitlabLine){there, line, false, false} : (GitlabLine){line, there, false, false};
    return true;
}

// SHA-1 (FIPS 180-4), for the line codes GitLab names lines of a diff by.
static u32 rol(u32 x, u32 n) {
    return (x << n) | (x >> (32 - n));
}

static void sha1_block(u32 h[5], const u8 *p) {
    u32 w[80];
    for (u32 i = 0; i < 16; i++)
        w[i] = (u32)p[4 * i] << 24 | (u32)p[4 * i + 1] << 16 | (u32)p[4 * i + 2] << 8 |
               (u32)p[4 * i + 3];
    for (u32 i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (u32 i = 0; i < 80; i++) {
        u32 f, k;
        if (i < 20)
            f = (b & c) | (~b & d), k = 0x5a827999;
        else if (i < 40)
            f = b ^ c ^ d, k = 0x6ed9eba1;
        else if (i < 60)
            f = (b & c) | (b & d) | (c & d), k = 0x8f1bbcdc;
        else
            f = b ^ c ^ d, k = 0xca62c1d6;
        u32 t = rol(a, 5) + f + e + k + w[i];
        e = d, d = c, c = rol(b, 30), b = a, a = t;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
}

static void sha1_hex(Str data, char out[41]) {
    u32 h[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    usize full = data.len / 64 * 64;
    for (usize i = 0; i < full; i += 64) sha1_block(h, (const u8 *)data.ptr + i);
    u8 tail[128] = {0};
    usize rest = data.len - full;
    if (rest) memcpy(tail, data.ptr + full, rest);
    tail[rest] = 0x80;
    usize blocks = rest + 9 <= 64 ? 1 : 2;
    u64 bits = (u64)data.len * 8;
    for (u32 i = 0; i < 8; i++) tail[blocks * 64 - 1 - i] = (u8)(bits >> (8 * i));
    for (usize b = 0; b < blocks; b++) sha1_block(h, tail + 64 * b);
    for (u32 i = 0; i < 5; i++) snprintf(out + 8 * i, 9, "%08x", h[i]);
}

Str gitlab_line_code(Arena *arena, Str path, const GitlabLine *line) {
    char hex[41];
    sha1_hex(path, hex);
    return str_fmt(arena, "%s_%u_%u", hex, line->old_line, line->new_line);
}

static void write_line(JsonWriter *w, Arena *arena, Str path, const GitlabLine *l) {
    json_begin_object(w);
    json_key(w, "line_code");
    json_write_str(w, gitlab_line_code(arena, path, l));
    if (l->added || l->removed) {
        json_key(w, "type");
        json_write_str(w, l->added ? S("new") : S("old"));
    }
    if (l->old_line) {
        json_key(w, "old_line");
        json_write_int(w, l->old_line);
    }
    if (l->new_line) {
        json_key(w, "new_line");
        json_write_int(w, l->new_line);
    }
    json_end_object(w);
}

bool gitlab_req_draft(Arena *arena, const HostClient *c, u32 number, const GitlabRefs *refs,
                      const HostDraftComment *draft, Str old_path, const GitlabLine *first,
                      const GitlabLine *last, HostRequest *out) {
    *out = (HostRequest){0};
    if (!number || !draft->body.len || draft->body.len > HOST_MAX_TEXT) return false;
    bool lines = draft->path.len != 0;
    if (lines && (!last || !host_sha_ok(refs->base_sha) || !host_sha_ok(refs->start_sha) ||
                  !host_sha_ok(refs->head_sha)))
        return false;
    if (!req_fmt(arena, c, "POST", out, "merge_requests/%u/draft_notes", number)) return false;
    ArenaMark scratch = scratch_begin(arena);
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    json_begin_object(&w);
    json_key(&w, "note");
    json_write_str(&w, draft->body);
    if (lines) {
        json_key(&w, "position");
        json_begin_object(&w);
        const char *keys[] = {"position_type", "base_sha", "start_sha",
                              "head_sha",      "old_path", "new_path"};
        Str values[] = {S("text"),
                        refs->base_sha,
                        refs->start_sha,
                        refs->head_sha,
                        old_path.len ? old_path : draft->path,
                        draft->path};
        for (u32 i = 0; i < ARRAY_LEN(keys); i++) {
            json_key(&w, keys[i]);
            json_write_str(&w, values[i]);
        }
        // The last line is the comment's; a line both sides have needs both numbers.
        if (last->old_line) {
            json_key(&w, "old_line");
            json_write_int(&w, last->old_line);
        }
        if (last->new_line) {
            json_key(&w, "new_line");
            json_write_int(&w, last->new_line);
        }
        if (first) {
            json_key(&w, "line_range");
            json_begin_object(&w);
            json_key(&w, "start");
            write_line(&w, scratch.arena, draft->path, first);
            json_key(&w, "end");
            write_line(&w, scratch.arena, draft->path, last);
            json_end_object(&w);
        }
        json_end_object(&w);
    }
    json_end_object(&w);
    out->body = str_dup(arena, (Str){(const char *)buf.items, buf.len});
    array_free(&buf);
    scratch_end(scratch);
    return true;
}

bool gitlab_parse_draft(Arena *arena, Str json, u64 *id, Str *error) {
    *id = 0;
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *v = host_parse_json(scratch.arena, arena, json, JSON_OBJECT, error);
    if (v) *id = host_id_field(v, "id");
    scratch_end(scratch);
    if (v && !*id) return host_fail(arena, error, "the answer is not a draft note");
    return v != NULL;
}

bool gitlab_req_draft_delete(Arena *arena, const HostClient *c, u32 number, u64 draft,
                             HostRequest *out) {
    *out = (HostRequest){0};
    return number && draft &&
           req_fmt(arena, c, "DELETE", out, "merge_requests/%u/draft_notes/%llu", number,
                   (unsigned long long)draft);
}

bool gitlab_req_publish(Arena *arena, const HostClient *c, u32 number, HostReviewEvent event,
                        HostRequest *out) {
    *out = (HostRequest){0};
    if (!number ||
        !req_fmt(arena, c, "POST", out, "merge_requests/%u/draft_notes/bulk_publish", number))
        return false;
    if (event == HOST_REVIEW_REQUEST_CHANGES)
        out->body = body_of(arena, "reviewer_state", S("requested_changes"));
    return true;
}

bool gitlab_req_approve(Arena *arena, const HostClient *c, u32 number, Str sha, HostRequest *out) {
    *out = (HostRequest){0};
    if (!number || !host_sha_ok(sha)) return false;
    if (!req_fmt(arena, c, "POST", out, "merge_requests/%u/approve", number)) return false;
    // The approval is of this commit: the service refuses it when the request moved on.
    out->body = body_of(arena, "sha", sha);
    return true;
}

// --- the verbs ---------------------------------------------------------------------------------

static bool fetch_user(Arena *arena, const HostClient *c, Str *login, Str *error) {
    HostRequest req;
    HostResponse res;
    if (!gitlab_req_user(arena, c, &req)) return host_bad_request(arena, error);
    return host_ask(arena, c, &req, &res, error) &&
           gitlab_parse_user(arena, res.body, login, error);
}

static bool fetch_pulls(Arena *arena, const HostClient *c, HostPull **out, u32 *count, Str *error) {
    Array(HostPull) all = {0};
    bool ok = true;
    for (u32 page = 1; ok && all.len < HOST_MAX_PULLS; page++) {
        HostRequest req;
        HostResponse res;
        HostPull *got = NULL;
        u32 n = 0;
        if (!gitlab_req_pulls(arena, c, page, &req)) ok = host_bad_request(arena, error);
        ok = ok && host_ask(arena, c, &req, &res, error) &&
             gitlab_parse_pulls(arena, res.body, &got, &n, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_PULLS - all.len));
        array_append(&all, got, n);
        if (n < page_size(c)) break;
    }
    if (ok) {
        *count = (u32)all.len;
        *out = host_copy(arena, all.items, all.len, sizeof **out);
    }
    array_free(&all);
    return ok;
}

static bool fetch_pull_refs(Arena *arena, const HostClient *c, u32 number, HostPull *out,
                            GitlabRefs *refs, Str *error) {
    HostRequest req;
    HostResponse res;
    if (!gitlab_req_pull(arena, c, number, &req)) return host_bad_request(arena, error);
    return host_ask(arena, c, &req, &res, error) &&
           gitlab_parse_pull(arena, res.body, out, refs, error);
}

static bool fetch_pull(Arena *arena, const HostClient *c, u32 number, HostPull *out, Str *error) {
    return fetch_pull_refs(arena, c, number, out, NULL, error);
}

static bool fetch_checks(Arena *arena, const HostClient *c, Str sha, HostCheck **out, u32 *count,
                         Str *error) {
    HostRequest req;
    HostResponse res;
    u64 pipeline = 0;
    if (!gitlab_req_pipelines(arena, c, sha, &req)) return host_bad_request(arena, error);
    if (!host_ask(arena, c, &req, &res, error) ||
        !gitlab_parse_pipelines(arena, res.body, &pipeline, error))
        return false;
    Array(HostCheck) all = {0};
    bool ok = true;
    for (u32 page = 1; pipeline && ok && all.len < HOST_MAX_CHECKS; page++) {
        HostCheck *got = NULL;
        u32 n = 0;
        if (!gitlab_req_jobs(arena, c, pipeline, page, &req)) ok = host_bad_request(arena, error);
        ok = ok && host_ask(arena, c, &req, &res, error) &&
             gitlab_parse_jobs(arena, res.body, &got, &n, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_CHECKS - all.len));
        array_append(&all, got, n);
        if (n < page_size(c)) break;
    }
    if (ok) {
        *count = (u32)all.len;
        *out = host_copy(arena, all.items, all.len, sizeof **out);
    }
    array_free(&all);
    return ok;
}

static bool fetch_job_log(Arena *arena, const HostClient *c, Str job, Str *log, bool *truncated,
                          Str *error) {
    HostRequest req;
    HostResponse res;
    if (!gitlab_req_job_log(arena, c, host_job_number(job), &req))
        return host_bad_request(arena, error);
    if (!host_ask(arena, c, &req, &res, error)) return false;
    *log = res.body;
    if (truncated) *truncated = res.truncated;
    return true;
}

static bool rerun_job(Arena *arena, const HostClient *c, Str job, Str *error) {
    HostRequest req;
    HostResponse res;
    if (!gitlab_req_job_retry(arena, c, host_job_number(job), &req))
        return host_bad_request(arena, error);
    return host_ask(arena, c, &req, &res, error);
}

// Every discussion, every page, up to HOST_MAX_COMMENTS notes; those of another head than
// `head` (when known) are outdated.
static bool fetch_discussions(Arena *arena, const HostClient *c, u32 number, Str head,
                              GitlabDiscussion **out, u32 *count, Str *error) {
    Array(GitlabDiscussion) all = {0};
    u32 notes = 0;
    bool ok = true;
    for (u32 page = 1; ok && notes < HOST_MAX_COMMENTS; page++) {
        HostRequest req;
        HostResponse res;
        GitlabDiscussion *got = NULL;
        u32 n = 0;
        if (!gitlab_req_discussions(arena, c, number, page, &req))
            ok = host_bad_request(arena, error);
        ok = ok && host_ask(arena, c, &req, &res, error) &&
             gitlab_parse_discussions(arena, res.body, head, &got, &n, error);
        if (!ok) break;
        for (u32 i = 0; i < n && notes < HOST_MAX_COMMENTS; i++) {
            got[i].count = MIN(got[i].count, HOST_MAX_COMMENTS - notes);
            notes += got[i].count;
            // One of the service's own notes alone, or without an id, is nothing to show.
            if (got[i].count && got[i].id.len) array_push(&all, got[i]);
        }
        if (n < page_size(c)) break;
    }
    if (ok) {
        *count = (u32)all.len;
        *out = host_copy(arena, all.items, all.len, sizeof **out);
    }
    array_free(&all);
    return ok;
}

static bool fetch_threads(Arena *arena, const HostClient *c, u32 number, HostThread **out,
                          u32 *count, Str *error) {
    HostPull pull;
    GitlabDiscussion *ds;
    u32 n;
    if (!fetch_pull(arena, c, number, &pull, error) ||
        !fetch_discussions(arena, c, number, pull.head_sha, &ds, &n, error))
        return false;
    Array(HostComment) comments = {0};
    Array(HostThreadState) states = {0};
    for (u32 i = 0; i < n; i++) {
        if (!ds[i].notes[0].path.len) continue; // on no line: the conversation's
        array_append(&comments, ds[i].notes, ds[i].count);
        HostThreadState s = {ds[i].id, ds[i].notes[0].id, ds[i].resolved};
        array_push(&states, s);
    }
    HostComment *list = host_copy(arena, comments.items, comments.len, sizeof *list);
    *count = hosting_threads(arena, list, (u32)comments.len, out);
    hosting_threads_apply(*out, *count, states.items, (u32)states.len);
    array_free(&comments);
    array_free(&states);
    return true;
}

static bool resolve_thread(Arena *arena, const HostClient *c, u32 number, Str thread_node_id,
                           bool resolved, Str *error) {
    HostRequest req;
    HostResponse res;
    if (!gitlab_req_resolve(arena, c, number, thread_node_id, resolved, &req))
        return host_bad_request(arena, error);
    return host_ask(arena, c, &req, &res, error);
}

static bool no_viewed(Arena *arena, const HostClient *c, u32 number, HostFileView **out, u32 *count,
                      Str *pull_node_id, Str *error) {
    UNUSED(c), UNUSED(number), UNUSED(out), UNUSED(count), UNUSED(pull_node_id);
    return host_fail(arena, error,
                     "GitLab keeps no viewed marks"); // mutate: ignore (hosting.c asks first)
}

static bool no_set_viewed(Arena *arena, const HostClient *c, Str node, Str path, bool viewed,
                          Str *error) {
    UNUSED(c), UNUSED(node), UNUSED(path), UNUSED(viewed);
    return host_fail(arena, error,
                     "GitLab keeps no viewed marks"); // mutate: ignore (hosting.c asks first)
}

static bool fetch_notes(Arena *arena, const HostClient *c, u32 number, HostNote **out, u32 *count,
                        Str *error) {
    GitlabDiscussion *ds;
    u32 n;
    if (!fetch_discussions(arena, c, number, S(""), &ds, &n, error)) return false;
    Array(HostNote) notes = {0};
    for (u32 i = 0; i < n; i++) {
        if (ds[i].notes[0].path.len) continue; // on lines: a thread's
        for (u32 k = 0; k < ds[i].count; k++) {
            const HostComment *m = &ds[i].notes[k];
            HostNote note = {m->id, m->body, m->author, m->created, m->url};
            array_push(&notes, note);
        }
    }
    *count = (u32)notes.len;
    *out = host_copy(arena, notes.items, notes.len, sizeof **out);
    array_free(&notes);
    return true;
}

static bool post_note(Arena *arena, const HostClient *c, u32 number, Str body, HostNote *out,
                      Str *error) {
    HostRequest req;
    HostResponse res;
    HostComment made;
    if (!gitlab_req_note(arena, c, number, body, &req)) return host_bad_request(arena, error);
    if (!host_ask(arena, c, &req, &res, error) || !gitlab_parse_note(arena, res.body, &made, error))
        return false;
    *out = (HostNote){made.id, made.body, made.author, made.created, made.url};
    return true;
}

static bool reply(Arena *arena, const HostClient *c, u32 number, u64 comment, Str thread_node_id,
                  Str body, HostComment *out, Str *error) {
    UNUSED(comment);
    HostRequest req;
    HostResponse res;
    if (!gitlab_req_reply(arena, c, number, thread_node_id, body, &req))
        return host_bad_request(arena, error);
    return host_ask(arena, c, &req, &res, error) && gitlab_parse_note(arena, res.body, out, error);
}

static bool fetch_diffs(Arena *arena, const HostClient *c, u32 number, GitlabFileDiff **out,
                        u32 *count, Str *error) {
    Array(GitlabFileDiff) all = {0};
    bool ok = true;
    for (u32 page = 1; ok && all.len < HOST_MAX_FILES; page++) {
        HostRequest req;
        HostResponse res;
        GitlabFileDiff *got = NULL;
        u32 n = 0;
        if (!gitlab_req_diffs(arena, c, number, page, &req)) ok = host_bad_request(arena, error);
        ok = ok && host_ask(arena, c, &req, &res, error) &&
             gitlab_parse_diffs(arena, res.body, &got, &n, error);
        if (!ok) break;
        n = MIN(n, (u32)(HOST_MAX_FILES - all.len));
        array_append(&all, got, n);
        if (n < host_page_size(c, DIFF_PAGE)) break;
    }
    if (ok) {
        *count = (u32)all.len;
        *out = host_copy(arena, all.items, all.len, sizeof **out);
    }
    array_free(&all);
    return ok;
}

// The lines of the diff a draft is on; false with *error when the merge request has them not.
static bool draft_lines(Arena *arena, const GitlabFileDiff *files, u32 file_count,
                        const HostDraftComment *d, Str *old_path, GitlabLine *first,
                        GitlabLine *last, bool *range, Str *error) {
    const GitlabFileDiff *f = NULL;
    for (u32 i = 0; i < file_count && !f; i++)
        if (str_eq(files[i].new_path, d->path) || str_eq(files[i].old_path, d->path)) f = &files[i];
    if (!f)
        return host_fail(arena, error, "%.*s is not changed in the merge request",
                         (int)MIN(d->path.len, 200), d->path.ptr);
    *old_path = f->old_path;
    *range = d->start_line != 0;
    if (!gitlab_diff_line(f->diff, d->side, d->line, last) ||
        (*range && !gitlab_diff_line(f->diff, d->side, d->start_line, first)))
        return host_fail(arena, error, "line %u of %.*s is not in the merge request's diff",
                         d->line, (int)MIN(d->path.len, 200), d->path.ptr);
    return true;
}

static void delete_drafts(Arena *arena, const HostClient *c, u32 number, const u64 *ids, u32 n) {
    for (u32 i = 0; i < n; i++) {
        HostRequest req;
        HostResponse res;
        Str ignored;
        // What could not be taken back stays with the person's drafts on the service.
        if (gitlab_req_draft_delete(arena, c, number, ids[i], &req))
            hosting_send(arena, c, &req, &res, &ignored);
    }
}

static bool add_draft(Arena *arena, const HostClient *c, u32 number, const GitlabRefs *refs,
                      const HostDraftComment *d, Str old_path, const GitlabLine *first,
                      const GitlabLine *last, IdList *made, Str *error) {
    HostRequest req;
    HostResponse res;
    u64 id;
    if (!gitlab_req_draft(arena, c, number, refs, d, old_path, first, last, &req))
        return host_bad_request(arena, error);
    if (!host_ask(arena, c, &req, &res, error) || !gitlab_parse_draft(arena, res.body, &id, error))
        return false;
    array_push(made, id);
    return true;
}

static bool submit_review(Arena *arena, const HostClient *c, u32 number, const HostReview *review,
                          u64 *id, Str *error) {
    HostPull pull;
    GitlabRefs refs;
    if (!fetch_pull_refs(arena, c, number, &pull, &refs, error)) return false;
    if (!str_eq(refs.head_sha, review->commit_id))
        return host_fail(arena, error,
                         "the merge request has new commits since its lines were read: refresh, "
                         "then submit");
    GitlabFileDiff *files = NULL;
    u32 file_count = 0;
    if (review->comment_count && !fetch_diffs(arena, c, number, &files, &file_count, error))
        return false;
    IdList made = {0};
    bool ok = true;
    for (u32 i = 0; ok && i < review->comment_count; i++) {
        const HostDraftComment *d = &review->comments[i];
        Str old_path;
        GitlabLine first, last;
        bool range;
        ok = draft_lines(arena, files, file_count, d, &old_path, &first, &last, &range, error) &&
             add_draft(arena, c, number, &refs, d, old_path, range ? &first : NULL, &last, &made,
                       error);
    }
    if (ok && review->body.len) {
        HostDraftComment summary = {.body = review->body};
        ok = add_draft(arena, c, number, &refs, &summary, S(""), NULL, NULL, &made, error);
    }
    HostRequest req;
    HostResponse res;
    if (ok && made.len) {
        ok = gitlab_req_publish(arena, c, number, review->event, &req) &&
             host_ask(arena, c, &req, &res, error);
    }
    if (!ok) delete_drafts(arena, c, number, made.items, (u32)made.len);
    array_free(&made);
    if (ok && review->event == HOST_REVIEW_APPROVE)
        ok = gitlab_req_approve(arena, c, number, review->commit_id, &req) &&
             host_ask(arena, c, &req, &res, error);
    *id = 0;
    return ok;
}

const HostVerbs k_gitlab_verbs = {
    fetch_user,  fetch_pulls,   fetch_pull,     fetch_checks, fetch_job_log,
    rerun_job,   fetch_threads, resolve_thread, no_viewed,    no_set_viewed,
    fetch_notes, post_note,     submit_review,  reply,
};
