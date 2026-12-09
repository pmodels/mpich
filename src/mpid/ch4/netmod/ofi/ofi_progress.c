/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "ofi_impl.h"
#include "ofi_events.h"

int MPIDI_OFI_progress_uninlined(int vci)
{
    int made_progress;
    return MPIDI_NM_progress(vci, &made_progress);
}

int MPIDI_OFI_async_add(int vci, int (*poll_fn) (MPIDI_OFI_async_t * entry), void *state)
{
    int mpi_errno = MPI_SUCCESS;

    MPIDI_OFI_async_t *entry = MPL_malloc(sizeof(MPIDI_OFI_async_t), MPL_MEM_OTHER);
    MPIR_ERR_CHKANDJUMP(!entry, mpi_errno, MPI_ERR_OTHER, "**nomem");
    entry->poll_fn = poll_fn;
    entry->state = state;
    DL_APPEND(MPIDI_OFI_global.per_vci[vci].async_q, entry);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Poll each entry once. An entry added during the pass, e.g. by a poll_fn, may wait for the next
 * pass. A poll_fn that ends up in progress on the same vci skips the queue instead of re-entering
 * it. */
int MPIDI_OFI_async_progress(int vci, int *made_progress)
{
    if (MPIDI_OFI_global.per_vci[vci].async_polling) {
        return MPI_SUCCESS;
    }
    MPIDI_OFI_global.per_vci[vci].async_polling = true;

    MPIDI_OFI_async_t *entry, *tmp;
    DL_FOREACH_SAFE(MPIDI_OFI_global.per_vci[vci].async_q, entry, tmp) {
        if (entry->poll_fn(entry) == MPIX_ASYNC_DONE) {
            DL_DELETE(MPIDI_OFI_global.per_vci[vci].async_q, entry);
            MPL_free(entry);
            *made_progress = 1;
        }
    }

    MPIDI_OFI_global.per_vci[vci].async_polling = false;
    return MPI_SUCCESS;
}
