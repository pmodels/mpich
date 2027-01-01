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

/* Not implemented yet: no origin is granted native access, so put and get use AM */

int MPIDI_OFI_dwin_region_grant(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank)
{
    return MPI_SUCCESS;
}

int MPIDI_OFI_dwin_region_revoke(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank)
{
    return MPI_SUCCESS;
}

int MPIDI_OFI_dwin_region_free(MPIR_Win * win, struct MPIDIG_dwin_region *region)
{
    return MPI_SUCCESS;
}
