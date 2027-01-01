/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SOCK_PROGRESS_H_INCLUDED
#define SOCK_PROGRESS_H_INCLUDED

#include "sock_impl.h"

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_progress(int vci, int *made_progress)
{
    int mpi_errno = MPI_SUCCESS;

    if (vci != 0) {
        /* the sock netmod only uses vci 0 */
        goto fn_exit;
    }

    mpi_errno = MPIDI_SOCK_progress(made_progress);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

#endif /* SOCK_PROGRESS_H_INCLUDED */
