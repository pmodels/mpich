/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "ipc_pre.h"
#include "ipc_types.h"
#include "ipc_p2p.h"

/* NOTE: MPIDI_IPC_hdr defined in ipc_types.h */

/* used in MPIDI_IPC_do_cts, MPIDI_IPC_rndv_cb and MPIDI_IPC_write_target_msg_cb */
typedef struct MPIDI_IPC_write {
    MPIDI_IPCI_type_t ipc_type;
    MPIR_Request *sreq;
    MPIR_Request *rreq;
} MPIDI_IPC_write_t;

/* used in MPIDI_IPC_complete and MPIDI_IPC_ack_target_msg_cb */
typedef struct MPIDI_IPC_ack {
    MPIDI_IPCI_type_t ipc_type;
    MPIR_Request *req_ptr;
} MPIDI_IPC_ack_t;

/* used in MPIDI_IPC_send_mapaddr and MPIDI_IPC_mapaddr_target_msg_cb */
typedef struct MPIDI_IPC_mapaddr {
    MPIDI_IPCI_type_t ipc_type;
    int mapped_lrank;           /* The node-local rank for the mapped address */
    void *base_addr;
    MPL_gpu_map_t map;
} MPIDI_IPC_mapaddr_t;

/* used in MPIDI_IPC_send_unmap and MPIDI_IPC_unmap_target_msg_cb */
typedef struct MPIDI_IPC_unmap {
    MPIDI_IPCI_type_t ipc_type;
    MPL_gpu_map_t map;
} MPIDI_IPC_unmap_t;

int MPIDI_IPC_ack_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                uint32_t attr, MPIR_Request ** req)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_IPC_ack_t *hdr = am_hdr;

    MPIR_FUNC_ENTER;

    if (attr & MPIDIG_AM_ATTR__IS_ASYNC) {
        *req = NULL;
    }
#ifdef MPIDI_CH4_SHM_ENABLE_GPU
    /* cleanup any GPU resources created as part of the IPC */
    if (MPIDI_SHM_REQUEST(hdr->req_ptr, ipc.ipc_type) == MPIDI_IPCI_TYPE__GPU) {
        mpi_errno = MPIDI_GPU_ipc_handle_complete(hdr->req_ptr);
        MPIR_ERR_CHECK(mpi_errno);
    }
#endif

    if (hdr->req_ptr->kind == MPIR_REQUEST_KIND__SEND) {
        MPIR_Request *sreq = hdr->req_ptr;
        MPIR_Datatype_release_if_not_builtin(MPIDIG_REQUEST(sreq, datatype));
        mpi_errno = MPID_Request_complete(sreq);
        MPIR_ERR_CHECK(mpi_errno);
    } else {
        MPIR_Request *rreq = hdr->req_ptr;
        mpi_errno = MPIDIG_REQUEST(rreq, req->target_cmpl_cb) (rreq);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_IPC_write_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                  uint32_t attr, MPIR_Request ** req)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_IPC_write_t *hdr = am_hdr;
    MPIR_FUNC_ENTER;

    if (attr & MPIDIG_AM_ATTR__IS_ASYNC) {
        *req = NULL;
    }

    MPIR_Request *sreq = hdr->sreq;
    MPIDIG_REQUEST(sreq, u.ipc.peer_req) = hdr->rreq;
    if (MPIDI_SHM_REQUEST(sreq, ipc.ipc_type) == MPIDI_IPCI_TYPE__NONE) {
        /* convert the request for ipc */
        MPIDIG_REQUEST(sreq, u.ipc.peer_rank) = MPIDIG_REQUEST(sreq, u.send.dest);
        MPIDIG_REQUEST(sreq, u.ipc.peer_req) = hdr->rreq;
        MPIDIG_REQUEST(sreq, u.ipc.src_dt_ptr) = NULL;
    }
    /* ipc write only for gpu, for now */
    MPIR_Assert(hdr->ipc_type == MPIDI_IPCI_TYPE__GPU || hdr->ipc_type == MPIDI_IPCI_TYPE__DIRECT);
#ifdef MPIDI_CH4_SHM_ENABLE_GPU
    void *ipc_hdr = hdr + 1;
    mpi_errno = MPIDI_GPU_write_data_async(ipc_hdr, sreq);
