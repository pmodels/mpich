/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "ucx_impl.h"

/* Dynamic windows with lazily sent MRs (mpidig_dwin.c). The origin unpacks a target's rkey
 * on the endpoint that put and get use, [am_vci][target vci], and destroys it when the
 * target detaches the region or at window free. */

struct dwin_attach_msg {
    uint64_t win_id;
    int src_rank;
    uint32_t seq;
    uint64_t base;
    uint64_t size;
    char rkey_buf[];
};

struct dwin_detach_msg {
    uint64_t win_id;
    int src_rank;
    uint32_t seq;
    uint64_t base;
};

/* region->nm_state. UCX picks its own keys, so the DETACH needs no ack. */
struct dwin_mem {
    ucp_mem_h mem_h;
    void *rkey_buf;             /* packed rkey, NULL if the region can't be registered */
    size_t rkey_size;
};

/* region->per_origin[] */
struct dwin_origin {
    bool has_rkey;              /* false if the origin has to use AM */
};

static void register_region(struct MPIDIG_dwin_region *region, struct dwin_mem *mem);
static int send_attach(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank);
static void cached_rkey_free(void *obj);

int MPIDI_UCX_dwin_init(MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;

    MPIR_FUNC_ENTER;

    /* the flush hooks track native ops per target */
    MPIDI_UCX_WIN(win).target_sync = MPL_calloc(win->comm_ptr->local_size,
                                                sizeof(MPIDI_UCX_win_target_sync_t), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!MPIDI_UCX_WIN(win).target_sync, mpi_errno, MPI_ERR_OTHER, "**nomem");

    mpi_errno = MPIDIG_dwin_cache_create(win, cached_rkey_free, &MPIDI_UCX_WIN(win).dwin_cache);
    MPIR_ERR_CHECK(mpi_errno);

    MPIDI_WIN(win, winattr) |= MPIDI_WINATTR_NM_LAZY_MR;

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

void MPIDI_UCX_dwin_finalize(MPIR_Win * win)
{
    if (!MPIDI_UCX_WIN(win).dwin_cache)
        return;

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    MPIDIG_dwin_cache_destroy(MPIDI_UCX_WIN(win).dwin_cache);
    MPIDI_UCX_WIN(win).dwin_cache = NULL;
    MPID_THREAD_VCI_EXIT(vci);
}

/* ---- target ---- */

int MPIDI_UCX_dwin_region_grant(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_mem *mem = region->nm_state;

    MPIR_FUNC_ENTER;

    if (!mem) {
        mem = MPL_calloc(1, sizeof(*mem), MPL_MEM_RMA);
        MPIR_ERR_CHKANDJUMP(!mem, mpi_errno, MPI_ERR_OTHER, "**nomem");
        region->nm_state = mem;
        register_region(region, mem);
    }

    struct dwin_origin *origin = MPL_malloc(sizeof(*origin), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!origin, mpi_errno, MPI_ERR_OTHER, "**nomem");
    origin->has_rkey = (mem->rkey_buf != NULL);
    region->per_origin[origin_rank] = origin;

    if (origin->has_rkey) {
        mpi_errno = send_attach(win, region, origin_rank);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_UCX_dwin_region_revoke(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_origin *origin = region->per_origin[origin_rank];

    MPIR_FUNC_ENTER;

    if (!origin->has_rkey)
        goto fn_exit;

    struct dwin_detach_msg msg;
    msg.win_id = MPIDIG_WIN(win, win_id);
    msg.src_rank = win->comm_ptr->rank;
    msg.seq = region->seq;
    msg.base = (uintptr_t) region->base;
    mpi_errno = MPIDI_NM_am_send_hdr(origin_rank, win->comm_ptr, MPIDI_UCX_DWIN_DETACH,
                                     &msg, sizeof(msg), MPIDI_WIN(win, am_vci),
                                     MPIDI_WIN_TARGET_VCI(win, origin_rank));
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_UCX_dwin_region_free(MPIR_Win * win, struct MPIDIG_dwin_region *region)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_mem *mem = region->nm_state;

    MPIR_FUNC_ENTER;

    region->nm_state = NULL;
    if (mem && mem->rkey_buf) {
        ucp_rkey_buffer_release(mem->rkey_buf);
        ucs_status_t status = ucp_mem_unmap(MPIDI_UCX_global.context, mem->mem_h);
        MPIDI_UCX_CHK_STATUS(status);
    }

  fn_exit:
    MPL_free(mem);
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* ---- origin ---- */

int MPIDI_UCX_dwin_attach_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                        uint32_t attr, MPIR_Request ** req)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_attach_msg *msg = am_hdr;
    struct MPIDI_UCX_dwin_rkey *cached = NULL;

    MPIR_FUNC_ENTER;

    /* Ignore it if the window is gone, or the CVAR is off here */
    MPIR_Win *win = MPIDIU_map_lookup(MPIDI_global.win_map, msg->win_id);
    if (win == MPIDIU_MAP_NOT_FOUND || !MPIDI_UCX_WIN(win).dwin_cache)
        goto fn_exit;

    int vci = MPIDI_WIN(win, am_vci);
    int vci_target = MPIDI_WIN_TARGET_VCI(win, msg->src_rank);
    ucp_rkey_h rkey;
    ucs_status_t status = ucp_ep_rkey_unpack(MPIDI_UCX_WIN_TO_EP(win, msg->src_rank, vci,
                                                                 vci_target), msg->rkey_buf, &rkey);
    /* without the rkey, put and get use AM */
    if (status == UCS_ERR_UNREACHABLE)
        goto fn_exit;
    MPIDI_UCX_CHK_STATUS(status);

    cached = MPL_malloc(sizeof(*cached), MPL_MEM_RMA);
    if (!cached) {
        ucp_rkey_destroy(rkey);
        MPIR_ERR_SETANDJUMP(mpi_errno, MPI_ERR_OTHER, "**nomem");
    }
    cached->entry.base = msg->base;
    cached->entry.size = msg->size;
    cached->entry.seq = msg->seq;
    cached->rkey = rkey;
    mpi_errno = MPIDIG_dwin_cache_insert(MPIDI_UCX_WIN(win).dwin_cache, msg->src_rank,
                                         &cached->entry);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    if (attr & MPIDIG_AM_ATTR__IS_ASYNC)
        *req = NULL;
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_UCX_dwin_detach_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                        uint32_t attr, MPIR_Request ** req)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_detach_msg *msg = am_hdr;

    MPIR_FUNC_ENTER;

    MPIR_Win *win = MPIDIU_map_lookup(MPIDI_global.win_map, msg->win_id);
    if (win == MPIDIU_MAP_NOT_FOUND || !MPIDI_UCX_WIN(win).dwin_cache)
        goto fn_exit;

    mpi_errno = MPIDIG_dwin_cache_drop(MPIDI_UCX_WIN(win).dwin_cache, msg->src_rank,
                                       msg->base, msg->seq);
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

/* Leaves mem->rkey_buf NULL if the region cannot be registered or the rkey does not fit in an AM
 * header */
static void register_region(struct MPIDIG_dwin_region *region, struct dwin_mem *mem)
{
    ucs_status_t status;

    /* device buffers are not supported */
    if (!MPIR_GPU_query_pointer_is_host(region->base))
        return;

    ucp_mem_map_params_t params;
    params.field_mask = UCP_MEM_MAP_PARAM_FIELD_ADDRESS | UCP_MEM_MAP_PARAM_FIELD_LENGTH;
    params.address = region->base;
    params.length = region->size;
    status = ucp_mem_map(MPIDI_UCX_global.context, &params, &mem->mem_h);
    if (status != UCS_OK)
        return;

    status = ucp_rkey_pack(MPIDI_UCX_global.context, mem->mem_h, &mem->rkey_buf, &mem->rkey_size);
    if (status == UCS_OK &&
        sizeof(struct dwin_attach_msg) + mem->rkey_size > MPIDI_NM_am_hdr_max_sz()) {
        ucp_rkey_buffer_release(mem->rkey_buf);
        status = UCS_ERR_BUFFER_TOO_SMALL;
    }
    if (status != UCS_OK) {
        mem->rkey_buf = NULL;
        ucp_mem_unmap(MPIDI_UCX_global.context, mem->mem_h);
    }
}

static int send_attach(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_mem *mem = region->nm_state;
    size_t msg_sz = sizeof(struct dwin_attach_msg) + mem->rkey_size;

    struct dwin_attach_msg *msg = MPL_malloc(msg_sz, MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!msg, mpi_errno, MPI_ERR_OTHER, "**nomem");
    msg->win_id = MPIDIG_WIN(win, win_id);
    msg->src_rank = win->comm_ptr->rank;
    msg->seq = region->seq;
    msg->base = (uintptr_t) region->base;
    msg->size = region->size;
    memcpy(msg->rkey_buf, mem->rkey_buf, mem->rkey_size);

    mpi_errno = MPIDI_NM_am_send_hdr_reply(win->comm_ptr, origin_rank, MPIDI_UCX_DWIN_ATTACH,
                                           msg, msg_sz, MPIDI_WIN(win, am_vci),
                                           MPIDI_WIN_TARGET_VCI(win, origin_rank));
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPL_free(msg);
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* A correct program has completed the ops that use the rkey before the target detached
 * the region, as UCX requires */
static void cached_rkey_free(void *obj)
{
    struct MPIDI_UCX_dwin_rkey *cached = obj;
    ucp_rkey_destroy(cached->rkey);
    MPL_free(cached);
}
