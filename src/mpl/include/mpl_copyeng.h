/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MPL_COPYENG_H_INCLUDED
#define MPL_COPYENG_H_INCLUDED

#include "mpl_help_threads.h"

/* Asynchronous memory copies. A started copy completes without any help from the caller. */

typedef enum {
    MPL_COPYENG_AUTO,
    MPL_COPYENG_NONE,
    MPL_COPYENG_THREADS,        /* runs on the helper threads, see mpl_help_threads.h */
    MPL_COPYENG_DSA,            /* Intel Data Streaming Accelerator, not implemented yet */
} MPL_copyeng_backend_t;

typedef struct {
    MPL_copyeng_backend_t backend;
    int max_helpers;            /* for each copy, 0 for all */
    size_t chunk_size;          /* 0 for the default */
} MPL_copyeng_config_t;

/* Owned by the caller. Must stay in place until the copy is done. */
typedef struct {
    MPL_ht_job_t job;
    char *dst;
    const char *src;
    size_t size;
    size_t lead;
    bool use_stream;
    MPL_atomic_uint64_t cursor;
    MPL_atomic_int_t done;
    MPL_atomic_int_t *signal_ptr;
    int signal_val;
} MPL_copyeng_req_t;

/* The threads backend needs MPL_ht_init first. On error, or before init, the engine is off. */
int MPL_copyeng_init(const MPL_copyeng_config_t * config);
/* Call before MPL_ht_finalize, which finishes the started copies */
int MPL_copyeng_finalize(void);
MPL_copyeng_backend_t MPL_copyeng_get_backend(void);

/* On error, e.g. when the engine is off, nothing is copied */
int MPL_copyeng_icopy(void *dst, const void *src, size_t size, MPL_copyeng_req_t * req);
/* Also stores signal_val to *signal_ptr when the copy is done, for example to notify another process.
 * The request may already be gone by then. */
int MPL_copyeng_icopy_signal(void *dst, const void *src, size_t size, MPL_atomic_int_t * signal_ptr,
                             int signal_val, MPL_copyeng_req_t * req);

static inline bool MPL_copyeng_test(MPL_copyeng_req_t * req)
{
    return MPL_atomic_acquire_load_int(&req->done);
}

#endif /* MPL_COPYENG_H_INCLUDED */
