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
    - name        : MPIR_CVAR_CH4_GLOBAL_PROGRESS
      category    : CH4
      type        : enum
      default     : normal
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : |-
        Sets the frequency of polling global progress. It is only relevant when multiple VCIs are enabled.
        low - only poll global progress very infrequently
        normal - the default frequency for typical applications
        high - always poll global progress

    - name        : MPIR_CVAR_CH4_PROGRESS_POLL_CEILING
      category    : CH4
      type        : int
      default     : 100
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        A wait on local requests polls only shm, and a wait on remote requests only the netmod.
        The transport left out is still polled at least this often, in microseconds, so that
        traffic that needs it (e.g. passive-target RMA) makes progress.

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

/* Global progress (polling every vci) is required for correctness. Currently we adopt the
 * simple approach to do global progress every MPIDI_CH4_PROG_POLL_MASK.
 */
#define MPIDI_CH4_PROG_POLL_NORMAL_MASK 0xff    /* 256 x 1us = 1/4 ms */
#define MPIDI_CH4_PROG_POLL_LOW_MASK 0xfffffff  /* 268435456 x 1us = 4.5 min. */
#define MPIDI_CH4_PROG_POLL_HIGH_MASK 0x1       /* always global progress */

extern MPL_TLS int global_vci_poll_count;

/* Counter to track how many consecutive calls to MPIDI_progress_test fail to make progress.
 * Used when MPIR_CVAR_CH4_PROGRESS_THROTTLE=true.
 */
extern MPL_TLS int no_progress_counter;

MPL_STATIC_INLINE_PREFIX int MPIDI_do_global_progress(void)
{
    if (MPIDI_global.n_vcis == 1) {
        return 0;
    } else {
        global_vci_poll_count++;
        if (MPIR_CVAR_CH4_GLOBAL_PROGRESS == MPIR_CVAR_CH4_GLOBAL_PROGRESS_normal) {
            return ((global_vci_poll_count & MPIDI_CH4_PROG_POLL_NORMAL_MASK) == 0);
        } else if (MPIR_CVAR_CH4_GLOBAL_PROGRESS == MPIR_CVAR_CH4_GLOBAL_PROGRESS_low) {
            return ((global_vci_poll_count & MPIDI_CH4_PROG_POLL_LOW_MASK) == 0);
        } else if (MPIR_CVAR_CH4_GLOBAL_PROGRESS == MPIR_CVAR_CH4_GLOBAL_PROGRESS_high) {
            return ((global_vci_poll_count & MPIDI_CH4_PROG_POLL_HIGH_MASK) == 0);
        } else {
            return 1;
        }
    }
}

#define MPIDI_THREAD_CS_ENTER_VCI_OPTIONAL(vci)         \
    if (!MPIDI_VCI_IS_EXPLICIT(vci) && !(flag & MPIDI_PROGRESS_NM_LOCKLESS)) {	\
        MPID_THREAD_CS_ENTER(VCI, MPIDI_VCI_LOCK(vci)); \
    }

#define MPIDI_THREAD_CS_EXIT_VCI_OPTIONAL(vci)          \
    if (!MPIDI_VCI_IS_EXPLICIT(vci) && !(flag & MPIDI_PROGRESS_NM_LOCKLESS)) {  \
        MPID_THREAD_CS_EXIT(VCI, MPIDI_VCI_LOCK(vci));	\
    } while (0)


/* define MPIDI_PROGRESS to make the code more readable (to avoid nested '#ifdef's) */
#ifdef MPIDI_CH4_DIRECT_NETMOD
#define MPIDI_PROGRESS(vci, is_global) \
    do {                                              \
        if (flag & MPIDI_PROGRESS_NM && (is_global || !made_progress)) {	      \
            MPIDI_THREAD_CS_ENTER_VCI_OPTIONAL(vci);  \
            mpi_errno = MPIDI_NM_progress(vci, &made_progress); \
            MPIDI_THREAD_CS_EXIT_VCI_OPTIONAL(vci);   \
            MPIR_ERR_CHECK(mpi_errno); \
        }                                             \
    } while (0)

#else
#define MPIDI_PROGRESS(vci, is_global) \
    do {                                                \
        if (flag & MPIDI_PROGRESS_SHM && (is_global || !made_progress)) { \
            MPID_THREAD_CS_ENTER(VCI, MPIDI_VCI_LOCK(vci));             \
            mpi_errno = MPIDI_SHM_progress(vci, &made_progress); \
            MPID_THREAD_CS_EXIT(VCI, MPIDI_VCI_LOCK(vci));              \
            MPIR_ERR_CHECK(mpi_errno); \
        }                                                               \
        if (flag & MPIDI_PROGRESS_NM && (is_global || !made_progress)) { \
            MPIDI_THREAD_CS_ENTER_VCI_OPTIONAL(vci);            \
            mpi_errno = MPIDI_NM_progress(vci, &made_progress); \
            MPIDI_THREAD_CS_EXIT_VCI_OPTIONAL(vci);                     \
            MPIR_ERR_CHECK(mpi_errno); \
        }                                                               \
  } while (0)
#endif

/* a cheap monotonic clock; MPIDI_global.progress.ticks_per_ns converts */
MPL_STATIC_INLINE_PREFIX uint64_t MPIDI_progress_ticks(void)
{
#if defined(__x86_64__)
    uint32_t lo, hi;
    __asm__ __volatile__("rdtsc":"=a"(lo), "=d"(hi));
    return ((uint64_t) hi << 32) | lo;
#elif defined(__aarch64__)
    uint64_t v;
    __asm__ __volatile__("mrs %0, cntvct_el0":"=r"(v));
    return v;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000000000 + ts.tv_nsec;
#endif
}

