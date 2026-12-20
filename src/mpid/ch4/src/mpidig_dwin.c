/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "mpidch4r.h"

/*
=== BEGIN_MPI_T_CVAR_INFO_BLOCK ===

cvars:
    - name        : MPIR_CVAR_CH4_RMA_DWIN_LAZY_MR
      category    : CH4
      type        : int
      default     : 1
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Native put and get on dynamic windows without the "coll_attach" info
        hint. After this many active-message puts and gets to an attached
        region, the target registers the region and sends its memory key to
        each origin that accesses it, and that origin then uses native RMA on
        it. 0 disables it, so that every put and get uses active messages. An
        origin that has not yet processed a detach may access memory attached
        later at the same address with the old key.

=== END_MPI_T_CVAR_INFO_BLOCK ===
*/

/* Native put and get on dynamic windows with lazily sent MRs.
 *
 * MPI_Win_attach is local and the origin knows only an address, so it has no MR key for
 * attached memory. The target keeps a table of its attached regions. After it has received
 * AM puts and gets to a region, it registers the region and sends the MR to that origin
 * (MPIDIG_DWIN_MR_ATTACH). The origin caches it per target and uses native put and get on
 * it; without it, put and get use AM. At detach the target sends MPIDIG_DWIN_MR_DETACH to
 * the origins that hold the MR, closes the MR and returns without waiting. Each holder acks
 * the DETACH (MPIDIG_DWIN_MR_DETACH_ACK) once it has dropped the MR, and the target keeps
 * the netmod key in quarantine until every holder has acked: a reused key would let a
 * stale MR reach another region instead of being rejected.
 *
 * - Atomics always use AM, so origins with and without the MR never mix NIC and CPU
 *   atomics on the same memory.
 * - Known hole: detach, attach overlapping memory again, and an access from an origin that
 *   has not yet processed the DETACH uses the old MR.
 * - Same-node origins are never sent the MR; they reach the window through shared memory.
 * - Both messages go from the target's am_vci to the origin's am_vci, so on OFI a DETACH
 *   cannot overtake its ATTACH. The seq numbers cover transports that do not keep order.
 * - Any message may arrive after the receiver freed the window; it is ignored. Window free
 *   is collective, so the target then frees its quarantined keys at once.
 *
 * Locking: the region table and the MR caches are guarded by the window's am_vci lock.
 * The AM handlers and the target callbacks run in progress with that lock held.
 */

/* An attached region at the target */
struct dwin_region {
    MPIR_Win *win;
    void *base;
    MPI_Aint size;
    uint32_t seq;
    int access_count;           /* AM puts and gets, counted up to the CVAR threshold */
    bool am_only;               /* registration failed or the key is too long to send */
    void *mr_handle;            /* netmod MR, NULL until registered */
    void *key;                  /* packed key, sent in ATTACH */
    int key_len;
    int num_holders;
    int max_holders;
    int *holders;               /* origins that were sent ATTACH */
};

struct MPIDIG_dwin {
    MPL_gavl_tree_t regions;    /* target: attached regions */
    MPL_gavl_tree_t *mrs;       /* origin: struct MPIDIG_dwin_mr per target rank,
                                 * created at the first ATTACH from that target */
    struct dwin_quarantine *quarantine; /* target: keys of detached regions */
    uint32_t next_seq;
};

/* A detached region's key, which must not be reused until every holder acked the DETACH */
struct dwin_quarantine {
    struct dwin_quarantine *next;
    uint32_t seq;
    int pending_acks;
    void *key;
    int key_len;
};

struct dwin_attach_msg {
    uint64_t win_id;
    int src_rank;
    uint32_t seq;
    uint64_t base;
    uint64_t size;
    int key_len;
    char key[];
};

struct dwin_detach_msg {
    uint64_t win_id;
    int src_rank;
    uint32_t seq;
    uint64_t base;
};

struct dwin_detach_ack_msg {
    uint64_t win_id;
    uint32_t seq;
};

