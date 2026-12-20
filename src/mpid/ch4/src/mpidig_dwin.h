/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MPIDIG_DWIN_H_INCLUDED
#define MPIDIG_DWIN_H_INCLUDED

/* Dynamic windows with lazily sent MRs (mpidig_dwin.c) */

/* An MR that a target sent to this origin. The netmod fills nm in dwin_key_unpack. */
struct MPIDIG_dwin_mr {
    MPIR_Win *win;
    uintptr_t base;
    uintptr_t size;
    uint32_t seq;
    union {
        uint64_t key;
        void *ptr;
    } nm;
};

int MPIDIG_dwin_init(MPIR_Win * win);
void MPIDIG_dwin_free(MPIR_Win * win);
int MPIDIG_dwin_attach(MPIR_Win * win, void *base, MPI_Aint size);
int MPIDIG_dwin_detach(MPIR_Win * win, const void *base);
int MPIDIG_dwin_check_mr(MPIR_Win * win, int origin_rank, const void *check_addr);
/* Returns the MR that covers [addr, addr + len) at target_rank, or NULL.
 * Call with the window's am_vci lock held, and use the result before releasing it. */
const struct MPIDIG_dwin_mr *MPIDIG_dwin_mr_search(MPIR_Win * win, int target_rank,
                                                   uintptr_t addr, uintptr_t len);
int MPIDIG_dwin_mr_attach_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                        uint32_t attr, MPIR_Request ** req);
int MPIDIG_dwin_mr_detach_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                        uint32_t attr, MPIR_Request ** req);
int MPIDIG_dwin_mr_detach_ack_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                            uint32_t attr, MPIR_Request ** req);

#endif /* MPIDIG_DWIN_H_INCLUDED */
