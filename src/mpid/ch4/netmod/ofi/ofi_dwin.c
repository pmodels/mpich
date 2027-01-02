/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "ofi_impl.h"
#include "ofi_noinline.h"

/* Dynamic windows with lazily sent MRs (mpidig_dwin.c). The target registers a region and sends
 * the MR key. At detach it closes the MR at once, but keeps the key in quarantine until every
 * origin has acked the DETACH: a reused key would let a stale one reach another region instead of
 * being rejected. */

struct dwin_attach_msg {
    uint64_t win_id;
    int src_rank;
    uint32_t seq;
    uint64_t base;
    uint64_t size;
    uint64_t mr_key;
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

/* region->nm_state: the MR of a region. A revoked key must not be reused until every origin that
 * held it has acked the DETACH, so the struct may outlive the region in
 * MPIDI_OFI_WIN(win).dwin_quarantine. */
struct MPIDI_OFI_dwin_mr {
    struct MPIDI_OFI_dwin_mr *prev, *next;
    struct fid_mr *mr;          /* NULL if the region can't be registered, or once it is closed */
    uint64_t mr_key;
    uint32_t seq;               /* of the region */
    int pending_acks;
    bool in_quarantine;
};

/* region->per_origin[] */
struct dwin_origin {
    bool has_key;               /* false if the origin has to use AM */
};

static int register_region(MPIR_Win * win, struct MPIDIG_dwin_region *region,
                           struct MPIDI_OFI_dwin_mr *dwin_mr);
static int send_attach(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank);
static void release_mr(MPIR_Win * win, struct MPIDI_OFI_dwin_mr *dwin_mr);
static void mr_key_free(uint64_t mr_key);
static void cached_key_free(void *obj);

int MPIDI_OFI_dwin_init(MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;

    if (MPIDIG_WIN(win, dwin)) {
        mpi_errno = MPIDIG_dwin_cache_create(win, cached_key_free, &MPIDI_OFI_WIN(win).dwin_cache);
        MPIR_ERR_CHECK(mpi_errno);
        /* put and get look up the MRs that targets send lazily */
        MPIDI_WIN(win, winattr) |= MPIDI_WINATTR_NM_LAZY_MR;
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Window free is collective, so no origin can still use a key in quarantine */
void MPIDI_OFI_dwin_finalize(MPIR_Win * win)
{
    if (!MPIDI_OFI_WIN(win).dwin_cache)
        return;

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    MPIDIG_dwin_cache_destroy(MPIDI_OFI_WIN(win).dwin_cache);
    MPIDI_OFI_WIN(win).dwin_cache = NULL;

    struct MPIDI_OFI_dwin_mr *dwin_mr, *tmp;
    DL_FOREACH_SAFE(MPIDI_OFI_WIN(win).dwin_quarantine, dwin_mr, tmp) {
        mr_key_free(dwin_mr->mr_key);
        MPL_free(dwin_mr);
    }
    MPIDI_OFI_WIN(win).dwin_quarantine = NULL;
    MPID_THREAD_VCI_EXIT(vci);
}

/* ---- target ---- */

int MPIDI_OFI_dwin_region_grant(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank)
{
    int mpi_errno = MPI_SUCCESS;
    struct MPIDI_OFI_dwin_mr *dwin_mr = region->nm_state;

    MPIR_FUNC_ENTER;

    if (!dwin_mr) {
        dwin_mr = MPL_calloc(1, sizeof(*dwin_mr), MPL_MEM_RMA);
        MPIR_ERR_CHKANDJUMP(!dwin_mr, mpi_errno, MPI_ERR_OTHER, "**nomem");
        dwin_mr->seq = region->seq;
        region->nm_state = dwin_mr;
        mpi_errno = register_region(win, region, dwin_mr);
        MPIR_ERR_CHECK(mpi_errno);
    }

    MPIR_Assert(region->per_origin[origin_rank] == NULL);
    struct dwin_origin *origin = MPL_malloc(sizeof(*origin), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!origin, mpi_errno, MPI_ERR_OTHER, "**nomem");
    origin->has_key = (dwin_mr->mr != NULL);
    region->per_origin[origin_rank] = origin;

    if (origin->has_key) {
        mpi_errno = send_attach(win, region, origin_rank);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_OFI_dwin_region_revoke(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank)
{
    int mpi_errno = MPI_SUCCESS;
    struct MPIDI_OFI_dwin_mr *dwin_mr = region->nm_state;
    struct dwin_origin *origin = region->per_origin[origin_rank];

    MPIR_FUNC_ENTER;

    if (!origin->has_key)
        goto fn_exit;

    /* the send may make progress and receive acks, so count it first */
    if (!dwin_mr->in_quarantine) {
        DL_PREPEND(MPIDI_OFI_WIN(win).dwin_quarantine, dwin_mr);
        dwin_mr->in_quarantine = true;
    }
    dwin_mr->pending_acks++;

    struct dwin_detach_msg msg;
    msg.win_id = MPIDIG_WIN(win, win_id);
    msg.src_rank = win->comm_ptr->rank;
    msg.seq = region->seq;
    msg.base = (uintptr_t) region->base;
    mpi_errno = MPIDI_NM_am_send_hdr(origin_rank, win->comm_ptr, MPIDI_OFI_DWIN_DETACH,
                                     &msg, sizeof(msg), MPIDI_WIN(win, am_vci),
                                     MPIDI_WIN_TARGET_VCI(win, origin_rank));
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_OFI_dwin_region_free(MPIR_Win * win, struct MPIDIG_dwin_region *region)
{
    int mpi_errno = MPI_SUCCESS;
    struct MPIDI_OFI_dwin_mr *dwin_mr = region->nm_state;

    MPIR_FUNC_ENTER;

    region->nm_state = NULL;
    if (!dwin_mr)
        goto fn_exit;
    if (!dwin_mr->mr) {
        /* never registered, so there is no key */
        MPL_free(dwin_mr);
        goto fn_exit;
    }

    /* A stale key at an origin that has not yet processed the DETACH is rejected from here on */
    MPIDI_OFI_CALL(fi_close(&dwin_mr->mr->fid), mr_unreg);
    dwin_mr->mr = NULL;
    release_mr(win, dwin_mr);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    /* never reuse the key */
    if (!dwin_mr->in_quarantine)
        MPL_free(dwin_mr);
    goto fn_exit;
}

int MPIDI_OFI_dwin_detach_ack_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                            uint32_t attr, MPIR_Request ** req)
{
    struct dwin_detach_ack_msg *msg = am_hdr;

    MPIR_FUNC_ENTER;

    /* The ack is late if the window is gone */
    MPIR_Win *win = MPIDIU_map_lookup(MPIDI_global.win_map, msg->win_id);
    if (win == MPIDIU_MAP_NOT_FOUND)
        goto fn_exit;

    struct MPIDI_OFI_dwin_mr *dwin_mr;
    DL_SEARCH_SCALAR(MPIDI_OFI_WIN(win).dwin_quarantine, dwin_mr, seq, msg->seq);
    if (dwin_mr) {
        dwin_mr->pending_acks--;
        release_mr(win, dwin_mr);
    }

  fn_exit:
    if (attr & MPIDIG_AM_ATTR__IS_ASYNC)
        *req = NULL;
    MPIR_FUNC_EXIT;
    return MPI_SUCCESS;
}

/* ---- origin ---- */

int MPIDI_OFI_dwin_attach_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                        uint32_t attr, MPIR_Request ** req)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_attach_msg *msg = am_hdr;

    MPIR_FUNC_ENTER;

    /* Ignore it if the window is gone, or the CVAR is off here */
    MPIR_Win *win = MPIDIU_map_lookup(MPIDI_global.win_map, msg->win_id);
    if (win == MPIDIU_MAP_NOT_FOUND || !MPIDI_OFI_WIN(win).dwin_cache)
        goto fn_exit;

    struct MPIDI_OFI_dwin_key *key = MPL_malloc(sizeof(*key), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!key, mpi_errno, MPI_ERR_OTHER, "**nomem");
    key->entry.base = msg->base;
    key->entry.size = msg->size;
    key->entry.seq = msg->seq;
    key->mr_key = msg->mr_key;
    mpi_errno = MPIDIG_dwin_cache_insert(MPIDI_OFI_WIN(win).dwin_cache, msg->src_rank, &key->entry);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    if (attr & MPIDIG_AM_ATTR__IS_ASYNC)
        *req = NULL;
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_OFI_dwin_detach_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                        uint32_t attr, MPIR_Request ** req)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_detach_msg *msg = am_hdr;

    MPIR_FUNC_ENTER;

    MPIR_Win *win = MPIDIU_map_lookup(MPIDI_global.win_map, msg->win_id);
    if (win == MPIDIU_MAP_NOT_FOUND)
        goto fn_exit;

    /* Ack even without a cache (the CVAR off here), since the target counts every origin that it
     * sent the key to */
    if (MPIDI_OFI_WIN(win).dwin_cache) {
        mpi_errno = MPIDIG_dwin_cache_drop(MPIDI_OFI_WIN(win).dwin_cache, msg->src_rank,
                                           msg->base, msg->seq);
        MPIR_ERR_CHECK(mpi_errno);
    }

    struct dwin_detach_ack_msg ack;
    ack.win_id = msg->win_id;
    ack.seq = msg->seq;
    mpi_errno = MPIDI_NM_am_send_hdr_reply(win->comm_ptr, msg->src_rank, MPIDI_OFI_DWIN_DETACH_ACK,
                                           &ack, sizeof(ack), MPIDI_WIN(win, am_vci),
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

/* ---- static routines ---- */

/* Leaves dwin_mr->mr NULL if the region cannot be registered */
static int register_region(MPIR_Win * win, struct MPIDIG_dwin_region *region,
                           struct MPIDI_OFI_dwin_mr *dwin_mr)
{
    int mpi_errno = MPI_SUCCESS;
    struct fid_mr *mr = NULL;
    uint64_t requested_key = 0ULL;
    int ctx_idx = MPIDI_OFI_get_ctx_index(MPIDI_WIN(win, am_vci), 0);
    int ret;

    MPIR_FUNC_ENTER;

    /* device buffers are not supported */
    if (!MPIDI_OFI_ENABLE_RMA || !MPIR_GPU_query_pointer_is_host(region->base))
        goto fn_exit;

    if (!MPIDI_OFI_ENABLE_MR_PROV_KEY) {
        requested_key = MPIDI_OFI_mr_key_alloc(MPIDI_OFI_LOCAL_MR_KEY, MPIDI_OFI_INVALID_MR_KEY);
        if (requested_key == MPIDI_OFI_INVALID_MR_KEY)
            goto fn_exit;
    }

    MPIDI_OFI_CALL_RETURN(fi_mr_reg(MPIDI_OFI_global.ctx[ctx_idx].domain, region->base,
                                    region->size, FI_REMOTE_READ | FI_REMOTE_WRITE, 0ULL,
                                    requested_key, 0ULL, &mr, NULL), ret);
    if (ret < 0) {
        mr_key_free(requested_key);
        goto fn_exit;
    }

    mpi_errno = MPIDI_OFI_mr_bind(MPIDI_OFI_global.prov_use[0], mr, MPIDI_OFI_WIN(win).ep,
                                  MPIDI_OFI_WIN(win).cmpl_cntr);
    MPIR_ERR_CHECK(mpi_errno);

    dwin_mr->mr = mr;
    dwin_mr->mr_key = fi_mr_key(mr);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    MPIDI_OFI_CALL_RETURN(fi_close(&mr->fid), ret);
    mr_key_free(requested_key);
    goto fn_exit;
}

static int send_attach(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank)
{
    struct MPIDI_OFI_dwin_mr *dwin_mr = region->nm_state;
    struct dwin_attach_msg msg;

    msg.win_id = MPIDIG_WIN(win, win_id);
    msg.src_rank = win->comm_ptr->rank;
    msg.seq = region->seq;
    msg.base = (uintptr_t) region->base;
    msg.size = region->size;
    msg.mr_key = dwin_mr->mr_key;
    return MPIDI_NM_am_send_hdr_reply(win->comm_ptr, origin_rank, MPIDI_OFI_DWIN_ATTACH,
                                      &msg, sizeof(msg), MPIDI_WIN(win, am_vci),
                                      MPIDI_WIN_TARGET_VCI(win, origin_rank));
}

/* Frees the key and dwin_mr once the MR is closed and no origin can still use the key */
static void release_mr(MPIR_Win * win, struct MPIDI_OFI_dwin_mr *dwin_mr)
{
    if (dwin_mr->mr || dwin_mr->pending_acks > 0)
        return;

    if (dwin_mr->in_quarantine)
        DL_DELETE(MPIDI_OFI_WIN(win).dwin_quarantine, dwin_mr);
    mr_key_free(dwin_mr->mr_key);
    MPL_free(dwin_mr);
}

static void mr_key_free(uint64_t mr_key)
{
    if (!MPIDI_OFI_ENABLE_MR_PROV_KEY)
        MPIDI_OFI_mr_key_free(MPIDI_OFI_LOCAL_MR_KEY, mr_key);
}

static void cached_key_free(void *obj)
{
    MPL_free(obj);
}
