/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"

/* RMA data calls handed off to the async progress thread (see mpir_async_handoff.h).
 *
 * MPI_Put, MPI_Get, MPI_Accumulate, MPI_Get_accumulate, MPI_Fetch_and_op and
 * MPI_Compare_and_swap complete only at the next synchronization call, so each is a
 * fire-and-forget task that the progress thread issues later. The passive-target
 * synchronization calls are handed off too (mpidig_win.c), so they are issued after the
 * operations pushed before them. MPI_Win_fence and MPI_Win_complete are not; they wait for
 * the issue of the earlier tasks first (MPIDI_rma_handoff_wait_issued).
 *
 * An issue error has no caller to return to: it is kept on the window and returned by the
 * window's next synchronization call. */

struct rma_handoff {
    const void *origin_addr;
    MPI_Aint origin_count;
    MPI_Datatype origin_datatype;
    void *result_addr;          /* get_accumulate, fetch_and_op, compare_and_swap */
    MPI_Aint result_count;
    MPI_Datatype result_datatype;
    const void *compare_addr;   /* compare_and_swap */
    int target_rank;
    MPI_Aint target_disp;
    MPI_Aint target_count;
    MPI_Datatype target_datatype;
    MPI_Op op;
    MPIR_Win *win;
};

/* ---- progress thread side ---- */

static void datatype_release(MPI_Datatype datatype)
{
    if (datatype != MPI_DATATYPE_NULL) {
        MPIR_Datatype_release_if_not_builtin(datatype);
    }
}

/* Keeps the first issue error for the window's next synchronization call */
static void finish_issue(struct rma_handoff *a, int mpi_errno)
{
    if (mpi_errno && MPIDI_WIN(a->win, handoff_errno) == MPI_SUCCESS) {
        MPIDI_WIN(a->win, handoff_errno) = mpi_errno;
    }
    datatype_release(a->origin_datatype);
    datatype_release(a->result_datatype);
    datatype_release(a->target_datatype);
}

static void issue_put(void *state)
{
    struct rma_handoff *a = state;
    finish_issue(a, MPID_Put(a->origin_addr, a->origin_count, a->origin_datatype,
                             a->target_rank, a->target_disp, a->target_count,
                             a->target_datatype, a->win));
}

static void issue_get(void *state)
{
    struct rma_handoff *a = state;
    finish_issue(a, MPID_Get((void *) a->origin_addr, a->origin_count, a->origin_datatype,
                             a->target_rank, a->target_disp, a->target_count,
                             a->target_datatype, a->win));
}

static void issue_accumulate(void *state)
{
    struct rma_handoff *a = state;
    finish_issue(a, MPID_Accumulate(a->origin_addr, a->origin_count, a->origin_datatype,
                                    a->target_rank, a->target_disp, a->target_count,
                                    a->target_datatype, a->op, a->win));
}

static void issue_get_accumulate(void *state)
{
    struct rma_handoff *a = state;
    finish_issue(a, MPID_Get_accumulate(a->origin_addr, a->origin_count, a->origin_datatype,
                                        a->result_addr, a->result_count, a->result_datatype,
                                        a->target_rank, a->target_disp, a->target_count,
                                        a->target_datatype, a->op, a->win));
}

static void issue_fetch_and_op(void *state)
{
    struct rma_handoff *a = state;
    finish_issue(a, MPID_Fetch_and_op(a->origin_addr, a->result_addr, a->origin_datatype,
                                      a->target_rank, a->target_disp, a->op, a->win));
}

static void issue_compare_and_swap(void *state)
{
    struct rma_handoff *a = state;
    finish_issue(a, MPID_Compare_and_swap(a->origin_addr, a->compare_addr, a->result_addr,
                                          a->origin_datatype, a->target_rank, a->target_disp,
                                          a->win));
}

/* ---- caller side ---- */

