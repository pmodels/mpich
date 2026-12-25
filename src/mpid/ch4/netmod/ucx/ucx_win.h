/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef UCX_WIN_H_INCLUDED
#define UCX_WIN_H_INCLUDED

#include "ucx_impl.h"

MPL_STATIC_INLINE_PREFIX bool MPIDI_UCX_win_need_flush(MPIR_Win * win)
{
    int rank;
    bool need_flush = false;
    for (rank = 0; rank < win->comm_ptr->local_size; rank++)
        need_flush |= (MPIDI_UCX_WIN(win).target_sync[rank].sync_state != MPIDI_UCX_WIN_ALL_CLEAR);
    return need_flush;
}

MPL_STATIC_INLINE_PREFIX bool MPIDI_UCX_win_need_flush_local(MPIR_Win * win)
{
    int rank;
    bool need_flush_local = false;
    for (rank = 0; rank < win->comm_ptr->local_size; rank++)
        need_flush_local |=
            (MPIDI_UCX_WIN(win).target_sync[rank].sync_state == MPIDI_UCX_WIN_ALL_PENDING);
    return need_flush_local;
}

MPL_STATIC_INLINE_PREFIX void MPIDI_UCX_win_unset_sync(MPIR_Win * win)
{
    int rank;
    for (rank = 0; rank < win->comm_ptr->local_size; rank++)
        MPIDI_UCX_WIN(win).target_sync[rank].sync_state = MPIDI_UCX_WIN_ALL_CLEAR;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_start(MPIR_Group * group, int assert, MPIR_Win * win)
{
    return MPIDIG_mpi_win_start(group, assert, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_complete(MPIR_Win * win)
{
    return MPIDIG_mpi_win_complete(win);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_post(MPIR_Group * group, int assert, MPIR_Win * win)
{
    return MPIDIG_mpi_win_post(group, assert, win);
}


MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_wait(MPIR_Win * win)
{
    return MPIDIG_mpi_win_wait(win);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_test(MPIR_Win * win, int *flag)
{
    return MPIDIG_mpi_win_test(win, flag);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_lock(int lock_type, int rank, int assert,
                                                   MPIR_Win * win, MPIDI_av_entry_t * addr)
{
    return MPIDIG_mpi_win_lock(lock_type, rank, assert, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_unlock(int rank, MPIR_Win * win,
                                                     MPIDI_av_entry_t * addr)
{
    return MPIDIG_mpi_win_unlock(rank, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_fence(int assert, MPIR_Win * win)
{
    return MPIDIG_mpi_win_fence(assert, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_shared_query(MPIR_Win * win,
                                                           int rank,
                                                           MPI_Aint * size, int *disp_unit,
                                                           void *baseptr)
{
    return MPIDIG_mpi_win_shared_query(win, rank, size, disp_unit, baseptr);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_flush(int rank, MPIR_Win * win,
                                                    MPIDI_av_entry_t * addr)
{
    return MPIDIG_mpi_win_flush(rank, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_flush_local_all(MPIR_Win * win)
{
    return MPIDIG_mpi_win_flush_local_all(win);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_unlock_all(MPIR_Win * win)
{
    return MPIDIG_mpi_win_unlock_all(win);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_flush_local(int rank, MPIR_Win * win,
                                                          MPIDI_av_entry_t * addr)
{
    return MPIDIG_mpi_win_flush_local(rank, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_sync(MPIR_Win * win)
{
    return MPIDIG_mpi_win_sync(win);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_flush_all(MPIR_Win * win)
{
    return MPIDIG_mpi_win_flush_all(win);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_mpi_win_lock_all(int assert, MPIR_Win * win)
{
    return MPIDIG_mpi_win_lock_all(assert, win);
}

/* The completion hooks flush without blocking: a flush starts on the first test of a
 * hook and is tested on the later ones, while the caller's progress polls the worker. A
 * window has one flush in flight at a time. A flush clears the sync state of the operations
 * it covers, so a caller that finds one in flight waits for it before it reads the sync
 * state itself. */

/* Starts a flush of ep, or of the vci's worker when ep is NULL */
MPL_STATIC_INLINE_PREFIX int MPIDI_UCX_flush_start(MPIR_Win * win, ucp_ep_h ep, int vci,
                                                   struct MPIDI_rma_cmpl *cmpl)
{
    int mpi_errno = MPI_SUCCESS;
    ucp_request_param_t param = { 0 };
    ucs_status_ptr_t request;

    if (ep) {
        request = ucp_ep_flush_nbx(ep, &param);
    } else {
        request = ucp_worker_flush_nbx(MPIDI_UCX_global.ctx[vci].worker, &param);
    }
    MPIDI_UCX_CHK_REQUEST(request);

    if (request == NULL) {
        cmpl->done = true;
    } else {
        cmpl->req = request;
        MPIDI_UCX_WIN(win).flush_in_flight = true;
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Tests the flush that cmpl started */
MPL_STATIC_INLINE_PREFIX int MPIDI_UCX_flush_test(MPIR_Win * win, struct MPIDI_rma_cmpl *cmpl)
{
    int mpi_errno = MPI_SUCCESS;

    ucs_status_t ucp_status = ucp_request_check_status(cmpl->req);
    if (ucp_status != UCS_INPROGRESS) {
        ucp_request_free(cmpl->req);
        cmpl->req = NULL;
        MPIDI_UCX_WIN(win).flush_in_flight = false;
        cmpl->done = true;
        MPIDI_UCX_CHK_STATUS(ucp_status);
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_rma_win_cmpl_hook(MPIR_Win * win, struct MPIDI_rma_cmpl *cmpl)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    if (cmpl->req) {
        mpi_errno = MPIDI_UCX_flush_test(win, cmpl);
        MPIR_ERR_CHECK(mpi_errno);
    } else if (!MPIDI_UCX_WIN(win).target_sync) {
        cmpl->done = true;
    } else if (!MPIDI_UCX_WIN(win).flush_in_flight) {
        if (MPIDI_UCX_win_need_flush(win)) {
            int vci = MPIDI_WIN(win, am_vci);
            MPIDI_UCX_win_unset_sync(win);
            mpi_errno = MPIDI_UCX_flush_start(win, NULL, vci, cmpl);
            MPIR_ERR_CHECK(mpi_errno);
        } else {
            cmpl->done = true;
        }
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_rma_win_local_cmpl_hook(MPIR_Win * win,
                                                              struct MPIDI_rma_cmpl *cmpl)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    if (cmpl->req) {
        mpi_errno = MPIDI_UCX_flush_test(win, cmpl);
        MPIR_ERR_CHECK(mpi_errno);
    } else if (!MPIDI_UCX_WIN(win).target_sync) {
        cmpl->done = true;
    } else if (!MPIDI_UCX_WIN(win).flush_in_flight) {
        if (MPIDI_UCX_win_need_flush_local(win)) {
            /* currently, UCP does not support local flush, so we have to call
             * a global flush. This is not good for performance - but OK for now */
            int vci = MPIDI_WIN(win, am_vci);
            /* TODO: should set to LOCAL_CLEAR after replace with real local flush. */
            MPIDI_UCX_win_unset_sync(win);
            mpi_errno = MPIDI_UCX_flush_start(win, NULL, vci, cmpl);
            MPIR_ERR_CHECK(mpi_errno);
        } else {
            cmpl->done = true;
        }
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_rma_target_cmpl_hook(int rank, MPIR_Win * win,
                                                           struct MPIDI_rma_cmpl *cmpl)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    if (cmpl->req) {
        mpi_errno = MPIDI_UCX_flush_test(win, cmpl);
        MPIR_ERR_CHECK(mpi_errno);
    } else if (!MPIDI_UCX_is_reachable_target(rank, win, MPIDI_WIN(win, winattr))) {
        cmpl->done = true;
    } else if (!MPIDI_UCX_WIN(win).flush_in_flight) {
        if (MPIDI_UCX_WIN(win).target_sync[rank].sync_state != MPIDI_UCX_WIN_ALL_CLEAR) {
            int vci = MPIDI_WIN(win, am_vci);
            int vci_target = MPIDI_WIN_TARGET_VCI(win, rank);
            ucp_ep_h ep = MPIDI_UCX_WIN_TO_EP(win, rank, vci, vci_target);
            MPIDI_UCX_WIN(win).target_sync[rank].sync_state = MPIDI_UCX_WIN_ALL_CLEAR;
            /* only flush the endpoint */
            mpi_errno = MPIDI_UCX_flush_start(win, ep, vci, cmpl);
            MPIR_ERR_CHECK(mpi_errno);
        } else {
            cmpl->done = true;
        }
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_NM_rma_target_local_cmpl_hook(int rank, MPIR_Win * win,
                                                                 struct MPIDI_rma_cmpl *cmpl)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    if (cmpl->req) {
        mpi_errno = MPIDI_UCX_flush_test(win, cmpl);
        MPIR_ERR_CHECK(mpi_errno);
    } else if (!MPIDI_UCX_is_reachable_target(rank, win, MPIDI_WIN(win, winattr))) {
        cmpl->done = true;
    } else if (!MPIDI_UCX_WIN(win).flush_in_flight) {
        if (MPIDI_UCX_WIN(win).target_sync[rank].sync_state == MPIDI_UCX_WIN_ALL_PENDING) {
            int vci = MPIDI_WIN(win, am_vci);
            int vci_target = MPIDI_WIN_TARGET_VCI(win, rank);
            ucp_ep_h ep = MPIDI_UCX_WIN_TO_EP(win, rank, vci, vci_target);
            /* TODO: should set to LOCAL_CLEAR after replace with real local flush. */
            MPIDI_UCX_WIN(win).target_sync[rank].sync_state = MPIDI_UCX_WIN_ALL_CLEAR;
            /* currently, UCP does not support local flush, so we have to call
             * a global flush. This is not good for performance - but OK for now */
            mpi_errno = MPIDI_UCX_flush_start(win, ep, vci, cmpl);
            MPIR_ERR_CHECK(mpi_errno);
        } else {
            cmpl->done = true;
        }
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}
#endif /* UCX_WIN_H_INCLUDED */
