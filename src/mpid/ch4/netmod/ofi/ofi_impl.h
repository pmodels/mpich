/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OFI_IMPL_H_INCLUDED
#define OFI_IMPL_H_INCLUDED

#include <mpidimpl.h>
/* NOTE: headers with global struct need be included before ofi_types.h */
#include "ofi_types.h"
#include "mpidch4r.h"
#include "ch4_impl.h"
#include "utlist.h"
#include "mpidu_gpu_cache.h"

extern unsigned long long PVAR_COUNTER_nic_sent_bytes_count[MPIDI_OFI_MAX_NICS] ATTRIBUTE((unused));
extern unsigned long long PVAR_COUNTER_nic_recvd_bytes_count[MPIDI_OFI_MAX_NICS]
ATTRIBUTE((unused));
extern unsigned long long PVAR_COUNTER_striped_nic_sent_bytes_count[MPIDI_OFI_MAX_NICS]
ATTRIBUTE((unused));
extern unsigned long long PVAR_COUNTER_striped_nic_recvd_bytes_count[MPIDI_OFI_MAX_NICS]
ATTRIBUTE((unused));
extern unsigned long long PVAR_COUNTER_rma_pref_phy_nic_put_bytes_count[MPIDI_OFI_MAX_NICS]
ATTRIBUTE((unused));
extern unsigned long long PVAR_COUNTER_rma_pref_phy_nic_get_bytes_count[MPIDI_OFI_MAX_NICS]
ATTRIBUTE((unused));


#define MPIDI_OFI_ENAVAIL   -1  /* OFI resource not available */
#define MPIDI_OFI_EPERROR   -2  /* OFI endpoint error */

#define MPIDI_OFI_DT(dt)         ((dt)->dev.netmod.ofi)
#define MPIDI_OFI_OP(op)         ((op)->dev.netmod.ofi)
#define MPIDI_OFI_COMM(comm)     ((comm)->dev.ch4.netmod.ofi)

#ifdef MPIDI_OFI_VNI_USE_DOMAIN
#define MPIDI_OFI_AV_ADDR_ROOT(av) \
    MPIDI_OFI_AV(av).root_dest
#define MPIDI_OFI_AV_ADDR_NONROOT(av, vci, nic) \
    MPIDI_OFI_AV(av).all_dest[(vci)*MPIDI_OFI_global.num_nics+(nic)]
#else /* scalable endpoints - all vci share the same addr */
#define MPIDI_OFI_AV_ADDR_ROOT(av) \
    MPIDI_OFI_AV(av).root_dest
#define MPIDI_OFI_AV_ADDR_NONROOT(av, vci, nic) \
    MPIDI_OFI_AV(av).all_dest[nic]
#endif

/* The av table is initially zeroed (via calloc). Only one entry can be ligitimately 0,
 * that is recorded in MPIDI_OFI_global.lpid0; so we need double check against that.
 */
#define MPIDI_OFI_AV_IS_UNSET(av, lpid) \
    MPIDI_OFI_AV_ADDR_ROOT(av) == 0 && (lpid) != MPIDI_OFI_global.lpid0

#define MPIDI_OFI_WIN(win)     ((win)->dev.netmod.ofi)

#define MPIDI_OFI_NIC_NAME(nic)    (MPIDI_OFI_global.prov_use[nic] ? \
                                    MPIDI_OFI_global.prov_use[nic]->domain_attr->name : "(n/a)")
#define MPIDI_OFI_DEFAULT_NIC_NAME (MPIDI_OFI_NIC_NAME(0))

#define MPIDI_OFI_EAGER_THRESH (MPIR_CVAR_CH4_OFI_EAGER_THRESHOLD == -1 ? MPIDI_OFI_global.max_msg_size : MPIR_CVAR_CH4_OFI_EAGER_THRESHOLD)

int MPIDI_OFI_progress_uninlined(int vci);
int MPIDI_OFI_handle_cq_error(int vci, int nic, ssize_t ret);

int MPIDI_OFI_register_memory_and_bind(char *buf, size_t data_sz, MPL_pointer_attr_t * attr,
                                       int ctx_idx, struct fid_mr **mr);
int MPIDI_OFI_mr_complete(struct fid_mr *mr, bool keep_cache);
int MPIDI_OFI_mr_cache_finalize(void);

/*
 * Helper routines and macros for request completion
 */
#define MPIDI_OFI_PROGRESS(vci)                                   \
    do {                                                          \
        int made_progress = 0; \
        mpi_errno = MPIDI_NM_progress(vci, &made_progress); \
        MPIR_ERR_CHECK(mpi_errno);                                \
        MPID_THREAD_CS_YIELD(GLOBAL, MPIR_THREAD_GLOBAL_ALLFUNC_MUTEX); \
    } while (0)

#define MPIDI_OFI_PROGRESS_WHILE(cond, vci) \
    while (cond) MPIDI_OFI_PROGRESS(vci)

#define MPIDI_OFI_ERR  MPIR_ERR_CHKANDJUMP2
#define MPIDI_OFI_CALL(FUNC,STR)                            \
    do {                                                    \
        ssize_t _ret = FUNC;                                \
        MPIDI_OFI_ERR(_ret<0,                       \
                              mpi_errno,                    \
                              MPI_ERR_OTHER,                \
                              "**ofid_"#STR,                \
                              "**ofid_"#STR" %s %s",        \
                              MPIDI_OFI_DEFAULT_NIC_NAME,   \
                              fi_strerror(-(int)_ret));          \
    } while (0)

#define MPIDI_OFI_CALL_RETRY(FUNC,vci_,STR)                 \
    do {                                                    \
    ssize_t _ret;                                           \
    int _retry = MPIR_CVAR_CH4_OFI_MAX_EAGAIN_RETRY;        \
    do {                                                    \
        _ret = FUNC;                                        \
        if (likely(_ret==0)) break;                          \
        MPIDI_OFI_ERR(_ret!=-FI_EAGAIN,             \
                              mpi_errno,                    \
                              MPI_ERR_OTHER,                \
                              "**ofid_"#STR,                \
                              "**ofid_"#STR" %s %s",        \
                              MPIDI_OFI_DEFAULT_NIC_NAME,   \
                              fi_strerror(-(int)_ret));          \
        if (_retry > 0) { \
            _retry--; \
            MPIR_ERR_CHKANDJUMP(_retry == 0, mpi_errno, MPIX_ERR_EAGAIN, "**eagain"); \
        } \
        /* FIXME: by fixing the recursive locking interface to account
         * for recursive locking in more than one lock (currently limited
         * to one due to scalar TLS counter), this lock yielding
         * operation can be avoided since we are inside a finite loop. */ \
        mpi_errno = MPIDI_OFI_retry_progress(vci_, _retry); \
        MPIR_ERR_CHECK(mpi_errno);                               \
    } while (1);                                            \
    } while (0)

#define MPIDI_OFI_CALL_RETRY_RETURN(FUNC,vci_,ret) \
    do { \
        int _retry = MPIR_CVAR_CH4_OFI_MAX_EAGAIN_RETRY; \
        while (1) { \
            ret = FUNC; \
            if (likely(ret != -FI_EAGAIN)) { \
                break; \
            } \
            if (_retry > 0) { \
                _retry--; \
                MPIR_ERR_CHKANDJUMP(_retry == 0, mpi_errno, MPIX_ERR_EAGAIN, "**eagain"); \
            } \
            mpi_errno = MPIDI_OFI_retry_progress(vci_, _retry); \
        } \
    } while (0)

