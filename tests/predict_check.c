// make predict: edit predictions against a real llama-server and a real model. Not part of
// the tests: it downloads the model when it is not there (gigabytes) and its results depend
// on the model. Each case in tests/data/predict/cases is a file before an edit, the file
// after it, and the file a good prediction leads to (or nothing, when there is nothing to
// do). Prints what matched, what was changed that should not have been, and the times.
//
//   predict_check MODEL DATA_DIR CASES_DIR [LLAMA_SERVER]
#include "base/arena.h"
#include "base/array.h"
#include "platform/os.h"
#include "predict/predict.h"
#include "predict/server.h"
#include "text/buffer.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Case {
    char name[128];
    Str path, before, typed, expect;
    bool nothing; // no "expect": the text should be left alone
} Case;

static u64 now_ms(void) {
    return os_now_ns() / 1000000;
}

// The text between the line "<<<name" and the next line that starts with "<<<".
static bool section(Str file, const char *name, Str *out) {
    char mark[32];
    int n = snprintf(mark, sizeof mark, "<<<%s\n", name);
    usize at = str_find(file, (Str){mark, (usize)n});
    if (at == STR_NPOS || (at > 0 && file.ptr[at - 1] != '\n')) return false;
    Str rest = str_sub(file, at + (usize)n, file.len);
    usize end = str_find(rest, S("\n<<<"));
    *out = end == STR_NPOS ? rest : str_sub(rest, 0, end + 1);
    return true;
}

static int by_name(const void *a, const void *b) {
    return strcmp(((const Case *)a)->name, ((const Case *)b)->name);
}

static int cmp_u32(const void *a, const void *b) {
    u32 x = *(const u32 *)a, y = *(const u32 *)b;
    return x < y ? -1 : x > y;
}

// Makes the edit that turns `before` into `typed` as the person would, waits for the
// answer, takes every change of it. The time is from the edit to the answer.
static Str run_case(Arena *arena, const PredictConfig *config, const Case *c, u32 *ms,
                    PredictStats *stats) {
    Predictor *p = predictor_new(NULL, NULL);
    predictor_configure(p, config);
    Buffer *buf = buf_new(1, c->before);
    usize pre = 0, suf = 0;
    while (pre < c->before.len && pre < c->typed.len && c->before.ptr[pre] == c->typed.ptr[pre])
        pre++;
    while (suf < c->before.len - pre && suf < c->typed.len - pre &&
           c->before.ptr[c->before.len - 1 - suf] == c->typed.ptr[c->typed.len - 1 - suf])
        suf++;
    Rope old = rope_clone(buf_text(buf));
    Str put = str_sub(c->typed, pre, c->typed.len - suf);
    buf_edit(buf, (u32)pre, (u32)(c->before.len - suf), put);
    PredictDoc doc = {.id = buf, .path = c->path, .buf = buf, .cursor = (u32)(pre + put.len)};
    const Rope *now = buf_text(buf);
    u64 start = now_ms();
    predictor_edited(p, &doc, &old, rope_offset_to_point(now, (u32)pre).row,
                     rope_offset_to_point(now, doc.cursor).row, start);
    rope_free(&old);
    bool asked = false;
    while (now_ms() < start + 60000) {
        predictor_poll(p, &doc, now_ms());
        predictor_stats(p, stats);
        if (stats->requests) asked = true;
        if (asked && !predictor_busy(p)) break;
        os_sleep_ms(1);
    }
    *ms = (u32)(now_ms() - start);
    PredictShown shown;
    for (int i = 0; i < 32 && predictor_shown(p, &doc, &shown); i++) {
        Str text = str_dup(arena, shown.text);
        u32 s = shown.start, e = shown.end;
        predictor_accept(p, &doc);
        Rope was = rope_clone(buf_text(buf));
        buf_edit(buf, s, e, text);
        doc.cursor = s + (u32)text.len;
        predictor_edited(p, &doc, &was, rope_offset_to_point(buf_text(buf), s).row,
                         rope_offset_to_point(buf_text(buf), doc.cursor).row, now_ms());
        rope_free(&was);
    }
    predictor_stats(p, stats);
    Str result = rope_to_str(buf_text(buf), arena);
    predictor_free(p);
    buf_free(buf);
    return result;
}

