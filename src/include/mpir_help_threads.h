/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MPIR_HELP_THREADS_H_INCLUDED
#define MPIR_HELP_THREADS_H_INCLUDED

/* The helper threads (mpl_help_threads.h) and the engines that run on them. For now that is the
 * engine for asynchronous memory copies (mpl_copyeng.h). */

/* Call it after the node map and the hardware topology are known */
int MPIR_Help_threads_init(void);
/* Finishes the copies in flight, and turns off the copy engine. Their MPIR_gpu_req can still be
 * tested. Call it before anything that a copy may access goes away, such as shared memory. */
int MPIR_Help_threads_finalize(void);

/* The largest MPI_Aint if the copy engine is off */
extern MPI_Aint MPIR_Copy_engine_min_size;

/* Whether an asynchronous copy of this size between contiguous host buffers uses the copy engine */
MPL_STATIC_INLINE_PREFIX bool MPIR_Copy_engine_is_eligible(MPI_Aint size)
{
    return size >= MPIR_Copy_engine_min_size;
}

/* Sets req to MPIR_NULL_REQUEST, and copies nothing, if the engine can't take the copy */
void MPIR_Copy_engine_icopy(void *dst, const void *src, MPI_Aint size, MPIR_gpu_req * req);

void MPIR_Help_threads_dump_summary(void);

#endif /* MPIR_HELP_THREADS_H_INCLUDED */
