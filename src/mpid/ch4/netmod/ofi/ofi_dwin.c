/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "ofi_impl.h"
#include "ofi_noinline.h"

/* Dynamic windows with lazily sent MRs (mpidig_dwin.c) */

int MPIDI_OFI_dwin_init(MPIR_Win * win)
{
    /* put and get look up the MRs that targets send lazily */
    if (MPIDIG_WIN(win, dwin))
        MPIDI_WIN(win, winattr) |= MPIDI_WINATTR_NM_LAZY_MR;
    return MPI_SUCCESS;
}

/* Leaves *handle NULL if the region cannot be registered */
int MPIDI_OFI_dwin_mr_reg(MPIR_Win * win, void *base, MPI_Aint size, void **handle, void **key,
                          int *key_len)
{
    int mpi_errno = MPI_SUCCESS;
    struct fid_mr *mr = NULL;
    uint64_t requested_key = 0ULL;
    int ctx_idx = MPIDI_OFI_get_ctx_index(MPIDI_WIN(win, am_vci), 0);
    int ret;

    MPIR_FUNC_ENTER;

    *handle = NULL;
    /* device buffers are not supported */
    if (!MPIDI_OFI_ENABLE_RMA || !MPIR_GPU_query_pointer_is_host(base))
        goto fn_exit;

    if (!MPIDI_OFI_ENABLE_MR_PROV_KEY) {
        requested_key = MPIDI_OFI_mr_key_alloc(MPIDI_OFI_LOCAL_MR_KEY, MPIDI_OFI_INVALID_MR_KEY);
        if (requested_key == MPIDI_OFI_INVALID_MR_KEY)
            goto fn_exit;
    }

    MPIDI_OFI_CALL_RETURN(fi_mr_reg(MPIDI_OFI_global.ctx[ctx_idx].domain, base, size,
                                    FI_REMOTE_READ | FI_REMOTE_WRITE, 0ULL, requested_key, 0ULL,
                                    &mr, NULL), ret);
    if (ret < 0) {
        if (!MPIDI_OFI_ENABLE_MR_PROV_KEY)
            MPIDI_OFI_mr_key_free(MPIDI_OFI_LOCAL_MR_KEY, requested_key);
        goto fn_exit;
    }

    mpi_errno = MPIDI_OFI_mr_bind(MPIDI_OFI_global.prov_use[0], mr, MPIDI_OFI_WIN(win).ep,
                                  MPIDI_OFI_WIN(win).cmpl_cntr);
    MPIR_ERR_CHECK(mpi_errno);

    uint64_t mr_key = fi_mr_key(mr);
    *key = MPL_malloc(sizeof(mr_key), MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!*key, mpi_errno, MPI_ERR_OTHER, "**nomem");
    memcpy(*key, &mr_key, sizeof(mr_key));
    *key_len = sizeof(mr_key);
    *handle = mr;

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    MPIDI_OFI_CALL_RETURN(fi_close(&mr->fid), ret);
    if (!MPIDI_OFI_ENABLE_MR_PROV_KEY)
        MPIDI_OFI_mr_key_free(MPIDI_OFI_LOCAL_MR_KEY, requested_key);
    goto fn_exit;
}

int MPIDI_OFI_dwin_mr_dereg(MPIR_Win * win, void *handle)
{
    int mpi_errno = MPI_SUCCESS;
    struct fid_mr *mr = handle;

    MPIR_FUNC_ENTER;

    /* The key stays allocated until MPIDI_OFI_dwin_mr_key_free: a stale key at an origin
     * that has not yet processed the DETACH is then rejected instead of reaching another MR. */
    MPIDI_OFI_CALL(fi_close(&mr->fid), mr_unreg);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Called once no origin can still use the key */
int MPIDI_OFI_dwin_mr_key_free(MPIR_Win * win, const void *key, int key_len)
{
    if (!MPIDI_OFI_ENABLE_MR_PROV_KEY) {
        uint64_t mr_key;
        MPIR_Assert(key_len == sizeof(mr_key));
        memcpy(&mr_key, key, sizeof(mr_key));
        MPIDI_OFI_mr_key_free(MPIDI_OFI_LOCAL_MR_KEY, mr_key);
    }
    return MPI_SUCCESS;
}

int MPIDI_OFI_dwin_key_unpack(MPIR_Win * win, int src_rank, const void *key, int key_len,
                              struct MPIDIG_dwin_mr *mr)
{
    MPIR_Assert(key_len == sizeof(mr->nm.key));
    memcpy(&mr->nm.key, key, sizeof(mr->nm.key));
    return MPI_SUCCESS;
}

int MPIDI_OFI_dwin_key_destroy(MPIR_Win * win, struct MPIDIG_dwin_mr *mr)
{
    return MPI_SUCCESS;
}
