/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "ofi_impl.h"
#include "ofi_noinline.h"

/* Dynamic window support: per-attach memory registration for windows with the
 * "coll_attach" info hint. */

/* Callback of MPL_gavl_tree_create to delete local registered MR for dynamic window */
static void dwin_close_mr(void *obj)
{
    MPIR_FUNC_ENTER;

    /* Close local MR */
    struct fid_mr *mr = (struct fid_mr *) obj;
    if (mr) {
        int ret ATTRIBUTE((unused));
        if (!MPIDI_OFI_ENABLE_MR_PROV_KEY) {
            uint64_t requested_key = fi_mr_key(mr);
            MPIDI_OFI_mr_key_free(MPIDI_OFI_LOCAL_MR_KEY, requested_key);
        }
        MPIDI_OFI_CALL_RETURN(fi_close(&mr->fid), ret);
        MPIR_Assert(ret >= 0);
    }

    MPIR_FUNC_EXIT;
    return;
}

/* Callback of MPL_gavl_tree_create to delete remote registered MR for dynamic window */
static void dwin_free_target_mr(void *obj)
{
    MPIR_FUNC_ENTER;

    /* Free cached buffer for remote MR */
    MPL_free(obj);

    MPIR_FUNC_EXIT;
    return;
}

int MPIDI_OFI_dwin_init(MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;

    MPIR_FUNC_ENTER;

    MPIR_CHKPMEM_DECL();

    /* Initialize memory region storage for per-attach memory registration
     * if MR is not successfully registered here and all attach calls are collective */
    if (!MPIDI_OFI_WIN(win).mr && MPIDIG_WIN(win, info_args).coll_attach) {
        /* Initialize AVL tree for local registered region */
        int mpl_err = MPL_SUCCESS;
        mpl_err = MPL_gavl_tree_create(dwin_close_mr, &MPIDI_OFI_WIN(win).dwin_mrs);
        MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER, "**mpl_gavl_create");

        /* Initialize AVL trees for remote registered regions */
        MPIR_CHKPMEM_MALLOC(MPIDI_OFI_WIN(win).dwin_target_mrs,
                            sizeof(MPL_gavl_tree_t) * win->comm_ptr->local_size, MPL_MEM_RMA);
        int i;
        for (i = 0; i < win->comm_ptr->local_size; i++) {
            mpl_err = MPL_gavl_tree_create(dwin_free_target_mr,
                                           &MPIDI_OFI_WIN(win).dwin_target_mrs[i]);
            MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER,
                                "**mpl_gavl_create");
        }

        /* Enable native RMA for now. Will be disabled if any registration fails at attach. */
        MPIDI_WIN(win, winattr) |= MPIDI_WINATTR_NM_REACHABLE;
        MPIDI_WIN(win, winattr) |= MPIDI_WINATTR_NM_DYNAMIC_MR;
    } else if (MPIDIG_WIN(win, dwin)) {
        /* put and get look up the MRs that targets send lazily */
        MPIDI_WIN(win, winattr) |= MPIDI_WINATTR_NM_LAZY_MR;
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    MPIR_CHKPMEM_REAP();
    goto fn_exit;
}

void MPIDI_OFI_dwin_free(MPIR_Win * win)
{
    /* Free storage of per-attach memory regions for dynamic window */
    if (win->create_flavor == MPI_WIN_FLAVOR_DYNAMIC &&
        !MPIDI_OFI_WIN(win).mr && MPIDIG_WIN(win, info_args).coll_attach) {
        int i;
        for (i = 0; i < win->comm_ptr->local_size; i++)
            MPL_gavl_tree_destroy(MPIDI_OFI_WIN(win).dwin_target_mrs[i]);
        MPL_free(MPIDI_OFI_WIN(win).dwin_target_mrs);
        MPL_gavl_tree_destroy(MPIDI_OFI_WIN(win).dwin_mrs);
    }
}

