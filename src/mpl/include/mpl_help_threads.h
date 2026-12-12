/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MPL_HELP_THREADS_H_INCLUDED
#define MPL_HELP_THREADS_H_INCLUDED

#include "mplconfig.h"
#include "mpl_atomic.h"
#include <stdbool.h>
#include <stddef.h>

/* A pool of helper threads that runs jobs in the background.
 *
 * A job is a client struct with an MPL_ht_job_t embedded in it. MPL_ht_start adds helpers to the
 * job. Each helper checks out a chunk, executes it, and repeats until checkout returns false. The
 * last helper to leave calls complete. The calling thread never runs any part of a job.
 *
 * Helpers are for work that is ready and runs to completion. A callback never waits, calls MPI,
 * takes MPICH locks, or wakes a thread outside the pool. To wait for a job and then start the next
 * one is up to the caller, e.g. an async thing that polls a flag set by complete.
 *
 * Helpers are created when a job first needs them. They may run on any cpu, regardless of the
 * affinity of the calling thread, and the OS decides where. Idle helpers sleep in the kernel and
 * cost no CPU time.
 *
 * Without MPL_ENABLE_HELP_THREADS, MPL_ht_init and MPL_ht_start return an error. */

typedef struct MPL_ht_job MPL_ht_job_t;

/* Filled by checkout and read by execute; the fields are up to the client */
typedef struct {
    size_t offset;
    size_t size;
    void *ptr;
} MPL_ht_chunk_t;

typedef struct {
    /* Called concurrently. False means there is nothing left to claim. */
    bool(*checkout) (MPL_ht_job_t * job, MPL_ht_chunk_t * chunk);
    void (*execute) (MPL_ht_job_t * job, MPL_ht_chunk_t * chunk);
    /* Called once, after all chunks have finished, typically to set a flag. The job memory is not
     * accessed afterward, so it may be reused or freed as soon as complete signals it. */
    void (*complete) (MPL_ht_job_t * job);
} MPL_ht_job_ops_t;

struct MPL_ht_job {
    const MPL_ht_job_ops_t *ops;
    MPL_atomic_int_t num_attached;
    int max_helpers;
    bool is_active;
    struct MPL_ht_job *prev, *next;
};

typedef enum {
    MPL_HT_IDLE_SLEEP,          /* linger, then sleep in the kernel */
    MPL_HT_IDLE_UMWAIT,         /* never sleep, wait with umwait: faster to activate, but keeps the
                                 * core. Same as MPL_HT_IDLE_SLEEP if the CPU has no umwait. */
} MPL_ht_idle_t;

typedef struct {
    int max_helpers;
    MPL_ht_idle_t idle;
    int linger_us;              /* how long an idle helper stays awake before it sleeps */
} MPL_ht_config_t;

int MPL_ht_init(const MPL_ht_config_t * config);
/* Finishes all started jobs, then ends the helpers */
int MPL_ht_finalize(void);
/* The number of helpers created so far, and the most there can be: 0 before MPL_ht_init */
int MPL_ht_num_helpers(void);
int MPL_ht_max_helpers(void);
/* Up to num_helpers helpers join the job. On error the job is not started. */
int MPL_ht_start(MPL_ht_job_t * job, const MPL_ht_job_ops_t * ops, int num_helpers);
/* A hint that a job will start soon: wakes helpers now to hide their wake-up latency */
void MPL_ht_prepare(int num_helpers);

#endif /* MPL_HELP_THREADS_H_INCLUDED */
