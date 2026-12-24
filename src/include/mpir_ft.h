/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MPIR_FT_H_INCLUDED
#define MPIR_FT_H_INCLUDED

MPL_STATIC_INLINE_PREFIX int MPID_Comm_AS_enabled(MPIR_Comm *);
extern int MPIR_CVAR_ENABLE_FT;

/* An incomplete anysource receive on a communicator with a failure the user has not acked */
#define MPIR_FT_ANYSRC_NEED_USER_ACK(req)                               \
    (MPIR_CVAR_ENABLE_FT && !MPIR_Request_is_complete(req) &&           \
     (req)->kind == MPIR_REQUEST_KIND__RECV &&                          \
     ((req)->flags & MPIR_REQUEST_FLAG__ANYSRC) &&                      \
     !MPID_Comm_AS_enabled((req)->comm))

/* This routine handle the request when its associated process failed. */
int MPIR_Request_handle_proc_failed(MPIR_Request * request_ptr);

/* The macros below use the caller's mpi_errno and fn_exit/fn_fail labels, as
 * MPIR_ERR_CHECK does. */

/* ---- WAIT: fail a blocking wait on a request that needs a user ack ---- */

#define MPIR_FT_ANYSRC_WAIT(req)                                        \
    do {                                                                \
        if (unlikely(MPIR_FT_ANYSRC_NEED_USER_ACK(req))) {              \
            mpi_errno = MPIR_Request_handle_proc_failed(req);           \
            goto fn_fail;                                               \
        }                                                               \
    } while (0)

/* ---- TEST: report a pending failure, keep the request ---- */

#define MPIR_FT_ANYSRC_SET_PENDING(status)                              \
    do {                                                                \
        MPIR_ERR_SET(mpi_errno, MPIX_ERR_PROC_FAILED_PENDING, "**failure_pending"); \
        if ((status) != MPI_STATUS_IGNORE) {                            \
            (status)->MPI_ERROR = mpi_errno;                            \
        }                                                               \
    } while (0)

#define MPIR_FT_ANYSRC_TEST(req, status)                                \
    do {                                                                \
        if (unlikely(MPIR_FT_ANYSRC_NEED_USER_ACK(req))) {              \
            MPIR_FT_ANYSRC_SET_PENDING(status);                         \
            goto fn_fail;                                               \
        }                                                               \
    } while (0)

/* found comes from MPIR_FT_ANYSRC_CHECK over the requests */
#define MPIR_FT_ANYSRC_TESTANY(found, flag, status)                     \
    do {                                                                \
        if (unlikely(found)) {                                          \
            MPIR_FT_ANYSRC_SET_PENDING(status);                         \
            *(flag) = TRUE;                                             \
            goto fn_fail;                                               \
        }                                                               \
    } while (0)

/* ---- TEST_ARRAY: mark each such request of a testall/testsome ---- */

#define MPIR_FT_ANYSRC_TEST_ARRAY(req, statuses, i, found)              \
    do {                                                                \
        if (unlikely(MPIR_FT_ANYSRC_NEED_USER_ACK(req))) {              \
            int rc_ = MPI_SUCCESS;                                      \
            MPIR_ERR_SET(rc_, MPIX_ERR_PROC_FAILED_PENDING, "**failure_pending"); \
            if ((statuses) != MPI_STATUSES_IGNORE)                      \
                (statuses)[i].MPI_ERROR = rc_;                          \
            found = TRUE;                                               \
        }                                                               \
    } while (0)

/* ---- CHECK: note a request that needs a user ack while scanning ---- */

#define MPIR_FT_ANYSRC_CHECK(req, found)                                \
    do {                                                                \
        if (unlikely(MPIR_FT_ANYSRC_NEED_USER_ACK(req))) {              \
            found = TRUE;                                               \
        }                                                               \
    } while (0)

/* ---- SENDRECV: fail the recv as WAIT does, and cancel the send ---- */

#define MPIR_FT_ANYSRC_SENDRECV(sreq, rreq)                             \
    do {                                                                \
        if (unlikely(MPIR_FT_ANYSRC_NEED_USER_ACK(rreq))) {             \
            mpi_errno = MPIR_Request_handle_proc_failed(rreq);          \
            if (!MPIR_Request_is_complete(sreq)) {                      \
                MPID_Cancel_send(sreq);                                 \
                MPIR_STATUS_SET_CANCEL_BIT((sreq)->status, FALSE);      \
            }                                                           \
            goto fn_fail;                                               \
        }                                                               \
    } while (0)

#endif /* MPIR_FT_H_INCLUDED */
