/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef CH4_WIN_H_INCLUDED
#define CH4_WIN_H_INCLUDED

#include "ch4_impl.h"
#include "mpidig_win.h"

MPL_STATIC_INLINE_PREFIX int MPID_Win_start(MPIR_Group * group, int assert, MPIR_Win * win)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    if (MPIR_async_handoff_active(win->comm_ptr)) {
        /* every netmod's call is MPIDIG's, which the progress thread runs split */
        struct MPIDIG_win_sync_args args = {.assert = assert,.group = group };
        mpi_errno = MPIDIG_win_sync_handoff(MPIDIG_WIN_SYNC_START, &args, win);
    } else {
        mpi_errno = MPIDI_NM_mpi_win_start(group, assert, win);
    }
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPID_Win_complete(MPIR_Win * win)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    if (MPIR_async_handoff_active(win->comm_ptr)) {
        /* every netmod's call is MPIDIG's, which the progress thread runs split */
        struct MPIDIG_win_sync_args args = { 0 };
        mpi_errno = MPIDIG_win_sync_handoff(MPIDIG_WIN_SYNC_COMPLETE, &args, win);
    } else {
        mpi_errno = MPIDI_NM_mpi_win_complete(win);
    }
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPID_Win_post(MPIR_Group * group, int assert, MPIR_Win * win)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    if (MPIR_async_handoff_active(win->comm_ptr)) {
        /* every netmod's call is MPIDIG's, which the progress thread runs split */
        struct MPIDIG_win_sync_args args = {.assert = assert,.group = group };
        mpi_errno = MPIDIG_win_sync_handoff(MPIDIG_WIN_SYNC_POST, &args, win);
    } else {
        mpi_errno = MPIDI_NM_mpi_win_post(group, assert, win);
    }
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPID_Win_wait(MPIR_Win * win)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    if (MPIR_async_handoff_active(win->comm_ptr)) {
        /* every netmod's call is MPIDIG's, which the progress thread runs split */
        struct MPIDIG_win_sync_args args = { 0 };
        mpi_errno = MPIDIG_win_sync_handoff(MPIDIG_WIN_SYNC_WAIT, &args, win);
    } else {
        mpi_errno = MPIDI_NM_mpi_win_wait(win);
    }
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}