#define MPIDI_OFI_CALL_RETRY_AM(FUNC,vci_,comm_,STR)                    \
    do {                                                                \
        ssize_t _ret;                                                   \
        do {                                                            \
            _ret = FUNC;                                                \
            if (likely(_ret==0)) break;                                  \
            MPIDI_OFI_ERR(_ret != -FI_EAGAIN,                  \
                                   mpi_errno,                           \
                                   MPI_ERR_OTHER,                       \
                                   "**ofid_"#STR,                        \
                                   "**ofid_"#STR" %s %s",               \
                                   MPIDI_OFI_DEFAULT_NIC_NAME,          \
                                   fi_strerror(-(int)_ret));                 \
            if (unlikely(MPIDI_comm_abort_expired(comm_)))              \
                MPIR_ERR_SETANDJUMP(mpi_errno, MPIX_ERR_EAGAIN, "**eagain"); \
            mpi_errno = MPIDI_OFI_progress_do_queue(vci_);              \
            if (mpi_errno != MPI_SUCCESS)                                \
                MPIR_ERR_CHECK(mpi_errno);                               \
        } while (_ret == -FI_EAGAIN);                                   \
    } while (0)

/* per-vci macros - we'll transition into these macros once the locks are
 * moved down to ofi-layer */
#define MPIDI_OFI_VCI_PROGRESS(vci_)                                    \
    do {                                                                \
        int made_progress = 0; \
        MPID_THREAD_VCI_ENTER(vci_);                                    \
        mpi_errno = MPIDI_NM_progress(vci_, &made_progress); \
        MPID_THREAD_VCI_EXIT(vci_);                                     \
        MPIR_ERR_CHECK(mpi_errno);                                      \
        MPID_THREAD_CS_YIELD(GLOBAL, MPIR_THREAD_GLOBAL_ALLFUNC_MUTEX); \
    } while (0)

#define MPIDI_OFI_VCI_PROGRESS_WHILE(vci_, cond)                            \
    do {                                                                    \
        int made_progress = 0; \
        MPID_THREAD_VCI_ENTER(vci_);                                        \
        while (cond) {                                                      \
            mpi_errno = MPIDI_NM_progress(vci_, &made_progress);                        \
            if (mpi_errno) {                                                \
                MPID_THREAD_VCI_EXIT(vci_);                                 \
                MPIR_ERR_POP(mpi_errno);                                    \
            }                                                               \
            MPID_THREAD_CS_YIELD(GLOBAL, MPIR_THREAD_GLOBAL_ALLFUNC_MUTEX); \
        }                                                                   \
        MPID_THREAD_VCI_EXIT(vci_);                                         \
    } while (0)

#define MPIDI_OFI_THREAD_CS_ENTER_VCI_OPTIONAL(vci_)            \
    do {                                                        \
        if (!MPIDI_VCI_SKIP_LOCK(vci_) && MPIDI_CH4_MT_MODEL != MPIDI_CH4_MT_LOCKLESS) {      \
            MPID_THREAD_VCI_ENTER(vci_);                        \
        }                                                       \
    } while (0)

#define MPIDI_OFI_THREAD_CS_EXIT_VCI_OPTIONAL(vci_)         \
    do {                                                    \
        if (!MPIDI_VCI_SKIP_LOCK(vci_) && MPIDI_CH4_MT_MODEL != MPIDI_CH4_MT_LOCKLESS) {  \
            MPID_THREAD_VCI_EXIT(vci_);                     \
        }                                                   \
    } while (0)

#define MPIDI_OFI_CALL_RETURN(FUNC, _ret)                               \
        do {                                                            \
            (_ret) = FUNC;                                              \
        } while (0)

#define MPIDI_OFI_REQUEST_CREATE(req, kind, vci) \
    do {                                                      \
        MPIDI_CH4_REQUEST_CREATE(req, kind, vci, 2);                    \
        MPIR_ERR_CHKANDSTMT((req) == NULL, mpi_errno, MPIX_ERR_NOREQ, goto fn_fail, "**nomemreq"); \
    } while (0)

MPL_STATIC_INLINE_PREFIX uintptr_t MPIDI_OFI_winfo_base(MPIR_Win * w, int rank)
{
    if (!MPIDI_OFI_ENABLE_MR_VIRT_ADDRESS)
        return 0;
    else
        return MPIDI_OFI_WIN(w).winfo[rank].base;
}

MPL_STATIC_INLINE_PREFIX uint64_t MPIDI_OFI_winfo_mr_key(MPIR_Win * w, int rank)
{
    if (!MPIDI_OFI_ENABLE_MR_PROV_KEY)
        return MPIDI_OFI_WIN(w).mr_key;
    else
        return MPIDI_OFI_WIN(w).winfo[rank].mr_key;
}

MPL_STATIC_INLINE_PREFIX void MPIDI_OFI_win_cntr_incr(MPIR_Win * win)
{
#if defined(MPIDI_CH4_USE_MT_RUNTIME) || defined(MPIDI_CH4_USE_MT_LOCKLESS)
    /* Lockless mode requires to use atomic operation, in order to make
     * cntrs thread-safe. */
    MPL_atomic_fetch_add_uint64(MPIDI_OFI_WIN(win).issued_cntr, 1);
#else
    (*MPIDI_OFI_WIN(win).issued_cntr)++;
#endif
}

/* Undo MPIDI_OFI_win_cntr_incr for an operation that could not be issued */
MPL_STATIC_INLINE_PREFIX void MPIDI_OFI_win_cntr_decr(MPIR_Win * win)
{
#if defined(MPIDI_CH4_USE_MT_RUNTIME) || defined(MPIDI_CH4_USE_MT_LOCKLESS)
    MPL_atomic_fetch_sub_uint64(MPIDI_OFI_WIN(win).issued_cntr, 1);
#else
    (*MPIDI_OFI_WIN(win).issued_cntr)--;
#endif
}

/* This is similar to MPIDI_OFI_multx_{sender,receiver}_nic_index, except no hashing */
MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_get_pref_nic(MPIR_Comm * comm_ptr, int rank)
{
    if (comm_ptr == NULL || MPIDI_OFI_COMM(comm_ptr).pref_nic == NULL) {
        return 0;
    } else {
        return MPIDI_OFI_COMM(comm_ptr).pref_nic[rank];
    }
}

/* Calculate the OFI context index.
 * The total number of OFI contexts will be the number of nics * number of vcis
 * Each nic will contain num_vcis vcis. Each corresponding to their respective vci index. */
MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_get_ctx_index(int vci, int nic)
{
    return nic * MPIDI_CH4_MAX_VCIS + vci;
}

MPL_STATIC_INLINE_PREFIX void MPIDI_OFI_cntr_incr(int vci, int nic)
{
#ifdef MPIDI_OFI_VNI_USE_DOMAIN
    int ctx_idx = MPIDI_OFI_get_ctx_index(vci, nic);
#else
    /* NOTE: shared with ctx[0] */
    int ctx_idx = MPIDI_OFI_get_ctx_index(0, nic);
#endif

#if defined(MPIDI_CH4_USE_MT_RUNTIME) || defined(MPIDI_CH4_USE_MT_LOCKLESS)
    MPL_atomic_fetch_add_uint64(&MPIDI_OFI_global.ctx[ctx_idx].rma_issued_cntr, 1);
#else
    MPIDI_OFI_global.ctx[ctx_idx].rma_issued_cntr++;
#endif
}

