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
        origin then uses native RMA on it. An origin on the same node is sent
        an XPMEM or GPU IPC handle instead, if available, and then copies
        directly to or from the region. 0 is the same as 1. -1 disables it,
        so that every put and get uses active messages. An origin that has not
        yet processed a detach may access memory attached later at the same
        address with the old key.

=== END_MPI_T_CVAR_INFO_BLOCK ===
*/

/* Native put and get on dynamic windows with lazily sent MRs.
 *
 * MPI_Win_attach is local and the origin knows only an address, so it can't access attached
 * memory natively at first and uses AM. The target keeps a table of its attached regions. After
 * it has received AM puts and gets to a region, it grants the origin native access
 * (dwin_region_grant), and revokes it at detach (dwin_region_revoke) without waiting.
 *
 * ch4 decides when to grant and revoke. The netmod (ofi_dwin.c, ucx_dwin.c) does it for origins
 * on other nodes, and shared memory (ipc_dwin.c) for those on the same node. Each has its own
 * ATTACH and DETACH messages, and caches at the origin what the target sent: an MR key, an rkey,
 * or an XPMEM or GPU IPC mapping. If a transport can't grant access, the origin stays on AM.
 *
 * - Atomics always use AM, so origins with and without native access never mix NIC and CPU
 *   atomics on the same memory.
 * - Known hole: detach, attach overlapping memory again, and an access from an origin that
 *   has not yet processed the DETACH uses what it has cached.
 * - Both messages go from the target's am_vci to the origin's am_vci, so on OFI a DETACH
 *   cannot overtake its ATTACH. The seq numbers cover transports that do not keep order.
 * - Any message may arrive after the receiver freed the window; it is ignored. Window free
 *   is collective, so it sends no messages.
 *
 * Locking: the region table and the origin caches are guarded by the window's am_vci lock.
 * The AM handlers and the target callbacks run in progress with that lock held.
 */

struct MPIDIG_dwin {
    MPL_gavl_tree_t regions;    /* target: struct MPIDIG_dwin_region */
    uint32_t next_seq;
};

static int revoke_all(MPIR_Win * win, struct MPIDIG_dwin_region *region);
static int free_transport_state(MPIR_Win * win, struct MPIDIG_dwin_region *region);
static void region_free(void *obj);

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

