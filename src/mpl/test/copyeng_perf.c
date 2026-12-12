/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* Activation latency of the helper threads, and bandwidth of copies with the copy engine. The
 * calling thread runs on the first of the --cpus, and the helpers on the next ones.
 *
 * Source and destination move through buffers of --pool_mb, so that the copies don't stay in the
 * cache. Before each job the caller sleeps for --gap_us, which lets the helpers go to sleep. All
 * numbers are medians. "memcpy" is the blocking memcpy of the caller, for comparison.
 *
 * Not run by make check. Build it with: make copyeng_perf */

#define _GNU_SOURCE
#include "mpl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef MPL_ENABLE_COPYENG_THREADS

int main(void)
{
    printf("The copy engine is not enabled\n");
    return 77;
}

#else

#include <pthread.h>
#include <sched.h>
#include <time.h>

#define MAX_LIST 64
#define MAX_HELPERS 256

static int num_helpers = 3;
static int num_iters = 20;
static size_t pool_size = (size_t) 512 << 20;

static double get_time_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e6 + ts.tv_nsec * 1e-3;
}

static void sleep_us(double us)
{
    if (us > 0) {
        struct timespec ts = {.tv_sec = (time_t) (us / 1e6) };
        ts.tv_nsec = (long) ((us - ts.tv_sec * 1e6) * 1e3);
        nanosleep(&ts, NULL);
    }
}

static int compare_double(const void *a, const void *b)
{
    double x = *(const double *) a, y = *(const double *) b;
    return (x > y) - (x < y);
}

static double get_median(double *vals, int n)
{
    qsort(vals, n, sizeof(double), compare_double);
    return vals[n / 2];
}

/* ---- activation: each helper records when it starts ---- */

struct latency_job {
    MPL_ht_job_t job;
    int num_chunks;
    MPL_atomic_int_t cursor;
    MPL_atomic_int_t num_started;
    double start_times[MAX_HELPERS];
    MPL_atomic_int_t done;
};

static bool latency_checkout(MPL_ht_job_t * job, MPL_ht_chunk_t * chunk)
{
    struct latency_job *p = MPL_container_of(job, struct latency_job, job);
    chunk->offset = MPL_atomic_fetch_add_int(&p->cursor, 1);
    return chunk->offset < p->num_chunks;
}

static void latency_execute(MPL_ht_job_t * job, MPL_ht_chunk_t * chunk)
{
    struct latency_job *p = MPL_container_of(job, struct latency_job, job);
    p->start_times[chunk->offset] = get_time_us();
    MPL_atomic_fetch_add_int(&p->num_started, 1);
    /* stay until all have started, so that each helper takes one chunk */
    while (MPL_atomic_acquire_load_int(&p->num_started) < p->num_chunks) {
    }
}

static void latency_complete(MPL_ht_job_t * job)
{
    struct latency_job *p = MPL_container_of(job, struct latency_job, job);
    MPL_atomic_release_store_int(&p->done, 1);
}

static const MPL_ht_job_ops_t latency_ops = {
    latency_checkout, latency_execute, latency_complete
};

static void run_latency(double gap_us, double *vals[3])
{
    static struct latency_job p;
    p.num_chunks = num_helpers;
    for (int i = 0; i < num_iters; i++) {
        MPL_atomic_relaxed_store_int(&p.cursor, 0);
        MPL_atomic_relaxed_store_int(&p.num_started, 0);
        MPL_atomic_relaxed_store_int(&p.done, 0);
        sleep_us(gap_us);
        double t0 = get_time_us();
        MPL_ht_start(&p.job, &latency_ops, num_helpers);
        vals[0][i] = get_time_us() - t0;
        while (!MPL_atomic_acquire_load_int(&p.done)) {
        }
        qsort(p.start_times, num_helpers, sizeof(double), compare_double);
        vals[1][i] = p.start_times[0] - t0;
        vals[2][i] = p.start_times[num_helpers - 1] - t0;
    }
    printf("%10g %10.2f %10.2f %10.2f\n", gap_us, get_median(vals[0], num_iters),
           get_median(vals[1], num_iters), get_median(vals[2], num_iters));
}

/* ---- bandwidth ---- */

static void run_copy(char *dst, char *src, size_t size, double gap_us, double *vals[3])
{
    size_t offset = 0;
    for (int i = 0; i < num_iters; i++) {
        MPL_copyeng_req_t req;
        sleep_us(gap_us);
        double t0 = get_time_us();
        MPL_copyeng_icopy(dst + offset, src + offset, size, &req);
        vals[0][i] = get_time_us() - t0;
        while (!MPL_copyeng_test(&req)) {
        }
        vals[1][i] = get_time_us() - t0;
        offset = (offset + 2 * size > pool_size) ? 0 : offset + size;

        t0 = get_time_us();
        memcpy(dst + offset, src + offset, size);
        vals[2][i] = get_time_us() - t0;
        offset = (offset + 2 * size > pool_size) ? 0 : offset + size;
    }
    double t_copy = get_median(vals[1], num_iters);
    printf("%10g %12zu %10.2f %10.1f %10.2f %10.2f\n", gap_us, size,
           get_median(vals[0], num_iters), t_copy, size / t_copy / 1e3,
           size / get_median(vals[2], num_iters) / 1e3);
}