/* The ceiling: a wait that leaves out a transport (shm for remote requests, the netmod for local
 * ones) still polls it on its vcis when it has not been polled for
 * MPIR_CVAR_CH4_PROGRESS_POLL_CEILING. Called after a poll that found nothing, and every 64 polls
 * that made progress. Times are per vci and transport, so a series of short waits cannot starve a
 * transport either. */
MPL_STATIC_INLINE_PREFIX int MPIDI_progress_ceiling(MPID_Progress_state * state, int flag,
                                                    int *made_progress)
{
    int mpi_errno = MPI_SUCCESS;
    uint64_t now = MPIDI_progress_ticks();
    for (int t = 0; t < 2; t++) {
        int transport = t ? MPIDI_PROGRESS_SHM : MPIDI_PROGRESS_NM;
        for (int i = 0; i < state->vci_count; i++) {
            int vci = state->vci[i];
            uint64_t *last = &MPIDI_global.progress.last_poll[t][vci];
            if (flag & transport) {
                *last = now;
            } else if (now - *last >= MPIDI_global.progress.ceiling) {
                *last = now;
                MPID_THREAD_CS_ENTER(VCI, MPIDI_VCI_LOCK(vci));
                if (transport == MPIDI_PROGRESS_NM) {
                    mpi_errno = MPIDI_NM_progress(vci, made_progress);
                } else {
#ifndef MPIDI_CH4_DIRECT_NETMOD
                    mpi_errno = MPIDI_SHM_progress(vci, made_progress);
#endif
                }
                MPID_THREAD_CS_EXIT(VCI, MPIDI_VCI_LOCK(vci));
                MPIR_ERR_CHECK(mpi_errno);
            }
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
    /* the transports to poll; MPIDI_PROGRESS uses it */
    int flag = state->flag;

    MPIR_FUNC_ENTER;

#ifdef HAVE_SIGNAL
    if (MPIDI_global.sigusr1_count > MPIDI_global.my_sigusr1_count) {
        MPIDI_global.my_sigusr1_count = MPIDI_global.sigusr1_count;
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

    /* A wait from the MPI layer (with hooks) may leave out a transport its requests do not use;
     * the ceiling and global progress poll it too. Without hooks, a caller asks for one
     * transport on purpose (reentrant safety), so it is never widened. */
    bool may_widen = (flag & MPIDI_PROGRESS_HOOKS) &&
        (flag & MPIDI_PROGRESS_ALL) != MPIDI_PROGRESS_ALL;

#if MPIDI_CH4_MAX_VCIS == 1
    /* fast path for single vci */
    MPIDI_PROGRESS(0, false);
#else
    /* multiple vci */
    bool is_explicit_vci = (state->vci_count == 1 && MPIDI_VCI_IS_EXPLICIT(state->vci[0]));
    if (is_explicit_vci && may_widen) {
        /* an explicit vci gets no global progress, so poll all of its transports */
        flag |= MPIDI_PROGRESS_ALL;
    }
    if (!is_explicit_vci && MPIDI_do_global_progress()) {
        if (may_widen) {
            flag |= MPIDI_PROGRESS_ALL;
        }
        for (int vci = 0; vci < MPIDI_global.n_vcis; vci++) {
            MPIDI_PROGRESS(vci, true);
        }
    } else {
        for (int i = 0; i < state->vci_count; i++) {
            int vci = state->vci[i];
            if (vci >= MPIDI_global.n_total_vcis) {
                continue;
            }
            MPIDI_PROGRESS(vci, false);
        }
    }
#endif

    if (may_widen && (!made_progress || (++state->busy_count & 63) == 0)) {
        mpi_errno = MPIDI_progress_ceiling(state, flag, &made_progress);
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
    state->flag = MPIDI_PROGRESS_ALL;
    state->busy_count = 0;
    /* For lockless, no VCI lock is needed during NM progress */
    if (MPIDI_CH4_MT_MODEL == MPIDI_CH4_MT_LOCKLESS) {
        state->flag |= MPIDI_PROGRESS_NM_LOCKLESS;
    }

    /* global progress by default */
    for (int i = 0; i < MPIDI_global.n_vcis; i++) {
        state->vci[i] = i;
    }
    state->vci_count = MPIDI_global.n_vcis;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_Progress_test(int flags)
{
    MPID_Progress_state state;
    MPIDI_progress_state_init(&state);
    state.flag = flags;
    return MPIDI_progress_test(&state);
}

/* provide an internal direct progress function. This is used in e.g. RMA, where
 * we need poke internal progress from inside a per-vci lock.
 */
MPL_STATIC_INLINE_PREFIX int MPIDI_progress_test_vci(int vci)
{
    int mpi_errno = MPI_SUCCESS;

    if (!MPIDI_VCI_IS_EXPLICIT(vci) && MPIDI_do_global_progress()) {
        MPID_THREAD_CS_EXIT(VCI, MPIDI_VCI_LOCK(vci));
        mpi_errno = MPID_Progress_test(NULL);
        MPID_THREAD_CS_ENTER(VCI, MPIDI_VCI_LOCK(vci));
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
        state.flag = MPIDI_PROGRESS_ALL;
        /* For lockless, no VCI lock is needed during NM progress */
        if (MPIDI_CH4_MT_MODEL == MPIDI_CH4_MT_LOCKLESS) {
            state.flag |= MPIDI_PROGRESS_NM_LOCKLESS;
        }

        state.vci[0] = stream_ptr->vci;
        state.vci_count = 1;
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