MPL_STATIC_INLINE_PREFIX void MPIDI_OFI_cntr_set(int ctx_idx, int val)
{
#if defined(MPIDI_CH4_USE_MT_RUNTIME) || defined(MPIDI_CH4_USE_MT_LOCKLESS)
    MPL_atomic_store_uint64(&MPIDI_OFI_global.ctx[ctx_idx].rma_issued_cntr, val);
#else
    MPIDI_OFI_global.ctx[ctx_idx].rma_issued_cntr = val;
#endif
}

MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_mr_bind(struct fi_info *prov, struct fid_mr *mr,
                                               struct fid_ep *ep, struct fid_cntr *cntr)
{
    int mpi_errno = MPI_SUCCESS;

    if (prov->domain_attr->mr_mode & FI_MR_ENDPOINT) {
        /* Bind the memory region to the endpoint */
        MPIDI_OFI_CALL(fi_mr_bind(mr, &ep->fid, 0ULL), mr_bind);
        MPIDI_OFI_CALL(fi_mr_enable(mr), mr_enable);
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* The largest rendezvous chunk, which is the size of the chunk buffer pool cells. With
 * MPIR_CVAR_CH4_OFI_PIPELINE_CHUNK_SZ at -1 (auto), the chunk size is chosen per message
 * (see choose_chunk_sz in ofi_rndv.c). */
#define MPIDI_OFI_RNDV_AUTO_CHUNK_MAX  1048576
#define MPIDI_OFI_PIPELINE_CHUNK_MAX \
    (MPIR_CVAR_CH4_OFI_PIPELINE_CHUNK_SZ > 0 ? MPIR_CVAR_CH4_OFI_PIPELINE_CHUNK_SZ : \
     MPIDI_OFI_RNDV_AUTO_CHUNK_MAX)

MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_alloc_pack_buf(MPIR_Request * req, MPI_Aint data_sz, int vci)
{
    int mpi_errno = MPI_SUCCESS;
    void *pack_buf = NULL;
    bool use_pipeline_pool = false;
    if (data_sz <= MPIDI_OFI_PIPELINE_CHUNK_MAX) {
        MPIDU_genq_private_pool_alloc_cell(MPIDI_OFI_global.per_vci[vci].pipeline_pool, &pack_buf);
    }

    if (pack_buf) {
        use_pipeline_pool = true;
    } else {
        pack_buf = MPL_aligned_alloc(64, data_sz, MPL_MEM_OTHER);
        MPIR_ERR_CHKANDJUMP1(pack_buf == NULL, mpi_errno,
                             MPI_ERR_OTHER, "**nomem", "**nomem %s", "Pack buffer alloc failed.");
    }

    MPIDI_OFI_REQUEST(req, noncontig.pack.pack_buffer) = pack_buf;
    MPIDI_OFI_REQUEST(req, noncontig.pack.use_pipeline_pool) = use_pipeline_pool;

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_free_pack_buf(MPIR_Request * req, int vci)
{
    int mpi_errno = MPI_SUCCESS;
    if (MPIDI_OFI_REQUEST(req, noncontig.pack.pack_buffer)) {
        if (MPIDI_OFI_REQUEST(req, noncontig.pack.use_pipeline_pool)) {
            MPIDU_genq_private_pool_free_cell(MPIDI_OFI_global.per_vci[vci].pipeline_pool,
                                              MPIDI_OFI_REQUEST(req, noncontig.pack.pack_buffer));
        } else {
            MPL_free(MPIDI_OFI_REQUEST(req, noncontig.pack.pack_buffer));
        }
    }
    return mpi_errno;
}

/* Externs:  see util.c for definition */
#define MPIDI_OFI_LOCAL_MR_KEY 0
#define MPIDI_OFI_COLL_MR_KEY 1
#define MPIDI_OFI_INVALID_MR_KEY 0xFFFFFFFFFFFFFFFFULL
int MPIDI_OFI_retry_progress(int vci, int retry);
int MPIDI_OFI_am_rdma_read_ack_handler(void *am_hdr, void *data,
                                       MPI_Aint in_data_sz, uint32_t attr, MPIR_Request ** req);
int MPIDI_OFI_rndv_info_handler(void *am_hdr, void *data, MPI_Aint data_sz,
                                uint32_t attr, MPIR_Request ** req);
int MPIDI_OFI_control_dispatch(void *buf);

/* Async things owned by the ofi netmod. An entry belongs to a vci and is polled by
 * MPIDI_NM_progress on that vci with the vci lock held, so poll_fn must not take the vci lock.
 * Add an entry only while holding that vci lock, e.g. from a cq event or from another poll_fn.
 * poll_fn returns MPIX_ASYNC_DONE, after which the entry is freed, or MPIX_ASYNC_NOPROGRESS. */
int MPIDI_OFI_async_add(int vci, int (*poll_fn) (MPIDI_OFI_async_t * entry), void *state);
int MPIDI_OFI_async_progress(int vci, int *made_progress);
#define MPIDI_OFI_async_get_state(entry) ((entry)->state)

void MPIDI_OFI_index_datatypes(struct fid_ep *ep);
int MPIDI_OFI_mr_key_allocator_init(void);
uint64_t MPIDI_OFI_mr_key_alloc(int key_type, uint64_t requested_key);
void MPIDI_OFI_mr_key_free(int key_type, uint64_t index);
void MPIDI_OFI_mr_key_allocator_destroy(void);
int MPIDI_OFI_datatype_to_ofi(MPI_Datatype dt, enum fi_datatype *fi_dt);
int MPIDI_OFI_op_to_ofi(MPI_Op op, enum fi_op *fi_op);

/* Dynamic window (ofi_dwin.c) */

/* An MR key that a target sent, in MPIDI_OFI_WIN(win).dwin_cache */
struct MPIDI_OFI_dwin_key {
    struct MPIDIG_dwin_cache_entry entry;
    uint64_t mr_key;
};

int MPIDI_OFI_dwin_init(MPIR_Win * win);
void MPIDI_OFI_dwin_finalize(MPIR_Win * win);
int MPIDI_OFI_dwin_attach_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                        uint32_t attr, MPIR_Request ** req);
int MPIDI_OFI_dwin_detach_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                        uint32_t attr, MPIR_Request ** req);
int MPIDI_OFI_dwin_detach_ack_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                            uint32_t attr, MPIR_Request ** req);

/* RMA */
#define MPIDI_OFI_INIT_CHUNK_CONTEXT(win,sigreq)                        \
    do {                                                                \
        if (sigreq) {                                                   \
            MPIDI_OFI_chunk_request *creq;                              \
            MPIR_cc_inc((*sigreq)->cc_ptr);                             \
            creq=(MPIDI_OFI_chunk_request*)MPL_malloc(sizeof(*creq), MPL_MEM_BUFFER); \
            MPIR_ERR_CHKANDSTMT(creq == NULL, mpi_errno, MPI_ERR_NO_MEM, goto fn_fail, "**nomem"); \
            creq->event_id = MPIDI_OFI_EVENT_CHUNK_DONE;                \
            creq->parent = *(sigreq);                                   \
            msg.context = &creq->context;                               \
        }                                                               \
        MPIDI_OFI_win_cntr_incr(win);                                   \
    } while (0)

