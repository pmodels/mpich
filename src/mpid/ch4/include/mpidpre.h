/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MPIDPRE_H_INCLUDED
#define MPIDPRE_H_INCLUDED

#ifdef HAVE_SYS_TYPES_H
#include <sys/types.h>
#endif

#ifdef HAVE_UCC
#include "../../common/ucc/mpid_ucc_pre.h"
#else
/* Define `MPIDI_DEV_COMM_DECL_UCC` as "nothing" */
#define MPIDI_DEV_COMM_DECL_UCC
#endif

#include "mpid_thread.h"
#include "mpid_sched.h"
#include "netmodpre.h"
#ifndef MPIDI_CH4_DIRECT_NETMOD
#include "shmpre.h"
#endif
#include "uthash.h"

#define MPID_TAG_DEV_BITS 0
#define MPID_MAX_BC_SIZE 4096
#define MPID_MAX_PORT_NAME MPID_MAX_BC_SIZE

enum {
    MPIDI_CH4_MT_DIRECT,
    MPIDI_CH4_MT_LOCKLESS,

    MPIDI_CH4_NUM_MT_MODELS,
};

#ifdef MPIDI_CH4_USE_MT_DIRECT
#define MPIDI_CH4_MT_MODEL MPIDI_CH4_MT_DIRECT
#elif defined MPIDI_CH4_USE_MT_LOCKLESS
#define MPIDI_CH4_MT_MODEL MPIDI_CH4_MT_LOCKLESS
#elif defined MPIDI_CH4_USE_MT_RUNTIME
#define MPIDI_CH4_MT_MODEL MPIDI_global.settings.mt_model
#else
#error "Unknown MT model or MT model not defined"
#endif

typedef struct {
    union {
    MPIDI_NM_DT_DECL} netmod;
} MPIDI_Devdt_t;
#define MPID_DEV_DATATYPE_DECL   MPIDI_Devdt_t   dev;

/* Progress components that a progress state may leave out (see MPIDI_progress_due) */
enum {
    MPIDI_COMPONENT_NM,
    MPIDI_COMPONENT_SHM,
    MPIDI_COMPONENT_VCIS,       /* the implicit vcis not listed in the state */
    MPIDI_COMPONENT_NUM
};

typedef struct {
    int flag;                   /* what to poll on every call */
    int64_t interval[MPIDI_COMPONENT_NUM];      /* longest time to leave a component out */
    int vci_count;              /* number of vcis that need progress */
    uint8_t vci[MPIDI_CH4_MAX_VCIS];    /* list of vcis that need progress */
} MPID_Progress_state;

typedef enum {
    MPIDI_PTYPE_RECV,
    MPIDI_PTYPE_SEND,
    MPIDI_PTYPE_BSEND,
    MPIDI_PTYPE_SSEND
} MPIDI_ptype;

/* pt2pt active message status:
 *     BUSY           - unexpected eager message. Clear once data copied into temp buffer.
 *     PEER_SSEND     - message from ssend, needs reply upon matching.
 *     UNEXPECTED     - unexpected message, using temp buffer. Clear once matched with recv buffer.
 *     UNEXP_DQUED    - unexpected message after mprobe, i.e. an MPI_Message.
 *     UNEXP_CLAIMED  - unexpected eager message mrecv'ed while it is BUSY.
 *     RCV_NON_CONTIG - mpidig_recv_utils has used an iov array that needs free.
 *     MATCHED        - unexpected message matched with recv, potentially with a pre-allocated match_req.
 *     RTS            - unexpected message is RNDV or TRANSPORT_RNDV
 *     IN_PROGRESS    - request (from irecv) is matched, thus can't be cancelled.
 *     UNEXP_MALLOC   - unexpected eager message buffer is malloc'ed rather than from pack_buf_pool.
 */
#define MPIDIG_REQ_BUSY           (0x1)
#define MPIDIG_REQ_PEER_SSEND     (0x1 << 1)
/* unexpected message, temp buffer */
#define MPIDIG_REQ_UNEXPECTED     (0x1 << 2)
#define MPIDIG_REQ_UNEXP_DQUED    (0x1 << 3)
#define MPIDIG_REQ_UNEXP_CLAIMED  (0x1 << 4)
#define MPIDIG_REQ_RCV_NON_CONTIG (0x1 << 5)
#define MPIDIG_REQ_MATCHED        (0x1 << 6)
#define MPIDIG_REQ_RTS            (0x1 << 7)
#define MPIDIG_REQ_IN_PROGRESS    (0x1 << 8)
#define MPIDIG_REQ_UNEXP_MALLOC   (0x1 << 9)