#endif
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* If the IPC handle/map are cached, target will notify sender mapped address */
int MPIDI_IPC_mapaddr_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                    uint32_t attr, MPIR_Request ** req)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

#ifdef MPIDI_CH4_SHM_ENABLE_GPU
    MPIDI_IPC_mapaddr_t *hdr = am_hdr;
    /* only for gpu, for now */
    MPIR_Assert(hdr->ipc_type == MPIDI_IPCI_TYPE__GPU);
    mpi_errno = MPIDI_GPU_ipc_cache_map_addr(hdr->base_addr, hdr->map, hdr->mapped_lrank);
#endif
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* If the IPC handle/map are cached, sender will notify target when to unmap */
int MPIDI_IPC_unmap_target_msg_cb(void *am_hdr, void *data, MPI_Aint in_data_sz,
                                  uint32_t attr, MPIR_Request ** req)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

#ifdef MPIDI_CH4_SHM_ENABLE_GPU
    MPIDI_IPC_unmap_t *hdr = am_hdr;
    /* only for gpu, for now */
    MPIR_Assert(hdr->ipc_type == MPIDI_IPCI_TYPE__GPU);
    mpi_errno = MPIDI_GPU_ipc_handle_unmap_base(&hdr->map);
#endif
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Maintain a single cache at origin (sender) side and use AM to synchronize with target.
 * Note: until we decide to use per-vci cache, use vci 0. That means:
 *   * in case vci != 0, we need also lock vci 0 before we update cache.
 */

