/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MPIR_FT_H_INCLUDED
#define MPIR_FT_H_INCLUDED

/* Fault tolerance (ULFM) for MPI_ANY_SOURCE receives, with MPIR_CVAR_ENABLE_FT.
 *
 * When a process of a communicator fails, a pending anysource receive on it
 * may wait for a message that never comes. ULFM requires such a receive to
 * report the failure until the user acknowledges it with
 * MPIX_Comm_failure_ack. The device keeps that state per communicator:
 * MPID_Comm_AS_enabled is false from the detection of a failure until the
 * ack (ch3: comm->dev.anysource_enabled). MPIR marks the receives it posts
 * with MPI_ANY_SOURCE (MPIR_REQUEST_FLAG__ANYSRC). An incomplete marked receive
 * on such a communicator needs a user ack (MPIR_FT_ANYSRC_NEED_USER_ACK): the
 * call returns an error code, which is how the user learns of the failure.
 *
 * The request paths check for it after each progress step, and react by
 * pattern; each pattern has a macro below, so a call site only names it:
 * - WAIT: a blocking wait cannot return the request pending, so it cancels
 *   the receive and fails with MPIX_ERR_PROC_FAILED.
 * - TEST, TESTANY: a test reports MPIX_ERR_PROC_FAILED_PENDING and keeps the
 *   request, which may still match once the failure is acknowledged.
 * - TEST_ARRAY: testall and testsome put the pending error in the status of
 *   each such request and return MPI_ERR_IN_STATUS.
 * - CHECK: waitall, waitany and waitsome note such a request while they scan;
 *   on one they run the matching test, so they do not block in progress.
 * - LEAVE_WAIT, WAITALL: the progress loops of these waits check as well, for a
 *   failure detected while they block. They leave the loop with the pending
 *   error, and the caller runs the matching test. If the test has nothing to
 *   report, e.g. after an ack by another thread, the caller waits again.
 * - SENDRECV: fails the receive as WAIT does and cancels the send.
 *
 * Limits:
 * - The check reads the communicator state when the waiter polls. A failure
 *   acknowledged by another thread before that poll is never reported to a
 *   receive that was pending at the failure.
 * - After WAIT fails, the request is left uncompleted, and the caller skips
 *   its completion processing.
 * - Only RECV requests count; a persistent receive is not checked.
 * - ch4 does not implement FT: its MPID_Comm_AS_enabled asserts.
 */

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

/* ---- LEAVE_WAIT: break out of a multi-request wait, for the caller to run the test ---- */

/* found comes from MPIR_FT_ANYSRC_CHECK over the requests */
#define MPIR_FT_ANYSRC_LEAVE_WAIT(found)                                \
    do {                                                                \
        if (unlikely(found)) {                                          \
            MPIR_ERR_SET(mpi_errno, MPIX_ERR_PROC_FAILED_PENDING, "**failure_pending"); \
            goto fn_fail;                                               \
        }                                                               \
    } while (0)

/* Scan all the requests: waitall may block on one that is not the anysource receive */
#define MPIR_FT_ANYSRC_WAITALL(count, reqs)                             \
    do {                                                                \
        if (unlikely(MPIR_CVAR_ENABLE_FT)) {                            \
            bool found_ = false;                                        \
            for (int i_ = 0; i_ < (count); i_++) {                      \
                if ((reqs)[i_]) {                                       \
                    MPIR_FT_ANYSRC_CHECK((reqs)[i_], found_);           \
                }                                                       \
            }                                                           \
            MPIR_FT_ANYSRC_LEAVE_WAIT(found_);                          \
        }                                                               \
    } while (0)

/* Whether the wait returned through LEAVE_WAIT */
#define MPIR_FT_ANYSRC_LEFT_WAIT(err)                                   \
    ((err) != MPI_SUCCESS && MPIR_ERR_GET_CLASS(err) == MPIX_ERR_PROC_FAILED_PENDING)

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