#define MPIDI_MAX_KVS_VALUE_LEN  4096

typedef struct MPIDIG_rreq_t {
    union {
        struct {
            void *buffer;
            MPI_Aint count;
            MPI_Datatype datatype;
        } mrcv;
    } u;

    MPIR_Request *peer_req_ptr;
    MPIR_Request *match_req;
} MPIDIG_rreq_t;

typedef struct MPIDIG_part_am_req_t {
    MPIR_Request *part_req_ptr;
} MPIDIG_part_am_req_t;

typedef struct MPIDIG_put_req_t {
    MPIR_Request *preq_ptr;
    void *flattened_dt;
    MPI_Aint origin_data_sz;
} MPIDIG_put_req_t;

typedef struct MPIDIG_get_req_t {
    MPIR_Request *greq_ptr;
    void *flattened_dt;
    int am_tag;
} MPIDIG_get_req_t;

typedef struct MPIDIG_cswap_req_t {
    MPIR_Request *creq_ptr;
    void *data;
} MPIDIG_cswap_req_t;

typedef struct MPIDIG_acc_req_t {
    MPIR_Request *req_ptr;
    MPI_Datatype origin_datatype;
    MPI_Datatype target_datatype;
    MPI_Aint origin_count;
    MPI_Aint target_count;
    void *target_addr;
    void *flattened_dt;
    void *data;                 /* for origin_data received and result_data being sent (in GET_ACC).
                                 * Not to be confused with result_addr below which saves the
                                 * result_addr parameter. */
    MPI_Aint result_data_sz;    /* only used in GET_ACC */
    void *result_addr;
    MPI_Aint result_count;
    void *origin_addr;
    MPI_Datatype result_datatype;
    MPI_Op op;
} MPIDIG_acc_req_t;

typedef int (*MPIDIG_req_cmpl_cb) (MPIR_Request * req);

/* structure used for supporting asynchronous payload transfer */
typedef enum {
    MPIDIG_RECV_NONE,
    MPIDIG_RECV_DATATYPE,       /* use the datatype info in MPIDIG_req_t */
    MPIDIG_RECV_CONTIG,         /* set and use the contig recv-buffer info */
    MPIDIG_RECV_IOV             /* set and use the iov recv-buffer info */
} MPIDIG_recv_type;

typedef int (*MPIDIG_recv_data_copy_cb) (MPIR_Request * req);

/* larger than any basic element */
#define MPIDIG_RECV_CARRY_MAX 32

typedef struct MPIDIG_req_async {
    MPIDIG_recv_type recv_type;
    bool is_device_buffer;
    uint8_t carry_sz;           /* used with MPIDIG_RECV_DATATYPE */
    MPI_Aint in_data_sz;
    MPI_Aint offset;
    /* the iov fields are not used with MPIDIG_RECV_DATATYPE, so the carry shares
     * their space, which keeps MPIDIG_req_ext_t within MPIDIU_REQUEST_POOL_CELL_SIZE */
    union {
        struct {
            struct iovec *iov_ptr;      /* used with MPIDIG_RECV_IOV */
            MPI_Aint iov_num;   /* used with MPIDIG_RECV_IOV */
            struct iovec iov_one;       /* used with MPIDIG_RECV_CONTIG */
        };
        /* the received bytes of a basic element split between segments */
        char carry[MPIDIG_RECV_CARRY_MAX];
    };
    MPIDIG_recv_data_copy_cb data_copy_cb;      /* called in recv_init/recv_type_init for async
                                                 * data copying */
} MPIDIG_rreq_async_t;

typedef struct MPIDIG_sreq_async {
    MPI_Datatype datatype;
    MPI_Aint data_sz_left;
    MPI_Aint offset;
    int seg_issued;
    int seg_completed;
} MPIDIG_sreq_async_t;