static int new_task(void (*issue) (void *state), MPIR_Win * win, struct rma_handoff **task)
{
    int mpi_errno = MPI_SUCCESS;

    struct rma_handoff *a = MPIR_async_handoff_forget_alloc(sizeof(struct rma_handoff), issue);
    MPIR_ERR_CHKANDJUMP(!a, mpi_errno, MPI_ERR_OTHER, "**nomem");

    a->origin_datatype = MPI_DATATYPE_NULL;
    a->result_datatype = MPI_DATATYPE_NULL;
    a->target_datatype = MPI_DATATYPE_NULL;
    a->win = win;
    *task = a;

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static void datatype_add_ref(MPI_Datatype datatype)
{
    if (datatype != MPI_DATATYPE_NULL) {
        MPIR_Datatype_add_ref_if_not_builtin(datatype);
    }
}

/* The datatypes are held until the issue */
static void push_task(struct rma_handoff *a)
{
    datatype_add_ref(a->origin_datatype);
    datatype_add_ref(a->result_datatype);
    datatype_add_ref(a->target_datatype);
    MPIR_async_handoff_forget_push(a);
}

static void set_target(struct rma_handoff *a, int target_rank, MPI_Aint target_disp,
                       MPI_Aint target_count, MPI_Datatype target_datatype)
{
    a->target_rank = target_rank;
    a->target_disp = target_disp;
    a->target_count = target_count;
    a->target_datatype = target_datatype;
}

int MPIDI_rma_handoff_put(const void *origin_addr, MPI_Aint origin_count,
                          MPI_Datatype origin_datatype, int target_rank, MPI_Aint target_disp,
                          MPI_Aint target_count, MPI_Datatype target_datatype, MPIR_Win * win)
{
    struct rma_handoff *a;
    int mpi_errno = new_task(issue_put, win, &a);
    if (mpi_errno == MPI_SUCCESS) {
        a->origin_addr = origin_addr;
        a->origin_count = origin_count;
        a->origin_datatype = origin_datatype;
        set_target(a, target_rank, target_disp, target_count, target_datatype);
        push_task(a);
    }
    return mpi_errno;
}

int MPIDI_rma_handoff_get(void *origin_addr, MPI_Aint origin_count,
                          MPI_Datatype origin_datatype, int target_rank, MPI_Aint target_disp,
                          MPI_Aint target_count, MPI_Datatype target_datatype, MPIR_Win * win)
{
    struct rma_handoff *a;
    int mpi_errno = new_task(issue_get, win, &a);
    if (mpi_errno == MPI_SUCCESS) {
        a->origin_addr = origin_addr;
        a->origin_count = origin_count;
        a->origin_datatype = origin_datatype;
        set_target(a, target_rank, target_disp, target_count, target_datatype);
        push_task(a);
    }
    return mpi_errno;
}

int MPIDI_rma_handoff_accumulate(const void *origin_addr, MPI_Aint origin_count,
                                 MPI_Datatype origin_datatype, int target_rank,
                                 MPI_Aint target_disp, MPI_Aint target_count,
                                 MPI_Datatype target_datatype, MPI_Op op, MPIR_Win * win)
{
    struct rma_handoff *a;
    int mpi_errno = new_task(issue_accumulate, win, &a);
    if (mpi_errno == MPI_SUCCESS) {
        a->origin_addr = origin_addr;
        a->origin_count = origin_count;
        a->origin_datatype = origin_datatype;
        set_target(a, target_rank, target_disp, target_count, target_datatype);
        a->op = op;
        push_task(a);
    }
    return mpi_errno;
}

int MPIDI_rma_handoff_get_accumulate(const void *origin_addr, MPI_Aint origin_count,
                                     MPI_Datatype origin_datatype, void *result_addr,
                                     MPI_Aint result_count, MPI_Datatype result_datatype,
                                     int target_rank, MPI_Aint target_disp,
                                     MPI_Aint target_count, MPI_Datatype target_datatype,
                                     MPI_Op op, MPIR_Win * win)
{
    struct rma_handoff *a;
    int mpi_errno = new_task(issue_get_accumulate, win, &a);
    if (mpi_errno == MPI_SUCCESS) {
        a->origin_addr = origin_addr;
        a->origin_count = origin_count;
        a->origin_datatype = origin_datatype;
        a->result_addr = result_addr;
        a->result_count = result_count;
        a->result_datatype = result_datatype;
        set_target(a, target_rank, target_disp, target_count, target_datatype);
        a->op = op;
        push_task(a);
    }
    return mpi_errno;
}

int MPIDI_rma_handoff_fetch_and_op(const void *origin_addr, void *result_addr,
                                   MPI_Datatype datatype, int target_rank, MPI_Aint target_disp,
                                   MPI_Op op, MPIR_Win * win)
{
    struct rma_handoff *a;
    int mpi_errno = new_task(issue_fetch_and_op, win, &a);
    if (mpi_errno == MPI_SUCCESS) {
        a->origin_addr = origin_addr;
        a->origin_datatype = datatype;
        a->result_addr = result_addr;
        a->target_rank = target_rank;
        a->target_disp = target_disp;
        a->op = op;
        push_task(a);
    }
    return mpi_errno;
}

int MPIDI_rma_handoff_compare_and_swap(const void *origin_addr, const void *compare_addr,
                                       void *result_addr, MPI_Datatype datatype,
                                       int target_rank, MPI_Aint target_disp, MPIR_Win * win)
{
    struct rma_handoff *a;
    int mpi_errno = new_task(issue_compare_and_swap, win, &a);
    if (mpi_errno == MPI_SUCCESS) {
        a->origin_addr = origin_addr;
        a->origin_datatype = datatype;
        a->compare_addr = compare_addr;
        a->result_addr = result_addr;
        a->target_rank = target_rank;
        a->target_disp = target_disp;
        push_task(a);
    }
    return mpi_errno;
}

/* ---- synchronization ---- */

int MPIDI_rma_handoff_take_error(MPIR_Win * win)
{
    int mpi_errno = MPIDI_WIN(win, handoff_errno);
    MPIDI_WIN(win, handoff_errno) = MPI_SUCCESS;
    return mpi_errno;
}

int MPIDI_rma_handoff_wait_issued(MPIR_Win * win)
{
    MPIR_async_handoff_wait_issued();
    return MPIDI_rma_handoff_take_error(win);
}
