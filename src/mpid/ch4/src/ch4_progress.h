/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef CH4_PROGRESS_H_INCLUDED
#define CH4_PROGRESS_H_INCLUDED

#include "ch4_impl.h"
#include "stream_workq.h"

/*
=== BEGIN_MPI_T_CVAR_INFO_BLOCK ===

cvars:
    - name        : MPIR_CVAR_CH4_PROGRESS_NETMOD_INTERVAL
      category    : CH4
      type        : int
      default     : 100
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        A wait on local requests does not poll the netmod on every call. This is the longest interval, in
        microseconds, for polling it, so that traffic that needs it (e.g. passive-target RMA)
        makes progress. A negative value turns it off, which may result in deadlocks.

    - name        : MPIR_CVAR_CH4_PROGRESS_SHM_INTERVAL
      category    : CH4
      type        : int
      default     : 100
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        A wait on remote requests does not poll shm on every call. This is the longest interval, in
        microseconds, for polling it, so that traffic that needs it (e.g. passive-target RMA)
        makes progress. A negative value turns it off, which may result in deadlocks.

    - name        : MPIR_CVAR_CH4_PROGRESS_VCI_INTERVAL
      category    : CH4
      type        : int
      default     : 1000
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        A wait polls only the VCIs its requests use. This is the longest interval, in microseconds,
        for polling all VCIs (global progress). It is only relevant when multiple VCIs are enabled. A
        negative value turns it off, which may result in deadlocks.

    - name        : MPIR_CVAR_CH4_PROGRESS_THROTTLE
      category    : CH4
      type        : boolean
      default     : 0
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        When running high PPN (high number of processes on a single node), keep polling progress may monopolize
        the underlying atomic queue and preventing packets being enqueued. A work around is to hold back progress
        polling. Setting MPIR_CVAR_CH4_PROGRESS_THROTTLE=true will throttle the progress polling by injecting
        usleep(1) every once a while.

    - name        : MPIR_CVAR_CH4_PROGRESS_THROTTLE_NO_PROGRESS_COUNT
      category    : CH4
      type        : int
      default     : 4096
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        When MPIR_CVAR_CH4_PROGRESS_THROTTLE=true, MPIR_CVAR_CH4_PROGRESS_THROTTLE_NO_PROGRESS_COUNT is the number
        of consecutive polls that must fail to make progress before calling usleep(1) in the progress. A higher value
        makes the usleep less frequent, and a lower value makes the usleep more frequent.
=== END_MPI_T_CVAR_INFO_BLOCK ===
*/

/* A progress call polls only what its state asks for. For correctness, a component it leaves out
 * (a transport, or the other vcis) is still polled at an interval. The interval is proportional to
 * the time since the component last made progress, up to the one in the state. So whatever the
 * length of the steps in its traffic, each is noticed late only by a fraction of that length.
 *
 * Progress counts only if what the states ask for has been idle for the maximum interval, i.e. the
 * wait may depend on the component. Otherwise it is typically the traffic of other threads, which
 * poll for it themselves.
 *
 * The clock is per thread and outlives the states, so that a series of short waits cannot starve a
 * component. */
#define MPIDI_PROGRESS_INTERVAL_RATIO 8 /* interval = (time since last progress) / 8 */
#define MPIDI_PROGRESS_CLOCK_MASK 0xf   /* read the clock every 16 calls */

typedef struct {
    unsigned int poll_count;
    bool own_progress;          /* what the states ask for made progress since last clock read */
    int64_t last_own_progress;
    int64_t last_poll[MPIDI_COMPONENT_NUM];
    int64_t last_progress[MPIDI_COMPONENT_NUM];
} MPIDI_progress_clock_t;

extern MPL_TLS MPIDI_progress_clock_t MPIDI_progress_clock;

/* Counter to track how many consecutive calls to MPIDI_progress_test fail to make progress.
 * Used when MPIR_CVAR_CH4_PROGRESS_THROTTLE=true.
 */
extern MPL_TLS int no_progress_counter;