/* Frees the key now: only for a key that no holder can still use */
static void key_free(MPIR_Win * win, void *key, int key_len)
{
    int mpi_errno ATTRIBUTE((unused));
    mpi_errno = MPIDI_NM_dwin_mr_key_free(win, key, key_len);
    MPIR_Assert(mpi_errno == MPI_SUCCESS);
    MPL_free(key);
}

static void region_free(void *obj)
{
    struct dwin_region *region = obj;
    if (region->mr_handle) {
        int mpi_errno ATTRIBUTE((unused));
        mpi_errno = MPIDI_NM_dwin_mr_dereg(region->win, region->mr_handle);
        MPIR_Assert(mpi_errno == MPI_SUCCESS);
        key_free(region->win, region->key, region->key_len);
    }
    MPL_free(region->holders);
    MPL_free(region);
}

static void mr_free(void *obj)
{
    struct MPIDIG_dwin_mr *mr = obj;
    int mpi_errno ATTRIBUTE((unused));
    mpi_errno = MPIDI_NM_dwin_key_destroy(mr->win, mr);
    MPIR_Assert(mpi_errno == MPI_SUCCESS);
    MPL_free(mr);
}

int MPIDIG_dwin_init(MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;
    struct MPIDIG_dwin *dwin = NULL;

    MPIR_FUNC_ENTER;

    /* "coll_attach" windows keep their own netmod path */
    if (MPIR_CVAR_CH4_RMA_DWIN_LAZY_MR <= 0 || MPIDIG_WIN(win, info_args).coll_attach)
        goto fn_exit;

    dwin = MPL_calloc(1, sizeof(struct MPIDIG_dwin), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!dwin, mpi_errno, MPI_ERR_OTHER, "**nomem");

    int mpl_err = MPL_gavl_tree_create(region_free, &dwin->regions);
    MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER, "**mpl_gavl_create");

    dwin->mrs = MPL_calloc(win->comm_ptr->local_size, sizeof(MPL_gavl_tree_t), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!dwin->mrs, mpi_errno, MPI_ERR_OTHER, "**nomem");

    MPIDIG_WIN(win, dwin) = dwin;

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    if (dwin && dwin->regions)
        MPL_gavl_tree_destroy(dwin->regions);
    MPL_free(dwin);
    goto fn_exit;
}

/* Window free is collective, so no messages are needed. A late ATTACH or DETACH finds
 * no dwin and is ignored. */
void MPIDIG_dwin_free(MPIR_Win * win)
{
    struct MPIDIG_dwin *dwin = MPIDIG_WIN(win, dwin);

    if (!dwin)
        return;

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    MPIDIG_WIN(win, dwin) = NULL;
    MPL_gavl_tree_destroy(dwin->regions);
    for (int i = 0; i < win->comm_ptr->local_size; i++) {
        if (dwin->mrs[i])
            MPL_gavl_tree_destroy(dwin->mrs[i]);
    }
    while (dwin->quarantine) {
        struct dwin_quarantine *q = dwin->quarantine;
        dwin->quarantine = q->next;
        key_free(win, q->key, q->key_len);
        MPL_free(q);
    }
    MPID_THREAD_VCI_EXIT(vci);

    MPL_free(dwin->mrs);
    MPL_free(dwin);
}

int MPIDIG_dwin_attach(MPIR_Win * win, void *base, MPI_Aint size)
{
    int mpi_errno = MPI_SUCCESS;
    struct MPIDIG_dwin *dwin = MPIDIG_WIN(win, dwin);

    MPIR_FUNC_ENTER;

    if (!dwin || size == 0)
        goto fn_exit;

    struct dwin_region *region = MPL_calloc(1, sizeof(struct dwin_region), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!region, mpi_errno, MPI_ERR_OTHER, "**nomem");
    region->win = win;
    region->base = base;
    region->size = size;

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    region->seq = ++dwin->next_seq;
    int mpl_err = MPL_gavl_tree_insert(dwin->regions, base, size, region);
    MPID_THREAD_VCI_EXIT(vci);
    MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER, "**mpl_gavl_insert");

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Closes the MR of a detached region. Its key stays in quarantine until each holder has
 * acked the DETACH. */
