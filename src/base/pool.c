#include "base/pool.h"

#include "base/arena.h"
#include "base/array.h"

#include <pthread.h>
#include <unistd.h>

typedef struct Job {
    JobFn fn;
    void *arg;
} Job;

// FIFO of jobs in a growable ring buffer; callers hold the owning mutex.
typedef struct JobQueue {
    Job *items;
    usize cap, head, len;
} JobQueue;

static void queue_push(JobQueue *q, Job job) {
    if (q->len == q->cap) {
        usize new_cap = q->cap ? q->cap * 2 : 64;
        Job *items = malloc(new_cap * sizeof(Job));
        ASSERT(items);
        for (usize i = 0; i < q->len; i++) items[i] = q->items[(q->head + i) % q->cap];
        free(q->items);
        q->items = items;
        q->cap = new_cap;
        q->head = 0;
    }
    q->items[(q->head + q->len) % q->cap] = job;
    q->len++;
}

static Job queue_pop(JobQueue *q) {
    Job job = q->items[q->head];
    q->head = (q->head + 1) % q->cap;
    q->len--;
    return job;
}

struct ThreadPool {
    pthread_t *threads;
    u32 thread_count;

    pthread_mutex_t mutex;
    pthread_cond_t work_cond; // signalled when a job is queued or on shutdown
    pthread_cond_t idle_cond; // signalled when the pool becomes idle
    JobQueue jobs;
    u32 running;
    bool shutdown;

    pthread_mutex_t main_mutex;
    JobQueue completions;
    void (*wake)(void *user);
    void *wake_user;
};

static void *worker_main(void *arg) {
    ThreadPool *pool = arg;
    pthread_mutex_lock(&pool->mutex);
    for (;;) {
        while (pool->jobs.len == 0 && !pool->shutdown)
            pthread_cond_wait(&pool->work_cond, &pool->mutex);
        if (pool->jobs.len == 0) break; // shutdown with nothing left to do
        Job job = queue_pop(&pool->jobs);
        pool->running++;
        pthread_mutex_unlock(&pool->mutex);

        job.fn(job.arg);

        pthread_mutex_lock(&pool->mutex);
        pool->running--;
        if (pool->running == 0 && pool->jobs.len == 0) pthread_cond_broadcast(&pool->idle_cond);
    }
    pthread_mutex_unlock(&pool->mutex);
    scratch_release();
    return NULL;
}

ThreadPool *pool_new(u32 threads) {
    if (threads == 0) {
        long cores = sysconf(_SC_NPROCESSORS_ONLN);
        threads = cores > 1 ? (u32)cores - 1 : 1;
    }
    ThreadPool *pool = calloc(1, sizeof *pool);
    ASSERT(pool);
    pthread_mutex_init(&pool->mutex, NULL);
    pthread_mutex_init(&pool->main_mutex, NULL);
    pthread_cond_init(&pool->work_cond, NULL);
    pthread_cond_init(&pool->idle_cond, NULL);
    pool->threads = calloc(threads, sizeof(pthread_t));
    ASSERT(pool->threads);
    pool->thread_count = threads;
    for (u32 i = 0; i < threads; i++) {
        int rc = pthread_create(&pool->threads[i], NULL, worker_main, pool);
        ASSERT(rc == 0);
    }
    return pool;
}

void pool_free(ThreadPool *pool) {
    if (!pool) return;
    pthread_mutex_lock(&pool->mutex);
    pool->shutdown = true;
    pthread_cond_broadcast(&pool->work_cond);
    pthread_mutex_unlock(&pool->mutex);
    for (u32 i = 0; i < pool->thread_count; i++) pthread_join(pool->threads[i], NULL);
    pthread_mutex_destroy(&pool->mutex);
    pthread_mutex_destroy(&pool->main_mutex);
    pthread_cond_destroy(&pool->work_cond);
    pthread_cond_destroy(&pool->idle_cond);
    free(pool->jobs.items);
    free(pool->completions.items);
    free(pool->threads);
    free(pool);
}

void pool_submit(ThreadPool *pool, JobFn fn, void *arg) {
    pthread_mutex_lock(&pool->mutex);
    ASSERT(!pool->shutdown);
    queue_push(&pool->jobs, (Job){fn, arg});
    pthread_cond_signal(&pool->work_cond);
    pthread_mutex_unlock(&pool->mutex);
}

void pool_wait_idle(ThreadPool *pool) {
    pthread_mutex_lock(&pool->mutex);
    while (pool->jobs.len > 0 || pool->running > 0)
        pthread_cond_wait(&pool->idle_cond, &pool->mutex);
    pthread_mutex_unlock(&pool->mutex);
}

bool pool_idle(ThreadPool *pool) {
    // A job posts its completion before it stops counting as running, so once none runs,
    // what it handed back is already queued.
    pthread_mutex_lock(&pool->mutex);
    bool idle = pool->jobs.len == 0 && pool->running == 0;
    pthread_mutex_unlock(&pool->mutex);
    if (!idle) return false;
    pthread_mutex_lock(&pool->main_mutex);
    idle = pool->completions.len == 0;
    pthread_mutex_unlock(&pool->main_mutex);
    return idle;
}

void pool_post_main(ThreadPool *pool, JobFn fn, void *arg) {
    pthread_mutex_lock(&pool->main_mutex);
    queue_push(&pool->completions, (Job){fn, arg});
    void (*wake)(void *) = pool->wake;
    void *user = pool->wake_user;
    pthread_mutex_unlock(&pool->main_mutex);
    if (wake) wake(user);
}

u32 pool_run_main(ThreadPool *pool) {
    u32 ran = 0;
    for (;;) {
        pthread_mutex_lock(&pool->main_mutex);
        if (pool->completions.len == 0) {
            pthread_mutex_unlock(&pool->main_mutex);
            break;
        }
        Job job = queue_pop(&pool->completions);
        pthread_mutex_unlock(&pool->main_mutex);
        job.fn(job.arg);
        ran++;
    }
    return ran;
}

void pool_set_wake(ThreadPool *pool, void (*wake)(void *user), void *user) {
    pthread_mutex_lock(&pool->main_mutex);
    pool->wake = wake;
    pool->wake_user = user;
    pthread_mutex_unlock(&pool->main_mutex);
}

u32 pool_thread_count(const ThreadPool *pool) {
    return pool->thread_count;
}