/* Window free is collective, so no messages are needed. The transports free the rest in their
 * win_free hooks, and ignore an ATTACH or DETACH that arrives after that. */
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

    struct MPIDIG_dwin_region *region = MPL_calloc(1, sizeof(*region), MPL_MEM_RMA);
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

    /* The transports send with the lock held, so hold it throughout */
    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    struct MPIDIG_dwin_region *region = MPL_gavl_tree_search(dwin->regions, base, 1);
    if (region && region->base == base) {
        mpi_errno = revoke_all(win, region);
        /* region_free can't return an error, so free the transports' part here */
        if (!mpi_errno)
            mpi_errno = free_transport_state(win, region);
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

/* Grant the origin native access to the region once the region has had enough AM puts and gets.
 * This is called lazily after receiving an AM rma op from the origin. */
int MPIDIG_dwin_check_access(MPIR_Win * win, int origin_rank, const void *check_addr)
{
    int mpi_errno = MPI_SUCCESS;
    struct MPIDIG_dwin *dwin = MPIDIG_WIN(win, dwin);

    MPIR_FUNC_ENTER;

    struct MPIDIG_dwin_region *region = MPL_gavl_tree_search(dwin->regions, check_addr, 1);
    if (!region || (region->per_origin && region->per_origin[origin_rank]))
        goto fn_exit;
    if (region->access_count < MPIR_CVAR_CH4_RMA_DWIN_LAZY_REPEAT)
        region->access_count++;
    if (region->access_count < MPIR_CVAR_CH4_RMA_DWIN_LAZY_REPEAT)
        goto fn_exit;

    if (!region->per_origin) {
        region->per_origin = MPL_calloc(win->comm_ptr->local_size, sizeof(void *), MPL_MEM_RMA);
        MPIR_ERR_CHKANDJUMP(!region->per_origin, mpi_errno, MPI_ERR_OTHER, "**nomem");
    }

    CH4_CALL(dwin_region_grant(win, region, origin_rank),
             MPIDI_rank_is_local(origin_rank, win->comm_ptr), mpi_errno);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static int revoke_all(MPIR_Win * win, struct MPIDIG_dwin_region *region)
{
    int mpi_errno = MPI_SUCCESS;

    if (!region->per_origin)
        goto fn_exit;

    for (int i = 0; i < win->comm_ptr->local_size; i++) {
        if (region->per_origin[i]) {
            CH4_CALL(dwin_region_revoke(win, region, i), MPIDI_rank_is_local(i, win->comm_ptr),
                     mpi_errno);
            MPIR_ERR_CHECK(mpi_errno);
        }
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static void region_free(void *obj)
{
    struct MPIDIG_dwin_region *region = obj;
    int mpi_errno ATTRIBUTE((unused));

    mpi_errno = free_transport_state(region->win, region);
    MPIR_Assert(mpi_errno == MPI_SUCCESS);
    if (region->per_origin) {
        for (int i = 0; i < region->win->comm_ptr->local_size; i++)
            MPL_free(region->per_origin[i]);
        MPL_free(region->per_origin);
    }
    MPL_free(region);
}

static int free_transport_state(MPIR_Win * win, struct MPIDIG_dwin_region *region)
{
    int mpi_errno = MPI_SUCCESS;

    mpi_errno = MPIDI_NM_dwin_region_free(win, region);
    MPIR_ERR_CHECK(mpi_errno);

#ifndef MPIDI_CH4_DIRECT_NETMOD
    mpi_errno = MPIDI_SHM_dwin_region_free(win, region);
    MPIR_ERR_CHECK(mpi_errno);
#endif

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* ---- origin cache, used by the transports ---- */

struct MPIDIG_dwin_cache {
    void (*free_fn) (void *);
    int num_targets;
    MPL_gavl_tree_t trees[];    /* per target rank, created at the first insert */
};

int MPIDIG_dwin_cache_create(MPIR_Win * win, void (*free_fn) (void *),
                             struct MPIDIG_dwin_cache **cache)
{
    int mpi_errno = MPI_SUCCESS;
    int num_targets = win->comm_ptr->local_size;

    *cache = MPL_calloc(1, sizeof(struct MPIDIG_dwin_cache) + num_targets * sizeof(MPL_gavl_tree_t),
                        MPL_MEM_RMA);
    MPIR_ERR_CHKANDJUMP(!*cache, mpi_errno, MPI_ERR_OTHER, "**nomem");
    (*cache)->free_fn = free_fn;
    (*cache)->num_targets = num_targets;

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

void MPIDIG_dwin_cache_destroy(struct MPIDIG_dwin_cache *cache)
{
    for (int i = 0; i < cache->num_targets; i++) {
        if (cache->trees[i])
            MPL_gavl_tree_destroy(cache->trees[i]);
    }
    MPL_free(cache);
}

int MPIDIG_dwin_cache_insert(struct MPIDIG_dwin_cache *cache, int target_rank,
                             struct MPIDIG_dwin_cache_entry *entry)
{
    int mpi_errno = MPI_SUCCESS;
    MPL_gavl_tree_t *tree = &cache->trees[target_rank];
    const void *base = (const void *) entry->base;
    int mpl_err;

    if (!*tree) {
        mpl_err = MPL_gavl_tree_create(cache->free_fn, tree);
        MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER, "**mpl_gavl_create");
    }

    /* drop an entry that was overtaken by a newer one */
    struct MPIDIG_dwin_cache_entry *old = MPL_gavl_tree_search(*tree, base, entry->size);
    if (old && old->seq > entry->seq) {
        cache->free_fn(entry);
        goto fn_exit;
    }

    /* This takes the entries inside the new region out of the tree, but does not free them. There
     * are none unless the transport lets an ATTACH overtake the DETACH before it. */
    mpl_err = MPL_gavl_tree_insert(*tree, base, entry->size, entry);
    MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER, "**mpl_gavl_insert");

  fn_exit:
    return mpi_errno;
  fn_fail:
    cache->free_fn(entry);
    goto fn_exit;
}

int MPIDIG_dwin_cache_drop(struct MPIDIG_dwin_cache *cache, int target_rank, uintptr_t base,
                           uint32_t seq)
{
    int mpi_errno = MPI_SUCCESS;
    MPL_gavl_tree_t tree = cache->trees[target_rank];

    if (!tree)
        goto fn_exit;

    struct MPIDIG_dwin_cache_entry *entry = MPL_gavl_tree_search(tree, (const void *) base, 1);
    if (entry && entry->base == base && entry->seq <= seq) {
        int mpl_err = MPL_gavl_tree_delete_start_addr(tree, (const void *) base);
        MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER,
                            "**mpl_gavl_delete_start_addr");
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

const void *MPIDIG_dwin_cache_search(struct MPIDIG_dwin_cache *cache, int target_rank,
                                     uintptr_t addr, uintptr_t len)
{
    if (!cache->trees[target_rank])
        return NULL;
    return MPL_gavl_tree_search(cache->trees[target_rank], (const void *) addr, len);
}
