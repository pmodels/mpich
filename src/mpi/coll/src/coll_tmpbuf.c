/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpiimpl.h"

/*
=== BEGIN_MPI_T_CVAR_INFO_BLOCK ===

cvars:
    - name        : MPIR_CVAR_COLL_TMPBUF_CACHE_MAXSIZE
      category    : COLLECTIVE
      type        : int
      default     : 16777216
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Maximum size in bytes of the scratch buffer that each communicator keeps
        cached for reuse by blocking collective algorithms. A larger request is still
        served, by an allocation for that call only. 0 disables the cache.

=== END_MPI_T_CVAR_INFO_BLOCK ===
*/

/* Scratch buffers that blocking collectives allocate on every call are costly at large
 * sizes: above the malloc mmap threshold each call maps and faults fresh pages.
 * MPIR_Coll_tmpbuf_alloc and MPIR_Coll_tmpbuf_free replace malloc and free for such
 * buffers. Each communicator keeps one slab, which grows to the largest request up to
 * MPIR_CVAR_COLL_TMPBUF_CACHE_MAXSIZE and is freed with the communicator.
 *
 * The slab serves one allocation at a time. A request while it is out, or larger than
 * the limit, falls back to malloc.
 *
 * Use it only within a blocking collective call. Blocking collectives on a comm are
 * serialized by MPI's ordering rule, so it needs no lock. Nonblocking collectives keep
 * their buffers in their schedules; their reuse belongs to the persistent path.
 */

void MPII_Coll_tmpbuf_comm_init(MPIR_Comm * comm)
{
    comm->coll.tmpbuf = NULL;
    comm->coll.tmpbuf_size = 0;
    comm->coll.tmpbuf_in_use = false;
}

void MPII_Coll_tmpbuf_comm_cleanup(MPIR_Comm * comm)
{
    MPIR_Assert(!comm->coll.tmpbuf_in_use);
    MPL_free(comm->coll.tmpbuf);
}

void *MPIR_Coll_tmpbuf_alloc(MPIR_Comm * comm, MPI_Aint size)
{
    if (size == 0 || comm->coll.tmpbuf_in_use || size > MPIR_CVAR_COLL_TMPBUF_CACHE_MAXSIZE) {
        return MPL_malloc(size, MPL_MEM_COLL);
    }

    if (size > comm->coll.tmpbuf_size) {
        MPL_free(comm->coll.tmpbuf);
        comm->coll.tmpbuf = MPL_malloc(size, MPL_MEM_COLL);
        comm->coll.tmpbuf_size = comm->coll.tmpbuf ? size : 0;
        if (!comm->coll.tmpbuf) {
            return NULL;
        }
    }

    comm->coll.tmpbuf_in_use = true;
    return comm->coll.tmpbuf;
}

void MPIR_Coll_tmpbuf_free(MPIR_Comm * comm, void *buf)
{
    if (buf && buf == comm->coll.tmpbuf) {
        MPIR_Assert(comm->coll.tmpbuf_in_use);
        comm->coll.tmpbuf_in_use = false;
    } else {
        MPL_free(buf);
    }
}
