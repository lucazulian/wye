#include "test.h"

#include "base/pool.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

typedef struct SumJob {
    ThreadPool *pool;
    atomic_ulong *total;
    u32 value;
    u32 *main_seen; // only touched on the main thread
} SumJob;

static void on_main(void *arg) {
    SumJob *job = arg;
    *job->main_seen += job->value;
}

static void work(void *arg) {
    SumJob *job = arg;
    atomic_fetch_add(job->total, job->value);
    pool_post_main(job->pool, on_main, job);
}

static void count_wake(void *user) {
    atomic_fetch_add((atomic_uint *)user, 1);
}

TEST(pool_runs_jobs_and_posts_back) {
    enum { N = 2000 };
    ThreadPool *pool = pool_new(4);
    CHECK_EQ(pool_thread_count(pool), 4);
    atomic_uint wakes = 0;
    pool_set_wake(pool, count_wake, &wakes);
    atomic_ulong total = 0;
    u32 main_seen = 0;
    static SumJob jobs[N];
    unsigned long expected = 0;
    for (u32 i = 0; i < N; i++) {
        jobs[i] = (SumJob){pool, &total, i, &main_seen};
        expected += i;
        pool_submit(pool, work, &jobs[i]);
        if (i % 100 == 0) pool_run_main(pool); // drain while workers are busy
    }
    pool_wait_idle(pool);
    CHECK(!pool_idle(pool)); // the completions have not run yet
    pool_run_main(pool);
    CHECK(pool_idle(pool));
    CHECK_EQ(atomic_load(&total), expected);
    CHECK_EQ(main_seen, expected);
    CHECK_EQ(atomic_load(&wakes), N);
    CHECK_EQ(pool_run_main(pool), 0);
    pool_free(pool);
}

static void nop(void *arg) {
    atomic_fetch_add((atomic_uint *)arg, 1);
}

TEST(pool_free_finishes_queued_jobs) {
    atomic_uint ran = 0;
    ThreadPool *pool = pool_new(1);
    for (int i = 0; i < 500; i++) pool_submit(pool, nop, &ran);
    pool_free(pool);
    CHECK_EQ(atomic_load(&ran), 500);
}

// A job that keeps the processor busy for about 20 ms of its own time.
static void spin(void *arg) {
    UNUSED(arg);
    struct timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    u64 start = (u64)ts.tv_sec * 1000000000ull + (u64)ts.tv_nsec, now = start;
    volatile u64 x = 0;
    while (now - start < 20000000ull) {
        x += now;
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
        now = (u64)ts.tv_sec * 1000000000ull + (u64)ts.tv_nsec;
    }
}

static u64 cpu_of(ThreadPool *pool, const char *name) {
    PoolCpu parts[POOL_CPU_NAMES];
    u32 n = pool_cpu(pool, parts, ARRAY_LEN(parts));
    for (u32 i = 0; i < n; i++)
        if (!strcmp(parts[i].name, name)) return parts[i].cpu_ns;
    return 0;
}

// The processor time of jobs is added up under the name they were given; unnamed ones are
// "Other".
TEST(pool_cpu_by_name) {
    ThreadPool *pool = pool_new(2);
    CHECK_EQ(cpu_of(pool, "Syntax"), 0);
    // The workers are asleep by now: a job must wake one.
    struct timespec nap = {0, 50000000};
    nanosleep(&nap, NULL);
    for (int i = 0; i < 3; i++) pool_submit_named(pool, "Syntax", spin, NULL);
    pool_submit(pool, spin, NULL);
    pool_wait_idle(pool);
    CHECK(cpu_of(pool, "Syntax") >= 60000000ull);
    CHECK(cpu_of(pool, "Other") >= 20000000ull);
    CHECK(cpu_of(pool, "Other") < 60000000ull);
    pool_free(pool);
}

static void nothing(void *arg) {
    UNUSED(arg);
}

// More names than places: those that find none are counted under "Other", none lost.
TEST(pool_cpu_names_past_the_last_place) {
    static char names[POOL_CPU_NAMES + 8][16];
    ThreadPool *pool = pool_new(1);
    for (int i = 0; i < POOL_CPU_NAMES + 8; i++) {
        snprintf(names[i], sizeof names[i], "job %d", i);
        pool_submit_named(pool, names[i], i == POOL_CPU_NAMES + 7 ? spin : nothing, NULL);
    }
    pool_wait_idle(pool);
    PoolCpu parts[POOL_CPU_NAMES + 8];
    u32 n = pool_cpu(pool, parts, ARRAY_LEN(parts));
    CHECK_EQ(n, POOL_CPU_NAMES);
    CHECK_STR(str_from_cstr(parts[n - 1].name), S("Other"));
    CHECK(cpu_of(pool, "Other") >= 20000000ull); // the last job's, which spun
    CHECK_EQ(cpu_of(pool, "job 40"), 0);
    pool_free(pool);
}
