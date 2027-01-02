/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "mpidch4r.h"
#include "ipc_noinline.h"
#include "ipc_types.h"

/* Shared memory put and get on dynamic windows (mpidig_dwin.c). The target sends an XPMEM handle
 * of a region in host memory, or a GPU IPC handle of one in device memory, and the origin maps it.
 * A region that can't be shared stays on AM.
 *
 * The DETACH needs no ack because there is no key to reuse. An XPMEM mapping depends only on the
 * address, but a GPU mapping refers to the allocation, so the origin must drop it before the
 * address is attached again. */

struct dwin_attach_msg {
    uint64_t win_id;
    int src_rank;
    uint32_t seq;
    uint64_t base;
    uint64_t size;
    MPIDI_IPCI_type_t ipc_type;
    MPIDI_IPCI_ipc_handle_t handle;
};

struct dwin_detach_msg {
    uint64_t win_id;
    int src_rank;
    uint32_t seq;
    uint64_t base;
};

/* region->shm_state */
struct dwin_mem {
    MPIDI_IPCI_type_t ipc_type; /* MPIDI_IPCI_TYPE__NONE if the region can't be shared */
    MPIDI_IPCI_ipc_handle_t handle;
    void *gpu_handle_ptr;       /* destroyed with the region, NULL if not needed */
};

/* region->per_origin[] */
struct dwin_origin {
    bool has_handle;            /* false if the origin has to use AM */
};

static bool ipc_is_enabled(void);
static void export_region(struct MPIDIG_dwin_region *region, struct dwin_mem *mem);
static bool origin_can_map(MPIR_Win * win, int origin_rank);
static int send_attach(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank);
static bool map_region(struct dwin_attach_msg *msg, struct MPIDI_POSIX_dwin_mapping *mapping);
static void mapping_free(void *obj);

int MPIDI_IPC_dwin_init(MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;

    if (MPIDIG_WIN(win, dwin) && ipc_is_enabled()) {
        mpi_errno = MPIDIG_dwin_cache_create(win, mapping_free, &win->dev.shm.posix.dwin_cache);
    }

    return mpi_errno;
}

void MPIDI_IPC_dwin_finalize(MPIR_Win * win)
{
    MPIDI_POSIX_win_t *posix_win = &win->dev.shm.posix;

    if (!posix_win->dwin_cache)
        return;

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    MPIDIG_dwin_cache_destroy(posix_win->dwin_cache);
    posix_win->dwin_cache = NULL;
    MPID_THREAD_VCI_EXIT(vci);
}

/* ---- target ---- */

