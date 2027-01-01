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
