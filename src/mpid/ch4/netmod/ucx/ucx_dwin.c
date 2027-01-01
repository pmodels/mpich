/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "ucx_impl.h"

/* Dynamic windows with lazily sent MRs (mpidig_dwin.c). The origin unpacks a target's rkey
 * on the endpoint that put and get use, [am_vci][target vci], and destroys it when the
 * target detaches the region or at window free. */

int MPIDI_UCX_dwin_init(MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;

    MPIR_FUNC_ENTER;

    /* the flush hooks track native ops per target */
    MPIDI_UCX_WIN(win).target_sync = MPL_calloc(win->comm_ptr->local_size,
                                                sizeof(MPIDI_UCX_win_target_sync_t), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!MPIDI_UCX_WIN(win).target_sync, mpi_errno, MPI_ERR_OTHER, "**nomem");

    MPIDI_WIN(win, winattr) |= MPIDI_WINATTR_NM_LAZY_MR;

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Not implemented yet: no origin is granted native access, so put and get use AM */

int MPIDI_UCX_dwin_region_grant(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank)
{
    return MPI_SUCCESS;
}

int MPIDI_UCX_dwin_region_revoke(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank)
{
    return MPI_SUCCESS;
}

int MPIDI_UCX_dwin_region_free(MPIR_Win * win, struct MPIDIG_dwin_region *region)
{
    return MPI_SUCCESS;
}