typedef struct MPIDIG_req_ext_t {
    union {
        MPIDIG_rreq_t rreq;
        MPIDIG_put_req_t preq;
        MPIDIG_get_req_t greq;
        MPIDIG_cswap_req_t creq;
        MPIDIG_acc_req_t areq;
        MPIDIG_part_am_req_t part_am_req;
    };

    MPIDIG_rreq_async_t recv_async;
    MPIDIG_sreq_async_t send_async;
    uint8_t local_vci;
    uint8_t remote_vci;
    struct iovec *iov;
    MPIDIG_req_cmpl_cb target_cmpl_cb;
    uint64_t seq_no;
    MPIR_Request *request;
    uint64_t status;
    struct MPIDIG_req_ext_t *next, *prev;

} MPIDIG_req_ext_t;

typedef struct MPIDIG_req_t {
    union {
    MPIDI_NM_REQUEST_AM_DECL} netmod_am;
#ifndef MPIDI_CH4_DIRECT_NETMOD
    struct {
    MPIDI_SHM_REQUEST_AM_DECL} shm_am;
#endif
    MPIDIG_req_ext_t *req;
    void *rndv_hdr;
    void *buffer;
    MPI_Aint count;
    MPI_Datatype datatype;
    union {
        struct {
            int dest;           /* needed for RNDV send */
        } send;
        struct {
            int context_id;     /* needed for recvq matching */
        } recv;
        struct {
            int peer_rank;
            MPIR_Request *peer_req;
            MPIR_Datatype *src_dt_ptr;
        } ipc;                  /* used by both sender and receiver */
        struct {
            int target_rank;
            MPI_Datatype target_datatype;
        } origin;
        struct {
            int origin_rank;
        } target;
    } u;
} MPIDIG_req_t;

/* Structure to capture arguments for pt2pt persistent communications */
typedef struct MPIDI_prequest {
    MPIDI_ptype p_type;         /* persistent request type */
    void *buffer;
    MPI_Aint count;
    int rank;
    int tag;
    int context_offset;
    MPI_Datatype datatype;
} MPIDI_prequest_t;

/* Structures for partitioned pt2pt request */
typedef struct MPIDIG_part_sreq {
    MPIR_cc_t ready_cntr;
} MPIDIG_part_sreq_t;

typedef struct MPIDIG_part_rreq {
    MPI_Aint sdata_size;        /* size of entire send data */
} MPIDIG_part_rreq_t;

typedef struct MPIDIG_part_request {
    MPIR_Request *peer_req_ptr;
    union {
        MPIDIG_part_sreq_t send;
        MPIDIG_part_rreq_t recv;
    } u;
} MPIDIG_part_request_t;

typedef struct MPIDI_part_request {
    MPIDIG_part_request_t am;

    /* partitioned attributes */
    void *buffer;
    MPI_Aint count;
    MPI_Datatype datatype;
    union {
        struct {
            int dest;
        } send;
        struct {
            int context_id;
        } recv;
    } u;
    union {
    MPIDI_NM_PART_DECL} netmod;
} MPIDI_part_request_t;

/* message queue within "self"-comms, i.e. MPI_COMM_SELF and all communicators with size of 1. */

typedef struct {
    void *buf;
    MPI_Aint count;
    MPI_Datatype datatype;
    int tag;
    int context_id;
    MPIR_Request *match_req;    /* for mrecv */
} MPIDI_self_request_t;

typedef enum {
    MPIDI_REQ_TYPE_NONE = 0,
    MPIDI_REQ_TYPE_AM,
} MPIDI_REQ_TYPE;

/* the transport a request goes through */
enum MPIDI_req_transport {
    MPIDI_REQ_TRANSPORT_NONE = 0,       /* not set, e.g. a request that is not point-to-point */
    MPIDI_REQ_TRANSPORT_NM,
    MPIDI_REQ_TRANSPORT_SHM,
};

typedef struct MPIDI_Devreq_t {
    /* completion notification counter: this must be decremented by
     * the request completion routine, when the completion count hits
     * zero.  this counter allows us to keep track of the completion
     * of multiple requests in a single place. */
    MPIR_cc_t *completion_notification;

    enum MPIDI_req_transport transport;
#ifndef MPIDI_CH4_DIRECT_NETMOD
    /* Anysource handling. Netmod and shm specific requests are cross
     * referenced. This must be present all of the time to avoid lots of extra
     * ifdefs in the code. */
    struct MPIR_Request *anysrc_partner;
    /* Set when an anysource receive is matched, so that MPI_Cancel can shortcut: a matched
     * request cannot be cancelled. */
    bool anysrc_matched;
#endif

    /* initialized to MPIDI_REQ_TYPE_NONE, set when one of the union field is set */
    MPIDI_REQ_TYPE type;
    union {
        /* The first fields are used by the MPIDIG apis */
        MPIDIG_req_t am;

        /* Used by pt2pt persistent communication */
        MPIDI_prequest_t preq;

        /* Used by partitioned communication */
        MPIDI_part_request_t part_req;

        MPIDI_self_request_t self;

        /* Used by the netmod direct apis */
        union {
        MPIDI_NM_REQUEST_DECL} netmod;

#ifndef MPIDI_CH4_DIRECT_NETMOD
        union {
        MPIDI_SHM_REQUEST_DECL} shm;
#endif
    } ch4;
} MPIDI_Devreq_t;

