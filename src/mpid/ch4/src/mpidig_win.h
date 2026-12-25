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

/* ---- synchronization calls, split into a start and a test ----
 *
 * A synchronization call waits in stages: for the netmod and shm completion hooks, then for
 * the AM operations, then for the messages it exchanges (a lock grant, an unlock ack, the
 * posts of a start, the completes of a wait). The start checks the epoch and sends what it
 * can send at once; each test advances the stages as far as they go without blocking. A
 * blocking call tests with progress in between (MPIDIG_win_sync_run); the async progress
 * thread runs a handed-off call with one test per progress pass. Start and test are called
 * with the window's vci lock held. */

enum MPIDIG_win_sync_op {
    MPIDIG_WIN_SYNC_FLUSH,
    MPIDIG_WIN_SYNC_FLUSH_LOCAL,
    MPIDIG_WIN_SYNC_FLUSH_ALL,
    MPIDIG_WIN_SYNC_FLUSH_LOCAL_ALL,
    MPIDIG_WIN_SYNC_UNLOCK,
    MPIDIG_WIN_SYNC_UNLOCK_ALL,
    MPIDIG_WIN_SYNC_LOCK,
    MPIDIG_WIN_SYNC_LOCK_ALL,
    MPIDIG_WIN_SYNC_START,
    MPIDIG_WIN_SYNC_COMPLETE,
    MPIDIG_WIN_SYNC_POST,
    MPIDIG_WIN_SYNC_WAIT,
    MPIDIG_WIN_SYNC_TEST,       /* a wait that checks once; only handed off */
    MPIDIG_WIN_SYNC_FENCE,      /* the local part; the caller adds the barrier */
};

enum MPIDIG_win_sync_stage {
    MPIDIG_WIN_SYNC_STAGE_CMPL, /* the netmod and shm completion hooks */
    MPIDIG_WIN_SYNC_STAGE_AM,   /* the AM operations */
    MPIDIG_WIN_SYNC_STAGE_MSG,  /* the messages from the peers */
    MPIDIG_WIN_SYNC_STAGE_BARRIER,      /* fence with ibarrier: the barrier */
};

/* The arguments of a call; each op reads the ones it has */
struct MPIDIG_win_sync_args {
    int rank;                   /* flush, flush_local, unlock, lock */
    int lock_type;              /* lock */
    int assert;                 /* lock, lock_all, start, post, fence */
    MPIR_Group *group;          /* start, post */
    int *flag;                  /* test */
    bool ibarrier;              /* fence: finish with a nonblocking barrier */
};

struct MPIDIG_win_sync_call {
    enum MPIDIG_win_sync_op op;
    enum MPIDIG_win_sync_stage stage;
    MPIR_Win *win;
    struct MPIDIG_win_sync_args args;
    MPIDIG_win_target_t *target_ptr;    /* flush, flush_local, unlock, lock */
    /* flush kinds: one more progress pass once the AM operations are done, to handle
     * remote AM (MPIDIG_rma_need_poll_am) */
    int poll_once;
    bool poll_first;            /* unlock kinds, complete, fence: one progress pass before
                                 * the AM check */
    unsigned locked;            /* lock, unlock: the lock count to wait for */
    int *ranks_in_win_grp;      /* complete */
    MPIR_Request *barrier_req;  /* fence with ibarrier */
    struct MPIDIG_rma_cmpl cmpl;
};

/* Sends a control message of type to each rank of the group of the call */
MPL_STATIC_INLINE_PREFIX int MPIDIG_win_sync_send_group(struct MPIDIG_win_sync_call *s,
                                                        MPIR_Group * group, int type)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Win *win = s->win;
    int vci = MPIDI_WIN(win, am_vci);
    int *ranks_in_win_grp = s->ranks_in_win_grp;

    if (!ranks_in_win_grp) {
        ranks_in_win_grp = (int *) MPL_malloc(sizeof(int) * group->size, MPL_MEM_RMA);
        MPIR_Assert(ranks_in_win_grp);
        mpi_errno = MPIDIG_fill_ranks_in_win_grp(win, group, ranks_in_win_grp);
        MPIR_ERR_CHECK(mpi_errno);
    }

    MPIDIG_win_cntrl_msg_t msg;
    msg.win_id = MPIDIG_WIN(win, win_id);
    msg.origin_rank = win->comm_ptr->rank;
    for (int win_grp_idx = 0; win_grp_idx < group->size; ++win_grp_idx) {
        int peer = ranks_in_win_grp[win_grp_idx];
        int vci_target = MPIDI_WIN_TARGET_VCI(win, peer);
        CH4_CALL(am_send_hdr(peer, win->comm_ptr, type, &msg, sizeof(msg), vci, vci_target),
                 MPIDI_rank_is_local(peer, win->comm_ptr), mpi_errno);
        if (mpi_errno != MPI_SUCCESS)
            MPIR_ERR_SETANDSTMT(mpi_errno, MPI_ERR_RMA_SYNC, goto fn_fail, "**rmasync");
    }

  fn_exit:
    if (ranks_in_win_grp != s->ranks_in_win_grp) {
        MPL_free(ranks_in_win_grp);
    }
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Lock and lock_all: sends the lock request(s), or with MPI_MODE_NOCHECK takes the lock at
 * once, so that the wait for the grant finds it done */
