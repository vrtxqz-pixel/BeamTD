// Tiny pthread worker pool: run(n, fn, ctx) calls fn(ctx, i, worker) for
// i in [0, n) across the workers and the calling thread, and returns when all
// are done. worker is 0 for the caller, 1..kWorkers for pool threads. Built
// without the C++ standard library (the shim links with -nostdlib++).
#pragma once
#include <pthread.h>

namespace par {

const int kWorkers = 4;  // plus the caller: five threads, the big cores of a typical phone

typedef void (*Task)(void* ctx, int index, int worker);

struct Pool;
struct Start { Pool* pool; int worker; };

struct Pool {
    pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t wake = PTHREAD_COND_INITIALIZER, done = PTHREAD_COND_INITIALIZER;
    pthread_t threads[kWorkers];
    Start starts[kWorkers];
    int started = 0;          // threads created
    unsigned generation = 0;  // bumped per job
    Task task = nullptr;
    void* ctx = nullptr;
    int count = 0;
    int next = 0;    // next index to hand out (atomic)
    int busy = 0;    // workers still inside the current job
};



inline void drain(Pool& p, int worker) {
    for (;;) {
        int i = __atomic_fetch_add(&p.next, 1, __ATOMIC_ACQ_REL);
        if (i >= p.count) return;
        p.task(p.ctx, i, worker);
    }
}

inline void* threadMain(void* arg) {
    Start s = *(const Start*)arg;
    Pool& p = *s.pool;
    unsigned seen = 0;
    pthread_mutex_lock(&p.mu);
    for (;;) {
        while (p.generation == seen) pthread_cond_wait(&p.wake, &p.mu);
        seen = p.generation;
        pthread_mutex_unlock(&p.mu);
        drain(p, s.worker);
        pthread_mutex_lock(&p.mu);
        if (--p.busy == 0) pthread_cond_signal(&p.done);
    }
    return nullptr;
}

// Returns how many pool threads are running (0 if none could be started, in
// which case run() still works, on the caller alone).
inline int ensure(Pool& p) {
    while (p.started < kWorkers) {
        Start* s = &p.starts[p.started];
        *s = Start{&p, p.started + 1};
        if (pthread_create(&p.threads[p.started], nullptr, threadMain, s) != 0) break;
        pthread_detach(p.threads[p.started]);
        ++p.started;
    }
    return p.started;
}

inline void run(Pool& p, int n, Task task, void* ctx) {
    if (n <= 0) return;
    int workers = ensure(p);
    if (workers == 0 || n == 1) {
        for (int i = 0; i < n; ++i) task(ctx, i, 0);
        return;
    }
    pthread_mutex_lock(&p.mu);
    p.task = task; p.ctx = ctx; p.count = n;
    __atomic_store_n(&p.next, 0, __ATOMIC_RELEASE);
    p.busy = workers;
    ++p.generation;
    pthread_cond_broadcast(&p.wake);
    pthread_mutex_unlock(&p.mu);
    drain(p, 0);
    pthread_mutex_lock(&p.mu);
    while (p.busy > 0) pthread_cond_wait(&p.done, &p.mu);
    pthread_mutex_unlock(&p.mu);
}

}  // namespace par