MPL_STATIC_INLINE_PREFIX uint32_t MPIDI_OFI_winfo_disp_unit(MPIR_Win * win, int rank)
{
    uint32_t ret;

    MPIR_FUNC_ENTER;

    if (MPIDI_OFI_ENABLE_MR_PROV_KEY || MPIDI_OFI_ENABLE_MR_VIRT_ADDRESS) {
        /* Always use winfo[rank].disp_unit if any of PROV_KEY and VIRT_ADDRESS is on.
         * Compiler can eliminate the branch in such a case. */
        ret = MPIDI_OFI_WIN(win).winfo[rank].disp_unit;
    } else if (MPIDI_OFI_WIN(win).winfo) {
        ret = MPIDI_OFI_WIN(win).winfo[rank].disp_unit;
    } else {
        ret = win->disp_unit;
    }

    MPIR_FUNC_EXIT;
    return ret;
}

MPL_STATIC_INLINE_PREFIX void MPIDI_OFI_sigreq_complete(MPIR_Request ** sigreq)
{
    if (sigreq) {
        /* If sigreq is not NULL, *sigreq should be a valid object now. */
        MPIR_Assert(*sigreq != NULL);
        MPID_Request_complete(*sigreq);
    }
}

MPL_STATIC_INLINE_PREFIX void MPIDI_OFI_load_iov(const void *buffer, int count,
                                                 MPI_Datatype datatype, MPI_Aint max_len,
                                                 MPI_Aint * loaded_iov_offset, struct iovec *iov)
{
    MPI_Aint outlen;
    MPIR_Typerep_to_iov_offset(buffer, count, datatype, *loaded_iov_offset, iov, max_len, &outlen);
    *loaded_iov_offset += outlen;
}

int MPIDI_OFI_issue_deferred_rma(MPIR_Win * win);
void MPIDI_OFI_complete_chunks(MPIDI_OFI_win_request_t * winreq);
int MPIDI_OFI_nopack_putget(const void *origin_addr, MPI_Aint origin_count,
                            MPI_Datatype origin_datatype, int target_rank,
                            MPI_Aint target_count, MPI_Datatype target_datatype,
                            MPIDI_OFI_target_mr_t target_mr, MPIR_Win * win,
                            MPIDI_av_entry_t * addr, int rma_type, MPIR_Request ** sigreq);
int MPIDI_OFI_pack_put(const void *origin_addr, MPI_Aint origin_count,
                       MPI_Datatype origin_datatype, int target_rank,
                       MPI_Aint target_count, MPI_Datatype target_datatype,
                       MPIDI_OFI_target_mr_t target_mr, MPIR_Win * win,
                       MPIDI_av_entry_t * addr, MPIR_Request ** sigreq);
int MPIDI_OFI_pack_get(void *origin_addr, MPI_Aint origin_count,
                       MPI_Datatype origin_datatype, int target_rank,
                       MPI_Aint target_count, MPI_Datatype target_datatype,
                       MPIDI_OFI_target_mr_t target_mr, MPIR_Win * win,
                       MPIDI_av_entry_t * addr, MPIR_Request ** sigreq);
int MPIDI_OFI_send_ack(MPIR_Request * rreq, int context_id, void *hdr, int hdr_sz,
                       int vci_local, int vci_remote);

/* With native atomics enabled, what can't be done natively is an error. It can't fall back to active
 * messages, because native and CPU atomics are not atomic to each other. */
#define MPIDI_OFI_CHECK_ATOMICS(cond, unmet) \
    MPIR_ERR_CHKANDJUMP1(!(cond), mpi_errno, MPI_ERR_OTHER, "**ofi_atomics", \
                         "**ofi_atomics %s", unmet)

/* Common Utility functions used by the
 * C and C++ components
 */
/* Set max size based on OFI acc ordering limit. */
MPL_STATIC_INLINE_PREFIX MPI_Aint MPIDI_OFI_check_acc_order_size(MPIR_Win * win, MPI_Aint data_size)
{
    MPI_Aint max_size = data_size;
    /* Check ordering limit:
     * - A value of -1 guarantees ordering for any data size.
     * - An order size value of 0 indicates that ordering is not guaranteed.
     * The check below returns the supported positive max_size, or zero which indicates disabled acc.*/
    if ((MPIDIG_WIN(win, info_args).accumulate_ordering & MPIDIG_ACCU_ORDER_WAR)
        && MPIDI_OFI_global.max_order_war != -1) {
        max_size = MPL_MIN(max_size, MPIDI_OFI_global.max_order_war);
    }
    if ((MPIDIG_WIN(win, info_args).accumulate_ordering & MPIDIG_ACCU_ORDER_WAW)
        && MPIDI_OFI_global.max_order_waw != -1) {
        max_size = MPL_MIN(max_size, MPIDI_OFI_global.max_order_waw);
    }
    if ((MPIDIG_WIN(win, info_args).accumulate_ordering & MPIDIG_ACCU_ORDER_RAW)
        && MPIDI_OFI_global.max_order_raw != -1) {
        max_size = MPL_MIN(max_size, MPIDI_OFI_global.max_order_raw);
    }
    return max_size;
}

MPL_STATIC_INLINE_PREFIX MPIDI_OFI_win_request_t *MPIDI_OFI_win_request_create(void)
{
    MPIDI_OFI_win_request_t *winreq;
    winreq = MPL_malloc(sizeof(*winreq), MPL_MEM_OTHER);
    return winreq;
}

MPL_STATIC_INLINE_PREFIX void MPIDI_OFI_win_request_complete(MPIDI_OFI_win_request_t * winreq)
{
    MPIDI_OFI_complete_chunks(winreq);
    if (winreq->rma_type == MPIDI_OFI_PUT &&
        winreq->noncontig.put.origin.datatype != MPI_DATATYPE_NULL &&
        winreq->noncontig.put.target.datatype != MPI_DATATYPE_NULL) {
        MPIR_Datatype_release_if_not_builtin(winreq->noncontig.put.origin.datatype);
        MPIR_Datatype_release_if_not_builtin(winreq->noncontig.put.target.datatype);
    } else if (winreq->rma_type == MPIDI_OFI_GET &&
               winreq->noncontig.get.origin.datatype != MPI_DATATYPE_NULL &&
               winreq->noncontig.get.target.datatype != MPI_DATATYPE_NULL) {
        MPIR_Datatype_release_if_not_builtin(winreq->noncontig.get.origin.datatype);
        MPIR_Datatype_release_if_not_builtin(winreq->noncontig.get.target.datatype);
    }
    MPL_free(winreq);
}

/* NOTE: in general, the address can be different between any two endpoints. Thus, we need
 *       a 4 dimension tuple of (nic_local, vci_local, nic_remote, vci_remote) for a given addr.
 *       However, libfabric let us to have the same addr for a (nic_remote, vci_remote) pair
 *       on any local endpoints, as long as we are careful in the insertion order). Thus,
 *       we get away with simplified interface using just (nic, vci) pair.
 */
