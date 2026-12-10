// base/pool: thread pool with a job queue and a channel back to the main thread.
//
// Workers run jobs submitted with pool_submit. A job hands its result back by
// posting a completion with pool_post_main; the main thread runs completions
// from its event loop with pool_run_main. Jobs must only receive immutable
// snapshots, never live editor state.
#ifndef WYE_POOL_H
#define WYE_POOL_H

#include "base/base.h"

typedef void (*JobFn)(void *arg);
typedef struct ThreadPool ThreadPool;

// threads == 0 picks (cores - 1), at least 1.
ThreadPool *pool_new(u32 threads);
// Waits for queued jobs to finish, joins the workers and frees the pool.
// Completions still pending are dropped without running.
void pool_free(ThreadPool *pool);

void pool_submit(ThreadPool *pool, JobFn fn, void *arg);
// Blocks until no job is queued or running.
void pool_wait_idle(ThreadPool *pool);
// True when no job is queued or running and no completion waits for the main thread.
bool pool_idle(ThreadPool *pool);

// Callable from any thread: schedules fn(arg) on the main thread.
void pool_post_main(ThreadPool *pool, JobFn fn, void *arg);
// Main thread: runs the pending completions, returns how many ran.
u32 pool_run_main(ThreadPool *pool);
// Called (from the posting thread) whenever a completion is queued, so the
// platform layer can wake a sleeping event loop.
void pool_set_wake(ThreadPool *pool, void (*wake)(void *user), void *user);

u32 pool_thread_count(const ThreadPool *pool);

#endif
