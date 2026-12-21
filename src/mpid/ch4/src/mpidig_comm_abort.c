/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "mpidch4r.h"

/*
=== BEGIN_MPI_T_CVAR_INFO_BLOCK ===

cvars:
    - name        : MPIR_CVAR_CH4_COMM_ABORT_TIMEOUT
      category    : CH4
      type        : int
      default     : 10
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        Seconds MPI_Abort on a non-world communicator spends trying to deliver
        the abort to the other processes. If delivery to any of them does not
        complete in time, the whole job is aborted through the process manager
        instead. The wait for completion is always bounded; send retries are
        bounded only on the OFI netmod. A value <= 0 means wait without limit.

=== END_MPI_T_CVAR_INFO_BLOCK ===
*/

static int comm_abort_origin_cb(MPIR_Request * sreq);
static int comm_abort_target_msg_cb(void *am_hdr,
                                    void *data, MPI_Aint data_sz, uint32_t attr,
                                    MPIR_Request ** req);

void MPIDIG_am_comm_abort_init(void)
{
    MPIDIG_am_reg_cb(MPIDIG_COMM_ABORT, &comm_abort_origin_cb, &comm_abort_target_msg_cb);
}

/* MPIDIG_COMM_ABORT */

struct am_comm_abort_hdr {
    int exit_code;
};

int MPIDIG_am_comm_abort(MPIR_Comm * comm, int exit_code)
{
    int mpi_errno = MPI_SUCCESS;
    int dest;
    int size = 0;
    int num_sent = 0;
    MPIR_Request *sreq = NULL;
    MPIR_Request **sreqs = NULL;

    MPIR_FUNC_ENTER;

    struct am_comm_abort_hdr am_hdr;
    am_hdr.exit_code = exit_code;

    if (comm->comm_kind == MPIR_COMM_KIND__INTRACOMM) {
        size = comm->local_size;
    } else {
        size = comm->remote_size;
    }

    sreqs = MPL_malloc(size * sizeof(*sreqs), MPL_MEM_OTHER);
    MPIR_ERR_CHKANDJUMP(sreqs == NULL, mpi_errno, MPI_ERR_OTHER, "**nomem");

    /* Bound the time spent in netmod retry loops and in the wait below */
    if (MPIR_CVAR_CH4_COMM_ABORT_TIMEOUT > 0) {
        MPL_wtime(&MPIDI_COMM(comm, abort_start));
        MPIDI_COMM(comm, abort_timeout) = MPIR_CVAR_CH4_COMM_ABORT_TIMEOUT;
        MPIDI_COMM(comm, abort_active) = true;
    }

    /* Issue all sends first so that a slow peer does not delay the others */
    for (dest = 0; dest < size; dest++) {
        if (comm->comm_kind == MPIR_COMM_KIND__INTRACOMM && dest == comm->rank)
            continue;

        /* 2 references, 1 for MPID-layer and 1 for MPIR-layer */
        MPID_THREAD_VCI_ENTER(0);
        sreq = MPIDIG_request_create(MPIR_REQUEST_KIND__SEND, 2, 0, 0);
        if (sreq == NULL) {
            MPID_THREAD_VCI_EXIT(0);
            MPIR_ERR_SETANDJUMP(mpi_errno, MPIX_ERR_NOREQ, "**nomemreq");
        }

        /* FIXME: only NM? */
        mpi_errno = MPIDI_NM_am_isend(dest, comm, MPIDIG_COMM_ABORT, &am_hdr,
                                      sizeof(am_hdr), NULL, 0, MPI_INT, 0, 0, sreq);
        MPID_THREAD_VCI_EXIT(0);
        MPIR_ERR_CHECK(mpi_errno);
        sreqs[num_sent++] = sreq;
    }

    /* Progress until all sends complete or the time limit passes. Do not use
     * MPIR_Wait_impl here, it cannot be bounded. */
    for (int idx = 0; idx < num_sent; idx++) {
        while (!MPIR_Request_is_complete(sreqs[idx])) {
            MPIR_ERR_CHKANDJUMP(MPIDI_comm_abort_expired(comm), mpi_errno, MPIX_ERR_EAGAIN,
                                "**eagain");
            mpi_errno = MPID_Progress_test(NULL);
            MPIR_ERR_CHECK(mpi_errno);
        }
        MPIR_Request_free(sreqs[idx]);
    }

  fn_exit:
    MPIDI_COMM(comm, abort_active) = false;
    MPL_free(sreqs);
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    /* Requests that did not complete are not freed: the caller escalates to a
     * job-wide abort, so the process is about to exit. */
    goto fn_exit;
}

static int comm_abort_origin_cb(MPIR_Request * sreq)
{
    return MPID_Request_complete(sreq);
}

static int comm_abort_target_msg_cb(void *am_hdr,
                                    void *data, MPI_Aint data_sz, uint32_t attr,
                                    MPIR_Request ** req)
{
    MPIR_FUNC_ENTER;

    struct am_comm_abort_hdr *hdr = am_hdr;

    MPL_exit(hdr->exit_code);

    MPIR_FUNC_EXIT;
    return MPI_SUCCESS;
}