MPL_STATIC_INLINE_PREFIX fi_addr_t MPIDI_OFI_av_to_phys(MPIDI_av_entry_t * av,
                                                        int local_vci, int local_nic,
                                                        int vci, int nic)
{
    fi_addr_t dest;
#ifndef MPIDI_OFI_VNI_USE_DOMAIN
    dest = MPIDI_OFI_AV_ADDR_ROOT(av);
#else
    if (local_vci == 0 && local_nic == 0) {
        if (vci == 0 && nic == 0) {
            /* root_dest */
            dest = MPIDI_OFI_AV_ADDR_ROOT(av);
        } else {
            /* remote endpoints share the same address except on local root endpoint which have an offset */
            dest = MPIDI_OFI_AV_ADDR_NONROOT(av, vci, nic) + MPIDI_OFI_AV(av).root_offset;
        }
    } else {
        /* all_dest[*] */
        dest = MPIDI_OFI_AV_ADDR_NONROOT(av, vci, nic);
    }
#endif

#ifdef MPIDI_OFI_VNI_USE_DOMAIN
    if (MPIDI_OFI_ENABLE_SCALABLE_ENDPOINTS) {
        return fi_rx_addr(dest, 0, MPIDI_OFI_MAX_ENDPOINTS_BITS);
    } else {
        return dest;
    }
#else /* MPIDI_OFI_VNI_USE_SEPCTX */
    if (MPIDI_OFI_ENABLE_SCALABLE_ENDPOINTS) {
        return fi_rx_addr(dest, vci, MPIDI_OFI_MAX_ENDPOINTS_BITS);
    } else {
        MPIR_Assert(vci == 0);
        return dest;
    }
#endif
}

/* a simpler version used where vci is not enabled, e.g. init and spawn */
MPL_STATIC_INLINE_PREFIX fi_addr_t MPIDI_OFI_av_to_phys_root(MPIDI_av_entry_t * av)
{
    return MPIDI_OFI_av_to_phys(av, 0, 0, 0, 0);
}

MPL_STATIC_INLINE_PREFIX bool MPIDI_OFI_is_tag_sync(uint64_t match_bits)
{
    return ((match_bits & MPIDI_OFI_PROTOCOL_MASK) == MPIDI_OFI_SYNC_SEND);
}

MPL_STATIC_INLINE_PREFIX bool MPIDI_OFI_is_tag_rndv(uint64_t match_bits)
{
    return (bool) (match_bits & MPIDI_OFI_RNDV_SEND);
}

MPL_STATIC_INLINE_PREFIX bool MPIDI_OFI_is_tag_rndv_pack(uint64_t match_bits)
{
    return ((match_bits & MPIDI_OFI_PROTOCOL_MASK) == MPIDI_OFI_RNDV_PACK);
}

MPL_STATIC_INLINE_PREFIX bool MPIDI_OFI_rndv_need_pack(int dt_contig, MPL_pointer_attr_t * attr)
{
    if (!dt_contig)
        return true;
    if (!MPL_gpu_attr_is_host(attr))
        return !MPIR_CVAR_CH4_OFI_RNDV_GPU_NO_PACK;
    return false;
}

MPL_STATIC_INLINE_PREFIX uint64_t MPIDI_OFI_init_sendtag(int contextid, int source, int tag)
{
    uint64_t match_bits;
    match_bits = contextid;

    if (!MPIDI_OFI_ENABLE_DATA) {
        match_bits = (match_bits << MPIDI_OFI_SOURCE_BITS);
        match_bits |= source;
    }

    match_bits = (match_bits << MPIDI_OFI_TAG_BITS);
    match_bits |= (MPIDI_OFI_TAG_MASK & tag);
    return match_bits;
}

