/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpiimpl.h"
#include "async_handoff_impl.h"

/* Handles of handoff requests.
 *
 * A handoff request is an MPIR_Request at the start of a malloc'ed block, of which only
 * the fields before the u union are used. Its handle is an indirect handle in pool
 * MPIR_ASYNC_HANDOFF_POOL naming an entry of a pointer table that holds the block's
 * address; MPIR_Request_get_ptr maps it back. A thread fills entries only in the table
 * blocks it has claimed, so it takes no lock, and claims another block when its blocks
 * are full. Whichever thread releases the last reference clears the entry; the owner of
 * the block (mpir_async_handoff.c) frees it. */

#define HANDOFF_BLOCK_SIZE REQUEST_NUM_INDICES
#define HANDOFF_MAX_BLOCKS REQUEST_BLOCK_MAX

/* entry -> request, NULL when free. Only the thread that claimed a block fills its
 * entries; any thread clears one. */
static MPL_atomic_ptr_t *handoff_table[HANDOFF_MAX_BLOCKS];
/* claimed blocks stay with their thread until finalize */
static MPL_atomic_int_t handoff_block_claimed[HANDOFF_MAX_BLOCKS];

/* the calling thread's blocks, valid while generation matches handoff_generation */
struct handoff_thread {
    int generation;
    int n_blocks;
    int cur;                    /* index into blocks of the block to fill */
    int cursor;                 /* entry to try next in that block */
    int blocks[HANDOFF_MAX_BLOCKS];
};

static MPL_TLS struct handoff_thread my_handoff;
static int handoff_generation;

static int alloc_entry(MPIR_Request * req);

/* Creates a handoff request at the start of a new block of size bytes, which the caller
 * may use for its own data; NULL when out of memory or table entries */
MPIR_Request *MPIR_async_handoff_request_create(MPIR_Request_kind_t kind, int ref_count,
                                                size_t size)
{
    MPIR_Assert(size >= sizeof(MPIR_Request));
    MPIR_Request *req = MPL_malloc(size, MPL_MEM_OTHER);
    if (req == NULL) {
        return NULL;
    }
    int handle = alloc_entry(req);
    if (handle == 0) {
        MPL_free(req);
        return NULL;
    }

    req->handle = handle;
    MPIR_Object_set_ref(req, ref_count);
    req->kind = kind;
    req->flags = 0;
    MPIR_cc_set(&req->cc, 1);
    req->cc_ptr = &req->cc;
    req->status.MPI_ERROR = MPI_SUCCESS;
    MPIR_STATUS_SET_CANCEL_BIT(req->status, FALSE);
    req->comm = NULL;
    return req;
}

MPIR_Request *MPIR_async_handoff_request_ptr(int blk, int idx)
{
    return (MPIR_Request *) MPL_atomic_relaxed_load_ptr(&handoff_table[blk][idx]);
}

/* Frees the request's entry when its last reference is released; the block itself is
 * freed by the caller */
void MPII_async_handoff_request_unmap(MPIR_Request * req)
{
    int blk = (req->handle & REQUEST_BLOCK_MASK) >> REQUEST_BLOCK_SHIFT;
    int idx = (req->handle & REQUEST_OBJECT_MASK) >> REQUEST_OBJECT_SHIFT;

    MPL_atomic_release_store_ptr(&handoff_table[blk][idx], NULL);
}

/* Starts a new generation, so that every thread claims its blocks anew */
void MPII_async_handoff_request_init(void)
{
    handoff_generation++;
}

void MPII_async_handoff_request_finalize(void)
{
    for (int blk = 0; blk < HANDOFF_MAX_BLOCKS; blk++) {
        if (handoff_table[blk]) {
            /* blocks of requests the user never freed */
            for (int idx = 0; idx < HANDOFF_BLOCK_SIZE; idx++) {
                MPL_free(MPL_atomic_relaxed_load_ptr(&handoff_table[blk][idx]));
            }
            MPL_free(handoff_table[blk]);
            handoff_table[blk] = NULL;
        }
        MPL_atomic_relaxed_store_int(&handoff_block_claimed[blk], 0);
    }
}

/* Claims a free block of the table for the calling thread; -1 when none is left */
static int claim_block(void)
{
    for (int blk = 0; blk < HANDOFF_MAX_BLOCKS; blk++) {
        if (MPL_atomic_relaxed_load_int(&handoff_block_claimed[blk]) == 0 &&
            MPL_atomic_cas_int(&handoff_block_claimed[blk], 0, 1) == 0) {
            if (handoff_table[blk] == NULL) {
                /* published before any handle of the block is */
                handoff_table[blk] = MPL_calloc(HANDOFF_BLOCK_SIZE, sizeof(MPL_atomic_ptr_t),
                                                MPL_MEM_OTHER);
                if (handoff_table[blk] == NULL) {
                    MPL_atomic_relaxed_store_int(&handoff_block_claimed[blk], 0);
                    return -1;
                }
            }
            return blk;
        }
    }
    return -1;
}

static int handoff_handle(int blk, int idx)
{
    return ((unsigned) HANDLE_KIND_INDIRECT << HANDLE_KIND_SHIFT) |
        (MPIR_REQUEST << HANDLE_MPI_KIND_SHIFT) | REQUEST_POOL_FLAG |
        (MPIR_ASYNC_HANDOFF_POOL << REQUEST_POOL_SHIFT) | (blk << REQUEST_BLOCK_SHIFT) | idx;
}

/* Records req in a free entry of the calling thread's blocks and returns its handle, or 0
 * when the table is full. Scans the current block from the cursor, then the thread's
 * other blocks, then claims a new block. */
static int alloc_entry(MPIR_Request * req)
{
    struct handoff_thread *me = &my_handoff;
    if (me->generation != handoff_generation) {
        me->generation = handoff_generation;
        me->n_blocks = 0;
        me->cur = 0;
        me->cursor = 0;
    }

    for (int k = 0; k < me->n_blocks; k++) {
        int b = (me->cur + k) % me->n_blocks;
        int blk = me->blocks[b];
        int start = (k == 0) ? me->cursor : 0;
        for (int n = 0; n < HANDOFF_BLOCK_SIZE; n++) {
            int idx = (start + n) % HANDOFF_BLOCK_SIZE;
            if (MPL_atomic_acquire_load_ptr(&handoff_table[blk][idx]) == NULL) {
                MPL_atomic_relaxed_store_ptr(&handoff_table[blk][idx], req);
                me->cur = b;
                me->cursor = (idx + 1) % HANDOFF_BLOCK_SIZE;
                return handoff_handle(blk, idx);
            }
        }
    }

    int blk = claim_block();
    if (blk < 0) {
        return 0;
    }
    me->blocks[me->n_blocks] = blk;
    me->cur = me->n_blocks++;
    me->cursor = 1;
    MPL_atomic_relaxed_store_ptr(&handoff_table[blk][0], req);
    return handoff_handle(blk, 0);
}
