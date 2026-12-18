/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpl.h"
#include "utlist.h"

MPL_SUPPRESS_OSX_HAS_NO_SYMBOLS_WARNING;

#ifdef MPL_ENABLE_HELP_THREADS

#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <linux/futex.h>
#include <sys/syscall.h>
#ifdef MPL_HAVE_WAITPKG
#ifdef MPL_USE_MEMORY_TRACING
/* immintrin.h uses them */
#undef malloc
#undef free
#endif
#include <cpuid.h>
#include <immintrin.h>
#endif

/* Started jobs are on a list under a lock, and stay there until a helper finds nothing left to
 * claim. Helpers only join a job on the list, and each helper takes the job off the list before it
 * drops its num_attached count, so the count reaches 0 exactly once, after all the work is done.
 *
 * A helper that finds no job marks itself idle and then checks the list again under the lock.
 * MPL_ht_start adds the job under the lock and then looks for idle helpers. One of them sees the
 * other, so a job is never left behind. */

/* The state is also the futex word. Only the helper leaves HELPER_RUN. To wake an idle helper, the
 * waker claims it first, so that concurrent wakers pick different helpers. */
enum {
    HELPER_RUN,
    HELPER_LINGER,
    HELPER_SLEEP,
    HELPER_CLAIMED,
};

struct helper {
    MPL_atomic_int_t state;
    /* set by the waker */
    int num_to_wake;            /* helpers that this one has to wake in turn */
    bool is_prepare;            /* woken by MPL_ht_prepare */
    /* set by the helper */
    double sleep_time;
    pthread_t thread;
} MPL_ATTR_ALIGNED(MPL_CACHELINE_SIZE);

static struct {
    int max_helpers;
    struct helper *helpers;
    MPL_atomic_int_t num_helpers;       /* only grows, under the lock */
    bool use_umwait;
    MPL_ht_idle_t idle;
    int linger_us;
    /* protected by lock */
    pthread_mutex_t lock;
    MPL_ht_job_t *jobs;
    bool is_finalizing;
} pool;

/* A helper woken by MPL_ht_prepare stays awake at least this long */
#define PREPARE_LINGER_US 500
/* With fan-out, a thread wakes this many helpers and each of them wakes its share of the rest */
#define FANOUT 2
/* Cores idle for longer are likely in a deep sleep state. Each level of the fan-out would then add
 * the exit latency of that state (100-200 us), so the caller wakes all the helpers itself. */
#define FANOUT_MAX_IDLE_US 1000

/* ---- low-level waiting ---- */

static double get_time_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e6 + ts.tv_nsec * 1e-3;
}

static void futex_wait(MPL_atomic_int_t * word, int val)
{
    syscall(SYS_futex, &word->v, FUTEX_WAIT_PRIVATE, val, NULL, NULL, 0);
}

static void futex_wake(MPL_atomic_int_t * word)
{
    syscall(SYS_futex, &word->v, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
}

static void cpu_pause(void)
{
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ volatile ("yield");
#else
    MPL_atomic_compiler_barrier();
#endif
}

#ifdef MPL_HAVE_WAITPKG
static bool detect_umwait(void)
{
    unsigned int eax, ebx, ecx, edx;
    return __get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx) && (ecx & (1 << 5));
}

/* Returns when the cache line of word is written, or after at most about 100 us */
__attribute__ ((target("waitpkg")))
static void umwait_word(MPL_atomic_int_t * word, int val)
{
    _umonitor((void *) &word->v);
    if (MPL_atomic_relaxed_load_int(word) == val) {
        _umwait(0, __builtin_ia32_rdtsc() + 100000);
    }
}
#else
static bool detect_umwait(void)
{
    return false;
}

static void umwait_word(MPL_atomic_int_t * word, int val)
{
    cpu_pause();
}
#endif

/* Stays awake until *word != val or until timeout_us has passed; a negative timeout_us means no
 * timeout. The caller has to load the word again with the memory order it needs. */
static void linger(MPL_atomic_int_t * word, int val, double timeout_us)
{
    double t_end = get_time_us() + timeout_us;
    while (MPL_atomic_relaxed_load_int(word) == val) {
        if (pool.use_umwait) {
            umwait_word(word, val);
        } else {
            for (int i = 0; i < 32 && MPL_atomic_relaxed_load_int(word) == val; i++) {
                cpu_pause();
            }
        }
        if (timeout_us >= 0 && get_time_us() >= t_end) {
            break;
        }
    }
}

/* ---- waking helpers ---- */

static bool claim_helper(struct helper *h, int idle_state)
{
    return MPL_atomic_relaxed_load_int(&h->state) == idle_state &&
        MPL_atomic_cas_int(&h->state, idle_state, HELPER_CLAIMED) == idle_state;
}

static void post_helper(struct helper *h, int num_to_wake, bool is_prepare)
{
    h->num_to_wake = num_to_wake;
    h->is_prepare = is_prepare;
    MPL_atomic_release_store_int(&h->state, HELPER_RUN);
}

