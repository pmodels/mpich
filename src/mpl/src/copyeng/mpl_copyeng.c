/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpl.h"

/* Larger chunks cost bandwidth for copies of about 16 MB, and make no difference for larger ones */
#define DEFAULT_CHUNK_SIZE (256 * 1024)
/* More helpers than this allows cost more to wake than they save */
#define MIN_CHUNKS_PER_HELPER 2
/* Smaller copies likely fit in the cache, where regular stores are faster. The decision is for the
 * whole copy: a single chunk is below the threshold at which memcpy uses non-temporal stores. */
#define STREAM_MIN_SIZE (1024 * 1024)

static struct {
    MPL_copyeng_backend_t backend;
    int max_helpers;
    size_t chunk_size;
} engine = {
.backend = MPL_COPYENG_NONE};

int MPL_copyeng_init(const MPL_copyeng_config_t * config)
{
    engine.backend = MPL_COPYENG_NONE;
    switch (config->backend) {
        case MPL_COPYENG_NONE:
            return MPL_SUCCESS;
        case MPL_COPYENG_AUTO:
        case MPL_COPYENG_THREADS:
            break;
        case MPL_COPYENG_DSA:
        default:
            return MPL_ERR_FAIL;
    }

#ifdef MPL_ENABLE_COPYENG_THREADS
    int num_helpers = MPL_ht_num_helpers();
    if (num_helpers == 0) {
        return MPL_ERR_FAIL;
    }
    engine.max_helpers = num_helpers;
    if (config->max_helpers > 0) {
        engine.max_helpers = MPL_MIN(num_helpers, config->max_helpers);
    }
    engine.chunk_size = DEFAULT_CHUNK_SIZE;
    if (config->chunk_size > 0) {
        engine.chunk_size = MPL_ROUND_UP_ALIGN(config->chunk_size, MPL_CACHELINE_SIZE);
    }
    engine.backend = MPL_COPYENG_THREADS;
    return MPL_SUCCESS;
#else
    return MPL_ERR_FAIL;
#endif
}

int MPL_copyeng_finalize(void)
{
    engine.backend = MPL_COPYENG_NONE;
    return MPL_SUCCESS;
}

MPL_copyeng_backend_t MPL_copyeng_get_backend(void)
{
    return engine.backend;
}

/* ---- threads backend ---- */

/* The chunks are laid out from the cache line boundary at or before dst, so that no two helpers
 * write the same line. The first chunk is lead bytes short. */
static bool copy_checkout(MPL_ht_job_t * job, MPL_ht_chunk_t * chunk)
{
    MPL_copyeng_req_t *req = MPL_container_of(job, MPL_copyeng_req_t, job);
    size_t end = req->lead + req->size;
    size_t start = MPL_atomic_fetch_add_uint64(&req->cursor, engine.chunk_size);
    if (start >= end) {
        return false;
    }

    size_t chunk_end = MPL_MIN(start + engine.chunk_size, end);
    start = MPL_MAX(start, req->lead);
    chunk->offset = start - req->lead;
    chunk->size = chunk_end - start;
    return true;
}

static void copy_execute(MPL_ht_job_t * job, MPL_ht_chunk_t * chunk)
{
    MPL_copyeng_req_t *req = MPL_container_of(job, MPL_copyeng_req_t, job);
    if (req->use_stream) {
        MPL_Memcpy_stream(req->dst + chunk->offset, req->src + chunk->offset, chunk->size);
    } else {
        memcpy(req->dst + chunk->offset, req->src + chunk->offset, chunk->size);
    }
}

static void copy_complete(MPL_ht_job_t * job)
{
    MPL_copyeng_req_t *req = MPL_container_of(job, MPL_copyeng_req_t, job);
    /* the owner may free the request as soon as done is set */
    MPL_atomic_int_t *signal_ptr = req->signal_ptr;
    int signal_val = req->signal_val;

    MPL_atomic_release_store_int(&req->done, 1);
    if (signal_ptr) {
        MPL_atomic_release_store_int(signal_ptr, signal_val);
    }
}

static const MPL_ht_job_ops_t copy_ops = {
    .checkout = copy_checkout,
    .execute = copy_execute,
    .complete = copy_complete,
};

static int threads_icopy(MPL_copyeng_req_t * req)
{
    req->lead = (uintptr_t) req->dst % MPL_CACHELINE_SIZE;
    req->use_stream = (req->size >= STREAM_MIN_SIZE);
    MPL_atomic_relaxed_store_uint64(&req->cursor, 0);

    size_t num_helpers = req->size / (engine.chunk_size * MIN_CHUNKS_PER_HELPER) + 1;
    return MPL_ht_start(&req->job, &copy_ops, (int) MPL_MIN(num_helpers, engine.max_helpers));
}

/* ---- copies ---- */

int MPL_copyeng_icopy(void *dst, const void *src, size_t size, MPL_copyeng_req_t * req)
{
    return MPL_copyeng_icopy_signal(dst, src, size, NULL, 0, req);
}

int MPL_copyeng_icopy_signal(void *dst, const void *src, size_t size, MPL_atomic_int_t * signal_ptr,
                             int signal_val, MPL_copyeng_req_t * req)
{
    req->dst = dst;
    req->src = src;
    req->size = size;
    req->signal_ptr = signal_ptr;
    req->signal_val = signal_val;
    MPL_atomic_relaxed_store_int(&req->done, 0);

    switch (engine.backend) {
        case MPL_COPYENG_THREADS:
            return threads_icopy(req);
        default:
            return MPL_ERR_FAIL;
    }
}
