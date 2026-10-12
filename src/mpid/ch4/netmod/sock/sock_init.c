/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "sock_impl.h"

int MPIDI_SOCK_init_local(int *tag_bits)
{
    /* TODO: not implemented yet */
    MPIR_Assert(0);
    return MPI_SUCCESS;
}

int MPIDI_SOCK_mpi_finalize_hook(void)
{
    /* TODO: not implemented yet */
    MPIR_Assert(0);
    return MPI_SUCCESS;
}

int MPIDI_SOCK_mpi_free_mem(void *ptr)
{
    int mpi_errno = MPI_SUCCESS;

    mpi_errno = MPIDIG_mpi_free_mem(ptr);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

void *MPIDI_SOCK_mpi_alloc_mem(MPI_Aint size, MPIR_Info * info_ptr)
{
    return MPIDIG_mpi_alloc_mem(size, info_ptr);
}
