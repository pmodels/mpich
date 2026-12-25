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

/* ---- ready send ---- */

static int issue_rsend(struct handoff_task *t)
{
    struct handoff_send *a = &t->u.send;
    return MPID_Irsend(a->buf, a->count, a->datatype, a->rank, a->tag, a->comm, a->attr, &t->req);
}

int MPIR_async_handoff_irsend(const void *buf, MPI_Aint count, MPI_Datatype datatype, int rank,
                              int tag, MPIR_Comm * comm, int attr, MPIR_Request ** request)
{
    struct handoff_task *t;
    int mpi_errno = MPII_async_handoff_new_nonblocking(MPIR_REQUEST_KIND__SEND, comm, datatype,
                                                       &t, request);
    if (mpi_errno == MPI_SUCCESS) {
        set_send(t, buf, count, datatype, rank, tag, comm, attr);
        t->issue = issue_rsend;
        MPII_async_handoff_push(t);
    }
    return mpi_errno;
}

/* ---- matched receive ---- */

static int issue_mrecv(struct handoff_task *t)
{
    struct handoff_mrecv *a = &t->u.mrecv;
    return MPID_Imrecv(a->buf, a->count, a->datatype, a->message, &t->req);
}

int MPIR_async_handoff_imrecv(void *buf, MPI_Aint count, MPI_Datatype datatype,
                              MPIR_Request * message, MPIR_Request ** request)
{
    struct handoff_task *t;
    int mpi_errno = MPII_async_handoff_new_nonblocking(MPIR_REQUEST_KIND__RECV, message->comm,
                                                       datatype, &t, request);
    if (mpi_errno == MPI_SUCCESS) {
        t->issue = issue_mrecv;
        t->u.mrecv.buf = buf;
        t->u.mrecv.count = count;
        t->u.mrecv.datatype = datatype;
        t->u.mrecv.message = message;
        MPII_async_handoff_push(t);
    }
    return mpi_errno;
}

/* ---- probe ----
 * A probe is a blocking task with no real request. It is issued after the receives
 * handed off before it, so it cannot see a message that one of them will match. */

static int issue_probe(struct handoff_task *t)
{
    struct handoff_probe *a = &t->u.probe;
    if (a->message) {
        return MPID_Improbe(a->source, a->tag, a->comm, a->attr, a->flag, a->message, t->status);
    }
    return MPID_Iprobe(a->source, a->tag, a->comm, a->attr, a->flag, t->status);
}

static void set_probe(struct handoff_task *t, int source, int tag, MPIR_Comm * comm, int attr,
                      int *flag, MPIR_Request ** message)
{
    t->issue = issue_probe;
    t->u.probe.source = source;
    t->u.probe.tag = tag;
    t->u.probe.comm = comm;
    t->u.probe.attr = attr;
    t->u.probe.flag = flag;
    t->u.probe.message = message;
}

int MPIR_async_handoff_iprobe(int source, int tag, MPIR_Comm * comm, int attr, int *flag,
                              MPI_Status * status)
{
    struct handoff_task t;
    set_probe(&t, source, tag, comm, attr, flag, NULL);
    return MPII_async_handoff_run_blocking(&t, status);
}

int MPIR_async_handoff_improbe(int source, int tag, MPIR_Comm * comm, int attr, int *flag,
                               MPIR_Request ** message, MPI_Status * status)
{
    struct handoff_task t;
    set_probe(&t, source, tag, comm, attr, flag, message);
    return MPII_async_handoff_run_blocking(&t, status);
}

/* the blocking probes repeat the probe until a message matches */
int MPIR_async_handoff_probe(int source, int tag, MPIR_Comm * comm, int attr, MPI_Status * status)
{
    int mpi_errno, flag = 0;
    do {
        mpi_errno = MPIR_async_handoff_iprobe(source, tag, comm, attr, &flag, status);
    } while (mpi_errno == MPI_SUCCESS && !flag);
    return mpi_errno;
}

int MPIR_async_handoff_mprobe(int source, int tag, MPIR_Comm * comm, int attr,
                              MPIR_Request ** message, MPI_Status * status)
{
    int mpi_errno, flag = 0;
    do {
        mpi_errno = MPIR_async_handoff_improbe(source, tag, comm, attr, &flag, message, status);
    } while (mpi_errno == MPI_SUCCESS && !flag);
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

/* ---- split operations ---- */

static int issue_split(struct handoff_task *t)
{
    return t->u.split.start(t->u.split.state);
}

int MPIR_async_handoff_split(int (*start) (void *state), int (*test) (void *state, bool * done),
                             void *state)
{
    struct handoff_task t;
    t.issue = issue_split;
    t.u.split.start = start;
    t.u.split.test = test;
    t.u.split.state = state;
    return MPII_async_handoff_run_split(&t);
}

/* ---- fire-and-forget operations ---- */

static int issue_forget(struct handoff_task *t)
{
    t->u.forget.issue(t->u.forget.state);
    return MPI_SUCCESS;
}

void *MPIR_async_handoff_forget_alloc(size_t size, void (*issue) (void *state))
{
    struct handoff_task *t = MPL_malloc(sizeof(struct handoff_task) + size, MPL_MEM_OTHER);
    if (!t) {
        return NULL;
    }
    t->mode = HANDOFF_FORGET;
    t->req = NULL;
    t->issue = issue_forget;
    t->u.forget.issue = issue;
    t->u.forget.state = t + 1;
    return t->u.forget.state;
}

void MPIR_async_handoff_forget_push(void *state)
{
    MPII_async_handoff_push((struct handoff_task *) state - 1);
}

/* ---- wait for the issue of earlier tasks ---- */

static int issue_nothing(struct handoff_task *t)
{
    return MPI_SUCCESS;
}

void MPIR_async_handoff_wait_issued(void)
{
    struct handoff_task t;
    t.issue = issue_nothing;
    MPII_async_handoff_run_blocking(&t, MPI_STATUS_IGNORE);
}
