/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MPIR_ASYNC_HANDOFF_H_INCLUDED
#define MPIR_ASYNC_HANDOFF_H_INCLUDED

/* Handing off operations to the async progress thread.
 *
 * With async progress, a thread that issues an operation takes the VCI lock that the
 * progress thread holds while it polls, and the two contend for it. Instead, the
 * issuing thread hands the operation to the progress thread as a task on a lock-free
 * list, and the progress thread issues it. A call site is one line, e.g. at the top of
 * MPID_Isend:
 *
 *     if (MPIR_async_handoff_active(comm))
 *         return MPIR_async_handoff_isend(buf, count, datatype, rank, tag, comm, attr, request);
 *
 * - A blocking operation waits for its task, which lives on the caller's stack.
 * - A nonblocking operation returns a handoff request at once (see mpir_async_handoff.c).
 *   Once the progress thread has issued the real request, the handoff request completes
 *   with it, and MPIR_Request_is_complete takes its status from the real request when it
 *   finds it complete. Code must check completion with MPIR_Request_is_complete before
 *   it reads the status.
 * - A persistent send or receive is started on the progress thread, which points the
 *   persistent request's cc_ptr at the real request's counter
 *   (MPIR_async_handoff_prequest_start).
 * - A split operation waits on a condition instead of a request (MPI_Win_flush): the progress
 *   thread runs its start once and then its test once per progress pass, so no blocking wait
 *   runs in the progress hook.
 * - A fire-and-forget operation has no request and nobody waits on it (MPI_Put, which
 *   completes at the next synchronization call): the progress thread issues it and frees it.
 * - Tasks are issued in the order they are added, so handed-off operations keep MPI's
 *   non-overtaking order among themselves. An operation that is not handed off can
 *   overtake a handed-off one still in the list.
 */

/* Whether an operation on comm by the calling thread should be handed off */
MPL_STATIC_INLINE_PREFIX bool MPIR_async_handoff_active(MPIR_Comm * comm)
{
    return MPL_atomic_relaxed_load_int(&MPIR_async_progress.active) && !MPIR_is_progress_thread
        && comm->stream_comm_type == MPIR_STREAM_COMM_NONE;
}

/* Blocking: return the result of completion processing. There is no request; a call site
 * that returns one sets it to NULL. */
int MPIR_async_handoff_send(const void *buf, MPI_Aint count, MPI_Datatype datatype, int rank,
                            int tag, MPIR_Comm * comm, int attr);
int MPIR_async_handoff_recv(void *buf, MPI_Aint count, MPI_Datatype datatype, int rank,
                            int tag, MPIR_Comm * comm, int attr, MPI_Status * status);

/* Probes: blocking tasks that return what MPID_Iprobe/MPID_Improbe return; probe and
 * mprobe repeat them until a message matches. */
int MPIR_async_handoff_iprobe(int source, int tag, MPIR_Comm * comm, int attr, int *flag,
                              MPI_Status * status);
int MPIR_async_handoff_improbe(int source, int tag, MPIR_Comm * comm, int attr, int *flag,
                               MPIR_Request ** message, MPI_Status * status);
int MPIR_async_handoff_probe(int source, int tag, MPIR_Comm * comm, int attr, MPI_Status * status);
int MPIR_async_handoff_mprobe(int source, int tag, MPIR_Comm * comm, int attr,
                              MPIR_Request ** message, MPI_Status * status);

/* Nonblocking: *request is a handoff request. */
int MPIR_async_handoff_isend(const void *buf, MPI_Aint count, MPI_Datatype datatype, int rank,
                             int tag, MPIR_Comm * comm, int attr, MPIR_Request ** request);
int MPIR_async_handoff_irecv(void *buf, MPI_Aint count, MPI_Datatype datatype, int rank,
                             int tag, MPIR_Comm * comm, int attr, MPIR_Request ** request);
int MPIR_async_handoff_irsend(const void *buf, MPI_Aint count, MPI_Datatype datatype, int rank,
                              int tag, MPIR_Comm * comm, int attr, MPIR_Request ** request);
int MPIR_async_handoff_imrecv(void *buf, MPI_Aint count, MPI_Datatype datatype,
                              MPIR_Request * message, MPIR_Request ** request);

/* Split: blocking; the progress thread calls start(state) once, then test(state, &done) once
 * per progress pass until done is set. state is the caller's. Returns the first error of start
 * or test. */
int MPIR_async_handoff_split(int (*start) (void *state), int (*test) (void *state, bool * done),
                             void *state);

/* Fire-and-forget: MPIR_async_handoff_forget_alloc returns size bytes of state for issue, which
 * the caller fills in and pushes with MPIR_async_handoff_forget_push. The progress thread calls
 * issue(state) and frees the state; issue handles its own errors. Returns NULL without memory. */
void *MPIR_async_handoff_forget_alloc(size_t size, void (*issue) (void *state));
void MPIR_async_handoff_forget_push(void *state);

/* Blocking: returns once the progress thread has issued every task pushed before, for a call
 * that is not handed off but needs the earlier ones issued (MPI_Win_fence) */
void MPIR_async_handoff_wait_issued(void);

/* Request-based RMA: *request is a handoff request. */
int MPIR_async_handoff_rput(const void *origin_addr, MPI_Aint origin_count,
                            MPI_Datatype origin_datatype, int target_rank, MPI_Aint target_disp,
                            MPI_Aint target_count, MPI_Datatype target_datatype, MPIR_Win * win,
                            MPIR_Request ** request);
int MPIR_async_handoff_rget(void *origin_addr, MPI_Aint origin_count,
                            MPI_Datatype origin_datatype, int target_rank, MPI_Aint target_disp,
                            MPI_Aint target_count, MPI_Datatype target_datatype, MPIR_Win * win,
                            MPIR_Request ** request);
int MPIR_async_handoff_raccumulate(const void *origin_addr, MPI_Aint origin_count,
                                   MPI_Datatype origin_datatype, int target_rank,
                                   MPI_Aint target_disp, MPI_Aint target_count,
                                   MPI_Datatype target_datatype, MPI_Op op, MPIR_Win * win,
                                   MPIR_Request ** request);
int MPIR_async_handoff_rget_accumulate(const void *origin_addr, MPI_Aint origin_count,
                                       MPI_Datatype origin_datatype, void *result_addr,
                                       MPI_Aint result_count, MPI_Datatype result_datatype,
                                       int target_rank, MPI_Aint target_disp,
                                       MPI_Aint target_count, MPI_Datatype target_datatype,
                                       MPI_Op op, MPIR_Win * win, MPIR_Request ** request);

/* Persistent send or receive: the async thread starts preq with MPID_Startall, which
 * issues the real request and points preq->cc_ptr at its counter after a write barrier. */
int MPIR_async_handoff_prequest_start(MPIR_Request * preq);

int MPIR_async_handoff_init(void);
int MPIR_async_handoff_finalize(void);
void MPIR_async_handoff_drain(void);

#endif /* MPIR_ASYNC_HANDOFF_H_INCLUDED */