typedef struct dwin_target_mr {
    uint64_t mr_key;
    uintptr_t size;
    const void *base;
} dwin_target_mr_t;

int MPIDI_OFI_mpi_win_attach_hook(MPIR_Win * win, void *base, MPI_Aint size)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    MPIR_Comm *comm_ptr = win->comm_ptr;
    dwin_target_mr_t *target_mrs;
    int mpl_err = MPL_SUCCESS, i;
    int nic = 0;
    int vci = MPIDI_WIN(win, am_vci);
    int ctx_idx = MPIDI_OFI_get_ctx_index(vci, nic);

    MPIR_FUNC_ENTER;

    MPIR_CHKLMEM_DECL();

    if (!MPIDI_OFI_ENABLE_RMA || MPIDI_OFI_WIN(win).mr || !MPIDIG_WIN(win, info_args).coll_attach)
        goto fn_exit;

    uint64_t requested_key = 0ULL;
    if (!MPIDI_OFI_ENABLE_MR_PROV_KEY) {
        requested_key = MPIDI_OFI_mr_key_alloc(MPIDI_OFI_LOCAL_MR_KEY, MPIDI_OFI_INVALID_MR_KEY);
        MPIR_ERR_CHKANDJUMP(requested_key == MPIDI_OFI_INVALID_MR_KEY, mpi_errno,
                            MPI_ERR_OTHER, "**ofid_mr_key");
    }

    int rc = 0, allrc = 0;
    struct fid_mr *mr = NULL;
    /* device buffers are not currently supported */
    if (!MPIR_GPU_query_pointer_is_host(base))
        rc = -1;
    else {
        MPIDI_OFI_CALL_RETURN(fi_mr_reg(MPIDI_OFI_global.ctx[ctx_idx].domain,   /* In:  Domain Object */
                                        base,   /* In:  Lower memory address */
                                        size,   /* In:  Length              */
                                        FI_REMOTE_READ | FI_REMOTE_WRITE,       /* In:  Expose MR for read  */
                                        0ULL,   /* In:  offset(not used)    */
                                        requested_key,  /* In:  requested key */
                                        0ULL,   /* In:  flags               */
                                        &mr,    /* Out: memregion object    */
                                        NULL), rc);     /* In:  context             */
        mpi_errno = MPIDI_OFI_mr_bind(MPIDI_OFI_global.prov_use[0], mr,
                                      MPIDI_OFI_WIN(win).ep, MPIDI_OFI_WIN(win).cmpl_cntr);
        MPIR_ERR_CHECK(mpi_errno);
    }

    /* Check if any process fails to register. If so, release local MR and force AM path. */
    MPIR_Allreduce_fallback(&rc, &allrc, 1, MPIR_INT_INTERNAL, MPI_MIN, comm_ptr,
                            MPIR_COLL_ATTR_SYNC);
    if (allrc < 0) {
        if (rc >= 0)
            MPIDI_OFI_CALL(fi_close(&mr->fid), fi_close);
        MPIDI_WIN(win, winattr) &= ~MPIDI_WINATTR_NM_REACHABLE; /* disable native RMA */
        goto fn_exit;
    }

    /* Local MR is searched only at win_detach */
    mpl_err = MPL_gavl_tree_insert(MPIDI_OFI_WIN(win).dwin_mrs, (const void *) base,
                                   (uintptr_t) size, (const void *) mr);
    MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER, "**mpl_gavl_insert");

    MPIR_CHKLMEM_MALLOC(target_mrs, sizeof(dwin_target_mr_t) * comm_ptr->local_size);

    /* Exchange remote MR across all processes because "coll_attach" info ensures
     * that all processes collectively call attach. */
    target_mrs[comm_ptr->rank].mr_key = fi_mr_key(mr);
    target_mrs[comm_ptr->rank].base = (const void *) base;
    target_mrs[comm_ptr->rank].size = (uintptr_t) size;
    mpi_errno = MPIR_Allgather_fallback(MPI_IN_PLACE, 0, MPI_DATATYPE_NULL, target_mrs,
                                        sizeof(dwin_target_mr_t), MPIR_BYTE_INTERNAL, comm_ptr,
                                        MPIR_COLL_ATTR_SYNC);
    MPIR_ERR_CHECK(mpi_errno);

    /* Insert each remote MR which will be searched when issuing an RMA operation
     * and deleted at win_detach or win_free. Lock against the search in other threads. */
    MPID_THREAD_VCI_ENTER(vci);
    for (i = 0; i < comm_ptr->local_size; i++) {
        MPIDI_OFI_target_mr_t *target_mr =
            (MPIDI_OFI_target_mr_t *) MPL_malloc(sizeof(MPIDI_OFI_target_mr_t), MPL_MEM_RMA);
        MPIR_Assert(target_mr);
        /* Store addr only for calculating offset when !MPIDI_OFI_ENABLE_MR_VIRT_ADDRESS */
        target_mr->addr = (uintptr_t) target_mrs[i].base;
        target_mr->mr_key = target_mrs[i].mr_key;

        mpl_err = MPL_gavl_tree_insert(MPIDI_OFI_WIN(win).dwin_target_mrs[i],
                                       target_mrs[i].base, target_mrs[i].size,
                                       (const void *) target_mr);
        if (mpl_err != MPL_SUCCESS)
            break;
    }
    MPID_THREAD_VCI_EXIT(vci);
    MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER, "**mpl_gavl_insert");

  fn_exit:
    MPIR_FUNC_EXIT;
    MPIR_CHKLMEM_FREEALL();
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_OFI_mpi_win_detach_hook(MPIR_Win * win, const void *base)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    MPIR_Comm *comm_ptr = win->comm_ptr;
    const void **target_bases;
    int mpl_err = MPL_SUCCESS, i;

    MPIR_CHKLMEM_DECL();

    if (!MPIDI_OFI_ENABLE_RMA || MPIDI_OFI_WIN(win).mr || !MPIDIG_WIN(win, info_args).coll_attach)
        goto fn_exit;

    /* Search and delete local MR. MR may not be found if the registration fails
     * at attach. However, we don't distinguish them for code simplicity. */
    mpl_err = MPL_gavl_tree_delete_start_addr(MPIDI_OFI_WIN(win).dwin_mrs, (const void *) base);
    MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER,
                        "**mpl_gavl_delete_start_addr");

    /* Notify remote processes to delete their local cached MR key */
    MPIR_CHKLMEM_MALLOC(target_bases, sizeof(const void *) * comm_ptr->local_size);

    /* Exchange remote MR across all processes because "coll_attach" info ensures
     * that all processes collectively call detach. */
    target_bases[comm_ptr->rank] = base;
    mpi_errno = MPIR_Allgather_fallback(MPI_IN_PLACE, 0, MPI_DATATYPE_NULL, target_bases,
                                        sizeof(const void *), MPIR_BYTE_INTERNAL, comm_ptr,
                                        MPIR_COLL_ATTR_SYNC);
    MPIR_ERR_CHECK(mpi_errno);

    /* Search and delete each remote MR. Lock against the search in other threads. */
    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    for (i = 0; i < comm_ptr->local_size; i++) {
        mpl_err = MPL_gavl_tree_delete_start_addr(MPIDI_OFI_WIN(win).dwin_target_mrs[i],
                                                  (const void *) target_bases[i]);
        if (mpl_err != MPL_SUCCESS)
            break;
    }
    MPID_THREAD_VCI_EXIT(vci);
    MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER,
                        "**mpl_gavl_delete_start_addr");

  fn_exit:
    MPIR_FUNC_EXIT;
    MPIR_CHKLMEM_FREEALL();
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* ---- hooks for dynamic windows with lazily sent MRs (mpidig_dwin.c) ---- */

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