MPL_STATIC_INLINE_PREFIX int MPID_Win_test(MPIR_Win * win, int *flag)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    if (MPIR_async_handoff_active(win->comm_ptr)) {
        /* every netmod's call is MPIDIG's, which the progress thread runs split */
        struct MPIDIG_win_sync_args args = {.flag = flag };
        mpi_errno = MPIDIG_win_sync_handoff(MPIDIG_WIN_SYNC_TEST, &args, win);
    } else {
        mpi_errno = MPIDI_NM_mpi_win_test(win, flag);
    }
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPID_Win_lock(int lock_type, int rank, int assert, MPIR_Win * win)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    if (MPIR_async_handoff_active(win->comm_ptr)) {
        /* every netmod's call is MPIDIG's, which the progress thread runs split */
        struct MPIDIG_win_sync_args args = {.rank = rank,.lock_type = lock_type,.assert = assert };
        mpi_errno = MPIDIG_win_sync_handoff(MPIDIG_WIN_SYNC_LOCK, &args, win);
    } else {
        mpi_errno = MPIDI_NM_mpi_win_lock(lock_type, rank, assert, win, NULL);
    }
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPID_Win_unlock(int rank, MPIR_Win * win)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    if (MPIR_async_handoff_active(win->comm_ptr)) {
        /* every netmod's call is MPIDIG's, which the progress thread runs split */
        struct MPIDIG_win_sync_args args = {.rank = rank };
        mpi_errno = MPIDIG_win_sync_handoff(MPIDIG_WIN_SYNC_UNLOCK, &args, win);
    } else {
        mpi_errno = MPIDI_NM_mpi_win_unlock(rank, win, NULL);
    }
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPID_Win_fence(int assert, MPIR_Win * win)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    if (MPIR_async_handoff_active(win->comm_ptr)) {
        /* every netmod's call is MPIDIG's, which the progress thread runs split */
        struct MPIDIG_win_sync_args args = {.assert = assert,.ibarrier = true };
        mpi_errno = MPIDIG_win_sync_handoff(MPIDIG_WIN_SYNC_FENCE, &args, win);
    } else {
        mpi_errno = MPIDI_NM_mpi_win_fence(assert, win);
    }
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPID_Win_flush_local(int rank, MPIR_Win * win)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    if (MPIR_async_handoff_active(win->comm_ptr)) {
        /* every netmod's call is MPIDIG's, which the progress thread runs split */
        struct MPIDIG_win_sync_args args = {.rank = rank };
        mpi_errno = MPIDIG_win_sync_handoff(MPIDIG_WIN_SYNC_FLUSH_LOCAL, &args, win);
    } else {
        mpi_errno = MPIDI_NM_mpi_win_flush_local(rank, win, NULL);
    }
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPID_Win_shared_query(MPIR_Win * win,
                                                   int rank, MPI_Aint * size, int *disp_unit,
                                                   void *baseptr)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;
    mpi_errno = MPIDI_NM_mpi_win_shared_query(win, rank, size, disp_unit, baseptr);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPID_Win_flush(int rank, MPIR_Win * win)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    if (MPIR_async_handoff_active(win->comm_ptr)) {
        /* every netmod's call is MPIDIG's, which the progress thread runs split */
        struct MPIDIG_win_sync_args args = {.rank = rank };
        mpi_errno = MPIDIG_win_sync_handoff(MPIDIG_WIN_SYNC_FLUSH, &args, win);
    } else {
        mpi_errno = MPIDI_NM_mpi_win_flush(rank, win, NULL);
    }
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPID_Win_flush_local_all(MPIR_Win * win)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    if (MPIR_async_handoff_active(win->comm_ptr)) {
        /* every netmod's call is MPIDIG's, which the progress thread runs split */
        struct MPIDIG_win_sync_args args = { 0 };
        mpi_errno = MPIDIG_win_sync_handoff(MPIDIG_WIN_SYNC_FLUSH_LOCAL_ALL, &args, win);
    } else {
        mpi_errno = MPIDI_NM_mpi_win_flush_local_all(win);
    }
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPID_Win_unlock_all(MPIR_Win * win)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    if (MPIR_async_handoff_active(win->comm_ptr)) {
        /* every netmod's call is MPIDIG's, which the progress thread runs split */
        struct MPIDIG_win_sync_args args = { 0 };
        mpi_errno = MPIDIG_win_sync_handoff(MPIDIG_WIN_SYNC_UNLOCK_ALL, &args, win);
    } else {
        mpi_errno = MPIDI_NM_mpi_win_unlock_all(win);
    }
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPID_Win_sync(MPIR_Win * win)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    mpi_errno = MPIDI_NM_mpi_win_sync(win);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPID_Win_flush_all(MPIR_Win * win)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    if (MPIR_async_handoff_active(win->comm_ptr)) {
        /* every netmod's call is MPIDIG's, which the progress thread runs split */
        struct MPIDIG_win_sync_args args = { 0 };
        mpi_errno = MPIDIG_win_sync_handoff(MPIDIG_WIN_SYNC_FLUSH_ALL, &args, win);
    } else {
        mpi_errno = MPIDI_NM_mpi_win_flush_all(win);
    }
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPID_Win_lock_all(int assert, MPIR_Win * win)
{
    int mpi_errno;
    MPIR_FUNC_ENTER;

    if (MPIR_async_handoff_active(win->comm_ptr)) {
        /* every netmod's call is MPIDIG's, which the progress thread runs split */
        struct MPIDIG_win_sync_args args = {.assert = assert };
        mpi_errno = MPIDIG_win_sync_handoff(MPIDIG_WIN_SYNC_LOCK_ALL, &args, win);
    } else {
        mpi_errno = MPIDI_NM_mpi_win_lock_all(assert, win);
    }
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

#endif /* CH4_WIN_H_INCLUDED */