static int release_mr(MPIR_Win * win, struct MPIDIG_dwin *dwin, struct dwin_region *region)
{
    int mpi_errno = MPI_SUCCESS;

    mpi_errno = MPIDI_NM_dwin_mr_dereg(win, region->mr_handle);
    region->mr_handle = NULL;
    MPIR_ERR_CHECK(mpi_errno);

    if (region->num_holders == 0) {
        key_free(win, region->key, region->key_len);
    } else {
        struct dwin_quarantine *q = MPL_malloc(sizeof(struct dwin_quarantine), MPL_MEM_RMA);
        MPIR_ERR_CHKANDJUMP(!q, mpi_errno, MPI_ERR_OTHER, "**nomem");
        q->seq = region->seq;
        q->pending_acks = region->num_holders;
        q->key = region->key;
        q->key_len = region->key_len;
        q->next = dwin->quarantine;
        dwin->quarantine = q;
    }
    region->key = NULL;

  fn_exit:
    return mpi_errno;
  fn_fail:
    /* leak the netmod key: never reusing it is safe */
    MPL_free(region->key);
    region->key = NULL;
    goto fn_exit;
}

int MPIDIG_dwin_detach(MPIR_Win * win, const void *base)
{
    int mpi_errno = MPI_SUCCESS;
    struct MPIDIG_dwin *dwin = MPIDIG_WIN(win, dwin);

    MPIR_FUNC_ENTER;

    if (!dwin)
        goto fn_exit;

    /* The send does not take the lock, so hold it throughout */
    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    struct dwin_region *region = MPL_gavl_tree_search(dwin->regions, base, 1);
    if (region && region->base == base) {
        struct dwin_detach_msg msg;
        msg.win_id = MPIDIG_WIN(win, win_id);
        msg.src_rank = win->comm_ptr->rank;
        msg.seq = region->seq;
        msg.base = (uintptr_t) base;
        for (int i = 0; i < region->num_holders; i++) {
            int rank = region->holders[i];
            mpi_errno = MPIDI_NM_am_send_hdr(rank, win->comm_ptr, MPIDIG_DWIN_MR_DETACH,
                                             &msg, sizeof(msg), vci,
                                             MPIDI_WIN_TARGET_VCI(win, rank));
            if (mpi_errno)
                break;
        }
        if (!mpi_errno && region->mr_handle)
            mpi_errno = release_mr(win, dwin, region);
        if (MPL_gavl_tree_delete_start_addr(dwin->regions, base) != MPL_SUCCESS && !mpi_errno)
            MPIR_ERR_SET(mpi_errno, MPI_ERR_OTHER, "**mpl_gavl_delete_start_addr");
    }
    MPID_THREAD_VCI_EXIT(vci);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* ---- target: send the MR lazily ---- */

static bool is_holder(struct dwin_region *region, int rank)
{
    for (int i = 0; i < region->num_holders; i++) {
        if (region->holders[i] == rank)
            return true;
    }
    return false;
}

/* Sets region->am_only if the netmod cannot register the region or the key does not fit
 * in an AM header */
static int register_region(MPIR_Win * win, struct dwin_region *region)
{
    int mpi_errno = MPI_SUCCESS;

    mpi_errno = MPIDI_NM_dwin_mr_reg(win, region->base, region->size, &region->mr_handle,
                                     &region->key, &region->key_len);
    MPIR_ERR_CHECK(mpi_errno);

    if (region->mr_handle &&
        sizeof(struct dwin_attach_msg) + region->key_len > MPIDI_NM_am_hdr_max_sz()) {
        mpi_errno = MPIDI_NM_dwin_mr_dereg(win, region->mr_handle);
        region->mr_handle = NULL;
        key_free(win, region->key, region->key_len);
        region->key = NULL;
        MPIR_ERR_CHECK(mpi_errno);
    }
    if (!region->mr_handle)
        region->am_only = true;

  fn_exit:
    return mpi_errno;
  fn_fail:
    region->am_only = true;
    goto fn_exit;
}

static int send_attach(MPIR_Win * win, struct dwin_region *region, int rank)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_attach_msg *msg = NULL;
    size_t msg_sz = sizeof(struct dwin_attach_msg) + region->key_len;

    if (region->num_holders == region->max_holders) {
        int max = region->max_holders ? region->max_holders * 2 : 4;
        int *holders = MPL_realloc(region->holders, max * sizeof(int), MPL_MEM_RMA);
        MPIR_ERR_CHKANDJUMP(!holders, mpi_errno, MPI_ERR_OTHER, "**nomem");
        region->holders = holders;
        region->max_holders = max;
    }

    msg = MPL_malloc(msg_sz, MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!msg, mpi_errno, MPI_ERR_OTHER, "**nomem");
    msg->win_id = MPIDIG_WIN(win, win_id);
    msg->src_rank = win->comm_ptr->rank;
    msg->seq = region->seq;
    msg->base = (uintptr_t) region->base;
    msg->size = region->size;
    msg->key_len = region->key_len;
    memcpy(msg->key, region->key, region->key_len);

    mpi_errno = MPIDI_NM_am_send_hdr_reply(win->comm_ptr, rank, MPIDIG_DWIN_MR_ATTACH, msg,
                                           msg_sz, MPIDI_WIN(win, am_vci),
                                           MPIDI_WIN_TARGET_VCI(win, rank));
    MPIR_ERR_CHECK(mpi_errno);

    region->holders[region->num_holders++] = rank;

  fn_exit:
    MPL_free(msg);
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Check whether the dynamic region is registered and decide to send its MR to the origin.
 * This is called lazily after receiving an AM rma op from the origin. */
int MPIDIG_dwin_check_mr(MPIR_Win * win, int origin_rank, const void *check_addr)
{
    int mpi_errno = MPI_SUCCESS;
    struct MPIDIG_dwin *dwin = MPIDIG_WIN(win, dwin);

    MPIR_FUNC_ENTER;

    struct dwin_region *region = MPL_gavl_tree_search(dwin->regions, check_addr, 1);
    if (!region || region->am_only)
        goto fn_exit;
    if (region->access_count < MPIR_CVAR_CH4_RMA_DWIN_LAZY_MR)
        region->access_count++;
    if (region->access_count < MPIR_CVAR_CH4_RMA_DWIN_LAZY_MR || is_holder(region, origin_rank))
        goto fn_exit;

    if (!region->mr_handle) {
        mpi_errno = register_region(win, region);
        MPIR_ERR_CHECK(mpi_errno);
        if (region->am_only)
            goto fn_exit;
    }

    mpi_errno = send_attach(win, region, origin_rank);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* ---- origin: MR cache ---- */

const struct MPIDIG_dwin_mr *MPIDIG_dwin_mr_search(MPIR_Win * win, int target_rank,
                                                   uintptr_t addr, uintptr_t len)
{
    struct MPIDIG_dwin *dwin = MPIDIG_WIN(win, dwin);

    if (!dwin || !dwin->mrs[target_rank])
        return NULL;
    return MPL_gavl_tree_search(dwin->mrs[target_rank], (const void *) addr, len);
}

/* Returns NULL if the message is late, i.e. the window is gone */
static MPIR_Win *lookup_win(uint64_t win_id)
{
    MPIR_Win *win = MPIDIU_map_lookup(MPIDI_global.win_map, win_id);
    if (win == MPIDIU_MAP_NOT_FOUND || !MPIDIG_WIN(win, dwin))
        return NULL;
    return win;
}

int MPIDIG_dwin_mr_attach_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                        uint32_t attr, MPIR_Request ** req)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_attach_msg *msg = am_hdr;
    struct MPIDIG_dwin_mr *mr = NULL;

    MPIR_FUNC_ENTER;

    MPIR_Win *win = lookup_win(msg->win_id);
    if (!win)
        goto fn_exit;

    struct MPIDIG_dwin *dwin = MPIDIG_WIN(win, dwin);
    MPL_gavl_tree_t *tree = &dwin->mrs[msg->src_rank];
    int mpl_err;
    if (!*tree) {
        mpl_err = MPL_gavl_tree_create(mr_free, tree);
        MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER, "**mpl_gavl_create");
    }

    /* drop an ATTACH that was overtaken by a newer one */
    struct MPIDIG_dwin_mr *old = MPL_gavl_tree_search(*tree, (const void *) (uintptr_t) msg->base,
                                                      msg->size);
    if (old && old->seq > msg->seq)
        goto fn_exit;

    mr = MPL_calloc(1, sizeof(struct MPIDIG_dwin_mr), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!mr, mpi_errno, MPI_ERR_OTHER, "**nomem");
    mr->win = win;
    mr->base = msg->base;
    mr->size = msg->size;
    mr->seq = msg->seq;
    mpi_errno = MPIDI_NM_dwin_key_unpack(win, msg->src_rank, msg->key, msg->key_len, mr);
    MPIR_ERR_CHECK(mpi_errno);

    /* this replaces and frees the cached MRs inside the new region */
    mpl_err = MPL_gavl_tree_insert(*tree, (const void *) (uintptr_t) msg->base, msg->size, mr);
    MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER, "**mpl_gavl_insert");

  fn_exit:
    if (attr & MPIDIG_AM_ATTR__IS_ASYNC)
        *req = NULL;
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    MPL_free(mr);
    goto fn_exit;
}

