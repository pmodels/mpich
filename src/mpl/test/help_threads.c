/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef MPL_ENABLE_HELP_THREADS

int main(void)
{
    /* automake's exit code for a skipped test */
    return 77;
}

#else

#include <pthread.h>
#include <sys/resource.h>
#include <unistd.h>

/* not assert, which NDEBUG removes */
#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            exit(1); \
        } \
    } while (0)

static void wait_done(MPL_atomic_int_t * done)
{
    while (!MPL_atomic_acquire_load_int(done)) {
        usleep(1);
    }
}

/* ---- job without work: complete is still called once ---- */

struct noop_job {
    MPL_ht_job_t job;
    int num_complete;
    MPL_atomic_int_t done;
};

static bool noop_checkout(MPL_ht_job_t * job, MPL_ht_chunk_t * chunk)
{
    return false;
}

static void noop_execute(MPL_ht_job_t * job, MPL_ht_chunk_t * chunk)
{
    CHECK(0);
}

static void noop_complete(MPL_ht_job_t * job)
{
    struct noop_job *p = (struct noop_job *) job;
    p->num_complete++;
    MPL_atomic_release_store_int(&p->done, 1);
}

static const MPL_ht_job_ops_t noop_ops = { noop_checkout, noop_execute, noop_complete };

static void test_noop(void)
{
    struct noop_job p;
    for (int i = 0; i < 2000; i++) {
        p.num_complete = 0;
        MPL_atomic_relaxed_store_int(&p.done, 0);
        CHECK(MPL_ht_start(&p.job, &noop_ops, 1 + i % MPL_ht_num_helpers()) == MPL_SUCCESS);
        wait_done(&p.done);
        CHECK(p.num_complete == 1);
    }
}

/* ---- data-parallel job: at complete, every chunk has been executed exactly once ---- */

struct data_job {
    MPL_ht_job_t job;
    int num_chunks;
    int max_helpers;
    MPL_atomic_int_t cursor;
    MPL_atomic_int_t num_running;
    char *marks;                /* plain memory, so that the thread sanitizer checks the ordering */
    MPL_atomic_int_t done;
};

static bool data_checkout(MPL_ht_job_t * job, MPL_ht_chunk_t * chunk)
{
    struct data_job *p = (struct data_job *) job;
    int i = MPL_atomic_fetch_add_int(&p->cursor, 1);
    chunk->offset = i;
    return i < p->num_chunks;
}

static void data_execute(MPL_ht_job_t * job, MPL_ht_chunk_t * chunk)
{
    struct data_job *p = (struct data_job *) job;
    CHECK(MPL_atomic_fetch_add_int(&p->num_running, 1) < p->max_helpers);
    /* uneven chunks, so that the helpers leave at different times */
    for (volatile int i = 0; i < (int) (chunk->offset % 7) * 50; i++) {
    }
    p->marks[chunk->offset]++;
    MPL_atomic_fetch_sub_int(&p->num_running, 1);
}

static void data_complete(MPL_ht_job_t * job)
{
    struct data_job *p = (struct data_job *) job;
    CHECK(MPL_atomic_acquire_load_int(&p->num_running) == 0);
    for (int i = 0; i < p->num_chunks; i++) {
        CHECK(p->marks[i] == 1);
        p->marks[i] = 2;
    }
    MPL_atomic_release_store_int(&p->done, 1);
}

static const MPL_ht_job_ops_t data_ops = { data_checkout, data_execute, data_complete };

static void run_data_jobs(int num_iters, int seed)
{
    for (int i = 0; i < num_iters; i++) {
        /* a new allocation each time: the memory checkers catch a helper that comes late */
        struct data_job *p = MPL_malloc(sizeof(*p), MPL_MEM_OTHER);
        p->num_chunks = (i * 13 + seed) % 64;
        p->max_helpers = 1 + (i + seed) % MPL_ht_num_helpers();
        p->marks = MPL_calloc(p->num_chunks + 1, 1, MPL_MEM_OTHER);
        MPL_atomic_relaxed_store_int(&p->cursor, 0);
        MPL_atomic_relaxed_store_int(&p->num_running, 0);
        MPL_atomic_relaxed_store_int(&p->done, 0);
        CHECK(MPL_ht_start(&p->job, &data_ops, p->max_helpers) == MPL_SUCCESS);
        if (i % 50 == 0) {
            usleep(1500);       /* let the helpers go to sleep */
        }
        wait_done(&p->done);
        for (int j = 0; j < p->num_chunks; j++) {
            CHECK(p->marks[j] == 2);
        }
        MPL_free(p->marks);
        MPL_free(p);
    }
}

/* ---- concurrent jobs from several threads ---- */

static void *concurrent_main(void *arg)
{
    run_data_jobs(1000, (int) (intptr_t) arg);
    return NULL;
}

static void test_concurrent(void)
{
    pthread_t threads[4];
    for (int i = 0; i < 4; i++) {
        CHECK(pthread_create(&threads[i], NULL, concurrent_main, (void *) (intptr_t) i) == 0);
    }
    for (int i = 0; i < 4; i++) {
        pthread_join(threads[i], NULL);
    }
}

/* ---- an idle pool uses no CPU time ---- */

static double get_cpu_ms(void)
{
    struct rusage ru;
    getrusage(RUSAGE_SELF, &ru);
    return (ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) * 1e3 +
        (ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) * 1e-3;
}

static void test_idle(void)
{
    MPL_ht_prepare(MPL_ht_num_helpers());
    usleep(50000);      /* past the linger time */
    double t = get_cpu_ms();
    usleep(500000);
    t = get_cpu_ms() - t;
    printf("CPU time in 500 ms idle: %.3f ms\n", t);
    CHECK(t < 5);
}

/* ---- finalize finishes the jobs that were started ---- */

static void test_finalize(void)
{
    struct data_job jobs[8];
    char marks[8][100] = { {0} };
    for (int i = 0; i < 8; i++) {
        jobs[i].num_chunks = 100;
        jobs[i].max_helpers = 2;
        jobs[i].marks = marks[i];
        MPL_atomic_relaxed_store_int(&jobs[i].cursor, 0);
        MPL_atomic_relaxed_store_int(&jobs[i].num_running, 0);
        MPL_atomic_relaxed_store_int(&jobs[i].done, 0);
        CHECK(MPL_ht_start(&jobs[i].job, &data_ops, 2) == MPL_SUCCESS);
    }
    CHECK(MPL_ht_finalize() == MPL_SUCCESS);
    for (int i = 0; i < 8; i++) {
        CHECK(MPL_atomic_acquire_load_int(&jobs[i].done));
    }
}

int main(void)
{
    /* no pool yet */
    struct noop_job p;
    CHECK(MPL_ht_num_helpers() == 0);
    CHECK(MPL_ht_start(&p.job, &noop_ops, 1) != MPL_SUCCESS);

    int pool_sizes[] = { 1, 2, 7 };
    int linger_us[] = { 0, 200 };
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 2; j++) {
            MPL_ht_config_t config = {.num_helpers = pool_sizes[i],.cpus = NULL,
                .idle = MPL_HT_IDLE_SLEEP,.linger_us = linger_us[j]
            };
            printf("helpers %d, linger %d us\n", pool_sizes[i], linger_us[j]);
            CHECK(MPL_ht_init(&config) == MPL_SUCCESS);
            CHECK(MPL_ht_num_helpers() == pool_sizes[i]);
            test_noop();
            run_data_jobs(2000, 0);
            test_concurrent();
            test_idle();
            test_finalize();
        }
    }
    return 0;
}

#endif /* MPL_ENABLE_HELP_THREADS */
