#include "test.h"

#include "base/pool.h"

#include <stdatomic.h>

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