static void wake_helpers(int n, bool is_prepare)
{
    int num_helpers = MPL_atomic_acquire_load_int(&pool.num_helpers);

    /* the helpers that are still awake first, they don't need a system call */
    for (int i = 0; i < num_helpers && n > 0; i++) {
        struct helper *h = &pool.helpers[i];
        if (claim_helper(h, HELPER_LINGER)) {
            post_helper(h, 0, is_prepare);
            n--;
        }
    }

    int num_branches = 0;
    for (int i = 0; i < num_helpers && n > 0; i++) {
        struct helper *h = &pool.helpers[i];
        if (claim_helper(h, HELPER_SLEEP)) {
            if (num_branches == 0) {
                bool use_fanout = (get_time_us() - h->sleep_time < FANOUT_MAX_IDLE_US);
                num_branches = use_fanout ? MPL_MIN(n, FANOUT) : n;
            }
            /* this helper and the ones it has to wake */
            int branch_size = (n + num_branches - 1) / num_branches;
            post_helper(h, branch_size - 1, is_prepare);
            futex_wake(&h->state);
            n -= branch_size;
            num_branches--;
        }
    }
}

/* ---- helper thread ---- */

static void allow_all_cpus(void);
static MPL_ht_job_t *find_job(void);
static void run_job(MPL_ht_job_t * job);
static bool wait_for_job(struct helper *h);

static void *helper_main(void *arg)
{
    struct helper *h = arg;
    allow_all_cpus();

    do {
        MPL_ht_job_t *job;
        while ((job = find_job())) {
            run_job(job);
        }
    } while (wait_for_job(h));

    return NULL;
}

/* A new thread inherits the affinity of its creator, often a single core */
static void allow_all_cpus(void)
{
    /* the kernel ignores the cpus that don't exist or that the process may not use */
    unsigned long mask[8192 / (8 * sizeof(unsigned long))];
    memset(mask, 0xff, sizeof(mask));
    syscall(SYS_sched_setaffinity, 0, sizeof(mask), mask);
}

/* Returns the job with the fewest helpers that can take one more. Call with the lock held. */
static MPL_ht_job_t *peek_job(void)
{
    MPL_ht_job_t *best = NULL, *job;
    int best_attached = INT_MAX;
    DL_FOREACH(pool.jobs, job) {
        int num_attached = MPL_atomic_relaxed_load_int(&job->num_attached);
        if (num_attached < job->max_helpers && num_attached < best_attached) {
            best = job;
            best_attached = num_attached;
        }
    }
    return best;
}

static MPL_ht_job_t *find_job(void)
{
    pthread_mutex_lock(&pool.lock);
    MPL_ht_job_t *job = peek_job();
    if (job) {
        MPL_atomic_fetch_add_int(&job->num_attached, 1);
    }
    pthread_mutex_unlock(&pool.lock);
    return job;
}

static void run_job(MPL_ht_job_t * job)
{
    MPL_ht_chunk_t chunk;
    while (job->ops->checkout(job, &chunk)) {
        job->ops->execute(job, &chunk);
    }

    pthread_mutex_lock(&pool.lock);
    if (job->is_active) {
        DL_DELETE(pool.jobs, job);
        job->is_active = false;
    }
    pthread_mutex_unlock(&pool.lock);

    if (MPL_atomic_fetch_sub_int(&job->num_attached, 1) == 1) {
        job->ops->complete(job);
    }
}

/* Returns false if the helper should exit */
static bool wait_for_job(struct helper *h)
{
    double linger_us = h->is_prepare ? MPL_MAX(pool.linger_us, PREPARE_LINGER_US) : pool.linger_us;
    if (pool.idle == MPL_HT_IDLE_UMWAIT && pool.use_umwait) {
        linger_us = -1;
    }
    h->num_to_wake = 0;
    h->is_prepare = false;
    MPL_atomic_release_store_int(&h->state, HELPER_LINGER);

    pthread_mutex_lock(&pool.lock);
    bool has_job = (peek_job() != NULL);
    bool is_finalizing = pool.is_finalizing;
    pthread_mutex_unlock(&pool.lock);

    if (has_job || is_finalizing) {
        if (MPL_atomic_cas_int(&h->state, HELPER_LINGER, HELPER_RUN) == HELPER_LINGER) {
            return has_job;
        }
    } else {
        linger(&h->state, HELPER_LINGER, linger_us);
        h->sleep_time = get_time_us();
        if (MPL_atomic_cas_int(&h->state, HELPER_LINGER, HELPER_SLEEP) == HELPER_LINGER) {
            while (MPL_atomic_relaxed_load_int(&h->state) == HELPER_SLEEP) {
                futex_wait(&h->state, HELPER_SLEEP);
            }
        }
    }

    /* A waker has claimed this helper and is about to post it */
    while (MPL_atomic_acquire_load_int(&h->state) != HELPER_RUN) {
        cpu_pause();
    }
    if (h->num_to_wake > 0) {
        wake_helpers(h->num_to_wake, h->is_prepare);
    }
    return true;
}

