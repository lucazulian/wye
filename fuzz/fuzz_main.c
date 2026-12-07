// Stand-alone driver for the fuzz targets, for toolchains without libFuzzer
// (Apple clang) and for timed runs under any sanitizer.
//
//   fuzz_x [--seconds N] [--iters N] [--seed S] [--max-len L] [--replicas R] [files...]
//
// Iteration i uses seed S+i, so a failure is reproduced with
//   fuzz_x --seed <printed seed> --iters 1
#include "base/base.h"
#include "base/rng.h"
#include "platform/os.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int LLVMFuzzerTestOneInput(const u8 *data, usize size);

static volatile u64 g_current_seed;
static const char *g_program;

static void on_abort(int sig) {
    char msg[160];
    int n = snprintf(msg, sizeof msg, "\nfuzz failure. Reproduce with: %s --seed %llu --iters 1\n",
                     g_program, (unsigned long long)g_current_seed);
    if (n > 0) (void)!write(2, msg, (usize)n);
    signal(sig, SIG_DFL);
    raise(sig);
}

// Mixes fully random bytes with small values, which reach deeper states in
// targets that interpret bytes as commands.
static usize make_input(Rng *rng, u8 *buf, usize max_len) {
    usize len = rng_below(rng, (u32)max_len + 1);
    u32 style = rng_below(rng, 3);
    for (usize i = 0; i < len; i++) {
        u64 x = rng_next(rng);
        buf[i] = style == 0 ? (u8)x : style == 1 ? (u8)(x % 24) : (u8)((x >> 8) % 3 ? x : x % 20);
    }
    return len;
}

int main(int argc, char **argv) {
    g_program = argv[0];
    f64 seconds = 0;
    u64 iters = 0, seed = 0;
    bool have_seed = false;
    usize max_len = 4096;
    int first_file = argc;
    for (int i = 1; i < argc; i++) {
        bool has_value = i + 1 < argc;
        if (!strcmp(argv[i], "--seconds") && has_value)
            seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--iters") && has_value)
            iters = strtoull(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--seed") && has_value)
            seed = strtoull(argv[++i], NULL, 10), have_seed = true;
        else if (!strcmp(argv[i], "--max-len") && has_value)
            max_len = (usize)strtoull(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--replicas") && has_value)
            setenv("WYE_FUZZ_REPLICAS", argv[++i], 1);
        else {
            first_file = i;
            break;
        }
    }
    signal(SIGABRT, on_abort);
    signal(SIGSEGV, on_abort);

    // Corpus files given on the command line run first.
    for (int i = first_file; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        if (!f) {
            fprintf(stderr, "cannot open %s\n", argv[i]);
            return 2;
        }
        u8 *buf = malloc(MB(1));
        usize n = fread(buf, 1, MB(1), f);
        fclose(f);
        LLVMFuzzerTestOneInput(buf, n);
        free(buf);
    }
    if (first_file < argc && seconds == 0 && iters == 0) return 0;

    if (seconds == 0 && iters == 0) seconds = 5;
    if (!have_seed) seed = os_now_ns();
    u8 *buf = malloc(max_len + 1);
    u64 start = os_now_ns(), done = 0, last_report = start;
    for (;; done++) {
        if (iters && done >= iters) break;
        u64 now = os_now_ns();
        if (seconds > 0 && (f64)(now - start) / 1e9 >= seconds) break;
        if (now - last_report > 60ull * 1000000000ull) {
            fprintf(stderr, "  ... %llu inputs, %.0f s\n", (unsigned long long)done,
                    (f64)(now - start) / 1e9);
            last_report = now;
        }
        g_current_seed = seed + done;
        Rng rng = rng_seed(g_current_seed);
        usize len = make_input(&rng, buf, max_len);
        LLVMFuzzerTestOneInput(buf, len);
    }
    free(buf);
    printf("%s: %llu inputs in %.1f s (seed %llu), no failures\n", argv[0],
           (unsigned long long)done, (f64)(os_now_ns() - start) / 1e9, (unsigned long long)seed);
    return 0;
}
