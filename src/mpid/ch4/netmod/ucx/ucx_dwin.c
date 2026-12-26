/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "ucx_impl.h"

/* Dynamic windows with lazily sent MRs (mpidig_dwin.c). The origin unpacks a target's rkey
 * on the endpoint that put and get use, [am_vci][target vci], and destroys it when the
 * target detaches the region or at window free. */

int MPIDI_UCX_dwin_init(MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;

    MPIR_FUNC_ENTER;

    /* the flush hooks track native ops per target */
    MPIDI_UCX_WIN(win).target_sync = MPL_calloc(win->comm_ptr->local_size,
                                                sizeof(MPIDI_UCX_win_target_sync_t), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!MPIDI_UCX_WIN(win).target_sync, mpi_errno, MPI_ERR_OTHER, "**nomem");
    MPIDI_UCX_WIN(win).flush_in_flight = false;

    MPIDI_WIN(win, winattr) |= MPIDI_WINATTR_NM_LAZY_MR;

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Leaves *handle NULL if the region cannot be registered */
int MPIDI_UCX_dwin_mr_reg(MPIR_Win * win, void *base, MPI_Aint size, void **handle, void **key,
                          int *key_len)
{
    int mpi_errno = MPI_SUCCESS;
    ucp_mem_h mem_h;
    void *rkey_buf = NULL;
    size_t rkey_size;
    ucs_status_t status;

    MPIR_FUNC_ENTER;

    *handle = NULL;
    /* device buffers are not supported */
    if (!MPIR_GPU_query_pointer_is_host(base))
        goto fn_exit;

    ucp_mem_map_params_t params;
    params.field_mask = UCP_MEM_MAP_PARAM_FIELD_ADDRESS | UCP_MEM_MAP_PARAM_FIELD_LENGTH;
    params.address = base;
    params.length = size;
    status = ucp_mem_map(MPIDI_UCX_global.context, &params, &mem_h);
    if (status != UCS_OK)
        goto fn_exit;

    status = ucp_rkey_pack(MPIDI_UCX_global.context, mem_h, &rkey_buf, &rkey_size);
    if (status != UCS_OK) {
        ucp_mem_unmap(MPIDI_UCX_global.context, mem_h);
        goto fn_exit;
    }

    *key = MPL_malloc(rkey_size, MPL_MEM_RMA);
    if (!*key) {
        ucp_rkey_buffer_release(rkey_buf);
        ucp_mem_unmap(MPIDI_UCX_global.context, mem_h);
        MPIR_ERR_SETANDJUMP(mpi_errno, MPI_ERR_OTHER, "**nomem");
    }
    memcpy(*key, rkey_buf, rkey_size);
    ucp_rkey_buffer_release(rkey_buf);
    *key_len = (int) rkey_size;
    *handle = mem_h;

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_UCX_dwin_mr_dereg(MPIR_Win * win, void *handle)
{
    int mpi_errno = MPI_SUCCESS;

    ucs_status_t status = ucp_mem_unmap(MPIDI_UCX_global.context, (ucp_mem_h) handle);
    MPIDI_UCX_CHK_STATUS(status);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* UCX picks its own keys */
int MPIDI_UCX_dwin_mr_key_free(MPIR_Win * win, const void *key, int key_len)
{
    return MPI_SUCCESS;
}

/* Leaves mr->nm.ptr NULL if the target is unreachable; put and get then use AM */
int MPIDI_UCX_dwin_key_unpack(MPIR_Win * win, int src_rank, const void *key, int key_len,
                              struct MPIDIG_dwin_mr *mr)
{
    int mpi_errno = MPI_SUCCESS;
    ucp_rkey_h rkey;

    MPIR_FUNC_ENTER;

    int vci = MPIDI_WIN(win, am_vci);
    int vci_target = MPIDI_WIN_TARGET_VCI(win, src_rank);
    ucs_status_t status = ucp_ep_rkey_unpack(MPIDI_UCX_WIN_TO_EP(win, src_rank, vci, vci_target),
                                             key, &rkey);
    if (status == UCS_ERR_UNREACHABLE) {
        mr->nm.ptr = NULL;
        goto fn_exit;
    }
    MPIDI_UCX_CHK_STATUS(status);
    mr->nm.ptr = rkey;

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* A correct program has completed the ops that use the rkey before the target detached
 * the region, as UCX requires */
int MPIDI_UCX_dwin_key_destroy(MPIR_Win * win, struct MPIDIG_dwin_mr *mr)
{
    if (mr->nm.ptr)
        ucp_rkey_destroy(mr->nm.ptr);
    return MPI_SUCCESS;
}