#define MPIDI_REQUEST_HDR_SIZE              offsetof(struct MPIR_Request, dev.ch4.netmod)
#define MPIDI_REQUEST(req,field)       (((req)->dev).field)
#define MPIDI_REQUEST_IS_SHM(req)      (MPIDI_REQUEST(req, transport) == MPIDI_REQ_TRANSPORT_SHM)
#define MPIDIG_REQUEST(req,field)       (((req)->dev.ch4.am).field)
#define MPIDI_PREQUEST(req,field)       (((req)->dev.ch4.preq).field)
#define MPIDI_PART_REQUEST(req,field)   (((req)->dev.ch4.part_req).field)
#define MPIDIG_PART_REQUEST(req, field)   (((req)->dev.ch4.part_req).am.field)
#define MPIDI_SELF_REQUEST(req, field)  (((req)->dev.ch4.self).field)

#define MPIDIG_REQUEST_IN_PROGRESS(r)   ((r)->dev.ch4.am.req->status & MPIDIG_REQ_IN_PROGRESS)

MPL_STATIC_INLINE_PREFIX void MPID_Request_create_hook(struct MPIR_Request *req);
MPL_STATIC_INLINE_PREFIX void MPID_Request_free_hook(struct MPIR_Request *req);
MPL_STATIC_INLINE_PREFIX void MPID_Request_destroy_hook(struct MPIR_Request *req);
MPL_STATIC_INLINE_PREFIX void MPID_Prequest_free_hook(MPIR_Request * req);
MPL_STATIC_INLINE_PREFIX void MPID_Part_request_free_hook(MPIR_Request * req);

typedef struct MPIDIG_win_shared_info {
    size_t size;
    void *shm_base_addr;
    uint32_t disp_unit;
    int ipc_mapped_device;
#ifndef MPIDI_CH4_DIRECT_NETMOD
    MPIDI_IPCI_type_t ipc_type;
#ifdef MPIDI_CH4_SHM_ENABLE_GPU
    MPL_gpu_map_t map;
    int global_dev_id;
#endif
#endif
} MPIDIG_win_shared_info_t;

#define MPIDIG_ACCU_ORDER_RAR (1)
#define MPIDIG_ACCU_ORDER_RAW (1 << 1)
#define MPIDIG_ACCU_ORDER_WAR (1 << 2)
#define MPIDIG_ACCU_ORDER_WAW (1 << 3)

typedef enum {
    MPIDIG_ACCU_SAME_OP,
    MPIDIG_ACCU_SAME_OP_NO_OP
} MPIDIG_win_info_accumulate_ops;

#define MPIDIG_ACCU_NUM_OP (MPIR_OP_N_BUILTIN)  /* builtin reduce op + cswap */

typedef enum {
    MPIDIG_RMA_LAT_PREFERRED = 0,
    MPIDIG_RMA_MR_PREFERRED,
} MPIDIG_win_info_perf_preference;

typedef struct MPIDIG_win_info_args_t {
    int no_locks;
    int same_size;
    int same_disp_unit;
    int accumulate_ordering;
    int alloc_shared_noncontig;
    int symheap_required;
    MPIDIG_win_info_accumulate_ops accumulate_ops;
    int accumulate_granularity;

    /* hints to tradeoff atomicity support */
    uint32_t which_accumulate_ops;      /* Arbitrary combination of {1<<max|1<<min|1<<sum|...}
                                         * with bit shift defined by op index (0<=index<MPIDIG_ACCU_NUM_OP).
                                         * any_op and none are two special values.
                                         * any_op by default. */
    bool accumulate_noncontig_dtype;    /* true by default. */
    MPI_Aint accumulate_max_bytes;      /* Non-negative integer, -1 (unlimited) by default.
                                         * TODO: can be set to win_size.*/
    bool disable_shm_accumulate;        /* false by default. */
    int perf_preference;        /* Arbitrary combination of MPIDIG_win_info_perf_preference.
                                 * By default MPICH/CH4 tends to optimize for low latency.
                                 * MPICH may ignore invalid combination. */

    /* alloc_shm: MPICH specific hint (same in CH3).
     * If true, MPICH will try to use shared memory routines for the window.
     * Default is true for allocate-based windows, and false for other
     * windows. Note that this hint can be also used in create-based windows,
     * and it means the user window buffer is allocated over shared memory,
     * thus RMA operation can use shm routines. */
    int alloc_shm;
    bool optimized_mr;          /* false by default. */
} MPIDIG_win_info_args_t;

