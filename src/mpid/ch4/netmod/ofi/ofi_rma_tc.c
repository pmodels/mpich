/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "ofi_impl.h"
#include <time.h>
#include <x86intrin.h>

/*
=== BEGIN_MPI_T_CVAR_INFO_BLOCK ===

cvars:
    - name        : MPIR_CVAR_CH4_RMA_TC
      category    : CH4
      type        : boolean
      default     : false
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        RMA get traffic control. A get is held in a per-target queue while the estimated time
        to drain what is already in flight to its target exceeds a latency budget
        (MPIR_CVAR_CH4_RMA_TC_BUDGET_NS, or MPIR_CVAR_CH4_RMA_TC_BUDGET_AM_NS on the
        active-message path). Held gets are released as the backlog falls, as active-message
        get batches or as individual gets, chosen by a cost model.

    - name        : MPIR_CVAR_CH4_RMA_TC_BUDGET_NS
      category    : CH4
      type        : int
      default     : 20000
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Latency budget (theta) of RMA traffic control for gets that go native, in ns.

    - name        : MPIR_CVAR_CH4_RMA_TC_BUDGET_AM_NS
      category    : CH4
      type        : int
      default     : 2000
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Latency budget of RMA traffic control for gets that go through active messages
        (device windows without HMEM, or OFI RMA off), in ns. Individual active-message gets
        cost the target CPU without building a backlog, so this budget is small.

    - name        : MPIR_CVAR_CH4_RMA_TC_COLD_BUDGET
      category    : CH4
      type        : int
      default     : 1
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Gets per target that RMA traffic control lets go straight out before it has a latency
        estimate (all origins start at once; a fan-in target sees this times the origins).

    - name        : MPIR_CVAR_CH4_RMA_TC_TARGET_MAX
      category    : CH4
      type        : int
      default     : 0
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Hard limit on native gets in flight from this origin to one target under RMA traffic
        control (an active-message batch counts as one). A target NIC can fail on the count of
        outstanding reads while their latency is still low, which the latency budget cannot see.
        0 (default) means max(4, MPIR_CVAR_CH4_RMA_TC_NIC_READS / number of off-node ranks in
        the window), so that all origins together stay under the NIC's limit.

    - name        : MPIR_CVAR_CH4_RMA_TC_NIC_READS
      category    : CH4
      type        : int
      default     : 768
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Outstanding native reads a target NIC is assumed to take, for the default of
        MPIR_CVAR_CH4_RMA_TC_TARGET_MAX (Aurora CXI fails between about 840 and 2500).

    - name        : MPIR_CVAR_CH4_RMA_TC_N_AM
      category    : CH4
      type        : int
      default     : -1
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        A batch of gets that would go native is sent as one active-message get batch
        when it has at least this many entries; smaller ones go as individual native
        gets. 0 keeps native batches native. -1 picks N_am from the batch's mean piece
        size with the cost model fitted on Aurora (about 8 at 8 B, 16 at 64 B, 32 at
        512 B, never above ~700 B).

    - name        : MPIR_CVAR_CH4_RMA_TC_BATCH_BYTES
      category    : CH4
      type        : int
      default     : 0
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Largest reply of one get batch, in bytes (B_max). A batch is closed when adding
        a piece would exceed it. A get larger than this does not join a batch. 0 means the
        largest reply that still goes eager (the AM eager limit minus a margin); a larger
        value makes big batches reply by rendezvous.

    - name        : MPIR_CVAR_CH4_RMA_TC_BATCH_MAX
      category    : CH4
      type        : int
      default     : 1024
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Largest number of entries in one get batch.

    - name        : MPIR_CVAR_CH4_RMA_TC_STATS
      category    : CH4
      type        : boolean
      default     : false
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Print per-window RMA traffic control statistics at window free (testing).

    - name        : MPIR_CVAR_CH4_RMA_TC_TRACE
      category    : CH4
      type        : int
      default     : 0
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        For testing: when > 0, one rank (MPIR_CVAR_CH4_RMA_TC_TRACE_RANK) records an
        estimator sample every k-th get and at every poll, and writes them at window free to
        tc_est.<rank>.<serial>.txt in the current directory (at most 400000 samples).

    - name        : MPIR_CVAR_CH4_RMA_TC_OBSERVE
      category    : CH4
      type        : boolean
      default     : false
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        For testing (traffic control v2, study 1): run the backlog estimators on every get
        but never hold one; every get is issued right away. Statistics with
        MPIR_CVAR_CH4_RMA_TC_STATS, samples with MPIR_CVAR_CH4_RMA_TC_TRACE.

    - name        : MPIR_CVAR_CH4_RMA_TC_EST_CAP
      category    : CH4
      type        : int
      default     : 64
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Backlog estimator: the completion counter (an MMIO read) is read on a back-off
        schedule. While the in-flight count and latency stay steady, the interval doubles,
        up to this many times the measured latency; when they grow, gets are queued, or the
        backlog nears the budget, it is read about every backlog/4.

    - name        : MPIR_CVAR_CH4_RMA_TC_EST_WINDOW_NS
      category    : CH4
      type        : int
      default     : 5000
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Backlog estimator: shortest interval, in ns, over which a completion rate is
        measured; shorter intervals are merged into the next one.

    - name        : MPIR_CVAR_CH4_RMA_TC_EST_SMOOTH
      category    : CH4
      type        : int
      default     : 4
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Backlog estimator: each rate measurement moves the smoothed rate by 1/SMOOTH of
        the difference.

    - name        : MPIR_CVAR_CH4_RMA_TC_COST_NAT_NS
      category    : CH4
      type        : int
      default     : 310
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Cost model: per-get cost of a native get, in ns (uncontended issue gap).

    - name        : MPIR_CVAR_CH4_RMA_TC_COST_NAT_BW
      category    : CH4
      type        : int
      default     : 23000
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Cost model: native get bandwidth in bytes per microsecond (MB/s).

    - name        : MPIR_CVAR_CH4_RMA_TC_PROBE_INTERVAL
      category    : CH4
      type        : int
      default     : 0
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Backlog estimator E2: every k-th get (if its target has no probe outstanding and
        it is not an Rget) carries its own completion, and its latency is measured.
        0 turns probes off.

    - name        : MPIR_CVAR_CH4_RMA_TC_TRACE_RANK
      category    : CH4
      type        : int
      default     : -1
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Rank (in the window's communicator) that records the trace; -1 means the last rank.

=== END_MPI_T_CVAR_INFO_BLOCK ===
*/

/* RMA get traffic control v2 (design: notes/plan/mpich/20261210-rma-traffic-control-v2-design.md).
 *
 * All state is per window and is touched only under the window's vci lock. A get that is small
 * and contiguous on both sides is "eligible". An eligible get goes straight out when its target
 * has nothing queued and the estimated backlog to that target is under the latency budget
 * (theta; a smaller one on the AM path); otherwise it joins the target's queue. Targets with
 * queued gets are on a ready list. Dispatch (after each get, from the async entry, and at sync)
 * releases queued gets while the backlog stays under the budget, in chunks chosen by a cost
 * model: an AM get batch when enough small pieces are queued (always on the AM path), else
 * one native get. Synchronization keeps pacing until the covered queues are empty.
 *
 * Backlog estimate (study 1): native gets complete through the window's completion counter, an
 * MMIO read done on a back-off schedule (EST_CAP). A ring of (issued count, issue time,
 * target) per get turns counter values into the latency of the newest get seen complete (E1L)
 * and per-target in-flight counts (FIFO completion assumed). Backlog of a target = max(E1L or
 * the age of the oldest get still in flight, the latency or current age of the target's probe).
 * AM ops use the same scheme with MPIDIG's off-node AM counters. Before any latency is known,
 * COLD_BUDGET gets per target go straight. */

typedef struct tc_entry {
    void *origin_addr;
    MPI_Aint origin_count;
    MPI_Datatype origin_datatype;
    MPI_Aint target_disp;
    MPI_Aint target_count;
    MPI_Datatype target_datatype;
    void *origin_ptr;           /* contiguous start at the origin */
    MPI_Aint target_lb;
    MPI_Aint len;
    MPIR_Request *ureq;         /* Rget request handed to the user, or NULL */
    double t_held;
} tc_entry_t;

/* held gets of one target, e[head..n) */
typedef struct tc_queue {
    int target;
    MPIDI_av_entry_t *av;
    bool is_dev;                /* origin buffers in device memory */
    bool native;                /* entries would go native if issued alone */
    int head, n, cap;
    MPI_Aint bytes;             /* bytes queued */
    tc_entry_t *e;
    struct tc_queue *next, *prev;       /* ready list */
} tc_queue_t;

