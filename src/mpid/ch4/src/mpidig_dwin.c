/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "mpidch4r.h"

/*
=== BEGIN_MPI_T_CVAR_INFO_BLOCK ===

cvars:
    - name        : MPIR_CVAR_CH4_RMA_DWIN_LAZY_REPEAT
      category    : CH4
      type        : int
      default     : 1
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Native put and get on dynamic windows. After this many active-message
        puts and gets to an attached region, the target registers the region
        and sends its memory key to each origin that accesses it, and that
        origin then uses native RMA on it. 0 disables it, so that every put
        and get uses active messages. An origin that has not yet processed a
        detach may access memory attached later at the same address with the
        old key.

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
};

struct MPIDIG_dwin {
    MPL_gavl_tree_t regions;    /* target: attached regions */
    uint32_t next_seq;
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

    if (MPIR_CVAR_CH4_RMA_DWIN_LAZY_REPEAT < 0)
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

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    MPIDIG_WIN(win, dwin) = NULL;
    MPL_gavl_tree_destroy(dwin->regions);
    MPID_THREAD_VCI_EXIT(vci);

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
    if (region && region->base == base) {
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

/* Count the accesses to an attached region.
 * This is called lazily after receiving an AM rma op from the origin. */
int MPIDIG_dwin_check_mr(MPIR_Win * win, int origin_rank, const void *check_addr)
{
    int mpi_errno = MPI_SUCCESS;
    struct MPIDIG_dwin *dwin = MPIDIG_WIN(win, dwin);

    MPIR_FUNC_ENTER;

    struct dwin_region *region = MPL_gavl_tree_search(dwin->regions, check_addr, 1);
    if (!region)
        goto fn_exit;
    if (region->access_count < MPIR_CVAR_CH4_RMA_DWIN_LAZY_REPEAT)
        region->access_count++;

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
}