static int parse_list(char *str, double *list)
{
    int n = 0;
    for (char *s = strtok(str, ","); s && n < MAX_LIST; s = strtok(NULL, ",")) {
        list[n++] = atof(s);
    }
    return n;
}

int main(int argc, char **argv)
{
    double sizes[MAX_LIST] = { 1 << 20, 4 << 20, 16 << 20, 64 << 20, 256 << 20 };
    double gaps[MAX_LIST] = { 0, 1000, 20000 };
    double cpu_list[MAX_LIST];
    int num_sizes = 5, num_gaps = 3, num_cpus = 0;
    MPL_ht_config_t config = {.linger_us = 200 };
    MPL_copyeng_config_t engine_config = {.backend = MPL_COPYENG_THREADS };

    for (int i = 1; i < argc; i++) {
        char *opt = argv[i];
        char *val = (i + 1 < argc) ? argv[i + 1] : NULL;
        if (strcmp(opt, "--umwait") == 0) {
            config.idle = MPL_HT_IDLE_UMWAIT;
            continue;
        } else if (!val) {
            opt = "";
        } else if (strcmp(opt, "--helpers") == 0) {
            num_helpers = atoi(val);
        } else if (strcmp(opt, "--cpus") == 0) {
            num_cpus = parse_list(val, cpu_list);
        } else if (strcmp(opt, "--linger_us") == 0) {
            config.linger_us = atoi(val);
        } else if (strcmp(opt, "--chunk") == 0) {
            engine_config.chunk_size = atol(val);
        } else if (strcmp(opt, "--sizes") == 0) {
            num_sizes = parse_list(val, sizes);
        } else if (strcmp(opt, "--gap_us") == 0) {
            num_gaps = parse_list(val, gaps);
        } else if (strcmp(opt, "--iters") == 0) {
            num_iters = atoi(val);
        } else if (strcmp(opt, "--pool_mb") == 0) {
            pool_size = (size_t) atol(val) << 20;
        } else {
            opt = "";
        }
        if (!*opt) {
            fprintf(stderr, "Usage: %s [--helpers N] [--cpus LIST] [--umwait] [--linger_us N]\n"
                    "    [--chunk BYTES] [--sizes LIST] [--gap_us LIST] [--iters N] [--pool_mb N]\n",
                    argv[0]);
            return 1;
        }
        i++;
    }
    if (num_helpers < 1 || num_helpers > MAX_HELPERS || num_iters < 1) {
        fprintf(stderr, "Invalid --helpers or --iters\n");
        return 1;
    }
    for (int i = 0; i < num_sizes; i++) {
        if (sizes[i] < 1 || sizes[i] > pool_size) {
            fprintf(stderr, "Each of the --sizes has to fit in --pool_mb\n");
            return 1;
        }
    }

    MPL_check_arch_features();
    int cpus[MAX_HELPERS];
    for (int i = 0; i < num_helpers; i++) {
        cpus[i] = (i + 1 < num_cpus) ? (int) cpu_list[i + 1] : -1;
    }
    if (num_cpus > 0) {
        int cpu = (int) cpu_list[0], err;
        MPL_thread_set_affinity(pthread_self(), &cpu, 1, &err);
    }
    config.num_helpers = num_helpers;
    config.cpus = cpus;
    if (MPL_ht_init(&config) || MPL_copyeng_init(&engine_config)) {
        fprintf(stderr, "Failed to start the helper threads\n");
        return 1;
    }

    char *src = MPL_malloc(pool_size, MPL_MEM_OTHER);
    char *dst = MPL_malloc(pool_size, MPL_MEM_OTHER);
    double *vals[3];
    for (int i = 0; i < 3; i++) {
        vals[i] = MPL_malloc(num_iters * sizeof(double), MPL_MEM_OTHER);
    }
    memset(src, 1, pool_size);
    memset(dst, 2, pool_size);

    printf("# helpers %d, idle %s, linger %d us\n", num_helpers,
           config.idle == MPL_HT_IDLE_UMWAIT ? "umwait" : "sleep", config.linger_us);
    printf("%10s %10s %10s %10s\n", "gap_us", "start_us", "first_us", "last_us");
    for (int i = 0; i < num_gaps; i++) {
        run_latency(gaps[i], vals);
    }
    printf("\n%10s %12s %10s %10s %10s %10s\n", "gap_us", "size", "start_us", "copy_us", "GB/s",
           "memcpy");
    for (int i = 0; i < num_gaps; i++) {
        for (int j = 0; j < num_sizes; j++) {
            run_copy(dst, src, (size_t) sizes[j], gaps[i], vals);
        }
    }

    MPL_copyeng_finalize();
    MPL_ht_finalize();
    MPL_free(src);
    MPL_free(dst);
    for (int i = 0; i < 3; i++) {
        MPL_free(vals[i]);
    }
    return 0;
}

#endif /* MPL_ENABLE_COPYENG_THREADS */
