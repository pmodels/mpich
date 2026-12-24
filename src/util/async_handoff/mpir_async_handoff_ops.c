/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpiimpl.h"
#include "async_handoff_impl.h"

/* The operations handed off to the async progress thread. Each one has its arguments
 * (a member of the union in struct handoff_task), a set_ function that fills them in
 * with the issue function, and its API, which hands the task over through
 * mpir_async_handoff.c. The issue function runs on the progress thread and calls the
 * device's nonblocking operation. */

/* ---- send ---- */

static int issue_send(struct handoff_task *t)
{
    struct handoff_send *a = &t->u.send;
    return MPID_Isend(a->buf, a->count, a->datatype, a->rank, a->tag, a->comm, a->attr, &t->req);
}

static void set_send(struct handoff_task *t, const void *buf, MPI_Aint count,
                     MPI_Datatype datatype, int rank, int tag, MPIR_Comm * comm, int attr)
{
    t->issue = issue_send;
    t->u.send.buf = buf;
    t->u.send.count = count;
    t->u.send.datatype = datatype;
    t->u.send.rank = rank;
    t->u.send.tag = tag;
    t->u.send.comm = comm;
    t->u.send.attr = attr;
}

int MPIR_async_handoff_send(const void *buf, MPI_Aint count, MPI_Datatype datatype, int rank,
                            int tag, MPIR_Comm * comm, int attr)
{
    struct handoff_task t;
    set_send(&t, buf, count, datatype, rank, tag, comm, attr);
    return MPII_async_handoff_run_blocking(&t, MPI_STATUS_IGNORE);
}

int MPIR_async_handoff_isend(const void *buf, MPI_Aint count, MPI_Datatype datatype, int rank,
                             int tag, MPIR_Comm * comm, int attr, MPIR_Request ** request)
{
    struct handoff_task *t;
    int mpi_errno = MPII_async_handoff_new_nonblocking(MPIR_REQUEST_KIND__SEND, comm, datatype,
                                                       &t, request);
    if (mpi_errno == MPI_SUCCESS) {
        set_send(t, buf, count, datatype, rank, tag, comm, attr);
        MPII_async_handoff_push(t);
    }
    return mpi_errno;
}

/* ---- recv ---- */

static int issue_recv(struct handoff_task *t)
{
    struct handoff_recv *a = &t->u.recv;
    return MPID_Irecv(a->buf, a->count, a->datatype, a->rank, a->tag, a->comm, a->attr, &t->req);
}

static void set_recv(struct handoff_task *t, void *buf, MPI_Aint count, MPI_Datatype datatype,
                     int rank, int tag, MPIR_Comm * comm, int attr)
{
    t->issue = issue_recv;
    t->u.recv.buf = buf;
    t->u.recv.count = count;
    t->u.recv.datatype = datatype;
    t->u.recv.rank = rank;
    t->u.recv.tag = tag;
    t->u.recv.comm = comm;
    t->u.recv.attr = attr;
}

int MPIR_async_handoff_recv(void *buf, MPI_Aint count, MPI_Datatype datatype, int rank,
                            int tag, MPIR_Comm * comm, int attr, MPI_Status * status)
{
    struct handoff_task t;
    set_recv(&t, buf, count, datatype, rank, tag, comm, attr);
    return MPII_async_handoff_run_blocking(&t, status);
}

int MPIR_async_handoff_irecv(void *buf, MPI_Aint count, MPI_Datatype datatype, int rank,
                             int tag, MPIR_Comm * comm, int attr, MPIR_Request ** request)
{
    struct handoff_task *t;
    int mpi_errno = MPII_async_handoff_new_nonblocking(MPIR_REQUEST_KIND__RECV, comm, datatype,
                                                       &t, request);
    if (mpi_errno == MPI_SUCCESS) {
        set_recv(t, buf, count, datatype, rank, tag, comm, attr);
        MPII_async_handoff_push(t);
    }
    return mpi_errno;
}

/* ---- persistent start ---- */

/* MPID_Startall issues the real request into preq->u.persist.real_request and points
 * preq->cc_ptr at its counter after a write barrier, or completes preq with the error in
 * its status, where the wait finds it */
static int issue_pstart(struct handoff_task *t)
{
    MPID_Startall(1, &t->u.pstart.preq);
    return MPI_SUCCESS;
}

int MPIR_async_handoff_prequest_start(MPIR_Request * preq)
{
    struct handoff_task *t;
    int mpi_errno = MPII_async_handoff_new_pstart(preq, &t);
    if (mpi_errno == MPI_SUCCESS) {
        t->issue = issue_pstart;
        MPII_async_handoff_push(t);
    }
    return mpi_errno;
}