/* Returns the flags of the components that are left out of flag and due for a poll */
MPL_STATIC_INLINE_PREFIX int MPIDI_progress_due(int flag, const int64_t * interval)
{
    MPIDI_progress_clock_t *clock = &MPIDI_progress_clock;
    if ((++clock->poll_count & MPIDI_PROGRESS_CLOCK_MASK) != 0) {
        return 0;
    }

    int due = 0;
    int64_t now = MPL_cycle_read();
    if (clock->own_progress) {
        clock->own_progress = false;
        clock->last_own_progress = now;
    }
    for (int i = 0; i < MPIDI_COMPONENT_NUM; i++) {
        if ((flag & MPIDI_PROGRESS_COMPONENT(i)) || interval[i] == MPIDI_PROGRESS_NEVER) {
            continue;
        }
        int64_t cur_interval = (now - clock->last_progress[i]) / MPIDI_PROGRESS_INTERVAL_RATIO;
        if (now - clock->last_poll[i] >= MPL_MIN(cur_interval, interval[i])) {
            clock->last_poll[i] = now;
            due |= MPIDI_PROGRESS_COMPONENT(i);
        }
    }
    return due;
}

/* Set what a state polls on every call, and the intervals for what it leaves out. The vcis in the
 * state must be set first. */
MPL_STATIC_INLINE_PREFIX void MPIDI_set_progress_flag(MPID_Progress_state * state, int flag)
{
    bool is_explicit_vci = (state->vci_count == 1 && MPIDI_VCI_IS_EXPLICIT(state->vci[0]));

    for (int i = 0; i < MPIDI_COMPONENT_NUM; i++) {
        state->interval[i] = MPIDI_global.progress_interval[i];
    }
    if (is_explicit_vci || MPIDI_global.n_vcis == 1) {
        state->interval[MPIDI_COMPONENT_VCIS] = MPIDI_PROGRESS_NEVER;
    }
    if (!(flag & MPIDI_PROGRESS_HOOKS)) {
        /* the caller asks for certain transports on purpose (reentrant safety) */
        state->interval[MPIDI_COMPONENT_NM] = MPIDI_PROGRESS_NEVER;
        state->interval[MPIDI_COMPONENT_SHM] = MPIDI_PROGRESS_NEVER;
    } else if (is_explicit_vci) {
        /* global progress does not cover an explicit vci, so always poll all of its transports */
        flag |= MPIDI_PROGRESS_ALL;
    }
    state->flag = flag;
}

/* Whether the async progress thread polls every VCI in state for the caller. Explicit
 * VCIs (streams) are not covered by the default progress thread; the VCI of handoff
 * proxy requests is, since the progress thread completes them. */
MPL_STATIC_INLINE_PREFIX bool MPIDI_skip_progress(MPID_Progress_state * state)
{
    if (!MPL_atomic_relaxed_load_int(&MPIR_async_progress.active) || MPIR_is_progress_thread) {
        return false;
    }
    for (int i = 0; i < state->vci_count; i++) {
        if (MPIDI_VCI_IS_EXPLICIT(state->vci[i]) && state->vci[i] != MPIR_ASYNC_HANDOFF_POOL) {
            return false;
        }
    }
    return true;
}

#define MPIDI_THREAD_CS_ENTER_VCI_OPTIONAL(vci, flag)         \
    if (!MPIDI_VCI_SKIP_LOCK(vci) && !((flag) & MPIDI_PROGRESS_NM_LOCKLESS)) {	\
        MPID_THREAD_VCI_ENTER(vci);                     \
    }

#define MPIDI_THREAD_CS_EXIT_VCI_OPTIONAL(vci, flag)          \
    if (!MPIDI_VCI_SKIP_LOCK(vci) && !((flag) & MPIDI_PROGRESS_NM_LOCKLESS)) {  \
        MPID_THREAD_VCI_EXIT(vci);                      \
    } while (0)