MPL_STATIC_INLINE_PREFIX int MPIDIG_win_sync_send_lock(struct MPIDIG_win_sync_call *s)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Win *win = s->win;
    int vci = MPIDI_WIN(win, am_vci);

    if (s->op == MPIDIG_WIN_SYNC_LOCK) {
        int rank = s->args.rank;
        int vci_target = MPIDI_WIN_TARGET_VCI(win, rank);
        MPIDIG_win_target_sync_lock_t *slock = &s->target_ptr->sync.lock;
        MPIR_Assert(slock->locked == 0);
        if (s->args.assert & MPI_MODE_NOCHECK) {
            s->target_ptr->sync.assert_mode |= MPI_MODE_NOCHECK;
            slock->locked = 1;
            s->locked = 1;
            goto fn_exit;
        }

        MPIDIG_win_cntrl_msg_t msg;
        msg.win_id = MPIDIG_WIN(win, win_id);
        msg.origin_rank = win->comm_ptr->rank;
        msg.lock_type = s->args.lock_type;

        s->locked = slock->locked + 1;
        CH4_CALL(am_send_hdr
                 (rank, win->comm_ptr, MPIDIG_WIN_LOCK, &msg, sizeof(msg), vci, vci_target),
                 MPIDI_rank_is_local(rank, win->comm_ptr), mpi_errno);
        if (mpi_errno != MPI_SUCCESS)
            MPIR_ERR_SETANDSTMT(mpi_errno, MPI_ERR_RMA_SYNC, goto fn_fail, "**rmasync");
    } else {
        int size = win->comm_ptr->local_size;
        MPIR_Assert(MPIDIG_WIN(win, sync).lockall.allLocked == 0);
        if (s->args.assert & MPI_MODE_NOCHECK) {
            MPIDIG_WIN(win, sync).assert_mode |= MPI_MODE_NOCHECK;
            MPIDIG_WIN(win, sync).lockall.allLocked = size;
            goto fn_exit;
        }

        for (int i = 0; i < size; i++) {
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
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Post: the whole call; it waits for nothing */
MPL_STATIC_INLINE_PREFIX int MPIDIG_win_sync_post(struct MPIDIG_win_sync_call *s)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Win *win = s->win;
    MPIR_Group *group = s->args.group;

    MPIDIG_EXPOSURE_EPOCH_CHECK_NONE(win, mpi_errno, goto fn_fail);

    MPIR_Group_add_ref(group);
    MPIR_ERR_CHKANDJUMP((MPIDIG_WIN(win, sync).pw.group != NULL),
                        mpi_errno, MPI_ERR_GROUP, "**group");

    MPIDIG_WIN(win, sync).pw.group = group;
    MPIR_Assert(group != NULL);
    if (!(s->args.assert & MPI_MODE_NOCHECK)) {
        mpi_errno = MPIDIG_win_sync_send_group(s, group, MPIDIG_WIN_POST);
        MPIR_ERR_CHECK(mpi_errno);
    }
    MPIDIG_WIN(win, sync).exposure_epoch_type = MPIDIG_EPOTYPE_POST;

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_win_sync_start(struct MPIDIG_win_sync_call *s,
                                                   enum MPIDIG_win_sync_op op,
                                                   const struct MPIDIG_win_sync_args *args,
                                                   MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDIG_win_target_t *target = NULL;
    enum MPIDIG_rma_cmpl_kind kind = MPIDIG_RMA_CMPL_WIN;
    int rank = args->rank;

    s->op = op;
    s->stage = MPIDIG_WIN_SYNC_STAGE_CMPL;
    s->win = win;
    s->args = *args;
    s->poll_once = 0;
    s->poll_first = false;
    s->ranks_in_win_grp = NULL;
    s->barrier_req = NULL;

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
            target = MPIDIG_win_target_find(win, rank);
            if (target) {
                if (MPIDIG_WIN(win, sync).access_epoch_type == MPIDIG_EPOTYPE_LOCK)
                    MPIDIG_EPOCH_CHECK_TARGET_LOCK(target, mpi_errno, goto fn_fail);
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
            target = MPIDIG_win_target_find(win, rank);
            MPIR_Assert(target);
            /* Check per-target lock epoch */
            MPIDIG_EPOCH_CHECK_TARGET_LOCK(target, mpi_errno, goto fn_fail);
            /* NOTE: lock blocking waits till granted */
            MPIR_Assert(target->sync.lock.locked == 1);
            s->poll_first = true;
            break;
        case MPIDIG_WIN_SYNC_UNLOCK_ALL:
            MPIDIG_ACCESS_EPOCH_CHECK(win, MPIDIG_EPOTYPE_LOCK_ALL, mpi_errno, goto fn_fail);
            /* NOTE: lockall blocking waits till all locks granted */
            MPIR_Assert(MPIDIG_WIN(win, sync).lockall.allLocked == win->comm_ptr->local_size);
            s->poll_first = true;
            break;
        case MPIDIG_WIN_SYNC_LOCK:
            MPIDIG_LOCK_EPOCH_CHECK_NONE(win, rank, mpi_errno, goto fn_fail);
            target = MPIDIG_win_target_get(win, rank);
            s->target_ptr = target;
            mpi_errno = MPIDIG_win_sync_send_lock(s);
            MPIR_ERR_CHECK(mpi_errno);
            s->stage = MPIDIG_WIN_SYNC_STAGE_MSG;
            break;
        case MPIDIG_WIN_SYNC_LOCK_ALL:
            MPIDIG_ACCESS_EPOCH_CHECK_NONE(win, mpi_errno, goto fn_fail);
            mpi_errno = MPIDIG_win_sync_send_lock(s);
            MPIR_ERR_CHECK(mpi_errno);
            s->stage = MPIDIG_WIN_SYNC_STAGE_MSG;
            break;
        case MPIDIG_WIN_SYNC_START:
            MPIDIG_ACCESS_EPOCH_CHECK_NONE(win, mpi_errno, goto fn_fail);
            MPIR_Group_add_ref(args->group);
            if (!(args->assert & MPI_MODE_NOCHECK)) {
                /* wait for the posts of the group's ranks only */
                s->ranks_in_win_grp = (int *) MPL_malloc(sizeof(int) * args->group->size,
                                                         MPL_MEM_RMA);
                MPIR_Assert(s->ranks_in_win_grp);
                mpi_errno = MPIDIG_fill_ranks_in_win_grp(win, args->group, s->ranks_in_win_grp);
                MPIR_ERR_CHECK(mpi_errno);
            }
            s->stage = MPIDIG_WIN_SYNC_STAGE_MSG;
            break;
        case MPIDIG_WIN_SYNC_COMPLETE:
            MPIDIG_ACCESS_EPOCH_CHECK(win, MPIDIG_EPOTYPE_START, mpi_errno, goto fn_fail);
            MPIR_Assert(MPIDIG_WIN(win, sync).sc.group != NULL);
            s->poll_first = true;
            break;
        case MPIDIG_WIN_SYNC_POST:
            mpi_errno = MPIDIG_win_sync_post(s);
            MPIR_ERR_CHECK(mpi_errno);
            s->stage = MPIDIG_WIN_SYNC_STAGE_MSG;
            break;
        case MPIDIG_WIN_SYNC_WAIT:
        case MPIDIG_WIN_SYNC_TEST:
            MPIDIG_EXPOSURE_EPOCH_CHECK(win, MPIDIG_EPOTYPE_POST, mpi_errno, goto fn_fail);
            s->stage = MPIDIG_WIN_SYNC_STAGE_MSG;
            break;
        case MPIDIG_WIN_SYNC_FENCE:
            MPIDIG_FENCE_EPOCH_CHECK(win, mpi_errno, goto fn_fail);
            s->poll_first = true;
            break;
    }
    s->target_ptr = target;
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
        case MPIDIG_WIN_SYNC_COMPLETE:
            /* FIXME: now we simply set per-target counters for PSCW, can it be optimized ? */
            return MPIDIG_win_check_group_local_completed(win, s->ranks_in_win_grp,
                                                          MPIDIG_WIN(win, sync).sc.group->size);
        case MPIDIG_WIN_SYNC_FENCE:
            return !(MPIR_cc_get(MPIDIG_WIN(win, local_cmpl_cnts)) != 0 ||
                     MPIR_cc_get(MPIDIG_WIN(win, remote_acc_cmpl_cnts)) != 0);
        default:
            return true;
    }
}

/* Unlock: sends the unlock message(s), or with MPI_MODE_NOCHECK releases the lock at once
 * (*sent stays false) */
MPL_STATIC_INLINE_PREFIX int MPIDIG_win_sync_send_unlock(struct MPIDIG_win_sync_call *s,
                                                         bool * sent)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Win *win = s->win;
    int rank = s->args.rank;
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
        s->locked = target_ptr->sync.lock.locked - 1;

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

/* After the AM operations: what the call sends, and whether it has more to wait for */
MPL_STATIC_INLINE_PREFIX int MPIDIG_win_sync_after_am(struct MPIDIG_win_sync_call *s,
                                                      bool * wait_more)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Win *win = s->win;

    *wait_more = false;
    switch (s->op) {
        case MPIDIG_WIN_SYNC_UNLOCK:
        case MPIDIG_WIN_SYNC_UNLOCK_ALL:
            mpi_errno = MPIDIG_win_sync_send_unlock(s, wait_more);
            MPIR_ERR_CHECK(mpi_errno);
            if (*wait_more) {
                s->stage = MPIDIG_WIN_SYNC_STAGE_MSG;
            }
            break;
        case MPIDIG_WIN_SYNC_COMPLETE:
            mpi_errno = MPIDIG_win_sync_send_group(s, MPIDIG_WIN(win, sync).sc.group,
                                                   MPIDIG_WIN_COMPLETE);
            MPIR_ERR_CHECK(mpi_errno);
            break;
        case MPIDIG_WIN_SYNC_FENCE:
            MPIDIG_EPOCH_FENCE_EVENT(win, s->args.assert);
            if (s->args.ibarrier) {
                /* See MPIDIG_mpi_win_fence for why there is always a barrier. The barrier
                 * takes the vci locks of its sends itself. */
                int vci = MPIDI_WIN(win, am_vci);
                MPID_THREAD_VCI_EXIT(vci);
                mpi_errno = MPIR_Ibarrier_impl(win->comm_ptr, &s->barrier_req);
                MPID_THREAD_VCI_ENTER(vci);
                MPIR_ERR_CHECK(mpi_errno);
                s->stage = MPIDIG_WIN_SYNC_STAGE_BARRIER;
                *wait_more = true;
            }
            break;
        default:
            break;
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Whether the messages the call waits for have arrived */
MPL_STATIC_INLINE_PREFIX bool MPIDIG_win_sync_msg_done(struct MPIDIG_win_sync_call *s)
{
    MPIR_Win *win = s->win;

    switch (s->op) {
        case MPIDIG_WIN_SYNC_UNLOCK:
        case MPIDIG_WIN_SYNC_LOCK:
            return s->target_ptr->sync.lock.locked == s->locked;
        case MPIDIG_WIN_SYNC_UNLOCK_ALL:
            return MPIDIG_WIN(win, sync).lockall.allLocked == 0;
        case MPIDIG_WIN_SYNC_LOCK_ALL:
            return MPIDIG_WIN(win, sync).lockall.allLocked == win->comm_ptr->local_size;
        case MPIDIG_WIN_SYNC_START:
            return (s->args.assert & MPI_MODE_NOCHECK) ||
                MPIDIG_win_check_group_posted(win, s->ranks_in_win_grp, s->args.group->size);
        case MPIDIG_WIN_SYNC_WAIT:
        case MPIDIG_WIN_SYNC_TEST:
            return MPIDIG_WIN(win, sync).pw.group->size == (int) MPIDIG_WIN(win, sync).sc.count;
        default:
            return true;
    }
}

/* Closes or opens the epoch once the call is complete */
MPL_STATIC_INLINE_PREFIX int MPIDIG_win_sync_finish(struct MPIDIG_win_sync_call *s)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Win *win = s->win;
    MPIR_Group *group;

    switch (s->op) {
        case MPIDIG_WIN_SYNC_UNLOCK:
            /* In performance-efficient mode, all allocated targets are freed at win_finalize. */
            if (MPIR_CVAR_CH4_RMA_MEM_EFFICIENT)
                MPIDIG_win_target_delete(win, s->target_ptr);

            MPIR_Assert(MPIDIG_WIN(win, sync).lock.count > 0);
            MPIDIG_WIN(win, sync).lock.count--;

            /* Reset window epoch only when all per-target lock epochs are closed. */
            if (MPIDIG_WIN(win, sync).lock.count == 0) {
                MPIDIG_WIN(win, sync).access_epoch_type = MPIDIG_EPOTYPE_NONE;
            }
            break;
        case MPIDIG_WIN_SYNC_UNLOCK_ALL:
            /* In performance-efficient mode, all allocated targets are freed at win_finalize. */
            if (MPIR_CVAR_CH4_RMA_MEM_EFFICIENT)
                MPIDIG_win_target_cleanall(win);
            MPIDIG_WIN(win, sync).access_epoch_type = MPIDIG_EPOTYPE_NONE;
            MPIDIG_WIN(win, sync).assert_mode = 0;
            break;
        case MPIDIG_WIN_SYNC_LOCK:
            s->target_ptr->sync.access_epoch_type = MPIDIG_EPOTYPE_LOCK;
            MPIDIG_WIN(win, sync).access_epoch_type = MPIDIG_EPOTYPE_LOCK;
            MPIDIG_WIN(win, sync).lock.count++;
            break;
        case MPIDIG_WIN_SYNC_LOCK_ALL:
            MPIDIG_WIN(win, sync).access_epoch_type = MPIDIG_EPOTYPE_LOCK_ALL;
            break;
        case MPIDIG_WIN_SYNC_START:
            if (!(s->args.assert & MPI_MODE_NOCHECK)) {
                for (int i = 0; i < s->args.group->size; i++)
                    MPIDIG_WIN(win, sync).pw.posted[s->ranks_in_win_grp[i]] = false;
            }
            MPIR_ERR_CHKANDJUMP((MPIDIG_WIN(win, sync).sc.group != NULL),
                                mpi_errno, MPI_ERR_GROUP, "**group");
            MPIDIG_WIN(win, sync).sc.group = s->args.group;
            MPIDIG_WIN(win, sync).access_epoch_type = MPIDIG_EPOTYPE_START;
            break;
        case MPIDIG_WIN_SYNC_COMPLETE:
            /* In performance-efficient mode, all allocated targets are freed at win_finalize. */
            if (MPIR_CVAR_CH4_RMA_MEM_EFFICIENT)
                MPIDIG_win_target_cleanall(win);
            MPIDIG_WIN(win, sync).access_epoch_type = MPIDIG_EPOTYPE_NONE;
            MPIR_Group_release(MPIDIG_WIN(win, sync).sc.group);
            MPIDIG_WIN(win, sync).sc.group = NULL;
            break;
        case MPIDIG_WIN_SYNC_WAIT:
        case MPIDIG_WIN_SYNC_TEST:
            group = MPIDIG_WIN(win, sync).pw.group;
            MPIDIG_WIN(win, sync).sc.count = 0;
            MPIDIG_WIN(win, sync).pw.group = NULL;
            MPIR_Group_release(group);
            MPIDIG_WIN(win, sync).exposure_epoch_type = MPIDIG_EPOTYPE_NONE;
            if (s->op == MPIDIG_WIN_SYNC_TEST) {
                *s->args.flag = 1;
            }
            break;
        default:
            break;
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Advances the stages as far as they go; *done once the call is complete */
MPL_STATIC_INLINE_PREFIX int MPIDIG_win_sync_test(struct MPIDIG_win_sync_call *s, bool * done)
{
    int mpi_errno = MPI_SUCCESS;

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
        if (s->op == MPIDIG_WIN_SYNC_COMPLETE) {
            MPIR_Group *group = MPIDIG_WIN(s->win, sync).sc.group;
            s->ranks_in_win_grp = (int *) MPL_malloc(sizeof(int) * group->size, MPL_MEM_RMA);
            MPIR_Assert(s->ranks_in_win_grp);
            mpi_errno = MPIDIG_fill_ranks_in_win_grp(s->win, group, s->ranks_in_win_grp);
            MPIR_ERR_CHECK(mpi_errno);
        }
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
        bool wait_more;
        mpi_errno = MPIDIG_win_sync_after_am(s, &wait_more);
        MPIR_ERR_CHECK(mpi_errno);
        if (wait_more) {
            goto fn_exit;
        }
    } else if (s->stage == MPIDIG_WIN_SYNC_STAGE_MSG) {
        if (!MPIDIG_win_sync_msg_done(s)) {
            if (s->op == MPIDIG_WIN_SYNC_TEST) {
                *s->args.flag = 0;
                *done = true;
            }
            goto fn_exit;
        }
    } else {
        MPIR_Assert(s->stage == MPIDIG_WIN_SYNC_STAGE_BARRIER);
        if (!MPIR_Request_is_complete(s->barrier_req)) {
            goto fn_exit;
        }
        /* freeing a request takes the vci lock of its pool */
        int vci = MPIDI_WIN(s->win, am_vci);
        MPID_THREAD_VCI_EXIT(vci);
        mpi_errno = s->barrier_req->status.MPI_ERROR;
        MPIR_Request_free(s->barrier_req);
        MPID_THREAD_VCI_ENTER(vci);
        s->barrier_req = NULL;
        MPIR_ERR_CHECK(mpi_errno);
    }
    mpi_errno = MPIDIG_win_sync_finish(s);
    MPIR_ERR_CHECK(mpi_errno);
    *done = true;

  fn_exit:
    if (*done || mpi_errno) {
        MPL_free(s->ranks_in_win_grp);
        s->ranks_in_win_grp = NULL;
    }
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Hands the call to the async progress thread, which runs it split (mpidig_win.c) */
int MPIDIG_win_sync_handoff(enum MPIDIG_win_sync_op op, const struct MPIDIG_win_sync_args *args,
                            MPIR_Win * win);

/* The blocking call: tests until done, polling progress on the window's vci in between */
MPL_STATIC_INLINE_PREFIX int MPIDIG_win_sync_run(enum MPIDIG_win_sync_op op,
                                                 const struct MPIDIG_win_sync_args *args,
                                                 MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;
    struct MPIDIG_win_sync_call s;
    bool done;
    MPIR_FUNC_ENTER;

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);

    mpi_errno = MPIDIG_win_sync_start(&s, op, args, win);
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

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_start(MPIR_Group * group, int assert, MPIR_Win * win)
{
    struct MPIDIG_win_sync_args args = {.assert = assert,.group = group };
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_START, &args, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_complete(MPIR_Win * win)
{
    struct MPIDIG_win_sync_args args = { 0 };
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_COMPLETE, &args, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_post(MPIR_Group * group, int assert, MPIR_Win * win)
{
    struct MPIDIG_win_sync_args args = {.assert = assert,.group = group };
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_POST, &args, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_wait(MPIR_Win * win)
{
    struct MPIDIG_win_sync_args args = { 0 };
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_WAIT, &args, win);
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
    struct MPIDIG_win_sync_args args = {.rank = rank,.lock_type = lock_type,.assert = assert };
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_LOCK, &args, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_unlock(int rank, MPIR_Win * win)
{
    struct MPIDIG_win_sync_args args = {.rank = rank };
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_UNLOCK, &args, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_fence(int massert, MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    struct MPIDIG_win_sync_args args = {.assert = massert };
    mpi_errno = MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_FENCE, &args, win);
    MPIR_ERR_CHECK(mpi_errno);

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
    mpi_errno = MPIR_Barrier_impl(win->comm_ptr);

  fn_exit:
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
    struct MPIDIG_win_sync_args args = {.rank = rank };
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_FLUSH, &args, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_flush_local_all(MPIR_Win * win)
{
    struct MPIDIG_win_sync_args args = { 0 };
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_FLUSH_LOCAL_ALL, &args, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_unlock_all(MPIR_Win * win)
{
    struct MPIDIG_win_sync_args args = { 0 };
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_UNLOCK_ALL, &args, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_flush_local(int rank, MPIR_Win * win)
{
    struct MPIDIG_win_sync_args args = {.rank = rank };
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_FLUSH_LOCAL, &args, win);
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
    struct MPIDIG_win_sync_args args = { 0 };
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_FLUSH_ALL, &args, win);
}

MPL_STATIC_INLINE_PREFIX int MPIDIG_mpi_win_lock_all(int assert, MPIR_Win * win)
{
    struct MPIDIG_win_sync_args args = {.assert = assert };
    return MPIDIG_win_sync_run(MPIDIG_WIN_SYNC_LOCK_ALL, &args, win);
}

#endif /* MPIDIG_WIN_H_INCLUDED */