int MPIDI_IPC_dwin_region_grant(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_mem *mem = region->shm_state;

    MPIR_FUNC_ENTER;

    if (!mem) {
        mem = MPL_calloc(1, sizeof(*mem), MPL_MEM_RMA);
        MPIR_ERR_CHKANDJUMP(!mem, mpi_errno, MPI_ERR_OTHER, "**nomem");
        export_region(region, mem);
        region->shm_state = mem;
    }

    struct dwin_origin *origin = MPL_malloc(sizeof(*origin), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!origin, mpi_errno, MPI_ERR_OTHER, "**nomem");
    origin->has_handle = (mem->ipc_type != MPIDI_IPCI_TYPE__NONE) &&
        origin_can_map(win, origin_rank);
    region->per_origin[origin_rank] = origin;

    if (origin->has_handle) {
        mpi_errno = send_attach(win, region, origin_rank);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_IPC_dwin_region_revoke(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_origin *origin = region->per_origin[origin_rank];

    MPIR_FUNC_ENTER;

    if (!origin->has_handle)
        goto fn_exit;

    struct dwin_detach_msg msg;
    msg.win_id = MPIDIG_WIN(win, win_id);
    msg.src_rank = win->comm_ptr->rank;
    msg.seq = region->seq;
    msg.base = (uintptr_t) region->base;
    mpi_errno = MPIDI_SHM_am_send_hdr(origin_rank, win->comm_ptr, MPIDI_IPC_DWIN_DETACH,
                                      &msg, sizeof(msg), MPIDI_WIN(win, am_vci),
                                      MPIDI_WIN_TARGET_VCI(win, origin_rank));
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_IPC_dwin_region_free(MPIR_Win * win, struct MPIDIG_dwin_region *region)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_mem *mem = region->shm_state;

    region->shm_state = NULL;
#ifdef MPIDI_CH4_SHM_ENABLE_GPU
    /* No origin still needs the handle: it got the ATTACH, which goes ahead of the reply to its
     * access, before it could complete the access. */
    if (mem)
        mpi_errno = MPIDI_GPU_handle_destroy(mem->gpu_handle_ptr);
#endif
    MPL_free(mem);

    return mpi_errno;
}

/* ---- origin ---- */

int MPIDI_IPC_dwin_attach_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                        uint32_t attr, MPIR_Request ** req)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_attach_msg *msg = am_hdr;

    MPIR_FUNC_ENTER;

    /* Ignore it if the window is gone, or a CVAR is off here */
    MPIR_Win *win = MPIDIU_map_lookup(MPIDI_global.win_map, msg->win_id);
    if (win == MPIDIU_MAP_NOT_FOUND || !win->dev.shm.posix.dwin_cache)
        goto fn_exit;

    struct MPIDI_POSIX_dwin_mapping *mapping = MPL_malloc(sizeof(*mapping), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!mapping, mpi_errno, MPI_ERR_OTHER, "**nomem");
    if (!map_region(msg, mapping)) {
        /* without the mapping, put and get use AM */
        MPL_free(mapping);
        goto fn_exit;
    }
    mapping->entry.base = msg->base;
    mapping->entry.size = msg->size;
    mapping->entry.seq = msg->seq;
    mapping->ipc_type = msg->ipc_type;
    mpi_errno = MPIDIG_dwin_cache_insert(win->dev.shm.posix.dwin_cache, msg->src_rank,
                                         &mapping->entry);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    if (attr & MPIDIG_AM_ATTR__IS_ASYNC)
        *req = NULL;
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_IPC_dwin_detach_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                        uint32_t attr, MPIR_Request ** req)
{
    int mpi_errno = MPI_SUCCESS;
    struct dwin_detach_msg *msg = am_hdr;

    MPIR_FUNC_ENTER;

    MPIR_Win *win = MPIDIU_map_lookup(MPIDI_global.win_map, msg->win_id);
    if (win == MPIDIU_MAP_NOT_FOUND || !win->dev.shm.posix.dwin_cache)
        goto fn_exit;

    mpi_errno = MPIDIG_dwin_cache_drop(win->dev.shm.posix.dwin_cache, msg->src_rank,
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

static bool ipc_is_enabled(void)
{
#ifdef MPIDI_CH4_SHM_ENABLE_XPMEM
    if (MPIR_CVAR_CH4_XPMEM_ENABLE)
        return true;
#endif
#ifdef MPIDI_CH4_SHM_ENABLE_GPU
    if (MPIR_CVAR_ENABLE_GPU && MPL_gpu_info.enable_ipc)
        return true;
#endif
    return false;
}

#ifdef MPIDI_CH4_SHM_ENABLE_GPU
static void export_gpu_region(struct MPIDIG_dwin_region *region, struct dwin_mem *mem);
#endif

/* Leaves mem->ipc_type MPIDI_IPCI_TYPE__NONE if the region can't be shared */
static void export_region(struct MPIDIG_dwin_region *region, struct dwin_mem *mem)
{
    mem->ipc_type = MPIDI_IPCI_TYPE__NONE;
#ifdef MPIDI_CH4_SHM_ENABLE_XPMEM
    if (MPIR_CVAR_CH4_XPMEM_ENABLE && MPIR_GPU_query_pointer_is_host(region->base)) {
        mem->handle.xpmem.src_lrank = MPIR_Process.local_rank;
        mem->handle.xpmem.is_contig = 1;
        mem->handle.xpmem.addr = region->base;
        mem->handle.xpmem.true_lb = 0;
        mem->handle.xpmem.range = region->size;
        mem->ipc_type = MPIDI_IPCI_TYPE__XPMEM;
    }
#endif
#ifdef MPIDI_CH4_SHM_ENABLE_GPU
    if (!MPIR_GPU_query_pointer_is_host(region->base))
        export_gpu_region(region, mem);
#endif
}

#ifdef MPIDI_CH4_SHM_ENABLE_GPU
static void export_gpu_region(struct MPIDIG_dwin_region *region, struct dwin_mem *mem)
{
    MPIDI_IPCI_ipc_attr_t attr;
    if (MPIDI_GPU_get_ipc_attr_win(region->base, region->size, &attr) != MPI_SUCCESS ||
        attr.ipc_type != MPIDI_IPCI_TYPE__GPU) {
        return;
    }
    /* the handle covers only the allocation that region->base is in */
    if ((uintptr_t) region->base + region->size >
        (uintptr_t) attr.u.gpu.bounds_base + attr.u.gpu.bounds_len) {
        return;
    }
    if (MPIDI_GPU_fill_ipc_handle(&attr, &mem->handle, &mem->gpu_handle_ptr) == MPI_SUCCESS)
        mem->ipc_type = MPIDI_IPCI_TYPE__GPU;
}
#endif

/* The XPMEM segment IDs are exchanged only within MPI_COMM_WORLD */
static bool origin_can_map(MPIR_Win * win, int origin_rank)
{
    return MPIR_LPID_WORLD_INDEX(MPIR_comm_rank_to_lpid(win->comm_ptr, origin_rank)) == 0;
}

static int send_attach(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank)
{
    struct dwin_mem *mem = region->shm_state;
    struct dwin_attach_msg msg;

    MPIR_Assert(sizeof(msg) <= MPIDI_SHM_am_hdr_max_sz());
    msg.win_id = MPIDIG_WIN(win, win_id);
    msg.src_rank = win->comm_ptr->rank;
    msg.seq = region->seq;
    msg.base = (uintptr_t) region->base;
    msg.size = region->size;
    msg.ipc_type = mem->ipc_type;
    msg.handle = mem->handle;
    return MPIDI_SHM_am_send_hdr_reply(win->comm_ptr, origin_rank, MPIDI_IPC_DWIN_ATTACH,
                                       &msg, sizeof(msg), MPIDI_WIN(win, am_vci),
                                       MPIDI_WIN_TARGET_VCI(win, origin_rank));
}

#ifdef MPIDI_CH4_SHM_ENABLE_GPU
static bool map_gpu_region(MPIDI_GPU_ipc_handle_t * handle,
                           struct MPIDI_POSIX_dwin_mapping *mapping);
#endif

/* Sets all of mapping but its entry. Returns false if the region can't be mapped here. */
static bool map_region(struct dwin_attach_msg *msg, struct MPIDI_POSIX_dwin_mapping *mapping)
{
    switch (msg->ipc_type) {
#ifdef MPIDI_CH4_SHM_ENABLE_XPMEM
        case MPIDI_IPCI_TYPE__XPMEM:
            /* The mapping stays in the XPMEM segment cache until finalize */
            mapping->global_dev_id = -1;
            return MPIDI_XPMEM_ipc_handle_map(msg->handle.xpmem, &mapping->addr) == MPI_SUCCESS;
#endif
#ifdef MPIDI_CH4_SHM_ENABLE_GPU
        case MPIDI_IPCI_TYPE__GPU:
            return map_gpu_region(&msg->handle.gpu, mapping);
#endif
        default:
            return false;
    }
}

#ifdef MPIDI_CH4_SHM_ENABLE_GPU
static bool map_gpu_region(MPIDI_GPU_ipc_handle_t * handle,
                           struct MPIDI_POSIX_dwin_mapping *mapping)
{
    /* the local buffers are not known yet, so prefer the device of the region */
    int map_dev = MPIDI_GPU_ipc_get_map_dev(handle->global_dev_id, -1, MPIR_BYTE_INTERNAL);
    if (MPIDI_GPU_ipc_handle_map_base(*handle, map_dev, &mapping->gpu_map, false) != MPI_SUCCESS)
        return false;

    mapping->addr = MPIR_get_contig_ptr(mapping->gpu_map.mapped_addr, handle->offset);
    mapping->global_dev_id = handle->global_dev_id;
    return true;
}
#endif

static void mapping_free(void *obj)
{
#ifdef MPIDI_CH4_SHM_ENABLE_GPU
    struct MPIDI_POSIX_dwin_mapping *mapping = obj;
    if (mapping->ipc_type == MPIDI_IPCI_TYPE__GPU) {
        int mpi_errno ATTRIBUTE((unused));
        mpi_errno = MPIDI_GPU_ipc_handle_unmap(&mapping->gpu_map);
        MPIR_Assert(mpi_errno == MPI_SUCCESS);
    }
#endif
    MPL_free(obj);
}