/* receive posting */
MPL_STATIC_INLINE_PREFIX uint64_t MPIDI_OFI_init_recvtag(uint64_t * mask_bits,
                                                         int contextid, int source, int tag)
{
    uint64_t match_bits = 0;
    *mask_bits = MPIDI_OFI_PROTOCOL_MASK;
    match_bits = contextid;

    if (!MPIDI_OFI_ENABLE_DATA) {
        match_bits = (match_bits << MPIDI_OFI_SOURCE_BITS);

        if (MPI_ANY_SOURCE == source) {
            match_bits = (match_bits << MPIDI_OFI_TAG_BITS);
            *mask_bits |= MPIDI_OFI_SOURCE_MASK;
        } else {
            match_bits |= source;
            match_bits = (match_bits << MPIDI_OFI_TAG_BITS);
        }
    } else {
        match_bits = (match_bits << MPIDI_OFI_TAG_BITS);
    }

    if (MPI_ANY_TAG == tag)
        *mask_bits |= MPIDI_OFI_TAG_MASK;
    else
        match_bits |= (MPIDI_OFI_TAG_MASK & tag);

    return match_bits;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_init_get_tag(uint64_t match_bits)
{
    return ((int) (match_bits & MPIDI_OFI_TAG_MASK));
}

MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_init_get_source(uint64_t match_bits)
{
    return ((int) ((match_bits & MPIDI_OFI_SOURCE_MASK) >> MPIDI_OFI_TAG_BITS));
}

/* ---- multiplex stream comm ---- */

/* A process can send from any of its streams, so the source rank alone does not tell the source
 * vci. Send both in place of the source rank, in the cq data and in the match bits. */
#define MPIDI_OFI_MULTIPLEX_VCI_BITS 6
#define MPIDI_OFI_MULTIPLEX_RANK_BITS \
    ((MPIDI_OFI_ENABLE_DATA ? MPIDI_OFI_IDATA_SRC_BITS : MPIDI_OFI_SOURCE_BITS) - \
     MPIDI_OFI_MULTIPLEX_VCI_BITS)

MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_multiplex_encode_source(int rank, int vci, int *source)
{
    int mpi_errno = MPI_SUCCESS;

    MPIR_Assert(vci >= 0 && vci < (1 << MPIDI_OFI_MULTIPLEX_VCI_BITS));
    MPIR_ERR_CHKANDJUMP(rank >= (1 << MPIDI_OFI_MULTIPLEX_RANK_BITS), mpi_errno, MPI_ERR_OTHER,
                        "**ch4|too_many_ranks");
    *source = rank | (vci << MPIDI_OFI_MULTIPLEX_RANK_BITS);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX void MPIDI_OFI_multiplex_decode_source(int source, int *rank, int *vci)
{
    *rank = source & ((1 << MPIDI_OFI_MULTIPLEX_RANK_BITS) - 1);
    *vci = (source >> MPIDI_OFI_MULTIPLEX_RANK_BITS) & ((1 << MPIDI_OFI_MULTIPLEX_VCI_BITS) - 1);
}

/* Get the source to use in the cq data and match bits. It is the rank except for multiplex. */
MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_get_wire_source(MPIR_Comm * comm, int rank, int vci,
                                                       int *source)
{
    if (unlikely(comm->stream_comm_type == MPIR_STREAM_COMM_MULTIPLEX) && rank != MPI_ANY_SOURCE) {
        return MPIDI_OFI_multiplex_encode_source(rank, vci, source);
    }
    *source = rank;
    return MPI_SUCCESS;
}

/* The vci of a stream is chosen by the user, so an MPI_ANY_SOURCE receive learns the source vci
 * only when it is matched. Update vci_remote, where the ack or cts is sent. For multiplex, also
 * turn the wire source in status.MPI_SOURCE into the rank. */
MPL_STATIC_INLINE_PREFIX void MPIDI_OFI_stream_update_source(MPIR_Request * rreq)
{
    MPIR_Comm *comm = rreq->comm;
    if (likely(comm->stream_comm_type == MPIR_STREAM_COMM_NONE)) {
        return;
    }

    if (comm->stream_comm_type == MPIR_STREAM_COMM_SINGLE) {
        int vci_src = comm->stream_comm.single.vci_table[rreq->status.MPI_SOURCE];
        int vci_dst = comm->stream_comm.single.vci_table[comm->rank];
        /* if both are MPIX_STREAM_NULL, the vcis are implicit */
        if (vci_src != 0 || vci_dst != 0) {
            MPIDI_OFI_REQUEST(rreq, vci_remote) = vci_src;
        }
    } else {
        int src_rank, vci_src;
        MPIDI_OFI_multiplex_decode_source(rreq->status.MPI_SOURCE, &src_rank, &vci_src);
        rreq->status.MPI_SOURCE = src_rank;
        MPIDI_OFI_REQUEST(rreq, vci_remote) = vci_src;
    }
}

MPL_STATIC_INLINE_PREFIX MPIR_Request *MPIDI_OFI_context_to_request(void *context)
{
    char *base = (char *) context;
    return (MPIR_Request *) MPL_container_of(base, MPIR_Request, dev.ch4.netmod);
}

struct MPIDI_OFI_contig_blocks_params {
    size_t max_pipe;
    MPI_Aint count;
    MPI_Aint last_loc;
    MPI_Aint start_loc;
    size_t last_chunk;
};

/* Calculate the index of the NIC used to send a message from sender_rank to receiver_rank
 *
 * comm - The communicator used to send the message.
 * ctxid_in_effect - The context ID that will be used to send the message.
 *                   On the sender side, this should be comm->context_id.
 *                   On the receiver side, this should be comm->recvcontext_id.
 * receiver_rank - The rank of the receiving process.
 * tag - The tag of the message being sent.
 */
MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_multx_sender_nic_index(MPIR_Comm * comm,
                                                              int ctxid_in_effect,
                                                              int sender_rank, int receiver_rank,
                                                              int tag)
{
    int nic_idx = 0;

    if (MPIDI_OFI_COMM(comm).pref_nic) {
        nic_idx = MPIDI_OFI_COMM(comm).pref_nic[sender_rank];
    } else if (MPIDI_OFI_COMM(comm).enable_hashing) {
        /* TODO - We should use the per-communicator value for the maximum number of NICs in this
         *        calculation once we have a per-communicator value for it. */
        nic_idx = ((unsigned int) (MPIR_CONTEXT_READ_FIELD(PREFIX, ctxid_in_effect) +
                                   receiver_rank + tag)) % MPIDI_OFI_global.num_nics;
    }

    return nic_idx;
}

/* Calculate the index of the NIC used to receive a message from sender_rank at receiver_rank
 *
 * comm - The communicator used to receive the message.
 * ctxid_in_effect - The context ID that will be used to receive the message.
 *                   On the sender side, this should be comm->context_id.
 *                   On the receiver side, this should be comm->recvcontext_id.
 * sender_rank - The rank of the sending process.
 * tag - The tag of the message being sent.
 */
MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_multx_receiver_nic_index(MPIR_Comm * comm,
                                                                int ctxid_in_effect,
                                                                int sender_rank, int receiver_rank,
                                                                int tag)
{
    int nic_idx = 0;

    if (MPIDI_OFI_COMM(comm).pref_nic) {
        nic_idx = MPIDI_OFI_COMM(comm).pref_nic[receiver_rank];
    } else if (MPIDI_OFI_COMM(comm).enable_hashing) {
        /* TODO - We should use the per-communicator value for the maximum number of NICs in this
         *        calculation once we have a per-communicator value for it. */
        nic_idx = ((unsigned int) (MPIR_CONTEXT_READ_FIELD(PREFIX, ctxid_in_effect) +
                                   sender_rank + tag)) % MPIDI_OFI_global.num_nics;
    }

    return nic_idx;
}

/* cq buffering routines --
 * in particular, when we encounter EAGAIN error during progress, such as during
 * active message handling, recursively calling progress may result in unpredictable
 * behaviors (e.g. stack overflow). Thus we need use the cq buffering to avoid
 * process further cq entries during (am-related) calls.
 */

/* local macros to make the code cleaner */
#define CQ_S_LIST MPIDI_OFI_global.per_vci[vci].cq_buffered_static_list
#define CQ_S_HEAD MPIDI_OFI_global.per_vci[vci].cq_buffered_static_head
#define CQ_S_TAIL MPIDI_OFI_global.per_vci[vci].cq_buffered_static_tail
#define CQ_D_HEAD MPIDI_OFI_global.per_vci[vci].cq_buffered_dynamic_head
#define CQ_D_TAIL MPIDI_OFI_global.per_vci[vci].cq_buffered_dynamic_tail

MPL_STATIC_INLINE_PREFIX bool MPIDI_OFI_has_cq_buffered(int vci)
{
    return (CQ_S_HEAD != CQ_S_TAIL) || (CQ_D_HEAD != NULL);
}

MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_progress_do_queue(int vci)
{
    int mpi_errno = MPI_SUCCESS;
    ssize_t ret = 0;
    struct fi_cq_tagged_entry cq_entry;
    MPIR_FUNC_ENTER;

    /* Caller must hold MPIDI_OFI_THREAD_FI_MUTEX */

    for (int nic = 0; nic < MPIDI_OFI_global.num_nics; nic++) {
        int ctx_idx = MPIDI_OFI_get_ctx_index(vci, nic);
        ret = fi_cq_read(MPIDI_OFI_global.ctx[ctx_idx].cq, &cq_entry, 1);

        if (unlikely(ret == -FI_EAGAIN))
            goto fn_exit;

        if (ret < 0) {
            mpi_errno = MPIDI_OFI_handle_cq_error(vci, nic, ret);
            goto fn_fail;
        }

        /* If the statically allocated buffered list is full or we've already
         * started using the dynamic list, continue using it. */
        if (((CQ_S_HEAD + 1) % MPIDI_OFI_NUM_CQ_BUFFERED == CQ_S_TAIL) || (CQ_D_HEAD != NULL)) {
            MPIDI_OFI_cq_list_t *list_entry =
                (MPIDI_OFI_cq_list_t *) MPL_malloc(sizeof(MPIDI_OFI_cq_list_t), MPL_MEM_BUFFER);
            MPIR_Assert(list_entry);
            list_entry->cq_entry = cq_entry;
            LL_APPEND(CQ_D_HEAD, CQ_D_TAIL, list_entry);
        } else {
            CQ_S_LIST[CQ_S_HEAD] = cq_entry;
            CQ_S_HEAD = (CQ_S_HEAD + 1) % MPIDI_OFI_NUM_CQ_BUFFERED;
        }
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_get_buffered(int vci, struct fi_cq_tagged_entry *wc)
{
    int num = 0;

    while (num < MPIDI_OFI_NUM_CQ_ENTRIES) {
        /* If the static list isn't empty, do so first */
        if (CQ_S_HEAD != CQ_S_TAIL) {
            wc[num] = CQ_S_LIST[CQ_S_TAIL];
            CQ_S_TAIL = (CQ_S_TAIL + 1) % MPIDI_OFI_NUM_CQ_BUFFERED;
        }
        /* If there's anything in the dynamic list, it goes second. */
        else if (CQ_D_HEAD != NULL) {
            MPIDI_OFI_cq_list_t *cq_list_entry = CQ_D_HEAD;
            LL_DELETE(CQ_D_HEAD, CQ_D_TAIL, cq_list_entry);
            wc[num] = cq_list_entry->cq_entry;
            MPL_free(cq_list_entry);
        } else {
            break;
        }

        num++;
    }

    return num;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_register_memory(char *send_buf, size_t data_sz,
                                                       MPL_pointer_attr_t * attr, int ctx_idx,
                                                       uint64_t rkey, struct fid_mr **mr)
{
    struct fi_mr_attr mr_attr = { 0 };
    struct iovec iov;
    int mpi_errno = MPI_SUCCESS;

    MPIR_FUNC_ENTER;

    iov.iov_base = send_buf;
    iov.iov_len = data_sz;
    mr_attr.mr_iov = &iov;
    mr_attr.iov_count = 1;
    mr_attr.access = FI_REMOTE_READ | FI_REMOTE_WRITE;
    mr_attr.requested_key = rkey;
    mr_attr.offset = 0;
    mr_attr.context = NULL;
    if (MPL_gpu_attr_is_dev(attr)) {
#ifdef MPL_HAVE_CUDA
        mr_attr.iface = FI_HMEM_CUDA;
        mr_attr.device.cuda = MPL_gpu_get_dev_id_from_attr(attr);
#elif defined MPL_HAVE_ZE
        /* OFI does not support tiles yet, need to pass the root device. */
        mr_attr.iface = FI_HMEM_ZE;
        mr_attr.device.ze = MPL_gpu_get_root_device(MPL_gpu_get_dev_id_from_attr(attr));
#elif defined MPL_HAVE_HIP && \
    FI_VERSION_GE(FI_VERSION(FI_MAJOR_VERSION, FI_MINOR_VERSION), FI_VERSION(2, 5))
        mr_attr.iface = FI_HMEM_ROCR;
        mr_attr.device.rocr = MPL_gpu_get_dev_id_from_attr(attr);
#else
        mr_attr.iface = FI_HMEM_SYSTEM;
#endif
    } else {
        mr_attr.iface = FI_HMEM_SYSTEM;
    }
    MPIDI_OFI_CALL(fi_mr_regattr
                   (MPIDI_OFI_global.ctx[ctx_idx].domain, &mr_attr, 0, mr), mr_regattr);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;

  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX void MPIDI_OFI_register_am_bufs(void)
{
    if (!MPIDI_OFI_global.am_bufs_registered) {
        for (int i = 0; i < MPIDI_OFI_global.num_vcis; i++) {
            MPIR_gpu_register_host(MPIDI_OFI_global.per_vci[i].am_bufs,
                                   (MPI_Aint) MPIDI_OFI_AM_BUFF_SZ * MPIDI_OFI_NUM_AM_BUFFERS);
        }
        MPIDI_OFI_global.am_bufs_registered = true;
    }
}

MPL_STATIC_INLINE_PREFIX void MPIDI_OFI_unregister_am_bufs(void)
{
    if (MPIDI_OFI_global.am_bufs_registered) {
        for (int i = 0; i < MPIDI_OFI_global.num_vcis; i++) {
            MPIR_gpu_unregister_host(MPIDI_OFI_global.per_vci[i].am_bufs);
        }
        MPIDI_OFI_global.am_bufs_registered = false;
    }
}

/* A datatype at MPI_BOTTOM holds absolute addresses that can be in both device and host memory,
 * and the query at true_lb only sees the first block. Since the iov path passes every address to
 * the provider, check each block. Packing handles such a datatype block by block. */
MPL_STATIC_INLINE_PREFIX bool MPIDI_OFI_bottom_has_gpu(const void *buf, MPI_Aint count,
                                                       MPI_Datatype datatype, MPI_Aint num_contig)
{
    if (!MPIR_ENABLE_GPU || buf != MPI_BOTTOM) {
        return false;
    }

    struct iovec *iovs = MPL_malloc(num_contig * sizeof(struct iovec), MPL_MEM_BUFFER);
    MPIR_Assertp(iovs);

    MPI_Aint actual_iov_len;
    MPIR_Typerep_to_iov_offset(buf, count, datatype, 0, iovs, num_contig, &actual_iov_len);

    bool has_gpu = false;
    for (MPI_Aint i = 0; i < actual_iov_len; i++) {
        if (!MPIR_GPU_query_pointer_is_host(iovs[i].iov_base)) {
            has_gpu = true;
            MPIDI_OFI_register_am_bufs();
            break;
        }
    }

    MPL_free(iovs);
    return has_gpu;
}

MPL_STATIC_INLINE_PREFIX void MPIDI_OFI_gpu_rma_register(const void *buffer, size_t size,
                                                         MPL_pointer_attr_t * attr, MPIR_Win * win,
                                                         int nic, void **desc)
{
    int mpi_errno = MPI_SUCCESS;
    struct fid_mr *mr = NULL;
    MPL_pointer_attr_t attr_tmp;

    *desc = NULL;

    int ctx_idx = MPIDI_OFI_get_ctx_index(MPIDI_WIN(win, am_vci), nic);
    if (!attr) {
        MPIR_GPU_query_pointer_attr(buffer, &attr_tmp);
        attr = &attr_tmp;
    }
    if (MPIDI_OFI_ENABLE_HMEM && MPIDI_OFI_ENABLE_MR_HMEM && MPL_gpu_attr_is_dev(attr)) {
        mpi_errno = MPIDI_OFI_register_memory_and_bind((char *) buffer, size, attr, ctx_idx, &mr);
        MPIR_Assert(mpi_errno == MPI_SUCCESS);
        if (mr != NULL) {
            *desc = fi_mr_desc(mr);
            MPIDI_OFI_mr_queue_t *elt = MPL_malloc(sizeof(MPIDI_OFI_mr_queue_t), MPL_MEM_OTHER);
            MPIR_ERR_CHKANDJUMP(!elt, mpi_errno, MPI_ERR_OTHER, "**nomem");

            elt->mr = mr;
            LL_APPEND(MPIDI_OFI_WIN(win).pending_mr_queue.head,
                      MPIDI_OFI_WIN(win).pending_mr_queue.tail, elt);
        }
    }

    return;
  fn_fail:
    MPIR_Assertp(mpi_errno == MPI_SUCCESS);
}

#undef CQ_S_LIST
#undef CQ_S_HEAD
#undef CQ_S_TAIL
#undef CQ_D_HEAD
#undef CQ_D_TAIL

MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_gpu_malloc_pack_buffer(void **ptr, size_t pack_size)
{
    if (MPIDI_OFI_ENABLE_HMEM) {
        return MPL_gpu_malloc_host(ptr, pack_size);
    } else {
#ifdef MPL_DEFINE_ALIGNED_ALLOC
        *ptr = MPL_aligned_alloc(256, pack_size, MPL_MEM_BUFFER);
#else
        *ptr = MPL_malloc(pack_size, MPL_MEM_BUFFER);
#endif
        return 0;
    }
}

MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_gpu_free_pack_buffer(void *ptr)
{
    if (MPIDI_OFI_ENABLE_HMEM) {
        return MPL_gpu_free_host(ptr);
    } else {
        MPL_free(ptr);
        return 0;
    }
}

/* For a staging copy between a device buffer and a host pack buffer that is small
 * enough for a fast (CPU) copy, replace the device buffer with its cached host mmap.
 * The attr type becomes MPL_GPU_POINTER_DEV_MMAP, so MPIR_Localcopy_gpu copies
 * directly instead of mmapping and unmapping the whole allocation on every call.
 * buf and attr are left unchanged if the cache is not used. */
MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_gpu_mmap_cached(void **buf, MPI_Datatype datatype,
                                                       MPI_Aint copy_sz, MPL_pointer_attr_t * attr,
                                                       MPI_Aint threshold)
{
    int mpi_errno = MPI_SUCCESS;
#ifdef MPL_HAVE_ZE
    /* MPIR_CVAR_GPU_FAST_COPY_MAX_SIZE is the ceiling of the direction thresholds */
    threshold = MPL_MIN(threshold, MPIR_CVAR_GPU_FAST_COPY_MAX_SIZE);
    if (!MPIR_CVAR_CH4_OFI_GPU_MMAP_CACHE || !MPL_gpu_attr_is_dev(attr) ||
        copy_sz == 0 || copy_sz > threshold) {
        goto fn_exit;
    }

    bool dt_contig;
    MPI_Aint true_lb;
    MPIDI_Datatype_check_contig_lb(datatype, dt_contig, true_lb);
    if (!dt_contig) {
        goto fn_exit;
    }

    void *dev_ptr = MPIR_get_contig_ptr(*buf, true_lb);
    void *host_ptr;
    mpi_errno = MPIDU_gpu_cache_local_mmap(dev_ptr, attr, &host_ptr);
    MPIR_ERR_CHECK(mpi_errno);
    if (host_ptr != dev_ptr) {
        /* MPIR_Localcopy_gpu adds true_lb back */
        *buf = (char *) host_ptr - true_lb;
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
#else
    return mpi_errno;
#endif
}

MPL_STATIC_INLINE_PREFIX MPL_gpu_engine_type_t MPIDI_OFI_gpu_get_send_engine_type(void)
{
    if (MPIR_CVAR_CH4_OFI_GPU_SEND_ENGINE_TYPE == MPIR_CVAR_CH4_OFI_GPU_SEND_ENGINE_TYPE_compute) {
        return MPL_GPU_ENGINE_TYPE_COMPUTE;
    } else if (MPIR_CVAR_CH4_OFI_GPU_SEND_ENGINE_TYPE ==
               MPIR_CVAR_CH4_OFI_GPU_SEND_ENGINE_TYPE_copy_high_bandwidth) {
        return MPL_GPU_ENGINE_TYPE_COPY_HIGH_BANDWIDTH;
    } else if (MPIR_CVAR_CH4_OFI_GPU_SEND_ENGINE_TYPE ==
               MPIR_CVAR_CH4_OFI_GPU_SEND_ENGINE_TYPE_copy_low_latency) {
        return MPL_GPU_ENGINE_TYPE_COPY_LOW_LATENCY;
    } else {
        return MPL_GPU_ENGINE_TYPE_LAST;
    }
}

MPL_STATIC_INLINE_PREFIX MPL_gpu_engine_type_t MPIDI_OFI_gpu_get_recv_engine_type(void)
{
    if (MPIR_CVAR_CH4_OFI_GPU_RECEIVE_ENGINE_TYPE ==
        MPIR_CVAR_CH4_OFI_GPU_RECEIVE_ENGINE_TYPE_compute) {
        return MPL_GPU_ENGINE_TYPE_COMPUTE;
    } else if (MPIR_CVAR_CH4_OFI_GPU_RECEIVE_ENGINE_TYPE ==
               MPIR_CVAR_CH4_OFI_GPU_RECEIVE_ENGINE_TYPE_copy_high_bandwidth) {
        return MPL_GPU_ENGINE_TYPE_COPY_HIGH_BANDWIDTH;
    } else if (MPIR_CVAR_CH4_OFI_GPU_RECEIVE_ENGINE_TYPE ==
               MPIR_CVAR_CH4_OFI_GPU_RECEIVE_ENGINE_TYPE_copy_low_latency) {
        return MPL_GPU_ENGINE_TYPE_COPY_LOW_LATENCY;
    } else {
        return MPL_GPU_ENGINE_TYPE_LAST;
    }
}

/* emulated inject.
 * * If msg_hdrp is not NULL, it is a am header, match_bits is ignored.
 * * If msg_hdrp is NULL, it is a tagged send.
 */
MPL_STATIC_INLINE_PREFIX int MPIDI_OFI_do_emulated_inject(fi_addr_t addr,
                                                          const MPIDI_OFI_am_header_t * msg_hdrp,
                                                          const void *am_hdr, size_t am_hdr_sz,
                                                          int nic, int vci, uint64_t match_bits)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Request *sreq;
    char *ibuf;
    size_t len;
    int ctx_idx = MPIDI_OFI_get_ctx_index(vci, nic);

    MPIDI_CH4_REQUEST_CREATE(sreq, MPIR_REQUEST_KIND__SEND, vci, 1);
    MPIR_ERR_CHKANDSTMT((sreq) == NULL, mpi_errno, MPIX_ERR_NOREQ, goto fn_fail, "**nomemreq");

    if (msg_hdrp) {
        len = am_hdr_sz + sizeof(*msg_hdrp);
        ibuf = (char *) MPL_malloc(len, MPL_MEM_BUFFER);
        MPIR_Assert(ibuf);
        memcpy(ibuf, msg_hdrp, sizeof(*msg_hdrp));
        memcpy(ibuf + sizeof(*msg_hdrp), am_hdr, am_hdr_sz);
    } else {
        len = am_hdr_sz;
        ibuf = (char *) MPL_malloc(len, MPL_MEM_BUFFER);
        MPIR_Assert(ibuf);
        memcpy(ibuf, am_hdr, am_hdr_sz);
    }

    MPIDI_OFI_REQUEST(sreq, event_id) = MPIDI_OFI_EVENT_INJECT_EMU;
    MPIDI_OFI_REQUEST(sreq, util.inject_buf) = ibuf;
    MPIDI_OFI_global.per_vci[vci].am_inflight_inject_emus += 1;

    if (msg_hdrp) {
        MPIDI_OFI_CALL_RETRY_AM(fi_send(MPIDI_OFI_global.ctx[ctx_idx].tx, ibuf, len, NULL,
                                        addr, &(MPIDI_OFI_REQUEST(sreq, context))),
                                vci, NULL, send);
    } else {
        MPIDI_OFI_CALL_RETRY_AM(fi_tsend(MPIDI_OFI_global.ctx[ctx_idx].tx, ibuf, len, NULL,
                                         addr, match_bits, &(MPIDI_OFI_REQUEST(sreq, context))),
                                vci, NULL, send);
    }
  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

#endif /* OFI_IMPL_H_INCLUDED */
