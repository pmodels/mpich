/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "ucx_impl.h"

/* The dynamic send and receive functions block until their UCX requests complete or time out. On
 * timeout, a pending request is cancelled and waited for (see cancel_dynamic_request), as the OFI
 * netmod does. The callbacks only set the done flag; the caller releases the request. */

static void dynamic_send_cb(void *request, ucs_status_t status, void *user_data)
{
    bool *done = user_data;
    *done = true;
}

static void dynamic_recv_cb(void *request, ucs_status_t status,
                            const ucp_tag_recv_info_t * info, void *user_data)
{
    bool *done = user_data;
    *done = true;
}

/* Cancel a timed-out request and wait for its callback, so that UCX no longer refers to the
 * caller's done flag and buffer when the caller returns. */
static void cancel_dynamic_request(ucp_worker_h worker, ucs_status_ptr_t req, bool * done)
{
    ucp_request_cancel(worker, req);
    while (!*done) {
        ucp_worker_progress(worker);
    }
}

static bool is_timed_out(MPL_time_t * time_start, int timeout)
{
    if (timeout <= 0) {
        return false;
    }

    MPL_time_t time_now;
    double time_gap;
    MPL_wtime(&time_now);
    MPL_wtime_diff(time_start, &time_now, &time_gap);
    return time_gap > (double) timeout;
}

static uint64_t get_dynamic_match_bits(int context_id, int tag)
{
    return MPIDI_UCX_DYNPROC |
        ((uint64_t) context_id << MPIDI_UCX_CONTEXT_ID_SHIFT) | (tag & MPIDI_UCX_TAG_MASK);
}

int MPIDI_UCX_dynamic_send(MPIR_Lpid remote_lpid, int tag, const void *buf, int size, int timeout)
{
    int mpi_errno = MPI_SUCCESS;

    uint64_t ucx_tag = get_dynamic_match_bits(0, tag);
    int vci = 0;
#ifdef MPICH_DEBUG_MUTEX
    MPID_THREAD_ASSERT_IN_CS(VCI, MPIDI_VCI_LOCK(vci));
#endif

    ucp_worker_h worker = MPIDI_UCX_global.ctx[vci].worker;
    ucp_ep_h ep = MPIDI_UCX_AV_TO_EP(MPIDIU_lpid_to_av_slow(remote_lpid), vci, vci);

    bool done = false;
    ucp_request_param_t param = {
        .op_attr_mask = UCP_OP_ATTR_FIELD_CALLBACK | UCP_OP_ATTR_FIELD_USER_DATA,
        .cb.send = dynamic_send_cb,
        .user_data = &done,
    };

    ucs_status_ptr_t req = ucp_tag_send_nbx(ep, buf, size, ucx_tag, &param);
    if (UCS_PTR_IS_ERR(req)) {
        mpi_errno = MPI_ERR_PORT;
        goto fn_exit;
    } else if (req == NULL) {
        /* completed in place */
        goto fn_exit;
    }

    MPL_time_t time_start;
    MPL_wtime(&time_start);
    while (!done) {
        if (is_timed_out(&time_start, timeout)) {
            cancel_dynamic_request(worker, req, &done);
            mpi_errno = MPI_ERR_PORT;
            break;
        }
        ucp_worker_progress(worker);
    }
    ucp_request_release(req);

  fn_exit:
    return mpi_errno;
}

int MPIDI_UCX_dynamic_recv(int tag, void *buf, int size, int timeout)
{
    int mpi_errno = MPI_SUCCESS;

    uint64_t ucx_tag = get_dynamic_match_bits(0, tag);
    uint64_t tag_mask = 0xffffffffffffffff;
    int vci = 0;
#ifdef MPICH_DEBUG_MUTEX
    MPID_THREAD_ASSERT_IN_CS(VCI, MPIDI_VCI_LOCK(vci));
#endif

    ucp_worker_h worker = MPIDI_UCX_global.ctx[vci].worker;

    bool done = false;
    ucp_request_param_t param = {
        .op_attr_mask = UCP_OP_ATTR_FIELD_CALLBACK | UCP_OP_ATTR_FIELD_USER_DATA,
        .cb.recv = dynamic_recv_cb,
        .user_data = &done,
    };

    ucs_status_ptr_t req = ucp_tag_recv_nbx(worker, buf, size, ucx_tag, tag_mask, &param);
    if (UCS_PTR_IS_ERR(req)) {
        mpi_errno = MPI_ERR_PORT;
        goto fn_exit;
    } else if (req == NULL) {
        /* completed in place */
        goto fn_exit;
    }

    MPL_time_t time_start;
    MPL_wtime(&time_start);
    while (!done) {
        if (is_timed_out(&time_start, timeout)) {
            cancel_dynamic_request(worker, req, &done);
            mpi_errno = MPI_ERR_PORT;
            break;
        }
        ucp_worker_progress(worker);
    }
    ucp_request_release(req);

  fn_exit:
    return mpi_errno;
}

