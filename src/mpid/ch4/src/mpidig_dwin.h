/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MPIDIG_DWIN_H_INCLUDED
#define MPIDIG_DWIN_H_INCLUDED

/* Dynamic windows with lazily sent MRs (mpidig_dwin.c) */

int MPIDIG_dwin_init(MPIR_Win * win);
void MPIDIG_dwin_free(MPIR_Win * win);
int MPIDIG_dwin_attach(MPIR_Win * win, void *base, MPI_Aint size);
int MPIDIG_dwin_detach(MPIR_Win * win, const void *base);
int MPIDIG_dwin_check_mr(MPIR_Win * win, int origin_rank, const void *check_addr);

#endif /* MPIDIG_DWIN_H_INCLUDED */
