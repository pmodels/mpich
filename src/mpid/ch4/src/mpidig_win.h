/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MPIDIG_WIN_H_INCLUDED
#define MPIDIG_WIN_H_INCLUDED

#include "ch4_types.h"

/*
=== BEGIN_MPI_T_CVAR_INFO_BLOCK ===

cvars:
    - name        : MPIR_CVAR_CH4_RMA_MEM_EFFICIENT
      category    : CH4
      type        : boolean
      default     : false
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_GROUP_EQ
      description : >-
        If true, memory-saving mode is on, per-target object is released
        at the epoch end call.
        If false, performance-efficient mode is on, all allocated target
        objects are cached and freed at win_finalize.

    - name        : MPIR_CVAR_CH4_RMA_ENABLE_DYNAMIC_AM_PROGRESS
      category    : CH4
      type        : boolean
      default     : false
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        If true, allows RMA synchronization calls to dynamically reduce the frequency
        of internal progress polling for incoming RMA active messages received on
        the target process. The RMA synchronization call initially polls progress
        with a low frequency (defined by MPIR_CVAR_CH4_RMA_AM_PROGRESS_LOW_FREQ_INTERVAL)
        to reduce synchronization overhead. Once any RMA active message has been
        received, it will always poll progress once at every synchronization call
        to ensure prompt target-side progress.
        Effective only for passive target synchronization MPI_Win_flush{_all}
        and MPI_Win_flush_local{_all}.

    - name        : MPIR_CVAR_CH4_RMA_AM_PROGRESS_INTERVAL
      category    : CH4
      type        : int
      default     : 1
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Specifies a static interval of progress polling for incoming RMA active messages
        received on the target process.
        Effective only for passive-target synchronization MPI_Win_flush{_all} and
        MPI_Win_flush_local{_all}. Interval indicates the number of performed
        flush calls before polling. It is counted globally across all windows.
        Invalid when MPIR_CVAR_CH4_RMA_ENABLE_DYNAMIC_AM_PROGRESS is true.

    - name        : MPIR_CVAR_CH4_RMA_AM_PROGRESS_LOW_FREQ_INTERVAL
      category    : CH4
      type        : int
      default     : 100
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Specifies the interval of progress polling with low frequency for
        incoming RMA active message received on the target process.
        Effective only for passive-target synchronization MPI_Win_flush{_all} and
        MPI_Win_flush_local{_all}. Interval indicates the number of performed
        flush calls before polling. It is counted globally across all windows.
        Used when MPIR_CVAR_CH4_RMA_ENABLE_DYNAMIC_AM_PROGRESS is true.

=== END_MPI_T_CVAR_INFO_BLOCK ===
*/

extern MPIR_T_pvar_timer_t PVAR_TIMER_rma_winlock_getlocallock ATTRIBUTE((unused));
extern MPIR_T_pvar_timer_t PVAR_TIMER_rma_wincreate_allgather ATTRIBUTE((unused));
extern MPIR_T_pvar_timer_t PVAR_TIMER_rma_amhdr_set ATTRIBUTE((unused));

/* ---- netmod and shm completion of RMA operations ---- */

/* which rma_*_cmpl_hook to test */
enum MPIDIG_rma_cmpl_kind {
    MPIDIG_RMA_CMPL_WIN,
    MPIDIG_RMA_CMPL_WIN_LOCAL,
    MPIDIG_RMA_CMPL_TARGET,
    MPIDIG_RMA_CMPL_TARGET_LOCAL,
};

/* The netmod and the shm hook of one completion, tested until both are done */
struct MPIDIG_rma_cmpl {
    enum MPIDIG_rma_cmpl_kind kind;
    int rank;                   /* the target, for the TARGET kinds */
    struct MPIDI_rma_cmpl nm;
    struct MPIDI_rma_cmpl shm;
};

MPL_STATIC_INLINE_PREFIX void MPIDIG_rma_cmpl_init(struct MPIDIG_rma_cmpl *cmpl,
                                                   enum MPIDIG_rma_cmpl_kind kind, int rank)
{
    cmpl->kind = kind;
    cmpl->rank = rank;
    cmpl->nm.done = false;
    cmpl->nm.req = NULL;
#ifndef MPIDI_CH4_DIRECT_NETMOD
    cmpl->shm.done = false;
#else
    cmpl->shm.done = true;
#endif
    cmpl->shm.req = NULL;
}

