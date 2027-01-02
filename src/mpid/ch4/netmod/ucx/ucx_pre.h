/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef UCX_PRE_H_INCLUDED
#define UCX_PRE_H_INCLUDED

#include <ucp/api/ucp.h>

#define MPIDI_UCX_KVSAPPSTRLEN 4096

/* need define MPIDI_BUILD_CH4_UPID_HASH to support dynamic process */
#define MPIDI_BUILD_CH4_UPID_HASH

typedef struct {
    int dummy;
} MPIDI_UCX_Global_t;

typedef union {
    MPIR_Request *req;
    MPI_Status *status;
    void *buf;
} MPIDI_UCX_ucp_request_t;

typedef struct {
    ucp_datatype_t ucp_datatype;
} MPIDI_UCX_dt_t;

enum MPIDI_UCX_reqtype {
    MPIDI_UCX_RECV_CONTIG,
    MPIDI_UCX_RECV_UNPACK,
    MPIDI_UCX_RECV_IOV,
    MPIDI_UCX_RECV_UCX_DT,
};

typedef union {
    ucp_tag_message_h message_handler;
    struct {
        MPIDI_UCX_ucp_request_t *ucp_request;

        /* for am_tag_send and am_tag_recv */
        int am_handler_id;
        MPIR_Request *am_req;

        enum MPIDI_UCX_reqtype type;
        union {
            struct {
                void *pack_buf;
                void *user_buf;
                MPI_Aint count;
                MPI_Datatype datatype;
            } pack;
            struct {
                ucp_dt_iov_t *iov;
            } iov;
        } u;
    } s;
} MPIDI_UCX_request_t;

typedef struct {
    bool is_in_send;
    union {
        struct {
            int handler_id;
            char *pack_buffer;
            ucp_dt_iov_t iov[2];
        } send;
        struct {
            MPI_Aint data_sz;
            void *data_desc;
            char *pack_buffer;
        } recv;
    } u;
} MPIDI_UCX_am_request_t;

#define MPIDI_UCX_AM_REQUEST(req,field) ((req)->dev.ch4.am.netmod_am.ucx.field)
#define MPIDI_UCX_AM_SEND_REQUEST(req,field) ((req)->dev.ch4.am.netmod_am.ucx.u.send.field)
#define MPIDI_UCX_AM_RECV_REQUEST(req,field) ((req)->dev.ch4.am.netmod_am.ucx.u.recv.field)

typedef struct MPIDI_UCX_am_header_t {
    uint16_t handler_id;
    uint8_t src_vci;
    uint8_t dst_vci;
    uint64_t data_sz;
    uint64_t payload[];
} MPIDI_UCX_am_header_t;

typedef struct MPIDI_UCX_win_info {
    ucp_rkey_h rkey;
    uint64_t addr;
    uint32_t disp;
} MPIDI_UCX_win_info_t;

/* Completion state of the RMA ops issued to a target since the last flush,
 * ordered by how much is outstanding */
typedef enum {
    MPIDI_UCX_WIN_ALL_CLEAR = 0,        /* nothing outstanding */
    MPIDI_UCX_WIN_LOCAL_CLEAR = 1,      /* locally complete, remote completion pending */
    MPIDI_UCX_WIN_ALL_PENDING = 2       /* local and remote completion pending */
} MPIDI_UCX_win_sync_state_t;

typedef struct MPIDI_UCX_win_target_sync {
    MPIDI_UCX_win_sync_state_t sync_state;
} MPIDI_UCX_win_target_sync_t;

typedef struct {
    MPIDI_UCX_win_info_t *info_table;   /* NULL indicates AM fallback for entire win */
    ucp_mem_h mem_h;
    bool mem_mapped;            /* Indicate whether mem_h has been mapped (e.g., supported mem type).
                                 * Set at win init and checked at win free for mem_unmap */

    MPIDI_UCX_win_target_sync_t *target_sync;
    /* dynamic window (ucx_dwin.c): rkeys that targets sent, protected by the am_vci lock */
    struct MPIDIG_dwin_cache *dwin_cache;
} MPIDI_UCX_win_t;

typedef struct {

    ucp_ep_h dest[MPIDI_CH4_MAX_VCIS][MPIDI_CH4_MAX_VCIS];
} MPIDI_UCX_addr_t;

typedef struct {
    int dummy;
} MPIDI_UCX_comm_t;

typedef struct {
    int dummy;
} MPIDI_UCX_op_t;

typedef struct {
    int dummy;
} MPIDI_UCX_part_t;

#endif /* UCX_PRE_H_INCLUDED */