/* an issued unit that needs reaping: Rget requests to complete, descriptors to free */
typedef struct tc_flight {
    MPIR_Request *ireq;
    int n;
    MPIR_Request **ureqs;       /* n entries, some may be NULL */
    MPIDIG_get_batch_desc_t *descs;
    struct tc_flight *next, *prev;
} tc_flight_t;

typedef struct MPIDI_OFI_tc {
    MPIR_Win *win;
    int vci;
    int comm_size;
    int target_max;             /* native gets in flight per target, see TC_TARGET_MAX */
    bool control;               /* false: observe only */
    double budget_nat, budget_am;       /* us */
    tc_queue_t **q;             /* per target, created when first needed */
    tc_queue_t *ready;          /* targets with queued gets */
    int *out_nat, *out_am;      /* per target in flight, from the completion rings */
    int *cold_used;             /* per target gets sent before a latency estimate existed */
    tc_flight_t *flights;
    bool registered;
    bool dispatching;           /* dispatch() is walking the ready list */
    /* origin memory kind cache: 2 MB region of the last queried pointer */
    uintptr_t dev_cache_region;
    bool dev_cache_valid, dev_cache_is_dev;
    /* backlog estimation, see the description above and the "backlog estimation" section */
    struct tc_est {
        bool on;
        /* native: checkpoints of (issued count, cumulative predicted work in us) */
        uint64_t *ck_issued;
        double *ck_cum;
        double *ck_t;           /* issue time */
        int *ck_tgt;            /* target */
        unsigned ck_head, ck_tail, ck_mask;     /* ring; tail = oldest not known complete */
        double cum_work;
        uint64_t last_issued;
        double next_read, read_int;     /* back-off schedule of counter reads (us) */
        double prev_n, prev_b;  /* in-flight count and backlog at the previous read */
        double b_nat, b_am;     /* backlog at the last read (native) / last AM check */
        bool clear;             /* both backlogs known and under their budgets (fast path) */
        bool synced;            /* a whole-window sync completed everything issued before it */
        uint64_t iss_at_read;   /* native issued count at the last read */
        double tau;             /* us per native get at the measured drain rate */
        double slack;           /* budget - backlog at the last read */
        double c0, inv_bw;      /* cost model: us per get, us per byte */
        /* last completion counter read */
        uint64_t nat_done;
        double nat_done_work, t_read;
        /* rate window */
        uint64_t win_done;
        double win_work, win_t;
        bool win_busy;
        double rate_w, rate_c;  /* predicted us completed per busy us; ops per busy us */
        double busy;            /* busy time in the current rate window */
        double lat;             /* E1L: issue-to-seen latency of the newest op seen complete */
        double lat_t;           /* when lat was measured (0: never) */
        /* AM */
        unsigned am_done;
        double am_win_t;
        unsigned am_win_done;
        bool am_win_busy;
        double rate_am;         /* AM ops per busy us */
        double am_busy, am_t_prev;
        unsigned *am_ck_idx;    /* AM ops: (done count at completion, issue time, target) ring */
        double *am_ck_t;
        int *am_ck_tgt;
        unsigned am_ck_head, am_ck_tail;
        double am_lat, am_lat_t;
        /* probes (E2) */
        int probe_countdown;
        int n_probes;
        MPIR_Request **probe_req;       /* per target */
        double *probe_t0, *probe_lat, *probe_tlat;
        int *probe_list;        /* targets with an outstanding probe */
        /* trace */
        int trace_every;
        uint64_t trace_count;
        struct tc_est_rec {
            double t;
            char kind;          /* 'S' sample, 'P' probe */
            int target;         /* probe target */
            uint64_t nat_issued, nat_done;
            unsigned am_done, am_inflight;
            float e0, e1w, e1c, eam, rate_w, rate_c, lat, e1l, eaml;
        } *rec;
        int rec_n, rec_cap;
        double t0;
        uint64_t n_reads, n_samples, n_probes_done;
        double sum_e1w;
    } est;
    /* statistics, see MPIDI_OFI_tc_free */
    struct {
        uint64_t gets, straight, held, cold_sends;
        uint64_t batches_am, batch_pieces, singles;
        uint64_t sync_waits, sync_bursts;
        double held_us;
        int queue_max;
        uint64_t batch_sizes[12];       /* AM batch sizes, log2 buckets */
    } st;
    /* test-only per-epoch stats (env MPIR_TC_EPOCH_STATS), printed at each whole-window sync */
    struct {
        bool on;
        int epoch;
        uint64_t gets, straight, held, batches, nat_issued;
        int n_read_max, raw_max;
    } ep;
} MPIDI_OFI_tc_t;

static int tc_poll(MPIDI_OFI_async_t * entry);
static int est_init(struct MPIDI_OFI_tc *tc);
static void est_update(struct MPIDI_OFI_tc *tc, bool from_poll, double now);
static bool est_idle(struct MPIDI_OFI_tc *tc);
static inline double tc_now_us(void);
static inline double est_tau_cold(struct MPIDI_OFI_tc *tc);
static inline void est_after_issue(struct MPIDI_OFI_tc *tc, MPI_Aint len, double t_issue,
                                   int target);

/* B_max in bytes: the CVAR, or by default the largest batch reply that still goes eager (a
 * reply at or above the eager limit takes the rendezvous path, which registers an MR per
 * message: the resource issue #7118 is about) */
static MPI_Aint tc_batch_bytes(void)
{
    if (MPIR_CVAR_CH4_RMA_TC_BATCH_BYTES > 0)
        return MPIR_CVAR_CH4_RMA_TC_BATCH_BYTES;
    return MPIDI_NM_am_eager_limit() - 256;
}

static bool win_has_native(MPIR_Win * win)
{
    return MPIDI_OFI_ENABLE_RMA && MPIDI_OFI_WIN(win).issued_cntr != NULL;
}

/* Pieces from which queued native gets go as one AM get batch. Auto (-1): the AM batch beats
 * n native gets when o_am + n (g + k s) < o_nat + n b_nat, with the C1c fit on Aurora (2 nodes,
 * 12 ppn, host): o_am - o_nat = 3.1 us, b_nat = 0.34 us, g = 0.095 us, k = 0.00032 us/B. */
static int queue_nam(tc_queue_t * q)
{
    if (MPIR_CVAR_CH4_RMA_TC_N_AM > 0)
        return MPIR_CVAR_CH4_RMA_TC_N_AM;
    if (MPIR_CVAR_CH4_RMA_TC_N_AM == 0)
        return INT_MAX;
    int avail = q->n - q->head;
    double s = avail > 0 ? (double) q->bytes / avail : 0;
    double denom = 0.34 - 0.095 - 0.00032 * s;
    if (denom <= 0.01)
        return INT_MAX;
    double n = 3.1 / denom;
    return n < 2 ? 2 : (int) n + 1;
}

/* -- state -- */