struct MPIDIG_win_lock {
    struct MPIDIG_win_lock *next;
    int rank;
    uint16_t mtype;             /* MPIDIG_WIN_LOCK or MPIDIG_WIN_LOCKALL */
    int16_t type;               /* MPI_LOCK_EXCLUSIVE or MPI_LOCK_SHARED */
};

typedef struct MPIDIG_win_lock_recvd {
    struct MPIDIG_win_lock *head;
    struct MPIDIG_win_lock *tail;
    int type;                   /* current lock's type */
    unsigned count;             /* count of granted locks (not received) */
} MPIDIG_win_lock_recvd_t;

typedef struct MPIDIG_win_target_sync_lock {
    /* NOTE: use volatile to avoid compiler optimization which keeps reading
     * register value when no dependency or function pointer is found in fully
     * inlined code.*/
    volatile unsigned locked;   /* locked == 0 or 1 */
} MPIDIG_win_target_sync_lock_t;

typedef struct MPIDIG_win_sync_lock {
    unsigned count;             /* count of lock epochs on the window */
} MPIDIG_win_sync_lock_t;

typedef struct MPIDIG_win_sync_lockall {
    /* NOTE: use volatile to avoid compiler optimization which keeps reading
     * register value when no dependency or function pointer is found in fully
     * inlined code.*/
    volatile unsigned allLocked;        /* 0 <= allLocked < size */
} MPIDIG_win_sync_lockall_t;

typedef struct MPIDIG_win_sync_sc {
    struct MPIR_Group *group;
    /* NOTE: use volatile to avoid compiler optimization which keeps reading
     * register value when no dependency or function pointer is found in fully
     * inlined code.*/
    volatile unsigned count;
} MPIDIG_win_sync_sc_t;

typedef struct MPIDIG_win_sync_pw {
    struct MPIR_Group *group;
    /* Set when a target's post arrives, cleared by the matching start. Indexed by the rank in the
     * window: a post for a later start can arrive before the ones the current start waits for.
     * Allocated when the first post arrives. */
    volatile bool *posted;
} MPIDIG_win_sync_pw_t;

typedef struct MPIDIG_win_target_sync {
    int access_epoch_type;      /* NONE, LOCK. */
    MPIDIG_win_target_sync_lock_t lock;
    uint32_t assert_mode;       /* bit-vector OR of zero or more of the following integer constant:
                                 * MPI_MODE_NOCHECK, MPI_MODE_NOSTORE, MPI_MODE_NOPUT, MPI_MODE_NOPRECEDE, MPI_MODE_NOSUCCEED. */
} MPIDIG_win_target_sync_t;

typedef struct MPIDIG_win_sync {
    int access_epoch_type;      /* NONE, FENCE, LOCKALL, START,
                                 * LOCK (refer to target_sync). */
    int exposure_epoch_type;    /* NONE, FENCE, POST. */
    uint32_t assert_mode;       /* bit-vector OR of zero or more of the following integer constant:
                                 * MPI_MODE_NOCHECK, MPI_MODE_NOSTORE, MPI_MODE_NOPUT, MPI_MODE_NOPRECEDE, MPI_MODE_NOSUCCEED. */

    /* access epochs */
    /* TODO: Can we put access epochs in union,
     * since no concurrent epochs is allowed ? */
    MPIDIG_win_sync_sc_t sc;
    MPIDIG_win_sync_lockall_t lockall;
    MPIDIG_win_sync_lock_t lock;

    /* exposure epochs */
    MPIDIG_win_sync_pw_t pw;
    MPIDIG_win_lock_recvd_t lock_recvd;
} MPIDIG_win_sync_t;