/* ---- pool ---- */

static int create_helpers(int n);

int MPL_ht_init(const MPL_ht_config_t * config)
{
    if (pool.max_helpers > 0 || config->max_helpers <= 0) {
        return MPL_ERR_THREAD;
    }

    pool.helpers = MPL_aligned_alloc(MPL_CACHELINE_SIZE, config->max_helpers *
                                     sizeof(struct helper), MPL_MEM_THREAD);
    if (pool.helpers == NULL) {
        return MPL_ERR_NOMEM;
    }
    MPL_atomic_relaxed_store_int(&pool.num_helpers, 0);
    pool.use_umwait = detect_umwait();
    pool.idle = config->idle;
    pool.linger_us = MPL_MAX(config->linger_us, 0);
    pool.jobs = NULL;
    pool.is_finalizing = false;
    pthread_mutex_init(&pool.lock, NULL);
    pool.max_helpers = config->max_helpers;
    return MPL_SUCCESS;
}

int MPL_ht_finalize(void)
{
    if (pool.max_helpers == 0) {
        return MPL_SUCCESS;
    }

    pthread_mutex_lock(&pool.lock);
    pool.is_finalizing = true;
    pthread_mutex_unlock(&pool.lock);

    int num_helpers = MPL_ht_num_helpers();
    wake_helpers(num_helpers, false);
    for (int i = 0; i < num_helpers; i++) {
        pthread_join(pool.helpers[i].thread, NULL);
    }

    pthread_mutex_destroy(&pool.lock);
    MPL_free(pool.helpers);
    pool.helpers = NULL;
    MPL_atomic_relaxed_store_int(&pool.num_helpers, 0);
    pool.max_helpers = 0;
    return MPL_SUCCESS;
}

int MPL_ht_num_helpers(void)
{
    return MPL_atomic_acquire_load_int(&pool.num_helpers);
}

int MPL_ht_max_helpers(void)
{
    return pool.max_helpers;
}

/* Creates helpers until there are n or the maximum. Returns the number of helpers, which is lower
 * if a thread can't be created. */
static int create_helpers(int n)
{
    n = MPL_MIN(n, pool.max_helpers);
    int num_helpers = MPL_ht_num_helpers();
    if (num_helpers >= n) {
        return num_helpers;
    }

    /* The application's signal handlers must not run on a helper */
    sigset_t all_signals, old_signals;
    sigfillset(&all_signals);
    pthread_sigmask(SIG_SETMASK, &all_signals, &old_signals);

    pthread_mutex_lock(&pool.lock);
    for (num_helpers = MPL_ht_num_helpers(); num_helpers < n; num_helpers++) {
        struct helper *h = &pool.helpers[num_helpers];
        h->num_to_wake = 0;
        h->is_prepare = false;
        MPL_atomic_relaxed_store_int(&h->state, HELPER_RUN);
        if (pthread_create(&h->thread, NULL, helper_main, h)) {
            break;
        }
        MPL_atomic_release_store_int(&pool.num_helpers, num_helpers + 1);
    }
    pthread_mutex_unlock(&pool.lock);

    pthread_sigmask(SIG_SETMASK, &old_signals, NULL);
    return num_helpers;
}

int MPL_ht_start(MPL_ht_job_t * job, const MPL_ht_job_ops_t * ops, int num_helpers)
{
    if (num_helpers <= 0 || create_helpers(num_helpers) == 0) {
        return MPL_ERR_THREAD;
    }

    job->ops = ops;
    MPL_atomic_relaxed_store_int(&job->num_attached, 0);
    job->max_helpers = num_helpers;
    job->is_active = true;

    pthread_mutex_lock(&pool.lock);
    DL_APPEND(pool.jobs, job);
    pthread_mutex_unlock(&pool.lock);
    /* from here on the job may complete at any time */

    wake_helpers(num_helpers, false);
    return MPL_SUCCESS;
}

void MPL_ht_prepare(int num_helpers)
{
    if (create_helpers(num_helpers) > 0) {
        wake_helpers(num_helpers, true);
    }
}

#else /* MPL_ENABLE_HELP_THREADS */

int MPL_ht_init(const MPL_ht_config_t * config)
{
    return MPL_ERR_THREAD;
}

int MPL_ht_finalize(void)
{
    return MPL_SUCCESS;
}

int MPL_ht_num_helpers(void)
{
    return 0;
}

int MPL_ht_max_helpers(void)
{
    return 0;
}

int MPL_ht_start(MPL_ht_job_t * job, const MPL_ht_job_ops_t * ops, int num_helpers)
{
    return MPL_ERR_THREAD;
}

void MPL_ht_prepare(int num_helpers)
{
}

#endif /* MPL_ENABLE_HELP_THREADS */
