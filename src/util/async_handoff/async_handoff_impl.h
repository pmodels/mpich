/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ASYNC_HANDOFF_IMPL_H_INCLUDED
#define ASYNC_HANDOFF_IMPL_H_INCLUDED

/* Shared by the files of the handoff (see mpir_async_handoff.h):
 * - mpir_async_handoff.c: the task queue, the completion of each mode and the progress
 *   hook that issues the tasks;
 * - mpir_async_handoff_ops.c: the operations, each with its arguments, its API and its
 *   issue function;
 * - mpir_async_handoff_request.c: the handles of handoff requests. */

/* How a task completes once the progress thread has issued it */
enum handoff_mode {
    HANDOFF_BLOCKING,           /* the caller spins on done */
    HANDOFF_NONBLOCKING,        /* the caller holds a handoff request */
    HANDOFF_PSTART,             /* the caller waits on the persistent request */
    HANDOFF_SPLIT,              /* blocking with no real request: tested on each pass */
    HANDOFF_FORGET,             /* nobody waits: freed after the issue */
};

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

struct handoff_mrecv {
    void *buf;
    MPI_Aint count;
    MPI_Datatype datatype;
    MPIR_Request *message;
};

struct handoff_probe {
    int source;
    int tag;
    MPIR_Comm *comm;
    int attr;
    int *flag;
    MPIR_Request **message;     /* improbe only */
};

/* request-based RMA; the task's datatype is target_datatype, the op holds the others */
struct handoff_rma {
    const void *origin_addr;
    MPI_Aint origin_count;
    MPI_Datatype origin_datatype;
    void *result_addr;          /* rget_accumulate */
    MPI_Aint result_count;
    MPI_Datatype result_datatype;
    int target_rank;
    MPI_Aint target_disp;
    MPI_Aint target_count;
    MPI_Datatype target_datatype;
    MPI_Op op;
    MPIR_Win *win;
};

struct handoff_pstart {
    MPIR_Request *preq;
};

struct handoff_split {
    int (*start) (void *state);
    int (*test) (void *state, bool * done);
    void *state;
};

struct handoff_forget {
    void (*issue) (void *state);
    void *state;                /* allocated with the task, after it */
};

struct handoff_task {
    /* nonblocking: the handoff request; only its fields before u are used */
    MPIR_Request req_head;
    struct handoff_task *next;
    enum handoff_mode mode;
    /* Run by the progress thread: issues the operation and stores the real request in
     * req, or leaves req NULL when nothing was issued */
    int (*issue) (struct handoff_task * t);
    union {
        struct handoff_send send;
        struct handoff_recv recv;
        struct handoff_mrecv mrecv;
        struct handoff_probe probe;
        struct handoff_pstart pstart;
        struct handoff_rma rma;
        struct handoff_split split;
        struct handoff_forget forget;
    } u;
    MPIR_Request *req;          /* the real request, issued by the progress thread */
    MPI_Datatype datatype;      /* nonblocking: its reference is dropped after the issue */
    /* blocking: the caller waits on done, then reads mpi_errno */
    MPI_Status *status;
    int mpi_errno;
    MPL_atomic_int_t done;
};

/* mpir_async_handoff.c: the ops fill in issue and u, then call one of these */
int MPII_async_handoff_run_blocking(struct handoff_task *t, MPI_Status * status);
int MPII_async_handoff_run_split(struct handoff_task *t);
int MPII_async_handoff_new_nonblocking(MPIR_Request_kind_t kind, MPIR_Comm * comm,
                                       MPI_Datatype datatype, struct handoff_task **task,
                                       MPIR_Request ** request);
int MPII_async_handoff_new_pstart(MPIR_Request * preq, struct handoff_task **task);
void MPII_async_handoff_push(struct handoff_task *t);

/* mpir_async_handoff_request.c */
void MPII_async_handoff_request_init(void);
void MPII_async_handoff_request_finalize(void);
void MPII_async_handoff_request_unmap(MPIR_Request * req);

#endif /* ASYNC_HANDOFF_IMPL_H_INCLUDED */