/* Receiver tells sender: "I mapped your base_addr at mapped_addr" */
int MPIDI_IPC_send_mapaddr(MPIR_Comm * comm, int rank, int local_vci, int remote_vci,
                           int ipc_type, void *base_addr, MPL_gpu_map_t map)
{
    int mpi_errno = MPI_SUCCESS;

    MPIR_Assert(ipc_type == MPIDI_IPCI_TYPE__GPU);

    MPIDI_IPC_mapaddr_t am_hdr;
    am_hdr.ipc_type = ipc_type;
    am_hdr.mapped_lrank = MPIR_Process.local_rank;
    am_hdr.base_addr = base_addr;
    am_hdr.map = map;

    CH4_CALL(am_send_hdr(rank, comm, MPIDI_IPC_MAPADDR,
                         &am_hdr, sizeof(am_hdr), local_vci, remote_vci), 1, mpi_errno);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Sender tells target: "Please unmap this address" */
int MPIDI_IPC_send_unmap(MPIR_Comm * comm, int rank, int local_vci, int remote_vci,
                         int ipc_type, MPL_gpu_map_t map)
{
    int mpi_errno = MPI_SUCCESS;

    MPIR_Assert(ipc_type == MPIDI_IPCI_TYPE__GPU);

    MPIDI_IPC_unmap_t am_hdr;
    am_hdr.ipc_type = ipc_type;
    am_hdr.map = map;

    CH4_CALL(am_send_hdr(rank, comm, MPIDI_IPC_UNMAP,
                         &am_hdr, sizeof(am_hdr), local_vci, remote_vci), 1, mpi_errno);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static int reply_ipc_write(MPIDI_IPCI_ipc_attr_t * ipc_attr, MPI_Aint count, MPI_Datatype datatype,
                           MPIR_Request * rreq)
{
    int mpi_errno = MPI_SUCCESS;

    int peer_rank = MPIDIG_REQUEST(rreq, u.ipc.peer_rank);
    /* In case we manage cache for remote processes (e.g. GPU), pass in remote_lrank */
    int remote_lrank = MPIDI_SHM_global.local_ranks[MPIDIU_get_grank(peer_rank, rreq->comm)];

    /* set ipc_type in request so MPIDI_GPU_ipc_handle_complete gets called at the end */
    MPIDI_SHM_REQUEST(rreq, ipc.ipc_type) = ipc_attr->ipc_type;

    void *hdr = NULL;
    MPI_Aint hdr_sz;
    mpi_errno = MPIDI_IPCI_prepare_ipc_hdr(ipc_attr, count, datatype, sizeof(MPIDI_IPC_write_t),
                                           rreq, remote_lrank, &hdr, &hdr_sz);
    MPIR_ERR_CHECK(mpi_errno);
    MPIDI_IPC_write_t *am_hdr = hdr;
    am_hdr->ipc_type = ipc_attr->ipc_type;
    am_hdr->sreq = MPIDIG_REQUEST(rreq, u.ipc.peer_req);
    am_hdr->rreq = rreq;

    int local_vci = MPIDIG_REQUEST(rreq, req->local_vci);
    int remote_vci = MPIDIG_REQUEST(rreq, req->remote_vci);
    CH4_CALL(am_send_hdr(peer_rank, rreq->comm, MPIDI_IPC_WRITE,
                         hdr, hdr_sz, local_vci, remote_vci), 1, mpi_errno);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPL_free(hdr);
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_IPC_rndv_cb(MPIR_Request * rreq)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    MPI_Aint src_data_sz = MPIDIG_recv_in_data_sz(rreq);
    MPIDI_IPC_hdr *ipc_hdr = MPIDIG_REQUEST(rreq, rndv_hdr);
    uintptr_t data_sz, recv_data_sz;
    bool is_async_copy = false;
    bool do_ipc_write = false;

    MPIDI_Datatype_check_size(MPIDIG_REQUEST(rreq, datatype), MPIDIG_REQUEST(rreq, count), data_sz);

    /* Data truncation checking */
    recv_data_sz = MPL_MIN(src_data_sz, data_sz);
    if (src_data_sz > data_sz)
        rreq->status.MPI_ERROR = MPI_ERR_TRUNCATE;

    /* Set receive status. NOTE: MPI_SOURCE/TAG already set at time of matching */
    MPIR_STATUS_SET_COUNT(rreq->status, recv_data_sz);

    /* initialize the ipc fields */
    MPIDIG_REQUEST(rreq, u.ipc.peer_rank) = rreq->status.MPI_SOURCE;
    MPIDIG_REQUEST(rreq, u.ipc.peer_req) = MPIDIG_REQUEST(rreq, req->rreq.peer_req_ptr);
    MPIDIG_REQUEST(rreq, u.ipc.src_dt_ptr) = NULL;

    bool need_pack = false;
    if (ipc_hdr->ipc_type != MPIDI_IPCI_TYPE__GPU && ipc_hdr->ipc_type != MPIDI_IPCI_TYPE__DIRECT) {
        void *buf = MPIDIG_REQUEST(rreq, buffer);
        MPI_Aint count = MPIDIG_REQUEST(rreq, count);
        MPI_Datatype datatype = MPIDIG_REQUEST(rreq, datatype);

        /* check if we should do recv-side ipc */
        MPIDI_IPCI_ipc_attr_t ipc_attr;
        mpi_errno = MPIDI_IPCI_get_ipc_attr(buf, count, datatype,
                                            sizeof(MPIDI_IPC_write_t), &ipc_attr);
        MPIR_ERR_CHECK(mpi_errno);
        if (ipc_attr.ipc_type == MPIDI_IPCI_TYPE__GPU) {
            do_ipc_write = true;
            mpi_errno = reply_ipc_write(&ipc_attr, count, datatype, rreq);
            MPIR_ERR_CHECK(mpi_errno);
            goto fn_exit;
        } else if (ipc_attr.ipc_type == MPIDI_IPCI_TYPE__SKIP) {
            need_pack = true;
        }
    }
    /* attach remote buffer */
    switch (ipc_hdr->ipc_type) {
#ifdef MPIDI_CH4_SHM_ENABLE_XPMEM
        case MPIDI_IPCI_TYPE__XPMEM:
            {
                void *src_buf = NULL;
                /* map */
                mpi_errno = MPIDI_XPMEM_ipc_handle_map(ipc_hdr->ipc_handle.xpmem, &src_buf);
                MPIR_ERR_CHECK(mpi_errno);
                /* copy */
                if (ipc_hdr->is_contig && src_data_sz <= data_sz &&
                    MPIR_Copy_engine_is_eligible(src_data_sz)) {
                    MPIR_gpu_req areq;
                    mpi_errno = MPIR_Ilocalcopy(src_buf, src_data_sz, MPIR_BYTE_INTERNAL,
                                                MPIDIG_REQUEST(rreq, buffer),
                                                MPIDIG_REQUEST(rreq, count),
                                                MPIDIG_REQUEST(rreq, datatype), &areq);
                    MPIR_ERR_CHECK(mpi_errno);
                    if (areq.type != MPIR_NULL_REQUEST) {
                        is_async_copy = true;
                        mpi_errno = MPIDI_IPCI_async_start(rreq, ipc_hdr->ipc_type, &areq);
                        MPIR_ERR_CHECK(mpi_errno);
                    }
                } else {
                    mpi_errno = MPIDI_IPCI_copy_data(ipc_hdr, rreq, src_buf, src_data_sz);
                    MPIR_ERR_CHECK(mpi_errno);
                }
                /* skip unmap */
            }
            break;
#endif
#ifdef MPIDI_CH4_SHM_ENABLE_CMA
        case MPIDI_IPCI_TYPE__CMA:
            mpi_errno = MPIDI_CMA_copy_data(ipc_hdr, rreq, src_data_sz, need_pack);
            MPIR_ERR_CHECK(mpi_errno);
            break;
#endif
#ifdef MPIDI_CH4_SHM_ENABLE_GPU
        case MPIDI_IPCI_TYPE__GPU:
        case MPIDI_IPCI_TYPE__DIRECT:
            is_async_copy = true;
            mpi_errno = MPIDI_GPU_copy_data_async(ipc_hdr, rreq, src_data_sz);
            MPIR_ERR_CHECK(mpi_errno);
            break;
#endif
        case MPIDI_IPCI_TYPE__NONE:
            break;
        default:
            MPIR_Assert(0);
    }

    IPC_TRACE("handle_lmt_recv: handle matched rreq %p [source %d, tag %d, "
              " context_id 0x%x], copy dst %p, bytes %ld\n", rreq,
              rreq->status.MPI_SOURCE, rreq->status.MPI_TAG,
              MPIDIG_REQUEST(rreq, u.recv.context_id), (char *) MPIDIG_REQUEST(rreq, buffer),
              recv_data_sz);

  fn_exit:
    if (!do_ipc_write && !is_async_copy) {
        mpi_errno = MPIDI_IPC_complete(rreq, ipc_hdr->ipc_type);
    }
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    /* Need to send ack and complete the request so we don't block sender and receiver */
    if (!rreq->status.MPI_ERROR) {
        is_async_copy = false;
        rreq->status.MPI_ERROR = mpi_errno;
    }
    goto fn_exit;
}

/* similar to MPIDIG_do_cts, but allow the possibility of an IPC write protocol */
int MPIDI_IPC_do_cts(MPIR_Request * rreq)
{
    int mpi_errno = MPI_SUCCESS;

    /* check ipc_attr and do IPC write if possible */
    void *buf = MPIDIG_REQUEST(rreq, buffer);
    MPI_Aint count = MPIDIG_REQUEST(rreq, count);
    MPI_Datatype datatype = MPIDIG_REQUEST(rreq, datatype);

    MPIDI_IPCI_ipc_attr_t ipc_attr;
    mpi_errno = MPIDI_IPCI_get_ipc_attr(buf, count, datatype, sizeof(MPIDI_IPC_write_t), &ipc_attr);
    MPIR_ERR_CHECK(mpi_errno);

    if (ipc_attr.ipc_type == MPIDI_IPCI_TYPE__GPU) {
        /* initialize the ipc fields */
        MPIDIG_REQUEST(rreq, u.ipc.peer_rank) = rreq->status.MPI_SOURCE;
        MPIDIG_REQUEST(rreq, u.ipc.peer_req) = MPIDIG_REQUEST(rreq, req->rreq.peer_req_ptr);
        MPIDIG_REQUEST(rreq, u.ipc.src_dt_ptr) = NULL;

        /* IPC write */
        mpi_errno = reply_ipc_write(&ipc_attr, count, datatype, rreq);
        MPIR_ERR_CHECK(mpi_errno);
        goto fn_exit;
    }

    /* generic rndv, same as MPIDIG_do_cts */
    int local_vci = MPIDIG_REQUEST(rreq, req->local_vci);
    int remote_vci = MPIDIG_REQUEST(rreq, req->remote_vci);
    int source_rank = rreq->status.MPI_SOURCE;

    MPIDIG_send_cts_msg_t am_hdr;
    am_hdr.sreq_ptr = (MPIDIG_REQUEST(rreq, req->rreq.peer_req_ptr));
    am_hdr.rreq_ptr = rreq;
    am_hdr.tag = -1;
    MPIR_Assert((void *) am_hdr.sreq_ptr != NULL);

    CH4_CALL(am_send_hdr_reply(rreq->comm, source_rank, MPIDIG_SEND_CTS,
                               &am_hdr, sizeof(am_hdr), local_vci, remote_vci),
             MPIDI_REQUEST(rreq, is_local), mpi_errno);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_IPC_complete(MPIR_Request * req, MPIDI_IPCI_type_t ipc_type)
{
    int mpi_errno = MPI_SUCCESS;

    MPIDI_IPC_ack_t am_hdr;
    am_hdr.ipc_type = ipc_type;
    am_hdr.req_ptr = MPIDIG_REQUEST(req, u.ipc.peer_req);

    int peer_rank = MPIDIG_REQUEST(req, u.ipc.peer_rank);
    int local_vci = MPIDIG_REQUEST(req, req->local_vci);
    int remote_vci = MPIDIG_REQUEST(req, req->remote_vci);
    CH4_CALL(am_send_hdr(peer_rank, req->comm, MPIDI_IPC_ACK,
                         &am_hdr, sizeof(am_hdr), local_vci, remote_vci), 1, mpi_errno);
    MPIR_ERR_CHECK(mpi_errno);

    if (MPIDIG_REQUEST(req, u.ipc.src_dt_ptr)) {
        MPIR_Datatype_free(MPIDIG_REQUEST(req, u.ipc.src_dt_ptr));
    }
#ifdef MPIDI_CH4_SHM_ENABLE_GPU
    if (ipc_type == MPIDI_IPCI_TYPE__GPU) {
        mpi_errno = MPIDI_GPU_ipc_map_complete(req);
        MPIR_Assert(mpi_errno == MPI_SUCCESS);
        MPIR_ERR_CHECK(mpi_errno);
    }
#endif

    /* send/recv complete */
    if (req->kind == MPIR_REQUEST_KIND__RECV) {
        mpi_errno = MPIDIG_REQUEST(req, req->target_cmpl_cb) (req);
        MPIR_ERR_CHECK(mpi_errno);
    } else {
        MPIR_Datatype_release_if_not_builtin(MPIDIG_REQUEST(req, datatype));
        mpi_errno = MPID_Request_complete(req);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* nonblocking IPCI_copy_data via MPIX_Async */
struct ipc_async {
    MPIR_Request *req;
    MPIDI_IPCI_type_t ipc_type;
    /* async handle */
    MPIR_gpu_req areq;
};

static int ipc_async_poll(MPIX_Async_thing thing)
{
    int err;
    int is_done = 0;

    struct ipc_async *p = MPIR_Async_thing_get_state(thing);
    MPIR_async_test(&(p->areq), &is_done);

    if (is_done) {
        int vci = MPIDIG_REQUEST(p->req, req->local_vci);

        MPID_THREAD_CS_ENTER(VCI, MPIDI_VCI_LOCK(vci));
        err = MPIDI_IPC_complete(p->req, p->ipc_type);
        MPIR_Assertp(err == MPI_SUCCESS);
        MPID_THREAD_CS_EXIT(VCI, MPIDI_VCI_LOCK(vci));

        MPL_free(p);
        return MPIX_ASYNC_DONE;
    }

    return MPIX_ASYNC_NOPROGRESS;
}

int MPIDI_IPCI_async_start(MPIR_Request * req, MPIDI_IPCI_type_t ipc_type, MPIR_gpu_req * areq)
{
    int mpi_errno = MPI_SUCCESS;

    struct ipc_async *p;
    p = MPL_malloc(sizeof(*p), MPL_MEM_OTHER);
    p->req = req;
    p->ipc_type = ipc_type;
    p->areq = *areq;

    mpi_errno = MPIR_Async_things_add(ipc_async_poll, p, NULL);

    return mpi_errno;
}