/* define MPIDI_PROGRESS to make the code more readable (to avoid nested '#ifdef's) */
#ifdef MPIDI_CH4_DIRECT_NETMOD
#define MPIDI_PROGRESS(vci, flag, is_due, made_progress) \
    do {                                              \
        if ((flag) & MPIDI_PROGRESS_NM && (is_due || !made_progress)) {	      \
            MPIDI_THREAD_CS_ENTER_VCI_OPTIONAL(vci, flag);  \
            mpi_errno = MPIDI_NM_progress(vci, &made_progress); \
            MPIDI_THREAD_CS_EXIT_VCI_OPTIONAL(vci, flag);   \
            MPIR_ERR_CHECK(mpi_errno); \
        }                                             \
    } while (0)

#else
#define MPIDI_PROGRESS(vci, flag, is_due, made_progress) \
    do {                                                \
        if ((flag) & MPIDI_PROGRESS_SHM && (is_due || !made_progress)) { \
            MPID_THREAD_VCI_ENTER(vci);                                 \
            mpi_errno = MPIDI_SHM_progress(vci, &made_progress); \
            MPID_THREAD_VCI_EXIT(vci);                                  \
            MPIR_ERR_CHECK(mpi_errno); \
        }                                                               \
        if ((flag) & MPIDI_PROGRESS_NM && (is_due || !made_progress)) { \
            MPIDI_THREAD_CS_ENTER_VCI_OPTIONAL(vci, flag);            \
            mpi_errno = MPIDI_NM_progress(vci, &made_progress); \
            MPIDI_THREAD_CS_EXIT_VCI_OPTIONAL(vci, flag);                     \
            MPIR_ERR_CHECK(mpi_errno); \
        }                                                               \
  } while (0)
#endif

/* A component made progress in its due poll (at last_poll). Count it if the wait is idle. */
MPL_STATIC_INLINE_PREFIX void MPIDI_progress_count(int component, int64_t max_interval)
{
    MPIDI_progress_clock_t *clock = &MPIDI_progress_clock;
    if (clock->last_poll[component] - clock->last_own_progress >= max_interval) {
        clock->last_progress[component] = clock->last_poll[component];
    }
}

