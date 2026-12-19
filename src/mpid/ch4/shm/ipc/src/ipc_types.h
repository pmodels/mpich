/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef IPC_TYPES_H_INCLUDED
#define IPC_TYPES_H_INCLUDED

#include "mpiimpl.h"

/* memory handle definition
 * MPIDI_IPCI_ipc_handle_t: memory handle send to remote processes
 * MPIDI_IPCI_ipc_attr_t: local memory attributes used to prepare memory handle
 */
typedef union MPIDI_IPCI_ipc_handle {
    MPIDI_XPMEM_ipc_handle_t xpmem;
    MPIDI_CMA_ipc_handle_t cma;
    MPIDI_GPU_ipc_handle_t gpu;
    MPIDI_GPU_ipc_direct_t direct;
} MPIDI_IPCI_ipc_handle_t;

typedef struct MPIDI_IPCI_ipc_attr {
    MPIDI_IPCI_type_t ipc_type;
    union {
        MPIDI_XPMEM_ipc_attr_t xpmem;
        MPIDI_CMA_ipc_attr_t cma;
        MPIDI_GPU_ipc_attr_t gpu;
    } u;
} MPIDI_IPCI_ipc_attr_t;

/* ctrl packet header types */
typedef struct MPIDI_IPC_rndv_hdr {
    MPIDI_IPCI_type_t ipc_type;
    MPIDI_IPCI_ipc_handle_t ipc_handle;
    uint64_t is_contig:8;
    uint64_t flattened_sz:24;   /* only if it's non-contig, flattened type
                                 * will be attached after this header. */
    MPI_Aint count;             /* only if it's non-contig */
} MPIDI_IPC_hdr;

#ifdef MPL_USE_DBG_LOGGING
extern MPL_dbg_class MPIDI_IPCI_DBG_GENERAL;
#endif
#define IPC_TRACE(...) \
    MPL_DBG_MSG_FMT(MPIDI_IPCI_DBG_GENERAL,VERBOSE,(MPL_DBG_FDEST, "IPC "__VA_ARGS__))

/* IPC is not used until MPIDI_IPC_comm_bootstrap completes. The bootstrap itself communicates
 * (e.g. the XPMEM segid allgather), and those messages must not take an IPC path that depends on
 * the information being exchanged. */
extern bool MPIDI_IPCI_is_ready;

#define MPIDI_IPCI_REQUEST(req, field)      ((req)->dev.ch4.am.shm_am.ipc.field)

int MPIDI_IPCI_is_repeat_addr(const void *addr, uint64_t buffer_id);

/* Sub-layer post headers pre-declare functions that cross sub-layer boundaries.
 * Include them here so any file that depends on IPC types also gets the
 * full IPC API (types + function declarations). */
#include "../gpu/gpu_post.h"
#include "../xpmem/xpmem_post.h"
#include "../cma/cma_post.h"

#endif /* IPC_TYPES_H_INCLUDED */
