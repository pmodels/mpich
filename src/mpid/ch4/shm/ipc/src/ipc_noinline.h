/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef IPC_NOINLINE_H_INCLUDED
#define IPC_NOINLINE_H_INCLUDED

#include "ipc_types.h"

int MPIDI_IPC_init_local(void);
int MPIDI_IPC_comm_bootstrap(MPIR_Comm * comm);
int MPIDI_IPC_mpi_finalize_hook(void);

int MPIDI_IPC_mpi_win_create_hook(MPIR_Win * win);
int MPIDI_IPC_mpi_win_free_hook(MPIR_Win * win);

/* Dynamic windows (ipc_dwin.c) */
int MPIDI_IPC_dwin_init(MPIR_Win * win);
void MPIDI_IPC_dwin_finalize(MPIR_Win * win);
int MPIDI_IPC_dwin_region_grant(MPIR_Win * win, struct MPIDIG_dwin_region *region, int origin_rank);
int MPIDI_IPC_dwin_region_revoke(MPIR_Win * win, struct MPIDIG_dwin_region *region,
                                 int origin_rank);
int MPIDI_IPC_dwin_region_free(MPIR_Win * win, struct MPIDIG_dwin_region *region);
int MPIDI_IPC_dwin_attach_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                        uint32_t attr, MPIR_Request ** req);
int MPIDI_IPC_dwin_detach_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                        uint32_t attr, MPIR_Request ** req);

int MPIDI_FD_comm_bootstrap(MPIR_Comm * comm);

#endif /* IPC_NOINLINE_H_INCLUDED */