int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: predict_check MODEL DATA_DIR CASES_DIR [LLAMA_SERVER]\n");
        return 2;
    }
    Arena *arena = arena_new(MB(1));
    Array(Case) cases = {0};
    DIR *d = opendir(argv[3]);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        usize len = strlen(e->d_name);
        if (len < 6 || strcmp(e->d_name + len - 5, ".case") != 0) continue;
        Case c = {0};
        Str file, path;
        snprintf(c.name, sizeof c.name, "%s", e->d_name);
        if (!os_read_file(arena, str_cstr(arena, str_fmt(arena, "%s/%s", argv[3], e->d_name)),
                          &file) ||
            !section(file, "path", &path) || !section(file, "before", &c.before) ||
            !section(file, "typed", &c.typed)) {
            fprintf(stderr, "%s: not a case\n", e->d_name);
            return 2;
        }
        c.path = str_trim(path);
        c.nothing = !section(file, "expect", &c.expect);
        array_push(&cases, c);
    }
    if (d) closedir(d);
    if (!cases.len) {
        fprintf(stderr, "no cases in %s\n", argv[3]);
        return 2;
    }
    qsort(cases.items, cases.len, sizeof(Case), by_name);

    PredictSettings settings;
    predict_settings_parse(NULL, &settings);
    settings.enabled = true;
    snprintf(settings.model, sizeof settings.model, "%s", argv[1]);
    if (argc > 4) snprintf(settings.server_path, sizeof settings.server_path, "%s", argv[4]);
    if (!predict_model_find(str_from_cstr(argv[1]))) {
        fprintf(stderr, "%s is not a model Wye knows\n", argv[1]);
        return 2;
    }
    PredictServerOptions options = {.data_dir = argv[2], .settings = &settings};
    PredictServer *server = predict_server_start(&options);
    PredictSetup setup;
    PredictConfig config;
    char said[256] = "", line[256];
    for (;;) {
        predict_server_poll(server, &setup, &config);
        predict_status(NULL, &setup, now_ms(), false, line, sizeof line);
        if (strcmp(line, said) != 0) fprintf(stderr, "%s\n", line);
        snprintf(said, sizeof said, "%s", line);
        if (setup.state == PREDICT_SETUP_READY || setup.state == PREDICT_SETUP_FAILED) break;
        os_sleep_ms(200);
    }
    if (setup.state != PREDICT_SETUP_READY) {
        predict_server_stop(server);
        return 1;
    }

    u32 *times = arena_alloc_n(arena, u32, cases.len);
    u32 matched = 0, wanted = 0, quiet = 0, unwanted = 0, ms;
    PredictStats st;
    // The first answer pays for loading the model: asked once and not counted.
    run_case(arena, &config, &cases.items[0], &ms, &st);
    printf("model %s (first answer after %u ms)\n", argv[1], ms);
    for (usize i = 0; i < cases.len; i++) {
        const Case *c = &cases.items[i];
        Str got = run_case(arena, &config, c, &times[i], &st);
        bool changed = !str_eq(got, c->typed);
        const char *verdict;
        if (c->nothing) {
            quiet++;
            unwanted += changed;
            verdict = changed ? "CHANGED" : "left alone";
        } else {
            wanted++;
            bool match = str_eq(got, c->expect);
            matched += match;
            verdict = match ? "match" : changed ? "other" : "nothing";
        }
        printf("%-32s %-10s %5u ms  in %llu out %llu\n", c->name, verdict, times[i],
               (unsigned long long)st.tokens_in, (unsigned long long)st.tokens_out);
    }
    qsort(times, cases.len, sizeof(u32), cmp_u32);
    printf("exact matches %u of %u; unwanted changes %u of %u; median %u ms, 90%% within %u ms\n",
           matched, wanted, unwanted, quiet, times[cases.len / 2],
           times[MIN(cases.len - 1, cases.len * 9 / 10)]);
    predict_server_stop(server);
    array_free(&cases);
    arena_free(arena);
    return 0;
}