int MPIDI_UCX_dynamic_sendrecv(MPIR_Lpid remote_lpid, MPIR_Comm * peer_comm, int tag,
                               const void *send_buf, int send_size, void *recv_buf, int recv_size,
                               int timeout)
{
    int mpi_errno = MPI_SUCCESS;

    /* NOTE: dynamic_sendrecv is always called inside CS of vci 0 */
    int vci = 0;
#ifdef MPICH_DEBUG_MUTEX
    MPID_THREAD_ASSERT_IN_CS(VCI, MPIDI_VCI_LOCK(vci));
#endif

    uint64_t tag_mask = 0xffffffffffffffff;     /* for recv */
    ucp_worker_h worker = MPIDI_UCX_global.ctx[vci].worker;
    MPIDI_av_entry_t *av = MPIDIU_lpid_to_av_slow(remote_lpid);
    ucp_ep_h ep = MPIDI_UCX_AV_TO_EP(av, vci, vci);

    ucs_status_ptr_t send_req = NULL;
    ucs_status_ptr_t recv_req = NULL;

    /* send */
    bool send_done = true;
    if (send_size > 0) {
        uint64_t ucx_tag = get_dynamic_match_bits(peer_comm->context_id, tag);

        ucp_request_param_t send_param = {
            .op_attr_mask = UCP_OP_ATTR_FIELD_CALLBACK | UCP_OP_ATTR_FIELD_USER_DATA,
            .cb.send = dynamic_send_cb,
            .user_data = &send_done,
        };

        send_done = false;
        send_req = ucp_tag_send_nbx(ep, send_buf, send_size, ucx_tag, &send_param);
        if (UCS_PTR_IS_ERR(send_req)) {
            /* FIXME: better error */
            send_req = NULL;
            mpi_errno = MPI_ERR_PORT;
            goto fn_exit;
        } else if (send_req == NULL) {
            send_done = true;
        }
    }

    /* recv */
    bool recv_done = true;
    if (recv_size > 0) {
        uint64_t ucx_tag = get_dynamic_match_bits(peer_comm->recvcontext_id, tag);

        ucp_request_param_t recv_param = {
            .op_attr_mask = UCP_OP_ATTR_FIELD_CALLBACK | UCP_OP_ATTR_FIELD_USER_DATA,
            .cb.recv = dynamic_recv_cb,
            .user_data = &recv_done,
        };

        recv_done = false;
        recv_req = ucp_tag_recv_nbx(worker, recv_buf, recv_size, ucx_tag, tag_mask, &recv_param);
        if (UCS_PTR_IS_ERR(recv_req)) {
            /* FIXME: better error */
            recv_req = NULL;
            mpi_errno = MPI_ERR_PORT;
            goto fn_exit;
        } else if (recv_req == NULL) {
            recv_done = true;
        }
    }

    /* wait */
    MPL_time_t time_start;
    MPL_wtime(&time_start);
    while (!send_done || !recv_done) {
        ucp_worker_progress(worker);

        if (is_timed_out(&time_start, timeout)) {
            mpi_errno = MPIX_ERR_TIMEOUT;
            break;
        }
        MPID_THREAD_CS_YIELD(GLOBAL, MPIR_THREAD_GLOBAL_ALLFUNC_MUTEX);
        MPID_THREAD_CS_YIELD(VCI, MPIDI_VCI_LOCK(vci));
    }

  fn_exit:
    /* also reached when the recv failed to post after the send was posted */
    if (send_req) {
        if (!send_done) {
            cancel_dynamic_request(worker, send_req, &send_done);
        }
        ucp_request_release(send_req);
    }
    if (recv_req) {
        if (!recv_done) {
            cancel_dynamic_request(worker, recv_req, &recv_done);
        }
        ucp_request_release(recv_req);
    }
    return mpi_errno;
}

int MPIDI_UCX_get_local_upids(MPIR_Comm * comm, int **local_upid_size, char **local_upids)
{
    int mpi_errno = MPI_SUCCESS;

#ifdef MPICH_DEBUG_MUTEX
    MPID_THREAD_ASSERT_IN_CS(VCI, MPIDI_VCI_LOCK(0));
#endif
    MPIR_CHKPMEM_DECL();
    MPIR_CHKPMEM_MALLOC((*local_upid_size), comm->local_size * sizeof(int), MPL_MEM_ADDRESS);
    MPIR_CHKPMEM_MALLOC((*local_upids), (MPI_Aint) comm->local_size * MPID_MAX_BC_SIZE,
                        MPL_MEM_BUFFER);

    MPI_Aint offset = 0;
    for (int i = 0; i < comm->local_size; i++) {
        MPIDI_upid_hash *t = MPIDIU_comm_rank_to_av(comm, i)->hash;
        (*local_upid_size)[i] = t->upid_len;
        memcpy((*local_upids) + offset, t->upid, t->upid_len);
        offset += t->upid_len;
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    MPIR_CHKPMEM_REAP();
    goto fn_exit;
}

int MPIDI_UCX_insert_upid(MPIR_Lpid lpid, const char *upid, int upid_len)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_av_entry_t *av = MPIDIU_lpid_to_av_slow(lpid);

#ifdef MPICH_DEBUG_MUTEX
    MPID_THREAD_ASSERT_IN_CS(VCI, MPIDI_VCI_LOCK(0));
#endif
    bool is_dynamic = (lpid & MPIR_LPID_DYNAMIC_MASK);
    bool do_insert = false;
    if (is_dynamic) {
        do_insert = true;
    } else if (!MPIDI_UCX_AV(av).dest[0][0]) {
        MPIDI_av_entry_t *dynamic_av = MPIDIU_find_dynamic_av(upid, upid_len);
        if (dynamic_av) {
            /* just copy it over */
            MPIDI_UCX_AV(av).dest[0][0] = MPIDI_UCX_AV(dynamic_av).dest[0][0];
        } else {
            do_insert = true;
        }
    }

    if (do_insert) {
        /* new entry */
        ucp_ep_params_t ep_params;
        ucs_status_t ucx_status;
        ep_params.field_mask = UCP_EP_PARAM_FIELD_REMOTE_ADDRESS;
        ep_params.address = (ucp_address_t *) upid;
        ucx_status = ucp_ep_create(MPIDI_UCX_global.ctx[0].worker, &ep_params,
                                   &MPIDI_UCX_AV(av).dest[0][0]);
        MPIDI_UCX_CHK_STATUS(ucx_status);
    }

    if (!is_dynamic) {
        MPIDIU_upidhash_add(upid, upid_len, lpid);
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}