int MPIDIG_dwin_mr_detach_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                        uint32_t attr, MPIR_Request ** req)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_detach_msg *msg = am_hdr;

    MPIR_FUNC_ENTER;

    /* Ack even without dwin (the CVAR off here), since the target counts every holder */
    MPIR_Win *win = MPIDIU_map_lookup(MPIDI_global.win_map, msg->win_id);
    if (win == MPIDIU_MAP_NOT_FOUND)
        goto fn_exit;

    struct MPIDIG_dwin *dwin = MPIDIG_WIN(win, dwin);
    MPL_gavl_tree_t tree = dwin ? dwin->mrs[msg->src_rank] : NULL;
    if (tree) {
        const void *base = (const void *) (uintptr_t) msg->base;
        struct MPIDIG_dwin_mr *mr = MPL_gavl_tree_search(tree, base, 1);
        if (mr && mr->base == msg->base && mr->seq <= msg->seq) {
            int mpl_err = MPL_gavl_tree_delete_start_addr(tree, base);
            MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER,
                                "**mpl_gavl_delete_start_addr");
        }
    }

    struct dwin_detach_ack_msg ack;
    ack.win_id = msg->win_id;
    ack.seq = msg->seq;
    mpi_errno = MPIDI_NM_am_send_hdr_reply(win->comm_ptr, msg->src_rank,
                                           MPIDIG_DWIN_MR_DETACH_ACK, &ack, sizeof(ack),
                                           MPIDI_WIN(win, am_vci),
                                           MPIDI_WIN_TARGET_VCI(win, msg->src_rank));
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    if (attr & MPIDIG_AM_ATTR__IS_ASYNC)
        *req = NULL;
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* ---- target: DETACH acks ---- */

int MPIDIG_dwin_mr_detach_ack_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                            uint32_t attr, MPIR_Request ** req)
{
    struct dwin_detach_ack_msg *msg = am_hdr;

    MPIR_FUNC_ENTER;

    MPIR_Win *win = lookup_win(msg->win_id);
    if (!win)
        goto fn_exit;

    struct dwin_quarantine **pq = &MPIDIG_WIN(win, dwin)->quarantine;
    while (*pq && (*pq)->seq != msg->seq)
        pq = &(*pq)->next;
    if (*pq && --(*pq)->pending_acks == 0) {
        struct dwin_quarantine *q = *pq;
        *pq = q->next;
        key_free(win, q->key, q->key_len);
        MPL_free(q);
    }

  fn_exit:
    if (attr & MPIDIG_AM_ATTR__IS_ASYNC)
        *req = NULL;
    MPIR_FUNC_EXIT;
    return MPI_SUCCESS;
}