static int tc_get_state(MPIR_Win * win, MPIDI_OFI_tc_t ** tc_out)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_OFI_tc_t *tc = MPIDI_OFI_WIN(win).tc;
    if (!tc) {
        tc = MPL_calloc(1, sizeof(MPIDI_OFI_tc_t), MPL_MEM_RMA);
        MPIR_ERR_CHKANDJUMP(!tc, mpi_errno, MPI_ERR_OTHER, "**nomem");
        tc->win = win;
        tc->vci = MPIDI_WIN(win, am_vci);
        tc->control = MPIR_CVAR_CH4_RMA_TC;
        tc->budget_nat = MPIR_CVAR_CH4_RMA_TC_BUDGET_NS * 1e-3;
        tc->budget_am = MPIR_CVAR_CH4_RMA_TC_BUDGET_AM_NS * 1e-3;
        tc->comm_size = win->comm_ptr->local_size;
        int n = tc->comm_size;
        if (MPIR_CVAR_CH4_RMA_TC_TARGET_MAX > 0) {
            tc->target_max = MPIR_CVAR_CH4_RMA_TC_TARGET_MAX;
        } else {
            int remote = 0;
            for (int r = 0; r < n; r++)
                remote += !MPIDI_rank_is_local(r, win->comm_ptr);
            tc->target_max = remote > 0 ? MPIR_CVAR_CH4_RMA_TC_NIC_READS / remote : INT_MAX;
            if (tc->target_max < 4)
                tc->target_max = 4;
        }
        tc->q = MPL_calloc(n, sizeof(tc_queue_t *), MPL_MEM_RMA);
        tc->out_nat = MPL_calloc(n, sizeof(int), MPL_MEM_RMA);
        tc->out_am = MPL_calloc(n, sizeof(int), MPL_MEM_RMA);
        tc->cold_used = MPL_calloc(n, sizeof(int), MPL_MEM_RMA);
        MPIR_ERR_CHKANDJUMP(!tc->q || !tc->out_nat || !tc->out_am || !tc->cold_used, mpi_errno,
                            MPI_ERR_OTHER, "**nomem");
        mpi_errno = est_init(tc);
        MPIR_ERR_CHECK(mpi_errno);
        tc->ep.on = getenv("MPIR_TC_EPOCH_STATS") != NULL;
        tc->ep.nat_issued = tc->est.last_issued;
        MPIDI_OFI_WIN(win).tc = tc;
    }
    *tc_out = tc;
  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static int tc_register(MPIDI_OFI_tc_t * tc)
{
    int mpi_errno = MPI_SUCCESS;
    if (!tc->registered) {
        mpi_errno = MPIDI_OFI_async_add(tc->vci, tc_poll, tc);
        MPIR_ERR_CHECK(mpi_errno);
        tc->registered = true;
    }
  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* -- backlog estimation (v2 study 1) --
 *
 * The estimators predict T_drain, the time until everything in flight on the window has
 * completed. Native gets complete through the window's completion counter (an MMIO read, so it
 * is read on a back-off schedule, see est_read). Each native get adds its predicted cost
 * (cost model, us) to a cumulative sum; a ring of (issued count, cumulative cost) checkpoints
 * turns a counter value into completed work, assuming FIFO completion. Over windows of at least
 * EST_WINDOW_NS in which the window was busy, the completion rate is measured, in predicted us
 * per us (rate_w) and in ops per us (rate_c). Estimates, with age = time since the counter read:
 *   E0  = W - age                (static model, rate 1)
 *   E1w = W / rate_w - age       (counter rate, cost weighted)
 *   E1c = N / rate_c - age       (counter rate, op count)
 *   Eam = N_am / rate_am         (AM ops, from MPIDIG's software counters)
 * E2 (probes): every PROBE_INTERVAL-th get carries a completion; its latency is recorded per
 * target. Completions need the CQ polled, so a counter read with probes outstanding also runs
 * progress. */

/* time in us from the TSC, calibrated once against CLOCK_MONOTONIC */
static double tc_tsc_inv;       /* us per tick */
static uint64_t tc_tsc0;

static void tc_tsc_calibrate(void)
{
    struct timespec a, b;
    if (tc_tsc_inv > 0)
        return;
    clock_gettime(CLOCK_MONOTONIC, &a);
    uint64_t c0 = __rdtsc();
    double ta = a.tv_sec * 1e6 + a.tv_nsec * 1e-3, tb;
    do {
        clock_gettime(CLOCK_MONOTONIC, &b);
        tb = b.tv_sec * 1e6 + b.tv_nsec * 1e-3;
    } while (tb - ta < 1000);
    uint64_t c1 = __rdtsc();
    tc_tsc0 = c0;
    tc_tsc_inv = (tb - ta) / (double) (c1 - c0);
}

static inline double tc_now_us(void)
{
    return (double) (__rdtsc() - tc_tsc0) * tc_tsc_inv;
}

static int est_init(MPIDI_OFI_tc_t * tc)
{
    int mpi_errno = MPI_SUCCESS;
    struct tc_est *e = &tc->est;
    unsigned size = 16384;
    e->on = true;
    e->ck_mask = size - 1;
    tc_tsc_calibrate();
    e->c0 = MPIR_CVAR_CH4_RMA_TC_COST_NAT_NS * 1e-3;
    e->inv_bw = 1.0 / MPIR_CVAR_CH4_RMA_TC_COST_NAT_BW;
    e->read_int = 5.0;  /* budget/4 with the default budget; reset per burst in est_after_issue */
    e->tau = est_tau_cold(tc);
    e->ck_issued = MPL_malloc(size * sizeof(uint64_t), MPL_MEM_RMA);
    e->ck_cum = MPL_malloc(size * sizeof(double), MPL_MEM_RMA);
    e->ck_t = MPL_malloc(size * sizeof(double), MPL_MEM_RMA);
    e->am_ck_idx = MPL_malloc(size * sizeof(unsigned), MPL_MEM_RMA);
    e->am_ck_t = MPL_malloc(size * sizeof(double), MPL_MEM_RMA);
    e->ck_tgt = MPL_malloc(size * sizeof(int), MPL_MEM_RMA);
    e->am_ck_tgt = MPL_malloc(size * sizeof(int), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!e->ck_issued || !e->ck_cum || !e->ck_t || !e->am_ck_idx || !e->am_ck_t ||
                        !e->ck_tgt || !e->am_ck_tgt, mpi_errno, MPI_ERR_OTHER, "**nomem");
    double now = tc_now_us();
    if (win_has_native(tc->win)) {
        e->last_issued = MPIDI_OFI_win_read_issued_cntr(tc->win);
        e->nat_done = fi_cntr_read(MPIDI_OFI_WIN(tc->win).cmpl_cntr);
    }
    e->win_done = e->nat_done;
    e->t_read = e->win_t = e->am_win_t = e->am_t_prev = now;
    e->am_done = e->am_win_done = (unsigned) MPIR_cc_get(MPIDIG_WIN(tc->win, am_done_total));
    if (MPIR_CVAR_CH4_RMA_TC_PROBE_INTERVAL > 0) {
        int n = tc->comm_size;
        e->probe_countdown = MPIR_CVAR_CH4_RMA_TC_PROBE_INTERVAL;
        e->probe_req = MPL_calloc(n, sizeof(MPIR_Request *), MPL_MEM_RMA);
        e->probe_t0 = MPL_calloc(n, sizeof(double), MPL_MEM_RMA);
        e->probe_lat = MPL_calloc(n, sizeof(double), MPL_MEM_RMA);
        e->probe_tlat = MPL_calloc(n, sizeof(double), MPL_MEM_RMA);
        e->probe_list = MPL_calloc(n, sizeof(int), MPL_MEM_RMA);
        MPIR_ERR_CHKANDJUMP(!e->probe_req || !e->probe_t0 || !e->probe_lat || !e->probe_tlat ||
                            !e->probe_list, mpi_errno, MPI_ERR_OTHER, "**nomem");
    }
    int trank = MPIR_CVAR_CH4_RMA_TC_TRACE_RANK;
    if (trank < 0)
        trank = tc->comm_size - 1;
    if (MPIR_CVAR_CH4_RMA_TC_TRACE > 0 && tc->win->comm_ptr->rank == trank) {
        e->trace_every = MPIR_CVAR_CH4_RMA_TC_TRACE;
        e->rec_cap = 400000;
        e->rec = MPL_malloc(e->rec_cap * sizeof(struct tc_est_rec), MPL_MEM_RMA);
        MPIR_ERR_CHKANDJUMP(!e->rec, mpi_errno, MPI_ERR_OTHER, "**nomem");
        e->t0 = now;
    }
  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static void est_free(MPIDI_OFI_tc_t * tc)
{
    struct tc_est *e = &tc->est;
    MPL_free(e->ck_issued);
    MPL_free(e->ck_cum);
    MPL_free(e->ck_t);
    MPL_free(e->am_ck_idx);
    MPL_free(e->am_ck_t);
    MPL_free(e->ck_tgt);
    MPL_free(e->am_ck_tgt);
    MPL_free(e->probe_req);
    MPL_free(e->probe_t0);
    MPL_free(e->probe_lat);
    MPL_free(e->probe_tlat);
    MPL_free(e->probe_list);
    MPL_free(e->rec);
}


/* account a get just issued (len bytes); native ops show up in the issued counter */
static inline void est_after_issue(MPIDI_OFI_tc_t * tc, MPI_Aint len, double t_issue, int target)
{
    struct tc_est *e = &tc->est;
    uint64_t issued = win_has_native(tc->win) ? MPIDI_OFI_win_read_issued_cntr(tc->win) : 0;
    if (!win_has_native(tc->win) || issued == e->last_issued) {
        /* went via AM (or to an on-node target, which the AM counters do not count) */
        unsigned n = (unsigned) MPIR_cc_get(MPIDIG_WIN(tc->win, am_inflight_cnts));
        unsigned d = (unsigned) MPIR_cc_get(MPIDIG_WIN(tc->win, am_done_total));
        if (n == 0)
            return;     /* on-node target: not an off-node AM op */
        if (e->am_ck_head - e->am_ck_tail > e->ck_mask) {
            tc->out_am[e->am_ck_tgt[e->am_ck_tail & e->ck_mask]]--;
            e->am_ck_tail++;
        }
        e->am_ck_idx[e->am_ck_head & e->ck_mask] = d + n;       /* done count once it completes */
        e->am_ck_t[e->am_ck_head & e->ck_mask] = t_issue;
        e->am_ck_tgt[e->am_ck_head & e->ck_mask] = target;
        e->am_ck_head++;
        tc->out_am[target]++;
        return;
    }
    if (e->last_issued == e->nat_done && e->next_read < t_issue)
        e->next_read = t_issue + e->read_int;   /* idle: first read one interval after this */
    e->cum_work += e->c0 * (double) (issued - e->last_issued) + e->inv_bw * (double) len;
    e->last_issued = issued;
    if (e->ck_head - e->ck_tail > e->ck_mask) {
        /* full: drop the oldest checkpoint (counted as complete) */
        tc->out_nat[e->ck_tgt[e->ck_tail & e->ck_mask]]--;
        e->ck_tail++;
    }
    e->ck_issued[e->ck_head & e->ck_mask] = issued;
    e->ck_cum[e->ck_head & e->ck_mask] = e->cum_work;
    e->ck_t[e->ck_head & e->ck_mask] = t_issue;
    e->ck_tgt[e->ck_head & e->ck_mask] = target;
    e->ck_head++;
    tc->out_nat[target]++;
}

static inline void est_rate(double *rate, double inst)
{
    if (*rate <= 0)
        *rate = inst;
    else
        *rate += (inst - *rate) / MPIR_CVAR_CH4_RMA_TC_EST_SMOOTH;
}

/* before a drain rate is measured: COLD_BUDGET gets per budget (all origins may start at once) */
static inline double est_tau_cold(MPIDI_OFI_tc_t * tc)
{
    int c = MPIR_CVAR_CH4_RMA_TC_COLD_BUDGET > 0 ? MPIR_CVAR_CH4_RMA_TC_COLD_BUDGET : 1;
    return tc->budget_nat / c;
}

static inline void est_set_clear(MPIDI_OFI_tc_t * tc)
{
    struct tc_est *e = &tc->est;
    bool nat_ok = e->lat_t > 0 && e->b_nat < tc->budget_nat;
    bool am_ok = e->am_ck_tail == e->am_ck_head || (e->am_lat_t > 0 && e->b_am < tc->budget_am);
    e->clear = nat_ok && am_ok;
}

/* After a whole-window synchronization everything issued before it is complete (the sync hook
 * calls MPIDI_OFI_tc_flush before its wait, and all queued gets were issued by then). Retire the
 * rings without reading the counter, and start the next burst with a short read interval. */
static void est_synced(MPIDI_OFI_tc_t * tc, double now)
{
    struct tc_est *e = &tc->est;
    e->synced = false;
    if (e->lat_t == 0 && e->ck_tail != e->ck_head) {
        e->lat = 1.0;   /* no measurement yet: the default latency */
        e->lat_t = now;
    }
    while (e->ck_tail != e->ck_head) {
        tc->out_nat[e->ck_tgt[e->ck_tail & e->ck_mask]]--;
        e->ck_tail++;
    }
    e->nat_done = e->last_issued;
    e->nat_done_work = e->cum_work;
    /* completions retired here happened outside any measured busy interval: start a new rate
     * window, or the next window counts them and overstates the drain rate */
    e->win_done = e->nat_done;
    e->win_work = e->nat_done_work;
    e->busy = 0;
    e->am_win_done = (unsigned) MPIR_cc_get(MPIDIG_WIN(tc->win, am_done_total));
    e->am_busy = 0;
    while (e->am_ck_tail != e->am_ck_head) {
        tc->out_am[e->am_ck_tgt[e->am_ck_tail & e->ck_mask]]--;
        e->am_ck_tail++;
    }
    e->b_nat = e->b_am = 0;
    e->win_busy = e->am_win_busy = false;
    e->iss_at_read = e->last_issued;
    e->t_read = now;
    e->slack = tc->budget_nat;
    /* every origin starts its next burst at the same time (after the sync): send one get per
     * budget until the first read of the burst refreshes the drain rate */
    e->tau = est_tau_cold(tc);
    e->read_int = 0.25 * tc->budget_nat < 5.0 ? 0.25 * tc->budget_nat : 5.0;
    e->prev_n = e->prev_b = 0;
    e->next_read = now + e->read_int;
    est_set_clear(tc);
}

static void est_read(MPIDI_OFI_tc_t * tc, double now)
{
    struct tc_est *e = &tc->est;
    uint64_t done = fi_cntr_read(MPIDI_OFI_WIN(tc->win).cmpl_cntr);
    double t_newest = -1;
    e->n_reads++;
    while (e->ck_tail != e->ck_head && e->ck_issued[e->ck_tail & e->ck_mask] <= done) {
        e->nat_done_work = e->ck_cum[e->ck_tail & e->ck_mask];
        t_newest = e->ck_t[e->ck_tail & e->ck_mask];
        tc->out_nat[e->ck_tgt[e->ck_tail & e->ck_mask]]--;
        e->ck_tail++;
    }
    if (e->ck_tail == e->ck_head) {
        e->nat_done_work = e->cum_work;
        /* nothing in flight: per-target counts are exactly 0 (FIFO attribution may have moved
         * counts between targets whose gets completed out of order) */
        if (done == e->last_issued)
            memset(tc->out_nat, 0, tc->comm_size * sizeof(int));
    }
    if (t_newest >= 0) {
        e->lat = now - t_newest;
        e->lat_t = now;
    }
    /* the interval since the last read counts as busy if work was in flight at its start */
    if (e->win_busy)
        e->busy += now - e->t_read;
    if (e->busy * 1e3 >= MPIR_CVAR_CH4_RMA_TC_EST_WINDOW_NS) {
        est_rate(&e->rate_w, (e->nat_done_work - e->win_work) / e->busy);
        est_rate(&e->rate_c, (double) (done - e->win_done) / e->busy);
        e->busy = 0;
        e->win_done = done;
        e->win_work = e->nat_done_work;
    } else if (!e->win_busy) {
        e->win_done = done;
        e->win_work = e->nat_done_work;
    }
    e->win_busy = e->last_issued > done;
    e->nat_done = done;
    e->t_read = now;

    /* backlog now, and the next read: back off while steady, read often while growing, while
     * gets are queued, or near the budget */
    double n = (double) (e->last_issued - done);
    double b = 0;
    if (e->ck_tail != e->ck_head) {
        double age = now - e->ck_t[e->ck_tail & e->ck_mask];
        b = e->lat > age ? e->lat : age;
    }
    e->b_nat = b;
    if (tc->ep.on && n > tc->ep.n_read_max)
        tc->ep.n_read_max = (int) n;
    /* hold decisions need the backlog only to within ~budget/4, so reads are never more often
     * than that; growth = the backlog rose by more than budget/8 since the last read */
    double lref = e->lat_t > 0 && e->lat > 1.0 ? e->lat : 1.0;
    double rmin = 0.25 * tc->budget_nat;
    if (rmin > 5.0)
        rmin = 5.0;
    if (rmin < 1.0)
        rmin = 1.0;
    bool grow = b > 1.5 * e->prev_b + 0.125 * tc->budget_nat;
    if (grow || tc->ready || b > 0.5 * tc->budget_nat) {
        e->read_int = b / 4 > rmin ? b / 4 : rmin;
    } else {
        e->read_int *= 2;
        if (e->read_int > MPIR_CVAR_CH4_RMA_TC_EST_CAP * lref)
            e->read_int = MPIR_CVAR_CH4_RMA_TC_EST_CAP * lref;
    }
    e->next_read = now + e->read_int;
    e->prev_n = n;
    e->prev_b = b;
    /* between reads, gets issued faster than the measured drain rate add to the backlog */
    e->iss_at_read = e->last_issued;
    e->tau = e->rate_c > 0 ? 1.0 / e->rate_c : est_tau_cold(tc);
    e->slack = tc->budget_nat - b;
    est_set_clear(tc);
}

/* native backlog growth since the last read: issued beyond what the drain rate clears */
static inline double est_growth(MPIDI_OFI_tc_t * tc, double now)
{
    struct tc_est *e = &tc->est;
    double g = e->tau * (double) (e->last_issued - e->iss_at_read) - (now - e->t_read);
    return g > 0 ? g : 0;
}

static void est_am(MPIDI_OFI_tc_t * tc, double now, unsigned *inflight)
{
    struct tc_est *e = &tc->est;
    unsigned done = (unsigned) MPIR_cc_get(MPIDIG_WIN(tc->win, am_done_total));
    unsigned n = (unsigned) MPIR_cc_get(MPIDIG_WIN(tc->win, am_inflight_cnts));
    double t_newest = -1;
    while (e->am_ck_tail != e->am_ck_head &&
           (int) (done - e->am_ck_idx[e->am_ck_tail & e->ck_mask]) >= 0) {
        t_newest = e->am_ck_t[e->am_ck_tail & e->ck_mask];
        tc->out_am[e->am_ck_tgt[e->am_ck_tail & e->ck_mask]]--;
        e->am_ck_tail++;
    }
    if (t_newest >= 0) {
        e->am_lat = now - t_newest;
        e->am_lat_t = now;
    }
    if (n == 0 && e->am_ck_tail != e->am_ck_head) {
        /* no AM op in flight: retire the ring and the per-target counts exactly */
        e->am_ck_tail = e->am_ck_head;
        memset(tc->out_am, 0, tc->comm_size * sizeof(int));
    } else if (n == 0 && e->am_ck_tail == e->am_ck_head && t_newest >= 0) {
        memset(tc->out_am, 0, tc->comm_size * sizeof(int));
    }
    if (e->am_win_busy)
        e->am_busy += now - e->am_t_prev;
    if (e->am_busy * 1e3 >= MPIR_CVAR_CH4_RMA_TC_EST_WINDOW_NS) {
        est_rate(&e->rate_am, (double) (done - e->am_win_done) / e->am_busy);
        e->am_busy = 0;
        e->am_win_done = done;
    } else if (!e->am_win_busy) {
        e->am_win_done = done;
    }
    e->am_win_busy = n > 0;
    e->am_t_prev = now;
    e->am_done = done;
    *inflight = n;
    double b = 0;
    if (e->am_ck_tail != e->am_ck_head) {
        double age = now - e->am_ck_t[e->am_ck_tail & e->ck_mask];
        b = e->am_lat > age ? e->am_lat : age;
    }
    e->b_am = b;
    est_set_clear(tc);
}

static inline void est_estimates(MPIDI_OFI_tc_t * tc, double now, unsigned am_inflight,
                                 double *e0, double *e1w, double *e1c, double *eam)
{
    struct tc_est *e = &tc->est;
    double age = now - e->t_read;
    double w = e->cum_work - e->nat_done_work;
    double n = (double) (e->last_issued - e->nat_done);
    double x;
    x = w - age;
    *e0 = x > 0 ? x : 0;
    x = e->rate_w > 0 ? w / e->rate_w - age : w - age;
    *e1w = x > 0 ? x : 0;
    x = e->rate_c > 0 ? n / e->rate_c - age : w - age;
    *e1c = x > 0 ? x : 0;
    *eam = e->rate_am > 0 ? am_inflight / e->rate_am : am_inflight * 3.4;
}

static void est_record(MPIDI_OFI_tc_t * tc, double now, char kind, int target, double lat,
                       unsigned am_inflight, uint64_t fresh_done)
{
    struct tc_est *e = &tc->est;
    if (e->rec_n >= e->rec_cap)
        return;
    struct tc_est_rec *r = &e->rec[e->rec_n++];
    double e0, e1w, e1c, eam;
    est_estimates(tc, now, am_inflight, &e0, &e1w, &e1c, &eam);
    r->t = now - e->t0;
    r->kind = kind;
    r->target = target;
    r->nat_issued = e->last_issued;
    r->nat_done = fresh_done;
    r->am_done = e->am_done;
    r->am_inflight = am_inflight;
    r->e0 = (float) e0;
    r->e1w = (float) e1w;
    r->e1c = (float) e1c;
    r->eam = (float) eam;
    r->rate_w = (float) e->rate_w;
    r->rate_c = (float) e->rate_c;
    r->lat = (float) lat;
    r->e1l = (float) (e->last_issued > e->nat_done ? e->b_nat : 0);
    r->eaml = (float) (am_inflight ? e->am_lat : 0);
}

static void est_probe_check(MPIDI_OFI_tc_t * tc, double now)
{
    struct tc_est *e = &tc->est;
    for (int i = 0; i < e->n_probes;) {
        int t = e->probe_list[i];
        if (!MPIR_Request_is_complete(e->probe_req[t])) {
            i++;
            continue;
        }
        double lat = now - e->probe_t0[t];
        e->probe_lat[t] = lat;
        e->probe_tlat[t] = now;
        e->n_probes_done++;
        if (e->rec)
            est_record(tc, now, 'P', t, lat, 0, e->nat_done);
        MPIDI_CH4_REQUEST_FREE(e->probe_req[t]);
        e->probe_req[t] = NULL;
        e->probe_list[i] = e->probe_list[--e->n_probes];
    }
}

/* called after each get and at each poll of the async entry */
static void est_update(MPIDI_OFI_tc_t * tc, bool from_poll, double now)
{
    struct tc_est *e = &tc->est;
    bool did_read = false;
    unsigned am_inflight = 0;

    if (e->synced)
        est_synced(tc, now);

    if (e->last_issued > e->nat_done && now >= e->next_read) {
        est_read(tc, now);
        did_read = true;
    }
    if (e->am_ck_tail != e->am_ck_head || e->rec)
        est_am(tc, now, &am_inflight);
    if (e->n_probes) {
        if (did_read && !from_poll) {
            int made_progress = 0;
            int mpi_errno = MPIDI_NM_progress(tc->vci, &made_progress);
            MPIR_Assertp(mpi_errno == MPI_SUCCESS);
            now = tc_now_us();
        }
        est_probe_check(tc, now);
    }
    if (e->rec) {
        e->n_samples++;
        if ((e->trace_count++ % e->trace_every) == 0) {
            uint64_t fresh = win_has_native(tc->win) ?
                fi_cntr_read(MPIDI_OFI_WIN(tc->win).cmpl_cntr) : 0;
            est_record(tc, now, 'S', -1, 0, am_inflight, fresh);
        }
        double e0, e1w, e1c, eam;
        est_estimates(tc, now, am_inflight, &e0, &e1w, &e1c, &eam);
        e->sum_e1w += e1w;
    }
}

static bool est_idle(MPIDI_OFI_tc_t * tc)
{
    struct tc_est *e = &tc->est;
    if (e->n_probes)
        return false;
    if (MPIR_cc_get(MPIDIG_WIN(tc->win, am_inflight_cnts)) > 0)
        return false;
    if (win_has_native(tc->win) && e->last_issued > e->nat_done)
        return false;
    return true;
}

/* -- issuing -- */

static int add_flight(MPIDI_OFI_tc_t * tc, MPIR_Request * ireq, int n, tc_entry_t * e,
                      MPIDIG_get_batch_desc_t * descs)
{
    int mpi_errno = MPI_SUCCESS;
    tc_flight_t *f = MPL_malloc(sizeof(tc_flight_t) + n * sizeof(MPIR_Request *), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!f, mpi_errno, MPI_ERR_OTHER, "**nomem");
    f->ireq = ireq;
    f->n = n;
    f->ureqs = (MPIR_Request **) (f + 1);
    for (int i = 0; i < n; i++)
        f->ureqs[i] = e[i].ureq;
    f->descs = descs;
    DL_APPEND(tc->flights, f);
    mpi_errno = tc_register(tc);
  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static void reap_flights(MPIDI_OFI_tc_t * tc)
{
    tc_flight_t *f, *tmp;
    DL_FOREACH_SAFE(tc->flights, f, tmp) {
        if (!MPIR_Request_is_complete(f->ireq))
            continue;
        for (int i = 0; i < f->n; i++) {
            if (f->ureqs[i])
                MPID_Request_complete(f->ureqs[i]);
        }
        MPIDI_CH4_REQUEST_FREE(f->ireq);
        MPL_free(f->descs);
        DL_DELETE(tc->flights, f);
        MPL_free(f);
    }
}

/* Issue one get now: as a probe when one is due (E2), else with the caller's request. The
 * estimators account for it. */
static int issue_now(MPIDI_OFI_tc_t * tc, void *origin_addr, MPI_Aint origin_count,
                     MPI_Datatype origin_datatype, int target, MPI_Aint target_disp,
                     MPI_Aint target_count, MPI_Datatype target_datatype, MPIDI_av_entry_t * av,
                     MPIDI_winattr_t winattr, MPIR_Request ** request, MPI_Aint len, double t_issue)
{
    int mpi_errno = MPI_SUCCESS;
    struct tc_est *e = &tc->est;
    MPIR_Request *preq = NULL;
    bool probe = false;
    if (e->probe_req && !request && --e->probe_countdown <= 0 && !e->probe_req[target] &&
        target != MPIDIU_win_comm_rank(tc->win, winattr)) {
        probe = true;
        e->probe_countdown = MPIR_CVAR_CH4_RMA_TC_PROBE_INTERVAL;
        e->probe_t0[target] = t_issue;
    }
    mpi_errno = MPIDI_OFI_get_direct(origin_addr, origin_count, origin_datatype, target,
                                     target_disp, target_count, target_datatype, tc->win, av,
                                     winattr, probe ? &preq : request);
    MPIR_ERR_CHECK(mpi_errno);
    if (probe) {
        e->probe_req[target] = preq;
        e->probe_list[e->n_probes++] = target;
    }
    est_after_issue(tc, len, t_issue, target);
    if (!tc->registered && (e->n_probes || (e->rec && !est_idle(tc)))) {
        mpi_errno = tc_register(tc);
        MPIR_ERR_CHECK(mpi_errno);
    }
  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* issue queued entry e as an individual get */
static int issue_single(MPIDI_OFI_tc_t * tc, tc_queue_t * q, tc_entry_t * e, double now)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Request *ireq = NULL;
    mpi_errno = issue_now(tc, e->origin_addr, e->origin_count, e->origin_datatype, q->target,
                          e->target_disp, e->target_count, e->target_datatype, q->av,
                          MPIDI_WIN(tc->win, winattr), e->ureq ? &ireq : NULL, e->len, now);
    MPIR_ERR_CHECK(mpi_errno);
    if (e->ureq) {
        mpi_errno = add_flight(tc, ireq, 1, e, NULL);
        MPIR_ERR_CHECK(mpi_errno);
    }
    tc->st.singles++;
  fn_exit:
    MPIR_Datatype_release_if_not_builtin(e->origin_datatype);
    MPIR_Datatype_release_if_not_builtin(e->target_datatype);
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* issue queued entries e[0..m) as one MPIDIG get batch */
static int issue_am_batch(MPIDI_OFI_tc_t * tc, tc_queue_t * q, tc_entry_t * e, int m,
                          MPI_Aint bytes)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Request *ireq = NULL;
    void **ptrs = NULL;
    MPIDIG_get_batch_desc_t *descs = MPL_malloc(m * sizeof(MPIDIG_get_batch_desc_t),
                                                MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!descs, mpi_errno, MPI_ERR_OTHER, "**nomem");
    ptrs = MPL_malloc(m * sizeof(void *), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!ptrs, mpi_errno, MPI_ERR_OTHER, "**nomem");
    for (int i = 0; i < m; i++) {
        descs[i].target_disp = e[i].target_disp;
        descs[i].target_lb = e[i].target_lb;
        descs[i].len = e[i].len;
        ptrs[i] = e[i].origin_ptr;
    }
    if (q->native)
        MPIDI_OFI_register_am_bufs();
    double t_issue = tc_now_us();
    mpi_errno = MPIDIG_get_batch(tc->win, q->target, m, ptrs, descs, tc->vci, &ireq);
    MPIR_ERR_CHECK(mpi_errno);
    est_after_issue(tc, bytes, t_issue, q->target);
    mpi_errno = add_flight(tc, ireq, m, e, descs);
    MPIR_ERR_CHECK(mpi_errno);
    tc->st.batches_am++;
    tc->st.batch_pieces += m;
    int bucket = 0;
    while ((1 << (bucket + 1)) <= m && bucket < 11)
        bucket++;
    tc->st.batch_sizes[bucket]++;
    for (int i = 0; i < m; i++) {
        MPIR_Datatype_release_if_not_builtin(e[i].origin_datatype);
        MPIR_Datatype_release_if_not_builtin(e[i].target_datatype);
    }
  fn_exit:
    MPL_free(ptrs);
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* -- control -- */

/* estimated backlog (us) to target t on the native or the AM path; < 0: no estimate yet */
static double tc_backlog(MPIDI_OFI_tc_t * tc, int t, bool native, double now)
{
    struct tc_est *e = &tc->est;
    double b = 0;
    if (native) {
        if (e->lat_t == 0)
            return -1;
        b = e->last_issued > e->nat_done ? e->b_nat + est_growth(tc, now) : 0;
    } else {
        if (e->am_lat_t == 0)
            return -1;
        b = e->am_ck_tail != e->am_ck_head ? e->b_am : 0;
    }
    if (e->probe_req) {
        if (e->probe_req[t]) {
            double age = now - e->probe_t0[t];
            if (age > b)
                b = age;
        } else if (e->probe_tlat[t] > 0 && now - e->probe_tlat[t] < 10 * tc->budget_nat &&
                   e->probe_lat[t] > b) {
            b = e->probe_lat[t];
        }
    }
    return b;
}

static bool can_send(MPIDI_OFI_tc_t * tc, int t, bool native, double now)
{
    if (tc->out_nat[t] + tc->out_am[t] <= 0)
        return true;    /* nothing in flight to t: never hold back */
    if (tc->out_nat[t] >= tc->target_max)
        return false;
    double b = tc_backlog(tc, t, native, now);
    if (b < 0)
        return tc->cold_used[t] < MPIR_CVAR_CH4_RMA_TC_COLD_BUDGET;
    return b < (native ? tc->budget_nat : tc->budget_am);
}

/* send one chunk from the head of q: an AM batch when enough small pieces are queued (always
 * on the AM path), else one get */
static int issue_chunk(MPIDI_OFI_tc_t * tc, tc_queue_t * q, double now)
{
    int mpi_errno = MPI_SUCCESS;
    int avail = q->n - q->head;
    tc_entry_t *e = &q->e[q->head];
    int m = 1;
    MPI_Aint bytes = e[0].len;
    bool am = avail >= 2 && (!q->native || avail >= queue_nam(q));
    if (am) {
        MPI_Aint limit = tc_batch_bytes();
        while (m < avail && m < MPIR_CVAR_CH4_RMA_TC_BATCH_MAX && bytes + e[m].len <= limit) {
            bytes += e[m].len;
            m++;
        }
    }
    if (tc->est.lat_t == 0 && tc->est.am_lat_t == 0)
        tc->cold_used[q->target]++;
    for (int i = 0; i < m; i++)
        tc->st.held_us += now - e[i].t_held;
    q->head += m;
    q->bytes -= bytes;
    if (m >= 2)
        mpi_errno = issue_am_batch(tc, q, e, m, bytes);
    else
        mpi_errno = issue_single(tc, q, e, now);
    return mpi_errno;
}

static void queue_unready(MPIDI_OFI_tc_t * tc, tc_queue_t * q)
{
    DL_DELETE(tc->ready, q);
    q->head = q->n = 0;
    q->bytes = 0;
}

/* Release queued gets while the backlog allows. force: -1 none, -2 all targets, else that
 * target: its queue goes out regardless of the budget. */
static int dispatch(MPIDI_OFI_tc_t * tc, int force)
{
    int mpi_errno = MPI_SUCCESS;
    tc_queue_t *q, *tmp;

    /* Issuing can hit EAGAIN, whose retry runs progress, which polls tc_poll -> dispatch. A
     * nested walk could unlink the queue the outer walk saved as next. */
    if (!tc->ready || tc->dispatching)
        return MPI_SUCCESS;
    tc->dispatching = true;
    double now = tc_now_us();
    DL_FOREACH_SAFE(tc->ready, q, tmp) {
        bool forced = force == -2 || force == q->target;
        while (q->head < q->n) {
            if (!forced && !can_send(tc, q->target, q->native, now))
                break;
            mpi_errno = issue_chunk(tc, q, now);
            MPIR_ERR_CHECK(mpi_errno);
        }
        if (q->head == q->n)
            queue_unready(tc, q);
    }
  fn_exit:
    tc->dispatching = false;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static int append_entry(MPIDI_OFI_tc_t * tc, int target, MPIDI_av_entry_t * av, bool is_dev,
                        bool native, tc_entry_t * e)
{
    int mpi_errno = MPI_SUCCESS;
    tc_queue_t *q = tc->q[target];
    if (!q) {
        q = MPL_calloc(1, sizeof(tc_queue_t), MPL_MEM_RMA);
        MPIR_ERR_CHKANDJUMP(!q, mpi_errno, MPI_ERR_OTHER, "**nomem");
        q->target = target;
        tc->q[target] = q;
    }
    if (q->head == q->n) {
        /* empty: (re)join the ready list */
        q->head = q->n = 0;
        q->bytes = 0;
        q->av = av;
        q->is_dev = is_dev;
        q->native = native;
        DL_APPEND(tc->ready, q);
    }
    if (q->n == q->cap) {
        if (q->head > 0) {
            memmove(q->e, q->e + q->head, (q->n - q->head) * sizeof(tc_entry_t));
            q->n -= q->head;
            q->head = 0;
        }
        if (q->n == q->cap) {
            int cap = q->cap ? 2 * q->cap : 16;
            tc_entry_t *ne = MPL_realloc(q->e, cap * sizeof(tc_entry_t), MPL_MEM_RMA);
            MPIR_ERR_CHKANDJUMP(!ne, mpi_errno, MPI_ERR_OTHER, "**nomem");
            q->e = ne;
            q->cap = cap;
        }
    }
    q->e[q->n++] = *e;
    q->bytes += e->len;
    if (q->n - q->head > tc->st.queue_max)
        tc->st.queue_max = q->n - q->head;
    MPIR_Datatype_add_ref_if_not_builtin(e->origin_datatype);
    MPIR_Datatype_add_ref_if_not_builtin(e->target_datatype);
  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static int tc_poll(MPIDI_OFI_async_t * entry)
{
    MPIDI_OFI_tc_t *tc = MPIDI_OFI_async_get_state(entry);

    reap_flights(tc);
    /* the estimator is only needed here to release queued gets (and for probes and traces);
     * otherwise the next get updates it */
    if (tc->ready || tc->est.n_probes || tc->est.rec)
        est_update(tc, true, tc_now_us());
    if (tc->ready) {
        int mpi_errno = dispatch(tc, -1);
        MPIR_Assertp(mpi_errno == MPI_SUCCESS);
    }
    if (!tc->ready && !tc->flights && !tc->est.n_probes && (!tc->est.rec || est_idle(tc))) {
        tc->registered = false;
        return MPIX_ASYNC_DONE;
    }
    return MPIX_ASYNC_NOPROGRESS;
}

/* origin memory kind, with a one-entry cache per 2 MB region */
static bool origin_is_dev(MPIDI_OFI_tc_t * tc, void *ptr)
{
    if (!MPIR_ENABLE_GPU)
        return false;
    uintptr_t region = (uintptr_t) ptr >> 21;
    if (tc->dev_cache_valid && tc->dev_cache_region == region)
        return tc->dev_cache_is_dev;
    MPL_pointer_attr_t attr;
    MPIR_GPU_query_pointer_attr(ptr, &attr);
    tc->dev_cache_region = region;
    tc->dev_cache_valid = true;
    tc->dev_cache_is_dev = !MPL_gpu_attr_is_host(&attr);
    return tc->dev_cache_is_dev;
}

/* -- interface -- */

int MPIDI_OFI_tc_get(void *origin_addr, MPI_Aint origin_count, MPI_Datatype origin_datatype,
                     int target_rank, MPI_Aint target_disp, MPI_Aint target_count,
                     MPI_Datatype target_datatype, MPIR_Win * win, MPIDI_av_entry_t * av,
                     MPIDI_winattr_t winattr, MPIR_Request ** request)
{
    int mpi_errno = MPI_SUCCESS;
    int origin_contig, target_contig;
    MPI_Aint origin_bytes, origin_lb, target_bytes, target_lb;
    MPIDI_OFI_tc_t *tc;

    MPIR_FUNC_ENTER;

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_CS_ENTER(VCI, MPIDI_VCI_LOCK(vci));

    mpi_errno = tc_get_state(win, &tc);
    MPIR_ERR_CHECK(mpi_errno);
    tc->st.gets++;
    double now = tc_now_us();
    est_update(tc, false, now);
    if (tc->ep.on) {
        int raw = (int) (tc->est.last_issued - tc->est.nat_done);
        if (raw > tc->ep.raw_max)
            tc->ep.raw_max = raw;
    }

    tc_queue_t *q = tc->q[target_rank];
    bool queued = q && q->head < q->n;

    /* fast path: observe only, or nothing queued for the target and the last backlog
     * measurements are under both budgets */
    if (!tc->control || (!queued && tc->est.clear && est_growth(tc, now) < tc->est.slack &&
                         tc->out_nat[target_rank] < tc->target_max)) {
        MPI_Aint len;
        MPIDI_Datatype_check_size(target_datatype, target_count, len);
        if (tc->control)
            tc->st.straight++;
        mpi_errno = issue_now(tc, origin_addr, origin_count, origin_datatype, target_rank,
                              target_disp, target_count, target_datatype, av, winattr, request,
                              len, now);
        MPIR_ERR_CHECK(mpi_errno);
        goto fn_exit_unlock;
    }

    MPIDI_Datatype_check_contig_size_lb(origin_datatype, origin_count, origin_contig,
                                        origin_bytes, origin_lb);
    MPIDI_Datatype_check_contig_size_lb(target_datatype, target_count, target_contig,
                                        target_bytes, target_lb);
    bool eligible = origin_contig && target_contig && target_bytes > 0 &&
        origin_bytes == target_bytes && target_bytes <= tc_batch_bytes() &&
        target_rank != MPIDIU_win_comm_rank(win, winattr) &&
        win->create_flavor != MPI_WIN_FLAVOR_DYNAMIC;

    if (eligible) {
        MPIDIG_RMA_OP_CHECK_SYNC(target_rank, win);
        /* nothing queued for the target and the backlog is under both budgets */
        if (!queued) {
            double b = tc_backlog(tc, target_rank, true, now);
            double bam = tc_backlog(tc, target_rank, false, now);
            if (tc->out_nat[target_rank] + tc->out_am[target_rank] == 0 ||
                (b >= 0 && bam >= 0 && b < tc->budget_nat && bam < tc->budget_am &&
                 tc->out_nat[target_rank] < tc->target_max))
                eligible = false;       /* straight out */
        }
    }
    if (!eligible) {
        if (tc->control)
            tc->st.straight++;
        mpi_errno = issue_now(tc, origin_addr, origin_count, origin_datatype, target_rank,
                              target_disp, target_count, target_datatype, av, winattr, request,
                              target_bytes, now);
        MPIR_ERR_CHECK(mpi_errno);
        goto fn_exit_unlock;
    }

    /* the get may be held: classify its path */
    void *origin_ptr = MPIR_get_contig_ptr(origin_addr, origin_lb);
    bool is_dev = origin_is_dev(tc, origin_ptr);
    bool native = MPIDI_OFI_ENABLE_RMA && (winattr & MPIDI_WINATTR_NM_REACHABLE) &&
        (!is_dev || MPIDI_OFI_ENABLE_HMEM);

    if (queued && (q->is_dev != is_dev || q->native != native)) {
        /* a queue holds one kind: release the old kind first */
        mpi_errno = dispatch(tc, target_rank);
        MPIR_ERR_CHECK(mpi_errno);
        queued = false;
    }
    if (!queued && can_send(tc, target_rank, native, now)) {
        if (tc->est.lat_t == 0 && tc->est.am_lat_t == 0)
            tc->st.cold_sends++, tc->cold_used[target_rank]++;
        tc->st.straight++;
        mpi_errno = issue_now(tc, origin_addr, origin_count, origin_datatype, target_rank,
                              target_disp, target_count, target_datatype, av, winattr, request,
                              target_bytes, now);
        MPIR_ERR_CHECK(mpi_errno);
        goto fn_exit_unlock;
    }

    tc_entry_t e;
    e.origin_addr = origin_addr;
    e.origin_count = origin_count;
    e.origin_datatype = origin_datatype;
    e.target_disp = target_disp;
    e.target_count = target_count;
    e.target_datatype = target_datatype;
    e.origin_ptr = origin_ptr;
    e.target_lb = target_lb;
    e.len = target_bytes;
    e.ureq = NULL;
    e.t_held = now;
    if (request) {
        MPIDI_CH4_REQUEST_CREATE(e.ureq, MPIR_REQUEST_KIND__RMA, vci, 2);
        MPIR_ERR_CHKANDSTMT(e.ureq == NULL, mpi_errno, MPIX_ERR_NOREQ, goto fn_fail, "**nomemreq");
        *request = e.ureq;
    }
    mpi_errno = append_entry(tc, target_rank, av, is_dev, native, &e);
    MPIR_ERR_CHECK(mpi_errno);
    tc->st.held++;

    mpi_errno = dispatch(tc, -1);
    MPIR_ERR_CHECK(mpi_errno);
    if (tc->ready) {
        mpi_errno = tc_register(tc);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit_unlock:
    MPID_THREAD_CS_EXIT(VCI, MPIDI_VCI_LOCK(vci));
  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    MPID_THREAD_CS_EXIT(VCI, MPIDI_VCI_LOCK(vci));
    goto fn_exit;
}

static bool sync_pending(MPIDI_OFI_tc_t * tc, int target)
{
    if (target < 0)
        return tc->ready != NULL;
    tc_queue_t *q = tc->q[target];
    return q && q->head < q->n;
}

/* Synchronization: release all queued gets to target (all targets if < 0), still paced by the
 * budget, before the caller's completion wait. Called with the window's vci lock held. If the
 * queue does not drain within 100 ms (no estimate progress), the rest goes out at once. */
int MPIDI_OFI_tc_flush(MPIR_Win * win, int target)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_OFI_tc_t *tc = MPIDI_OFI_WIN(win).tc;
    if (tc && target < 0)
        tc->est.synced = true;  /* the caller's wait completes everything issued: see est_synced */
    if (tc && target < 0 && tc->ep.on) {
        fprintf(stdout, "TC_EPOCH rank %d epoch %d gets %lu straight %lu held %lu am_batches %lu "
                "nat_issued %lu n_read_max %d raw_max %d queued %d tau %.2f lat %.1f rate_c %.3f\n",
                tc->win->comm_ptr->rank, tc->ep.epoch++,
                (unsigned long) (tc->st.gets - tc->ep.gets),
                (unsigned long) (tc->st.straight - tc->ep.straight),
                (unsigned long) (tc->st.held - tc->ep.held),
                (unsigned long) (tc->st.batches_am - tc->ep.batches),
                (unsigned long) (tc->est.last_issued - tc->ep.nat_issued), tc->ep.n_read_max,
                tc->ep.raw_max, tc->ready != NULL, tc->est.tau, tc->est.lat, tc->est.rate_c);
        fflush(stdout);
        tc->ep.gets = tc->st.gets;
        tc->ep.straight = tc->st.straight;
        tc->ep.held = tc->st.held;
        tc->ep.batches = tc->st.batches_am;
        tc->ep.nat_issued = tc->est.last_issued;
        tc->ep.n_read_max = tc->ep.raw_max = 0;
    }
    if (!tc || !sync_pending(tc, target))
        return MPI_SUCCESS;
    double t0 = tc_now_us();
    mpi_errno = dispatch(tc, -1);
    MPIR_ERR_CHECK(mpi_errno);
    /* AM-path queues go out now, as batches: their completions need full progress (other vcis,
     * shm), which this loop does not run, so pacing them here would only stall */
    {
        tc_queue_t *q, *tmp;
        DL_FOREACH_SAFE(tc->ready, q, tmp) {
            if (!q->native && (target < 0 || q->target == target)) {
                mpi_errno = dispatch(tc, q->target);
                MPIR_ERR_CHECK(mpi_errno);
            }
        }
    }
    if (sync_pending(tc, target))
        tc->st.sync_waits++;
    while (sync_pending(tc, target)) {
        if (tc_now_us() - t0 > 1e5) {
            tc->st.sync_bursts++;
            mpi_errno = dispatch(tc, target < 0 ? -2 : target);
            MPIR_ERR_CHECK(mpi_errno);
            break;
        }
        int made_progress = 0;
        mpi_errno = MPIDI_NM_progress(tc->vci, &made_progress);
        MPIR_ERR_CHECK(mpi_errno);
        reap_flights(tc);
        tc->est.next_read = 0;  /* read the counter now */
        est_update(tc, true, tc_now_us());
        mpi_errno = dispatch(tc, -1);
        MPIR_ERR_CHECK(mpi_errno);
    }
  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_OFI_tc_free(MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_OFI_tc_t *tc = MPIDI_OFI_WIN(win).tc;
    if (!tc)
        return MPI_SUCCESS;

    int vci = tc->vci;
    MPID_THREAD_CS_ENTER(VCI, MPIDI_VCI_LOCK(vci));
    MPIR_Assert(tc->ready == NULL);
    /* the async entry removes itself once nothing is left */
    while (tc->registered) {
        int made_progress = 0;
        mpi_errno = MPIDI_NM_progress(vci, &made_progress);
        MPIR_ERR_CHECK(mpi_errno);
    }
    MPID_THREAD_CS_EXIT(VCI, MPIDI_VCI_LOCK(vci));

    if (MPIR_CVAR_CH4_RMA_TC_STATS && tc->control) {
        char sizes[256];
        int off = 0;
        for (int i = 0; i < 12; i++)
            off += snprintf(sizes + off, sizeof(sizes) - off, "%s%lu", i ? "," : "",
                            (unsigned long) tc->st.batch_sizes[i]);
        fprintf(stdout,
                "TC_STATS rank %d target_max %d budget_us %.1f/%.1f gets %lu straight %lu held %lu "
                "cold_sends %lu am_batches %lu batch_pieces %lu singles %lu held_us_mean %.1f "
                "queue_max %d sync_waits %lu sync_bursts %lu cntr_reads %lu probes %lu "
                "batch_sizes_log2 %s\n", win->comm_ptr->rank, tc->target_max, tc->budget_nat,
                tc->budget_am, (unsigned long) tc->st.gets, (unsigned long) tc->st.straight,
                (unsigned long) tc->st.held, (unsigned long) tc->st.cold_sends,
                (unsigned long) tc->st.batches_am, (unsigned long) tc->st.batch_pieces,
                (unsigned long) tc->st.singles, tc->st.held ? tc->st.held_us / tc->st.held : 0.0,
                tc->st.queue_max, (unsigned long) tc->st.sync_waits,
                (unsigned long) tc->st.sync_bursts, (unsigned long) tc->est.n_reads,
                (unsigned long) tc->est.n_probes_done, sizes);
        fflush(stdout);
    }

    if (tc->est.on) {
        struct tc_est *e = &tc->est;
        if (MPIR_CVAR_CH4_RMA_TC_STATS && !tc->control) {
            fprintf(stdout, "TC_EST rank %d gets %lu samples %lu cntr_reads %lu probes %lu "
                    "e1w_mean %.2f rate_w %.3f rate_c %.3f rate_am %.4f\n",
                    win->comm_ptr->rank, (unsigned long) tc->st.gets,
                    (unsigned long) e->n_samples, (unsigned long) e->n_reads,
                    (unsigned long) e->n_probes_done,
                    e->n_samples ? e->sum_e1w / e->n_samples : 0.0, e->rate_w, e->rate_c,
                    e->rate_am);
            fflush(stdout);
        }
        if (e->rec) {
            static int est_serial = 0;
            char fname[64];
            snprintf(fname, sizeof(fname), "tc_est.%d.%d.txt", win->comm_ptr->rank, est_serial++);
            FILE *f = fopen(fname, "w");
            if (f) {
                fprintf(f, "# cost_nat_ns %d cost_nat_bw %d cap %d window_ns %d smooth %d "
                        "probe %d every %d comm_size %d\n",
                        MPIR_CVAR_CH4_RMA_TC_COST_NAT_NS, MPIR_CVAR_CH4_RMA_TC_COST_NAT_BW,
                        MPIR_CVAR_CH4_RMA_TC_EST_CAP, MPIR_CVAR_CH4_RMA_TC_EST_WINDOW_NS,
                        MPIR_CVAR_CH4_RMA_TC_EST_SMOOTH, MPIR_CVAR_CH4_RMA_TC_PROBE_INTERVAL,
                        e->trace_every, tc->comm_size);
                fprintf(f, "# kind t_us target nat_issued nat_done am_done am_inflight "
                        "e0 e1w e1c eam rate_w rate_c lat_us e1l eaml\n");
                for (int i = 0; i < e->rec_n; i++) {
                    struct tc_est_rec *r = &e->rec[i];
                    fprintf(f,
                            "%c %.3f %d %lu %lu %u %u %.3f %.3f %.3f %.3f %.4f %.4f %.3f %.3f %.3f\n",
                            r->kind, r->t, r->target, (unsigned long) r->nat_issued,
                            (unsigned long) r->nat_done, r->am_done, r->am_inflight, r->e0, r->e1w,
                            r->e1c, r->eam, r->rate_w, r->rate_c, r->lat, r->e1l, r->eaml);
                }
                fclose(f);
            }
        }
        est_free(tc);
    }

    for (int i = 0; i < tc->comm_size; i++) {
        if (tc->q[i]) {
            MPL_free(tc->q[i]->e);
            MPL_free(tc->q[i]);
        }
    }
    MPL_free(tc->q);
    MPL_free(tc->out_nat);
    MPL_free(tc->out_am);
    MPL_free(tc->cold_used);
    MPL_free(tc);
    MPIDI_OFI_WIN(win).tc = NULL;
  fn_exit:
    return mpi_errno;
  fn_fail:
    MPID_THREAD_CS_EXIT(VCI, MPIDI_VCI_LOCK(vci));
    goto fn_exit;
}
