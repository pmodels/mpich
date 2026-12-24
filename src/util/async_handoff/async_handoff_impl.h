/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ASYNC_HANDOFF_IMPL_H_INCLUDED
#define ASYNC_HANDOFF_IMPL_H_INCLUDED

/* Shared by the files of the handoff (see mpir_async_handoff.h):
 * - mpir_async_handoff.c: the task queue, the completion of tasks and the progress hook
 *   that issues them;
 * - mpir_async_handoff_ops.c: the operations, each with its arguments, its API and its
 *   issue function;
 * - mpir_async_handoff_request.c: the handles of handoff requests. */

struct handoff_send {
    const void *buf;
    MPI_Aint count;
    MPI_Datatype datatype;
    int rank;
    int tag;
    MPIR_Comm *comm;
    int attr;
};

struct handoff_recv {
    void *buf;
    MPI_Aint count;
    MPI_Datatype datatype;
    int rank;
    int tag;
    MPIR_Comm *comm;
    int attr;
};

struct handoff_task {
    struct handoff_task *next;
    /* Run by the progress thread: issues the operation and stores the real request in
     * req, or leaves req NULL when nothing was issued */
    int (*issue) (struct handoff_task * t);
    union {
        struct handoff_send send;
        struct handoff_recv recv;
    } u;
    MPIR_Request *req;          /* the real request, issued by the progress thread */
    /* the caller waits on done, then reads mpi_errno */
    MPI_Status *status;
    int mpi_errno;
    MPL_atomic_int_t done;
};

/* mpir_async_handoff.c: the ops fill in issue and u, then call this */
int MPII_async_handoff_run_blocking(struct handoff_task *t, MPI_Status * status);

/* mpir_async_handoff_request.c */
void MPII_async_handoff_request_init(void);
void MPII_async_handoff_request_finalize(void);
void MPII_async_handoff_request_unmap(MPIR_Request * req);

#endif /* ASYNC_HANDOFF_IMPL_H_INCLUDED */