/* Tests the hooks that are not done yet, once; called with the window's vci lock held */
MPL_STATIC_INLINE_PREFIX int MPIDIG_rma_cmpl_test(MPIR_Win * win, struct MPIDIG_rma_cmpl *cmpl,
                                                  bool * done)
{
    int mpi_errno = MPI_SUCCESS;
    int rank = cmpl->rank;

    if (!cmpl->nm.done) {
        switch (cmpl->kind) {
            case MPIDIG_RMA_CMPL_WIN:
                mpi_errno = MPIDI_NM_rma_win_cmpl_hook(win, &cmpl->nm);
                break;
            case MPIDIG_RMA_CMPL_WIN_LOCAL:
                mpi_errno = MPIDI_NM_rma_win_local_cmpl_hook(win, &cmpl->nm);
                break;
            case MPIDIG_RMA_CMPL_TARGET:
                mpi_errno = MPIDI_NM_rma_target_cmpl_hook(rank, win, &cmpl->nm);
                break;
            case MPIDIG_RMA_CMPL_TARGET_LOCAL:
                mpi_errno = MPIDI_NM_rma_target_local_cmpl_hook(rank, win, &cmpl->nm);
                break;
        }
        MPIR_ERR_CHECK(mpi_errno);
    }
#ifndef MPIDI_CH4_DIRECT_NETMOD
    if (!cmpl->shm.done) {
        switch (cmpl->kind) {
            case MPIDIG_RMA_CMPL_WIN:
                mpi_errno = MPIDI_SHM_rma_win_cmpl_hook(win, &cmpl->shm);
                break;
            case MPIDIG_RMA_CMPL_WIN_LOCAL:
                mpi_errno = MPIDI_SHM_rma_win_local_cmpl_hook(win, &cmpl->shm);
                break;
            case MPIDIG_RMA_CMPL_TARGET:
                mpi_errno = MPIDI_SHM_rma_target_cmpl_hook(rank, win, &cmpl->shm);
                break;
            case MPIDIG_RMA_CMPL_TARGET_LOCAL:
                mpi_errno = MPIDI_SHM_rma_target_local_cmpl_hook(rank, win, &cmpl->shm);
                break;
        }
        MPIR_ERR_CHECK(mpi_errno);
    }
#endif
    *done = cmpl->nm.done && cmpl->shm.done;

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Tests the hooks until both are done, polling progress on vci in between; called with the
 * vci lock held */
MPL_STATIC_INLINE_PREFIX int MPIDIG_rma_cmpl_wait(MPIR_Win * win, enum MPIDIG_rma_cmpl_kind kind,
                                                  int rank, int vci)
{
    int mpi_errno = MPI_SUCCESS;
    struct MPIDIG_rma_cmpl cmpl;
    bool done;

    MPIDIG_rma_cmpl_init(&cmpl, kind, rank);
    mpi_errno = MPIDIG_rma_cmpl_test(win, &cmpl, &done);
    MPIR_ERR_CHECK(mpi_errno);
    while (!done) {
        mpi_errno = MPIDI_progress_test_vci(vci);
        MPIR_ERR_CHECK(mpi_errno);
        MPID_THREAD_CS_YIELD(GLOBAL, MPIR_THREAD_GLOBAL_ALLFUNC_MUTEX);
        MPID_THREAD_VCI_YIELD(vci);

        mpi_errno = MPIDIG_rma_cmpl_test(win, &cmpl, &done);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDIG_RMA_Init_sync_pvars(void);
int MPIDIG_mpi_win_set_info(MPIR_Win * win, MPIR_Info * info);
int MPIDIG_mpi_win_get_info(MPIR_Win * win, MPIR_Info ** info_p_p);
int MPIDIG_mpi_win_free(MPIR_Win ** win_ptr);
int MPIDIG_mpi_win_create(void *base, MPI_Aint length, int disp_unit, MPIR_Info * info,
                          MPIR_Comm * comm_ptr, MPIR_Win ** win_ptr);
int MPIDIG_mpi_win_attach(MPIR_Win * win, void *base, MPI_Aint size);
int MPIDIG_mpi_win_allocate_shared(MPI_Aint size, int disp_unit, MPIR_Info * info_ptr,
                                   MPIR_Comm * comm_ptr, void **base_ptr, MPIR_Win ** win_ptr);
int MPIDIG_mpi_win_detach(MPIR_Win * win, const void *base);
int MPIDIG_mpi_win_allocate(MPI_Aint size, int disp_unit, MPIR_Info * info,
                            MPIR_Comm * comm, void *baseptr, MPIR_Win ** win_ptr);
int MPIDIG_mpi_win_create_dynamic(MPIR_Info * info, MPIR_Comm * comm, MPIR_Win ** win_ptr);

MPL_STATIC_INLINE_PREFIX int MPIDIG_fill_ranks_in_win_grp(MPIR_Win * win_ptr,
                                                          MPIR_Group * group_ptr,
                                                          int *ranks_in_win_grp)
{
    int mpi_errno = MPI_SUCCESS;
    int i, *ranks_in_grp = NULL;
    MPIR_Group *win_grp_ptr;

    MPIR_FUNC_ENTER;

    ranks_in_grp = (int *) MPL_malloc(group_ptr->size * sizeof(int), MPL_MEM_RMA);
    MPIR_Assert(ranks_in_grp);
    for (i = 0; i < group_ptr->size; i++)
        ranks_in_grp[i] = i;

    mpi_errno = MPIR_Comm_group_impl(win_ptr->comm_ptr, &win_grp_ptr);
    MPIR_ERR_CHECK(mpi_errno);

    mpi_errno = MPIR_Group_translate_ranks_impl(group_ptr, group_ptr->size,
                                                ranks_in_grp, win_grp_ptr, ranks_in_win_grp);
    MPIR_ERR_CHECK(mpi_errno);

    mpi_errno = MPIR_Group_free_impl(win_grp_ptr);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPL_free(ranks_in_grp);

    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX bool MPIDIG_win_check_group_posted(MPIR_Win * win,
                                                            const int *ranks_in_win_grp,
                                                            int grp_size)
{
    volatile bool *posted = MPIDIG_WIN(win, sync).pw.posted;
    if (posted == NULL)
        return grp_size == 0;

    for (int i = 0; i < grp_size; i++) {
        if (!posted[ranks_in_win_grp[i]])
            return false;
    }
    return true;
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_start(MPIR_Group * group, int assert, MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;
    int *ranks_in_win_grp = NULL;
    MPIR_FUNC_ENTER;

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);

    MPIDIG_ACCESS_EPOCH_CHECK_NONE(win, mpi_errno, goto fn_fail);

    MPIR_Group_add_ref(group);
    if (assert & MPI_MODE_NOCHECK) {
        goto no_check;
    }

    ranks_in_win_grp = (int *) MPL_malloc(sizeof(int) * group->size, MPL_MEM_RMA);
    MPIR_Assert(ranks_in_win_grp);

    mpi_errno = MPIDIG_fill_ranks_in_win_grp(win, group, ranks_in_win_grp);
    MPIR_ERR_CHECK(mpi_errno);

    MPIDIU_PROGRESS_WHILE(!MPIDIG_win_check_group_posted(win, ranks_in_win_grp, group->size), vci);
    for (int i = 0; i < group->size; i++)
        MPIDIG_WIN(win, sync).pw.posted[ranks_in_win_grp[i]] = false;

  no_check:
    MPIR_ERR_CHKANDJUMP((MPIDIG_WIN(win, sync).sc.group != NULL),
                        mpi_errno, MPI_ERR_GROUP, "**group");
    MPIDIG_WIN(win, sync).sc.group = group;
    MPIDIG_WIN(win, sync).access_epoch_type = MPIDIG_EPOTYPE_START;

  fn_exit:
    MPL_free(ranks_in_win_grp);
    MPID_THREAD_VCI_EXIT(vci);
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_complete(MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDIG_win_cntrl_msg_t msg;
    int win_grp_idx, peer;
    MPIR_Group *group;
    int *ranks_in_win_grp = NULL;
    int need_unlock = 0;

    MPIR_FUNC_ENTER;

    MPIDIG_ACCESS_EPOCH_CHECK(win, MPIDIG_EPOTYPE_START, mpi_errno, return mpi_errno);

    group = MPIDIG_WIN(win, sync).sc.group;
    MPIR_Assert(group != NULL);

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    need_unlock = 1;

    /* Ensure op completion in netmod and shmmod */
    mpi_errno = MPIDIG_rma_cmpl_wait(win, MPIDIG_RMA_CMPL_WIN, -1, vci);
    MPIR_ERR_CHECK(mpi_errno);

    msg.win_id = MPIDIG_WIN(win, win_id);
    msg.origin_rank = win->comm_ptr->rank;

    /* Ensure completion of AM operations */
    ranks_in_win_grp = (int *) MPL_malloc(sizeof(int) * group->size, MPL_MEM_RMA);
    MPIR_Assert(ranks_in_win_grp);

    mpi_errno = MPIDIG_fill_ranks_in_win_grp(win, group, ranks_in_win_grp);
    MPIR_ERR_CHECK(mpi_errno);

    /* FIXME: now we simply set per-target counters for PSCW, can it be optimized ? */
    MPIDIU_PROGRESS_DO_WHILE(!MPIDIG_win_check_group_local_completed
                             (win, ranks_in_win_grp, group->size), vci);

    for (win_grp_idx = 0; win_grp_idx < group->size; ++win_grp_idx) {
        peer = ranks_in_win_grp[win_grp_idx];

        int vci_target = MPIDI_WIN_TARGET_VCI(win, peer);
        CH4_CALL(am_send_hdr
                 (peer, win->comm_ptr, MPIDIG_WIN_COMPLETE, &msg, sizeof(msg), vci, vci_target),
                 MPIDI_rank_is_local(peer, win->comm_ptr), mpi_errno);
        if (mpi_errno != MPI_SUCCESS)
            MPIR_ERR_SETANDSTMT(mpi_errno, MPI_ERR_RMA_SYNC, goto fn_fail, "**rmasync");
    }

    /* In performance-efficient mode, all allocated targets are freed at win_finalize. */
    if (MPIR_CVAR_CH4_RMA_MEM_EFFICIENT)
        MPIDIG_win_target_cleanall(win);
    MPIDIG_WIN(win, sync).access_epoch_type = MPIDIG_EPOTYPE_NONE;
    MPIR_Group_release(MPIDIG_WIN(win, sync).sc.group);
    MPIDIG_WIN(win, sync).sc.group = NULL;

  fn_exit:
    MPL_free(ranks_in_win_grp);

    if (need_unlock) {
        MPID_THREAD_VCI_EXIT(vci);
    }
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_post(MPIR_Group * group, int assert, MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDIG_win_cntrl_msg_t msg;
    int win_grp_idx, peer;
    int *ranks_in_win_grp = NULL;

    MPIR_FUNC_ENTER;
    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);

    MPIDIG_EXPOSURE_EPOCH_CHECK_NONE(win, mpi_errno, goto fn_fail);

    MPIR_Group_add_ref(group);
    MPIR_ERR_CHKANDJUMP((MPIDIG_WIN(win, sync).pw.group != NULL),
                        mpi_errno, MPI_ERR_GROUP, "**group");

    MPIDIG_WIN(win, sync).pw.group = group;
    MPIR_Assert(group != NULL);
    if (assert & MPI_MODE_NOCHECK) {
        goto no_check;
    }

    msg.win_id = MPIDIG_WIN(win, win_id);
    msg.origin_rank = win->comm_ptr->rank;

    ranks_in_win_grp = (int *) MPL_malloc(sizeof(int) * group->size, MPL_MEM_RMA);
    MPIR_Assert(ranks_in_win_grp);

    mpi_errno = MPIDIG_fill_ranks_in_win_grp(win, group, ranks_in_win_grp);
    MPIR_ERR_CHECK(mpi_errno);

    for (win_grp_idx = 0; win_grp_idx < group->size; ++win_grp_idx) {
        peer = ranks_in_win_grp[win_grp_idx];
        int vci_target = MPIDI_WIN_TARGET_VCI(win, peer);
        CH4_CALL(am_send_hdr
                 (peer, win->comm_ptr, MPIDIG_WIN_POST, &msg, sizeof(msg), vci, vci_target),
                 MPIDI_rank_is_local(peer, win->comm_ptr), mpi_errno);
        if (mpi_errno != MPI_SUCCESS)
            MPIR_ERR_SETANDSTMT(mpi_errno, MPI_ERR_RMA_SYNC, goto fn_fail, "**rmasync");
    }

  no_check:
    MPIDIG_WIN(win, sync).exposure_epoch_type = MPIDIG_EPOTYPE_POST;
  fn_exit:
    MPL_free(ranks_in_win_grp);

    MPID_THREAD_VCI_EXIT(vci);
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_wait(MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Group *group;

    MPIR_FUNC_ENTER;
    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);

    MPIDIG_EXPOSURE_EPOCH_CHECK(win, MPIDIG_EPOTYPE_POST, mpi_errno, goto fn_fail);
    group = MPIDIG_WIN(win, sync).pw.group;
    MPIDIU_PROGRESS_WHILE(group->size != (int) MPIDIG_WIN(win, sync).sc.count, vci);

    MPIDIG_WIN(win, sync).sc.count = 0;
    MPIDIG_WIN(win, sync).pw.group = NULL;
    MPIR_Group_release(group);
    MPIDIG_WIN(win, sync).exposure_epoch_type = MPIDIG_EPOTYPE_NONE;

  fn_exit:
    MPID_THREAD_VCI_EXIT(vci);
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_test(MPIR_Win * win, int *flag)
{
    int mpi_errno = MPI_SUCCESS;

    MPIR_FUNC_ENTER;
#if MPICH_THREAD_GRANULARITY == MPICH_THREAD_GRANULARITY__VCI
    int vci = MPIDI_WIN(win, am_vci);
#endif
    MPID_THREAD_VCI_ENTER(vci);

    MPIDIG_EXPOSURE_EPOCH_CHECK(win, MPIDIG_EPOTYPE_POST, mpi_errno, goto fn_fail);

    MPIR_Group *group;
    group = MPIDIG_WIN(win, sync).pw.group;

    if (group->size == (int) MPIDIG_WIN(win, sync).sc.count) {
        MPIDIG_WIN(win, sync).sc.count = 0;
        MPIDIG_WIN(win, sync).pw.group = NULL;
        *flag = 1;
        MPIR_Group_release(group);
        MPIDIG_WIN(win, sync).exposure_epoch_type = MPIDIG_EPOTYPE_NONE;
    } else {
        MPID_THREAD_VCI_EXIT(vci);
        mpi_errno = MPID_Progress_test(NULL);
        MPID_THREAD_VCI_ENTER(vci);
        *flag = 0;
    }

  fn_exit:
    MPID_THREAD_VCI_EXIT(vci);
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_lock(int lock_type, int rank, int assert,
                                                 MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;
    unsigned locked;

    MPIR_FUNC_ENTER;
    int vci = MPIDI_WIN(win, am_vci);
    int vci_target = MPIDI_WIN_TARGET_VCI(win, rank);
    MPID_THREAD_VCI_ENTER(vci);

    MPIDIG_LOCK_EPOCH_CHECK_NONE(win, rank, mpi_errno, goto fn_fail);

    MPIDIG_win_target_t *target_ptr = MPIDIG_win_target_get(win, rank);

    MPIDIG_win_target_sync_lock_t *slock = &target_ptr->sync.lock;
    MPIR_Assert(slock->locked == 0);
    if (assert & MPI_MODE_NOCHECK) {
        target_ptr->sync.assert_mode |= MPI_MODE_NOCHECK;
        slock->locked = 1;
        goto no_check;
    }

    MPIDIG_win_cntrl_msg_t msg;
    msg.win_id = MPIDIG_WIN(win, win_id);
    msg.origin_rank = win->comm_ptr->rank;
    msg.lock_type = lock_type;

    locked = slock->locked + 1;
    CH4_CALL(am_send_hdr(rank, win->comm_ptr, MPIDIG_WIN_LOCK, &msg, sizeof(msg), vci, vci_target),
             MPIDI_rank_is_local(rank, win->comm_ptr), mpi_errno);

    if (mpi_errno != MPI_SUCCESS)
        MPIR_ERR_SETANDSTMT(mpi_errno, MPI_ERR_RMA_SYNC, goto fn_fail, "**rmasync");

    MPIDIU_PROGRESS_WHILE(slock->locked != locked, vci);
  no_check:
    target_ptr->sync.access_epoch_type = MPIDIG_EPOTYPE_LOCK;

    MPIDIG_WIN(win, sync).access_epoch_type = MPIDIG_EPOTYPE_LOCK;
    MPIDIG_WIN(win, sync).lock.count++;

  fn_exit:
    MPID_THREAD_VCI_EXIT(vci);
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* ---- passive-target synchronization, split into a start and a test ----
 *
 * MPI_Win_flush{,_local}{,_all} and MPI_Win_unlock{,_all} wait in stages: for the netmod
 * and shm completion hooks, then for the AM operations, then, to unlock, for the target's
 * ack. The start checks the epoch; each test advances the stages as far as they go without
 * blocking. A blocking call tests with progress in between (MPIDIG_win_sync_run); the
 * async progress thread runs a handed-off call with one test per progress pass. Start and
 * test are called with the window's vci lock held. */

enum MPIDIG_win_sync_op {
    MPIDIG_WIN_SYNC_FLUSH,
    MPIDIG_WIN_SYNC_FLUSH_LOCAL,
    MPIDIG_WIN_SYNC_FLUSH_ALL,
    MPIDIG_WIN_SYNC_FLUSH_LOCAL_ALL,
    MPIDIG_WIN_SYNC_UNLOCK,
    MPIDIG_WIN_SYNC_UNLOCK_ALL,
};

enum MPIDIG_win_sync_stage {
    MPIDIG_WIN_SYNC_STAGE_CMPL, /* the netmod and shm completion hooks */
    MPIDIG_WIN_SYNC_STAGE_AM,   /* the AM operations */
    MPIDIG_WIN_SYNC_STAGE_UNLOCK,       /* unlock: the target's ack */
};

struct MPIDIG_win_sync_call {
    enum MPIDIG_win_sync_op op;
    enum MPIDIG_win_sync_stage stage;
    MPIR_Win *win;
    int rank;
    MPIDIG_win_target_t *target_ptr;    /* flush, flush_local and unlock */
    /* flush kinds: one more progress pass once the AM operations are done, to handle
     * remote AM (MPIDIG_rma_need_poll_am) */
    int poll_once;
    bool poll_first;            /* unlock kinds: one progress pass before the AM check */
    unsigned unlocked;          /* unlock: the lock count once the target acks */
    struct MPIDIG_rma_cmpl cmpl;
};

MPL_STATIC_INLINE_PREFIX int MPIDIG_win_sync_start(struct MPIDIG_win_sync_call *s,
                                                   enum MPIDIG_win_sync_op op, int rank,
                                                   MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDIG_win_target_t *target_ptr = NULL;
    enum MPIDIG_rma_cmpl_kind kind = MPIDIG_RMA_CMPL_WIN;

    s->op = op;
    s->stage = MPIDIG_WIN_SYNC_STAGE_CMPL;
    s->win = win;
    s->rank = rank;
    s->poll_once = 0;
    s->poll_first = false;

    switch (op) {
        case MPIDIG_WIN_SYNC_FLUSH:
        case MPIDIG_WIN_SYNC_FLUSH_LOCAL:
            /* Check window lock epoch. */
            MPIDIG_EPOCH_CHECK_PASSIVE(win, mpi_errno, goto fn_fail);
            kind = (op == MPIDIG_WIN_SYNC_FLUSH) ? MPIDIG_RMA_CMPL_TARGET :
                MPIDIG_RMA_CMPL_TARGET_LOCAL;
            /* If target object is not created (e.g., when all operations issued
             * to the target were via shm and in lockall), we also need trigger
             * progress once to handle remote AM. */
            target_ptr = MPIDIG_win_target_find(win, rank);
            if (target_ptr) {
                if (MPIDIG_WIN(win, sync).access_epoch_type == MPIDIG_EPOTYPE_LOCK)
                    MPIDIG_EPOCH_CHECK_TARGET_LOCK(target_ptr, mpi_errno, goto fn_fail);
            }
            s->poll_once = MPIDIG_rma_need_poll_am()? 1 : 0;
            break;
        case MPIDIG_WIN_SYNC_FLUSH_ALL:
        case MPIDIG_WIN_SYNC_FLUSH_LOCAL_ALL:
            MPIDIG_EPOCH_CHECK_PASSIVE(win, mpi_errno, goto fn_fail);
            kind = (op == MPIDIG_WIN_SYNC_FLUSH_ALL) ? MPIDIG_RMA_CMPL_WIN :
                MPIDIG_RMA_CMPL_WIN_LOCAL;
            /* FIXME: now we simply set per-target counters for lockall in case
             * user flushes per target, but this should be optimized. */
            s->poll_once = MPIDIG_rma_need_poll_am()? 1 : 0;
            break;
        case MPIDIG_WIN_SYNC_UNLOCK:
            /* Check window lock epoch. */
            MPIDIG_ACCESS_EPOCH_CHECK(win, MPIDIG_EPOTYPE_LOCK, mpi_errno, goto fn_fail);
            kind = MPIDIG_RMA_CMPL_TARGET;
            target_ptr = MPIDIG_win_target_find(win, rank);
            MPIR_Assert(target_ptr);
            /* Check per-target lock epoch */
            MPIDIG_EPOCH_CHECK_TARGET_LOCK(target_ptr, mpi_errno, goto fn_fail);
            /* NOTE: lock blocking waits till granted */
            MPIR_Assert(target_ptr->sync.lock.locked == 1);
            s->poll_first = true;
            break;
        case MPIDIG_WIN_SYNC_UNLOCK_ALL:
            MPIDIG_ACCESS_EPOCH_CHECK(win, MPIDIG_EPOTYPE_LOCK_ALL, mpi_errno, goto fn_fail);
            /* NOTE: lockall blocking waits till all locks granted */
            MPIR_Assert(MPIDIG_WIN(win, sync).lockall.allLocked == win->comm_ptr->local_size);
            s->poll_first = true;
            break;
    }
    s->target_ptr = target_ptr;
    MPIDIG_rma_cmpl_init(&s->cmpl, kind, rank);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Whether the AM operations the call waits for are complete */
MPL_STATIC_INLINE_PREFIX bool MPIDIG_win_sync_am_done(struct MPIDIG_win_sync_call *s)
{
    MPIR_Win *win = s->win;
    MPIDIG_win_target_t *target_ptr = s->target_ptr;

    switch (s->op) {
        case MPIDIG_WIN_SYNC_FLUSH:
            return !((target_ptr && (MPIR_cc_get(target_ptr->remote_cmpl_cnts) != 0 ||
                                     MPIR_cc_get(target_ptr->remote_acc_cmpl_cnts) != 0)) ||
                     s->poll_once-- > 0);
        case MPIDIG_WIN_SYNC_FLUSH_LOCAL:
            return !((target_ptr && MPIR_cc_get(target_ptr->local_cmpl_cnts) != 0) ||
                     s->poll_once-- > 0);
        case MPIDIG_WIN_SYNC_FLUSH_ALL:
            return !(!MPIDIG_win_check_all_targets_remote_completed(win) || s->poll_once-- > 0);
        case MPIDIG_WIN_SYNC_FLUSH_LOCAL_ALL:
            return !(!MPIDIG_win_check_all_targets_local_completed(win) || s->poll_once-- > 0);
        case MPIDIG_WIN_SYNC_UNLOCK:
            return !(MPIR_cc_get(target_ptr->remote_cmpl_cnts) != 0 ||
                     MPIR_cc_get(target_ptr->remote_acc_cmpl_cnts) != 0);
        case MPIDIG_WIN_SYNC_UNLOCK_ALL:
            return MPIDIG_win_check_all_targets_remote_completed(win);
    }
    return true;
}

/* Unlock: sends the unlock message(s), or with MPI_MODE_NOCHECK releases the lock at once
 * (*sent stays false) */
MPL_STATIC_INLINE_PREFIX int MPIDIG_win_sync_send_unlock(struct MPIDIG_win_sync_call *s,
                                                         bool * sent)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Win *win = s->win;
    int rank = s->rank;
    int vci = MPIDI_WIN(win, am_vci);

    *sent = false;
    if (s->op == MPIDIG_WIN_SYNC_UNLOCK) {
        MPIDIG_win_target_t *target_ptr = s->target_ptr;
        MPIDIG_win_cntrl_msg_t msg;

        if (target_ptr->sync.assert_mode & MPI_MODE_NOCHECK) {
            target_ptr->sync.lock.locked = 0;
            goto fn_exit;
        }

        msg.win_id = MPIDIG_WIN(win, win_id);
        msg.origin_rank = win->comm_ptr->rank;
        s->unlocked = target_ptr->sync.lock.locked - 1;

        int vci_target = MPIDI_WIN_TARGET_VCI(win, rank);
        CH4_CALL(am_send_hdr
                 (rank, win->comm_ptr, MPIDIG_WIN_UNLOCK, &msg, sizeof(msg), vci, vci_target),
                 MPIDI_rank_is_local(rank, win->comm_ptr), mpi_errno);
        if (mpi_errno != MPI_SUCCESS)
            MPIR_ERR_SETANDSTMT(mpi_errno, MPI_ERR_RMA_SYNC, goto fn_fail, "**rmasync");
    } else {
        if (MPIDIG_WIN(win, sync).assert_mode & MPI_MODE_NOCHECK) {
            MPIDIG_WIN(win, sync).lockall.allLocked = 0;
            goto fn_exit;
        }
        for (int i = 0; i < win->comm_ptr->local_size; i++) {
            MPIDIG_win_cntrl_msg_t msg;
            msg.win_id = MPIDIG_WIN(win, win_id);
            msg.origin_rank = win->comm_ptr->rank;

            int vci_target = MPIDI_WIN_TARGET_VCI(win, i);
            CH4_CALL(am_send_hdr
                     (i, win->comm_ptr, MPIDIG_WIN_UNLOCKALL, &msg, sizeof(msg), vci, vci_target),
                     MPIDI_rank_is_local(i, win->comm_ptr), mpi_errno);
            if (mpi_errno != MPI_SUCCESS)
                MPIR_ERR_SETANDSTMT(mpi_errno, MPI_ERR_RMA_SYNC, goto fn_fail, "**rmasync");
        }
    }
    *sent = true;

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Unlock: closes the epoch once the lock is released */
MPL_STATIC_INLINE_PREFIX void MPIDIG_win_sync_close_epoch(struct MPIDIG_win_sync_call *s)
{
    MPIR_Win *win = s->win;

    if (s->op == MPIDIG_WIN_SYNC_UNLOCK) {
        /* In performance-efficient mode, all allocated targets are freed at win_finalize. */
        if (MPIR_CVAR_CH4_RMA_MEM_EFFICIENT)
            MPIDIG_win_target_delete(win, s->target_ptr);

        MPIR_Assert(MPIDIG_WIN(win, sync).lock.count > 0);
        MPIDIG_WIN(win, sync).lock.count--;

        /* Reset window epoch only when all per-target lock epochs are closed. */
        if (MPIDIG_WIN(win, sync).lock.count == 0) {
            MPIDIG_WIN(win, sync).access_epoch_type = MPIDIG_EPOTYPE_NONE;
        }
    } else {
        /* In performance-efficient mode, all allocated targets are freed at win_finalize. */
        if (MPIR_CVAR_CH4_RMA_MEM_EFFICIENT)
            MPIDIG_win_target_cleanall(win);
        MPIDIG_WIN(win, sync).access_epoch_type = MPIDIG_EPOTYPE_NONE;
        MPIDIG_WIN(win, sync).assert_mode = 0;
    }
}

/* Advances the stages as far as they go; *done once the call is complete */
MPL_STATIC_INLINE_PREFIX int MPIDIG_win_sync_test(struct MPIDIG_win_sync_call *s, bool * done)
{
    int mpi_errno = MPI_SUCCESS;
    bool is_unlock = (s->op == MPIDIG_WIN_SYNC_UNLOCK || s->op == MPIDIG_WIN_SYNC_UNLOCK_ALL);

    *done = false;
    if (s->stage == MPIDIG_WIN_SYNC_STAGE_CMPL) {
        /* Ensure op completion in netmod and shmmod */
        bool cmpl_done;
        mpi_errno = MPIDIG_rma_cmpl_test(s->win, &s->cmpl, &cmpl_done);
        MPIR_ERR_CHECK(mpi_errno);
        if (!cmpl_done) {
            goto fn_exit;
        }
        s->stage = MPIDIG_WIN_SYNC_STAGE_AM;
    }

    if (s->stage == MPIDIG_WIN_SYNC_STAGE_AM) {
        /* Ensure completion of AM operations */
        if (s->poll_first) {
            s->poll_first = false;
            goto fn_exit;
        }
        if (!MPIDIG_win_sync_am_done(s)) {
            goto fn_exit;
        }
        if (!is_unlock) {
            *done = true;
            goto fn_exit;
        }

        bool sent;
        mpi_errno = MPIDIG_win_sync_send_unlock(s, &sent);
        MPIR_ERR_CHECK(mpi_errno);
        if (sent) {
            s->stage = MPIDIG_WIN_SYNC_STAGE_UNLOCK;
            goto fn_exit;
        }
    } else {
        MPIR_Assert(s->stage == MPIDIG_WIN_SYNC_STAGE_UNLOCK);
        if (s->op == MPIDIG_WIN_SYNC_UNLOCK) {
            if (s->target_ptr->sync.lock.locked != s->unlocked) {
                goto fn_exit;
            }
        } else if (MPIDIG_WIN(s->win, sync).lockall.allLocked) {
            goto fn_exit;
        }
    }
    MPIDIG_win_sync_close_epoch(s);
    *done = true;

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Hands the call to the async progress thread, which runs it split (mpidig_win.c) */
int MPIDIG_win_sync_handoff(enum MPIDIG_win_sync_op op, int rank, MPIR_Win * win);

/* The blocking call: tests until done, polling progress on the window's vci in between */
MPL_STATIC_INLINE_PREFIX int MPIDIG_win_sync_run(enum MPIDIG_win_sync_op op, int rank,
                                                 MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;
    struct MPIDIG_win_sync_call s;
    bool done;
    MPIR_FUNC_ENTER;

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);

    mpi_errno = MPIDIG_win_sync_start(&s, op, rank, win);
    MPIR_ERR_CHECK(mpi_errno);

    mpi_errno = MPIDIG_win_sync_test(&s, &done);
    MPIR_ERR_CHECK(mpi_errno);
    while (!done) {
        mpi_errno = MPIDI_progress_test_vci(vci);
        MPIR_ERR_CHECK(mpi_errno);
        MPID_THREAD_CS_YIELD(GLOBAL, MPIR_THREAD_GLOBAL_ALLFUNC_MUTEX);
        MPID_THREAD_VCI_YIELD(vci);

        mpi_errno = MPIDIG_win_sync_test(&s, &done);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    MPID_THREAD_VCI_EXIT(vci);
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_unlock(int rank, MPIR_Win * win)
{
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_UNLOCK, rank, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_fence(int massert, MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;
    int need_unlock = 0;
    MPIR_FUNC_ENTER;

    MPIDIG_FENCE_EPOCH_CHECK(win, mpi_errno, goto fn_fail);

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    need_unlock = 1;

    /* Ensure op completion in netmod and shmmod */
    mpi_errno = MPIDIG_rma_cmpl_wait(win, MPIDIG_RMA_CMPL_WIN, -1, vci);
    MPIR_ERR_CHECK(mpi_errno);

    /* Ensure completion of AM operations */
    MPIDIU_PROGRESS_DO_WHILE(MPIR_cc_get(MPIDIG_WIN(win, local_cmpl_cnts)) != 0 ||
                             MPIR_cc_get(MPIDIG_WIN(win, remote_acc_cmpl_cnts)) != 0, vci);
    MPIDIG_EPOCH_FENCE_EVENT(win, massert);

    /*
     * We always make a barrier even if MPI_MODE_NOPRECEDE is specified.
     * This is necessary because we no longer defer executions of RMA ops
     * until synchronization calls as CH3 did. Otherwise, the code like
     * this won't work correctly (cf. f77/rma/wingetf)
     *
     * Rank 0                          Rank 1
     * ----                            ----
     * Store to local mem in window
     * MPI_Win_fence(MODE_NOPRECEDE)   MPI_Win_fence(MODE_NOPRECEDE)
     * MPI_Get(from rank 1)
     */
    /* MPIR_Barrier_impl's state is protected by ALLFUNC_MUTEX.
     * In VCI granularity, individual send/recv/wait operations will take
     * the VCI lock internally. */
    MPID_THREAD_VCI_EXIT(vci);
    need_unlock = 0;
    mpi_errno = MPIR_Barrier_impl(win->comm_ptr);

  fn_exit:
    if (need_unlock) {
        MPID_THREAD_VCI_EXIT(vci);
    }
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_win_shared_query_self(MPIR_Win * win, int rank, MPI_Aint * size,
                                                          int *disp_unit, void *baseptr)
{
    if (rank == win->comm_ptr->rank || (rank == MPI_PROC_NULL && win->comm_ptr->local_size == 1)) {
        *size = win->size;
        *disp_unit = win->disp_unit;
        *((void **) baseptr) = win->base;
    } else {
        *size = 0;
        *disp_unit = 0;
        *((void **) baseptr) = NULL;
    }
    return MPI_SUCCESS;
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_win_shared_query_part(MPIR_Win * win, int rank, MPI_Aint * size,
                                                          int *disp_unit, void *baseptr)
{
    if (rank == win->comm_ptr->rank) {
        *size = win->size;
        *disp_unit = win->disp_unit;
        *((void **) baseptr) = win->base;
    } else if (rank == MPI_PROC_NULL || !MPIDI_rank_is_local(rank, win->comm_ptr) ||
               MPIDIG_WIN(win, shared_table) == NULL) {
        *size = 0;
        *disp_unit = 0;
        *((void **) baseptr) = NULL;
    } else {
        /* find shm_rank in node_comm. Q: can we rely on MPIR_Get_intranode_rank(comm_ptr, rank)? */
        MPIR_Lpid lpid = MPIR_comm_rank_to_lpid(win->comm_ptr, rank);
        int shm_rank = MPIR_Group_lpid_to_rank(win->comm_ptr->node_comm->local_group, lpid);
        MPIR_Assert(shm_rank >= 0);

        MPIDIG_win_shared_info_t *shared_table = MPIDIG_WIN(win, shared_table);
        *size = shared_table[shm_rank].size;
        *disp_unit = shared_table[shm_rank].disp_unit;
        *(void **) baseptr = shared_table[shm_rank].shm_base_addr;
    }
    return MPI_SUCCESS;
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_shared_query(MPIR_Win * win, int rank, MPI_Aint * size,
                                                         int *disp_unit, void *baseptr)
{
    int mpi_errno = MPI_SUCCESS;
    int offset = rank;
    MPIDIG_win_shared_info_t *shared_table = MPIDIG_WIN(win, shared_table);

    MPIR_FUNC_ENTER;

    if (!shared_table || win->comm_ptr->node_comm == NULL) {
        mpi_errno = MPIDIG_win_shared_query_self(win, rank, size, disp_unit, baseptr);
        goto fn_exit;
    }

    bool whole_shared = (win->comm_ptr->local_size == win->comm_ptr->node_comm->local_size);
    if (!whole_shared) {
        mpi_errno = MPIDIG_win_shared_query_part(win, rank, size, disp_unit, baseptr);
        goto fn_exit;
    }

    /* When rank is MPI_PROC_NULL, return the memory region belonging the lowest
     * rank that specified size > 0*/
    if (rank == MPI_PROC_NULL) {
        /* Default, if no process has size > 0. */
        *size = 0;
        *disp_unit = 0;
        *((void **) baseptr) = NULL;

        for (offset = 0; offset < win->comm_ptr->local_size; offset++) {
            if (shared_table[offset].size > 0) {
                *size = shared_table[offset].size;
                *disp_unit = shared_table[offset].disp_unit;
                *((void **) baseptr) = shared_table[offset].shm_base_addr;
                break;
            }
        }
    } else {
        *size = shared_table[offset].size;
        *disp_unit = shared_table[offset].disp_unit;
        *(void **) baseptr = shared_table[offset].shm_base_addr;
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_flush(int rank, MPIR_Win * win)
{
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_FLUSH, rank, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_flush_local_all(MPIR_Win * win)
{
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_FLUSH_LOCAL_ALL, -1, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_unlock_all(MPIR_Win * win)
{
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_UNLOCK_ALL, -1, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_flush_local(int rank, MPIR_Win * win)
{
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_FLUSH_LOCAL, rank, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_sync(MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    MPIDIG_EPOCH_CHECK_PASSIVE(win, mpi_errno, goto fn_fail);
    MPL_atomic_read_write_barrier();

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_flush_all(MPIR_Win * win)
{
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_FLUSH_ALL, -1, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_lock_all(int assert, MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;

    MPIR_FUNC_ENTER;
    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);

    MPIDIG_ACCESS_EPOCH_CHECK_NONE(win, mpi_errno, goto fn_fail);

    MPIR_Assert(MPIDIG_WIN(win, sync).lockall.allLocked == 0);

    int size;
    size = win->comm_ptr->local_size;
    if (assert & MPI_MODE_NOCHECK) {
        MPIDIG_WIN(win, sync).assert_mode |= MPI_MODE_NOCHECK;
        MPIDIG_WIN(win, sync).lockall.allLocked = size;
        goto no_check;
    }

    int i;
    for (i = 0; i < size; i++) {
        MPIDIG_win_cntrl_msg_t msg;
        msg.win_id = MPIDIG_WIN(win, win_id);
        msg.origin_rank = win->comm_ptr->rank;
        msg.lock_type = MPI_LOCK_SHARED;

        int vci_target = MPIDI_WIN_TARGET_VCI(win, i);
        CH4_CALL(am_send_hdr
                 (i, win->comm_ptr, MPIDIG_WIN_LOCKALL, &msg, sizeof(msg), vci, vci_target),
                 MPIDI_rank_is_local(i, win->comm_ptr), mpi_errno);
        if (mpi_errno != MPI_SUCCESS)
            MPIR_ERR_SETANDSTMT(mpi_errno, MPI_ERR_RMA_SYNC, goto fn_fail, "**rmasync");
    }

    MPIDIU_PROGRESS_WHILE(size != (int) MPIDIG_WIN(win, sync).lockall.allLocked, vci);
  no_check:
    MPIDIG_WIN(win, sync).access_epoch_type = MPIDIG_EPOTYPE_LOCK_ALL;

  fn_exit:
    MPID_THREAD_VCI_EXIT(vci);
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

#endif /* MPIDIG_WIN_H_INCLUDED */
