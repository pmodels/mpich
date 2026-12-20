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
 * attached memory. The target keeps a table of its attached regions, from which it will
 * later register a region and send its MR to the origins that access it. */

/* An attached region at the target */
struct dwin_region {
    void *base;
    MPI_Aint size;
};

struct MPIDIG_dwin {
    MPL_gavl_tree_t regions;    /* target: attached regions */
};

static void region_free(void *obj)
{
    struct dwin_region *region = obj;
    MPL_free(region);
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

    MPIDIG_WIN(win, dwin) = dwin;

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    MPL_free(dwin);
    goto fn_exit;
}

void MPIDIG_dwin_free(MPIR_Win * win)
{
    struct MPIDIG_dwin *dwin = MPIDIG_WIN(win, dwin);

    if (!dwin)
        return;

    MPL_gavl_tree_destroy(dwin->regions);
    MPL_free(dwin);
    MPIDIG_WIN(win, dwin) = NULL;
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
    region->base = base;
    region->size = size;

    /* lock against progress, which reads the table */
    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    int mpl_err = MPL_gavl_tree_insert(dwin->regions, base, size, region);
    MPID_THREAD_VCI_EXIT(vci);
    MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER, "**mpl_gavl_insert");

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDIG_dwin_detach(MPIR_Win * win, const void *base)
{
    int mpi_errno = MPI_SUCCESS;
    struct MPIDIG_dwin *dwin = MPIDIG_WIN(win, dwin);

    MPIR_FUNC_ENTER;

    if (!dwin)
        goto fn_exit;

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    struct dwin_region *region = MPL_gavl_tree_search(dwin->regions, base, 1);
    int mpl_err = MPL_SUCCESS;
    if (region && region->base == base)
        mpl_err = MPL_gavl_tree_delete_start_addr(dwin->regions, base);
    MPID_THREAD_VCI_EXIT(vci);
    MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER,
                        "**mpl_gavl_delete_start_addr");

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}