typedef struct MPIDIG_win_target {
    MPIR_cc_t local_cmpl_cnts;  /* increase at OP issuing, decrease at local completion */
    MPIR_cc_t remote_cmpl_cnts; /* increase at OP issuing, decrease at remote completion */
    MPIR_cc_t remote_acc_cmpl_cnts;     /* for acc only, increase at OP issuing, decrease at remote completion */
    MPIDIG_win_target_sync_t sync;
    int rank;
    UT_hash_handle hash_handle;
} MPIDIG_win_target_t;

struct MPIDIG_dwin;
struct MPIDIG_dwin_mr;

typedef struct MPIDIG_win_t {
    uint64_t win_id;
    void *mmap_addr;
    int64_t mmap_sz;

    /* per-window OP completion for fence */
    MPIR_cc_t local_cmpl_cnts;  /* increase at OP issuing, decrease at local completion */
    MPIR_cc_t remote_cmpl_cnts; /* increase at OP issuing, decrease at remote completion */
    MPIR_cc_t remote_acc_cmpl_cnts;     /* for acc only, increase at OP issuing, decrease at remote completion */

    MPIDIG_win_sync_t sync;
    MPIDIG_win_info_args_t info_args;
    MPIDIG_win_shared_info_t *shared_table;
#ifdef MPIDI_CH4_SHM_ENABLE_GPU
    void *gpu_ipc_handle_ptr;   /* local IPC handle, destroyed at win free */
#endif

    /* per-target structure for sync and OP completion. */
    MPIDIG_win_target_t *targets;

    struct MPIDIG_dwin *dwin;   /* dynamic window with lazily sent MRs, NULL if not used */
} MPIDIG_win_t;

typedef enum {
    MPIDI_WINATTR_DIRECT_INTRA_COMM = 1,
    MPIDI_WINATTR_SHM_ALLOCATED = 2,    /* shm optimized flag (0 or 1), set at shmmod win initialization time.
                                         * Equal to 1 if the window has a shared memory region associated with it
                                         * and the shmmod supports load/store based RMA operations over the window
                                         * (e.g., may rely on support of interprocess mutex). */
    MPIDI_WINATTR_ACCU_NO_SHM = 4,      /* shortcut of disable_shm_accumulate in MPIDIG_win_info_args_t. */
    MPIDI_WINATTR_NM_REACHABLE = 16,    /* whether a netmod may reach the window. Set by netmod at win init.
                                         * Each netmod decides the definition of "reachable" at win_init based on
                                         * its internal optimization. */
    MPIDI_WINATTR_MR_PREFERRED = 64,    /* message rate preferred flag. Default unless user set
                                         * latency preference. */
    MPIDI_WINATTR_NM_LAZY_MR = 128,     /* put and get may use MRs that targets send lazily
                                         * (mpidig_dwin.c). Valid only for dynamic window.
                                         * Set by netmod. Atomics ignore it and use AM. */
    MPIDI_WINATTR_NM_NATIVE_ATOMICS = 256,      /* all atomics are issued natively by the netmod, none by
                                                 * active messages or shared memory. Set by netmod at win init,
                                                 * together with ACCU_NO_SHM. */
    MPIDI_WINATTR_LAST_BIT
} MPIDI_winattr_bit_t;

/* A nonblocking test of RMA completion (the rma_*_cmpl_hook API). The caller zeroes it and
 * calls the hook, with progress in between, until done is set; req is the netmod's, for a
 * flush in flight. */
struct MPIDI_rma_cmpl {
    bool done;
    void *req;
};

typedef unsigned MPIDI_winattr_t;       /* bit-vector of zero or multiple integer attributes defined in MPIDI_winattr_bit_t. */

typedef struct {
    MPIDI_winattr_t winattr;    /* attributes for performance optimization at fast path. */
    MPIDIG_win_t am;
    int am_vci;                 /* both netmod and shm have to use the same vci for am operations or
                                 * we won't be able to effectively progress at synchronization */
    int *vci_table;
    /* the first issue error of a handed-off RMA operation, for the next synchronization
     * call (ch4_rma_handoff.c) */
    int handoff_errno;
    union {
    MPIDI_NM_WIN_DECL} netmod;
#ifndef MPIDI_CH4_DIRECT_NETMOD
    struct {
        /* multiple shmmods may co-exist. */
    MPIDI_SHM_WIN_DECL} shm;
#endif
} MPIDI_Devwin_t;

