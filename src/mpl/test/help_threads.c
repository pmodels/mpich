/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#define _GNU_SOURCE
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
#include <sched.h>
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
        CHECK(MPL_ht_start(&p.job, &noop_ops, 1 + i % MPL_ht_max_helpers()) == MPL_SUCCESS);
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
        p->max_helpers = 1 + (i + seed) % MPL_ht_max_helpers();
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

/* ---- helpers are created when a job needs them, and not limited to the caller's cpus ---- */

struct create_job {
    MPL_ht_job_t job;
    int num_chunks;
    MPL_atomic_int_t cursor;
    MPL_atomic_int_t num_started;
    cpu_set_t cpus[7];
    MPL_atomic_int_t done;
};

static bool create_checkout(MPL_ht_job_t * job, MPL_ht_chunk_t * chunk)
{
    struct create_job *p = (struct create_job *) job;
    chunk->offset = MPL_atomic_fetch_add_int(&p->cursor, 1);
    return chunk->offset < p->num_chunks;
}

static void create_execute(MPL_ht_job_t * job, MPL_ht_chunk_t * chunk)
{
    struct create_job *p = (struct create_job *) job;
    CHECK(sched_getaffinity(0, sizeof(cpu_set_t), &p->cpus[chunk->offset]) == 0);
    /* hangs if there are fewer helpers than chunks */
    MPL_atomic_fetch_add_int(&p->num_started, 1);
    while (MPL_atomic_acquire_load_int(&p->num_started) < p->num_chunks) {
        usleep(1);
    }
}

static void create_complete(MPL_ht_job_t * job)
{
    struct create_job *p = (struct create_job *) job;
    MPL_atomic_release_store_int(&p->done, 1);
}

static const MPL_ht_job_ops_t create_ops = { create_checkout, create_execute, create_complete };

static void test_create(void)
{
    cpu_set_t old_cpus, one_cpu;
    CHECK(sched_getaffinity(0, sizeof(old_cpus), &old_cpus) == 0);
    int cpu = 0;
    while (!CPU_ISSET(cpu, &old_cpus)) {
        cpu++;
    }
    CPU_ZERO(&one_cpu);
    CPU_SET(cpu, &one_cpu);
    CHECK(sched_setaffinity(0, sizeof(one_cpu), &one_cpu) == 0);

    for (int n = 1; n <= MPL_ht_max_helpers(); n++) {
        struct create_job p;
        p.num_chunks = n;
        MPL_atomic_relaxed_store_int(&p.cursor, 0);
        MPL_atomic_relaxed_store_int(&p.num_started, 0);
        MPL_atomic_relaxed_store_int(&p.done, 0);
        CHECK(MPL_ht_start(&p.job, &create_ops, n) == MPL_SUCCESS);
        CHECK(MPL_ht_num_helpers() == n);
        wait_done(&p.done);
        for (int i = 0; i < n; i++) {
            cpu_set_t common;
            CPU_AND(&common, &p.cpus[i], &old_cpus);
            CHECK(CPU_EQUAL(&common, &old_cpus));
        }
    }

    CHECK(sched_setaffinity(0, sizeof(old_cpus), &old_cpus) == 0);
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
    MPL_ht_prepare(MPL_ht_max_helpers());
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
    CHECK(MPL_ht_max_helpers() == 0);
    CHECK(MPL_ht_start(&p.job, &noop_ops, 1) != MPL_SUCCESS);

    int pool_sizes[] = { 1, 2, 7 };
    int linger_us[] = { 0, 200 };
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 2; j++) {
            MPL_ht_config_t config = {.max_helpers = pool_sizes[i],
                .idle = MPL_HT_IDLE_SLEEP,.linger_us = linger_us[j]
            };
            printf("helpers %d, linger %d us\n", pool_sizes[i], linger_us[j]);
            CHECK(MPL_ht_init(&config) == MPL_SUCCESS);
            CHECK(MPL_ht_max_helpers() == pool_sizes[i]);
            CHECK(MPL_ht_num_helpers() == 0);
            /* once let the concurrent jobs create the helpers */
            if (j == 0) {
                test_create();
            }
            test_concurrent();
            test_noop();
            run_data_jobs(2000, 0);
            test_idle();
            test_finalize();
        }
    }
    return 0;
}

#endif /* MPL_ENABLE_HELP_THREADS */
