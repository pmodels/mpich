/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "ucx_impl.h"

/* Hooks for dynamic windows with lazily sent MRs (mpidig_dwin.c) */

int MPIDI_UCX_dwin_mr_reg(MPIR_Win * win, void *base, MPI_Aint size, void **handle, void **key,
                          int *key_len)
{
    /* not supported yet: the region stays on the AM path */
    *handle = NULL;
    return MPI_SUCCESS;
}

int MPIDI_UCX_dwin_mr_dereg(MPIR_Win * win, void *handle)
{
    return MPI_SUCCESS;
}

int MPIDI_UCX_dwin_mr_key_free(MPIR_Win * win, const void *key, int key_len)
{
    return MPI_SUCCESS;
}

int MPIDI_UCX_dwin_key_unpack(MPIR_Win * win, int src_rank, const void *key, int key_len,
                              struct MPIDIG_dwin_mr *mr)
{
    return MPI_SUCCESS;
}

int MPIDI_UCX_dwin_key_destroy(MPIR_Win * win, struct MPIDIG_dwin_mr *mr)
{
    return MPI_SUCCESS;
}