/* Poll the components that a state leaves out and that are due */
MPL_STATIC_INLINE_PREFIX int MPIDI_progress_left_out(MPID_Progress_state * state, int due,
                                                     int *made_progress_out)
{
    int mpi_errno = MPI_SUCCESS;
    int lockless = state->flag & MPIDI_PROGRESS_NM_LOCKLESS;

    for (int c = MPIDI_COMPONENT_NM; c <= MPIDI_COMPONENT_SHM; c++) {
        if (due & MPIDI_PROGRESS_COMPONENT(c)) {
            int made_progress = 0;
            for (int i = 0; i < state->vci_count; i++) {
                int vci = state->vci[i];
                if (vci < MPIDI_global.n_total_vcis) {
                    MPIDI_PROGRESS(vci, MPIDI_PROGRESS_COMPONENT(c) | lockless, true,
                                   made_progress);
                }
            }
            if (made_progress) {
                *made_progress_out = 1;
                MPIDI_progress_count(c, state->interval[c]);
            }
        }
    }

    if (due & MPIDI_PROGRESS_VCIS) {
        /* poll all transports, unless the caller asks for certain ones (no hooks) */
        int flag = (state->flag & MPIDI_PROGRESS_HOOKS) ? MPIDI_PROGRESS_ALL : state->flag;
        bool left_out_made_progress = false;
        for (int vci = 0; vci < MPIDI_global.n_vcis; vci++) {
            int made_progress = 0;
            MPIDI_PROGRESS(vci, flag | lockless, true, made_progress);
            if (made_progress) {
                *made_progress_out = 1;
                /* progress on the vcis in the state is no reason to poll the others more */
                bool in_state = false;
                for (int i = 0; i < state->vci_count; i++) {
                    in_state |= (state->vci[i] == vci);
                }
                left_out_made_progress |= !in_state;
            }
        }
        if (left_out_made_progress) {
            MPIDI_progress_count(MPIDI_COMPONENT_VCIS, state->interval[MPIDI_COMPONENT_VCIS]);
        }
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_progress_test(MPID_Progress_state * state)
{
    int mpi_errno = MPI_SUCCESS;
    int made_progress = 0;
    /* the transports to poll */
    int flag = state->flag;

    MPIR_FUNC_ENTER;

#ifdef HAVE_SIGNAL
    /* the swap lets only one thread handle the signal */
    if (unlikely(MPL_atomic_relaxed_load_int(&MPIDI_global.sigusr1_flag)) &&
        MPL_atomic_swap_int(&MPIDI_global.sigusr1_flag, 0)) {
        mpi_errno = MPIDI_check_for_failed_procs();
        MPIR_ERR_CHECK(mpi_errno);
    }
#endif

#ifdef ENABLE_THREADCOMM
    MPIR_Threadcomm_progress(&made_progress);
    if (made_progress) {
        goto fn_exit;
    }
#endif

    if (MPIDI_skip_progress(state)) {
        /* The async thread may switch the cc_ptr of a handoff request this thread waits on
         * (see mpir_async_handoff.c). The compiler barrier makes the caller's loop reload
         * cc_ptr on each check instead of keeping it in a register; a hardware barrier is
         * not needed, since a late view of the switch only delays the wait. */
        MPL_atomic_compiler_barrier();
        goto fn_exit;
    }

    if (flag & MPIDI_PROGRESS_HOOKS) {
        mpi_errno = MPIR_Progress_hook_exec_all(-1, &made_progress);
        MPIR_ERR_CHECK(mpi_errno);
        if (made_progress) {
            goto fn_exit;
        }
        for (int i = 0; i < state->vci_count; i++) {
            int vci = state->vci[i];
            mpi_errno = MPIR_Progress_hook_exec_all(vci, &made_progress);
            MPIR_ERR_CHECK(mpi_errno);
            if (made_progress) {
                goto fn_exit;
            }
        }
    }
    /* todo: progress unexp_list */

#if MPIDI_CH4_MAX_VCIS == 1
    /* fast path for single vci */
    MPIDI_PROGRESS(0, flag, false, made_progress);
#else
    /* multiple vci */
    for (int i = 0; i < state->vci_count; i++) {
        int vci = state->vci[i];
        if (vci >= MPIDI_global.n_total_vcis) {
            continue;
        }
        MPIDI_PROGRESS(vci, flag, false, made_progress);
    }
#endif

    if (made_progress) {
        MPIDI_progress_clock.own_progress = true;
    }

    int due = MPIDI_progress_due(flag, state->interval);
    if (due) {
        mpi_errno = MPIDI_progress_left_out(state, due, &made_progress);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    if (MPIR_CVAR_CH4_PROGRESS_THROTTLE) {
        if (made_progress) {
            no_progress_counter = 0;
        } else if (no_progress_counter > MPIR_CVAR_CH4_PROGRESS_THROTTLE_NO_PROGRESS_COUNT) {
            MPID_Thread_yield();
        } else {
            no_progress_counter++;
        }
    }
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Init with all VCIs. Performance critical path should always pass in explicit
 * state, thus avoid poking all progresses */
MPL_STATIC_INLINE_PREFIX void MPIDI_progress_state_init(MPID_Progress_state * state)
{
    int flag = MPIDI_PROGRESS_ALL;
    /* For lockless, no VCI lock is needed during NM progress */
    if (MPIDI_CH4_MT_MODEL == MPIDI_CH4_MT_LOCKLESS) {
        flag |= MPIDI_PROGRESS_NM_LOCKLESS;
    }

    /* global progress by default */
    for (int i = 0; i < MPIDI_global.n_vcis; i++) {
        state->vci[i] = i;
    }
    state->vci_count = MPIDI_global.n_vcis;
    MPIDI_set_progress_flag(state, flag);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_Progress_test(int flags)
{
    MPID_Progress_state state;
    MPIDI_progress_state_init(&state);
    MPIDI_set_progress_flag(&state, flags);
    return MPIDI_progress_test(&state);
}

/* provide an internal direct progress function. This is used in e.g. RMA, where
 * we need poke internal progress from inside a per-vci lock.
 */
MPL_STATIC_INLINE_PREFIX int MPIDI_progress_test_vci(int vci)
{
    int mpi_errno = MPI_SUCCESS;

    /* callers yield the VCI lock between calls, so the progress thread can poll */
    if (!MPIDI_VCI_IS_EXPLICIT(vci) && MPL_atomic_relaxed_load_int(&MPIR_async_progress.active) &&
        !MPIR_is_progress_thread) {
        /* see the compiler barrier in MPIDI_progress_test */
        MPL_atomic_compiler_barrier();
        return MPI_SUCCESS;
    }

    if (MPIDI_global.n_vcis > 1 && !MPIDI_VCI_IS_EXPLICIT(vci) &&
        MPIDI_progress_due(MPIDI_PROGRESS_NM | MPIDI_PROGRESS_SHM,
                           MPIDI_global.progress_interval)) {
        MPID_THREAD_VCI_EXIT(vci);
        mpi_errno = MPID_Progress_test(NULL);
        MPID_THREAD_VCI_ENTER(vci);
    } else {
        int made_progress = 0;
        mpi_errno = MPIDI_NM_progress(vci, &made_progress);
        MPIR_ERR_CHECK(mpi_errno);
#ifndef MPIDI_CH4_DIRECT_NETMOD
        mpi_errno = MPIDI_SHM_progress(vci, &made_progress);
        MPIR_ERR_CHECK(mpi_errno);
#endif
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX void MPID_Progress_start(MPID_Progress_state * state)
{
    MPIR_FUNC_ENTER;

    MPIDI_progress_state_init(state);

    MPIR_FUNC_EXIT;
    return;
}

MPL_STATIC_INLINE_PREFIX void MPID_Progress_end(MPID_Progress_state * state)
{
    MPIR_FUNC_ENTER;

    MPIR_FUNC_EXIT;
    return;
}

MPL_STATIC_INLINE_PREFIX int MPID_Progress_test(MPID_Progress_state * state)
{
    if (state == NULL) {
        MPID_Progress_state progress_state;

        MPIDI_progress_state_init(&progress_state);
        return MPIDI_progress_test(&progress_state);
    } else {
        return MPIDI_progress_test(state);
    }
}

MPL_STATIC_INLINE_PREFIX int MPID_Progress_poke(void)
{
    int ret;

    MPIR_FUNC_ENTER;

    ret = MPID_Progress_test(NULL);

    MPIR_FUNC_EXIT;
    return ret;
}

MPL_STATIC_INLINE_PREFIX int MPID_Stream_progress(MPIR_Stream * stream_ptr)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    if (stream_ptr == NULL) {
        MPID_Progress_test(NULL);
    } else {
        if (stream_ptr->type == MPIR_STREAM_GPU) {
            MPIDU_stream_workq_progress_ops(stream_ptr->vci);
        }
        MPID_Progress_state state;
        int flag = MPIDI_PROGRESS_ALL;
        /* For lockless, no VCI lock is needed during NM progress */
        if (MPIDI_CH4_MT_MODEL == MPIDI_CH4_MT_LOCKLESS) {
            flag |= MPIDI_PROGRESS_NM_LOCKLESS;
        }

        state.vci[0] = stream_ptr->vci;
        state.vci_count = 1;
        MPIDI_set_progress_flag(&state, flag);
        MPID_Progress_test(&state);

        if (stream_ptr->type == MPIR_STREAM_GPU) {
            MPIDU_stream_workq_progress_wait_list(stream_ptr->vci);
        }
    }

    MPIR_FUNC_EXIT;
    return mpi_errno;
}

#if MPICH_THREAD_GRANULARITY == MPICH_THREAD_GRANULARITY__GLOBAL
#define MPIDI_PROGRESS_YIELD() MPID_THREAD_CS_YIELD(GLOBAL, MPIR_THREAD_GLOBAL_ALLFUNC_MUTEX)
#else
#define MPIDI_PROGRESS_YIELD() \
    do { \
        if (MPIR_IS_THREADED) { \
            MPID_Thread_yield(); \
        } \
    } while (0)
#endif

MPL_STATIC_INLINE_PREFIX int MPID_Progress_wait(MPID_Progress_state * state)
{
    int mpi_errno = MPID_Progress_test(state);
    MPIDI_PROGRESS_YIELD();
    return mpi_errno;
}

#endif /* CH4_PROGRESS_H_INCLUDED */
