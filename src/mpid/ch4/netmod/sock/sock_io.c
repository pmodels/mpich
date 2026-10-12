/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "sock_impl.h"

int MPIDI_SOCK_progress(int *made_progress)
{
    int mpi_errno = MPI_SUCCESS;
    char strerrbuf[MPIR_STRERROR_BUF_SIZE] ATTRIBUTE((unused));

    int ret;
    do {
        ret = poll(MPIDI_SOCK_global.pollfds, MPIDI_SOCK_global.num_pollfds, 0);
    } while (ret < 0 && errno == EINTR);
    MPIR_ERR_CHKANDJUMP2(ret < 0, mpi_errno, MPI_ERR_OTHER, "**ch4_sock_poll",
                         "**ch4_sock_poll %s %d",
                         MPIR_Strerror(errno, strerrbuf, MPIR_STRERROR_BUF_SIZE), errno);
    if (ret == 0) {
        goto fn_exit;
    }

    if (MPIDI_SOCK_global.pollfds[0].revents) {
        MPIDI_SOCK_global.pollfds[0].revents = 0;
        mpi_errno = MPIDI_SOCK_conn_accept();
        MPIR_ERR_CHECK(mpi_errno);
        *made_progress = 1;
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}