#define MPIDIG_WIN(win,field)        (((win)->dev.am).field)
#define MPIDI_WIN(win,field)         ((win)->dev).field

typedef unsigned MPIDI_locality_t;

#ifdef HAVE_DEBUGGER_SUPPORT
typedef struct MPIDIG_comm_t {
    MPIR_Request **posted_head_ptr;
    MPIR_Request **unexp_head_ptr;
} MPIDIG_comm_t;
#endif

typedef struct MPIDI_Devcomm_t {
    struct {
        /* The first fields are used by the AM(MPIDIG) apis */
#ifdef HAVE_DEBUGGER_SUPPORT
        MPIDIG_comm_t am;
#endif
        /* for netmod internal send/recv (e.g. am_tag_{send,recv}, pipeline, rndv_{read,write} */
        MPL_atomic_int_t next_am_tag;
        int next_am_tag_bits;

        /* Used by the netmod direct apis */
        union {
        MPIDI_NM_COMM_DECL} netmod;

#ifndef MPIDI_CH4_DIRECT_NETMOD
        union {
        MPIDI_SHM_COMM_DECL} shm;
#endif

        struct MPIR_Comm *multi_leads_comm;
        /* sub communicators related for multi-leaders based implementation */
        struct MPIR_Comm *inter_node_leads_comm, *sub_node_comm, *intra_node_leads_comm;
        /* Pointers to store info of multi-leaders based compositions */
        struct MPIDI_Multileads_comp_info_t *alltoall_comp_info, *allgather_comp_info,
            *allreduce_comp_info;
        int shm_size_per_lead;

        /* bounded delivery of MPI_Abort on this communicator: while abort_active,
         * communication on it gives up after abort_timeout seconds from abort_start */
        bool abort_active;
        MPL_time_t abort_start;
        double abort_timeout;
    } ch4;
} MPIDI_Devcomm_t;

typedef struct MPIDI_Multileads_comp_info_t {
    int use_multi_leads;        /* if multi-leaders based composition can be used for comm */
    void *shm_addr;
} MPIDI_Multileads_comp_info_t;

#define MPIDIG_COMM(comm,field) ((comm)->dev.ch4.am).field
#define MPIDI_COMM(comm,field) ((comm)->dev.ch4).field
#define MPIDI_COMM_ALLTOALL(comm,field) ((comm)->dev.ch4.alltoall_comp_info)->field
#define MPIDI_COMM_ALLGATHER(comm,field) ((comm)->dev.ch4.allgather_comp_info)->field
#define MPIDI_COMM_ALLREDUCE(comm,field) ((comm)->dev.ch4.allreduce_comp_info)->field


typedef struct {
    union {
    MPIDI_NM_OP_DECL} netmod;
} MPIDI_Devop_t;

typedef struct {
    struct MPIDU_stream_workq *workq;
} MPIDI_Devstream_t;

#define MPID_DEV_REQUEST_DECL    MPIDI_Devreq_t  dev;
#define MPID_DEV_WIN_DECL        MPIDI_Devwin_t  dev;
#define MPID_DEV_COMM_DECL       MPIDI_Devcomm_t dev;	\
    MPIDI_DEV_COMM_DECL_UCC;
#define MPID_DEV_OP_DECL         MPIDI_Devop_t   dev;
#define MPID_DEV_STREAM_DECL     MPIDI_Devstream_t dev;

#ifdef MPIDI_BUILD_CH4_UPID_HASH
typedef struct {
    void *upid;
    int upid_len;
    MPIR_Lpid lpid;
    UT_hash_handle hh;
} MPIDI_upid_hash;
#endif

typedef struct MPIDI_av_entry {
    union {
    MPIDI_NM_ADDR_DECL} netmod;
    MPIDI_locality_t is_local;
    int node_id;
#ifdef MPIDI_BUILD_CH4_UPID_HASH
    MPIDI_upid_hash *hash;
#endif
} MPIDI_av_entry_t;

typedef struct MPIDI_num_vci {
    int n_vcis;
    int n_total_vcis;
} MPIDI_num_vci_t;

#define HAVE_DEV_COMM_HOOK

int MPIDI_check_for_failed_procs(void);

#ifdef HAVE_SIGNAL
void MPIDI_sigusr1_handler(int sig);
#endif

#include "mpidu_pre.h"

#endif /* MPIDPRE_H_INCLUDED */
