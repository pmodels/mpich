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

/* ---- request-based RMA ---- */

/* The origin and result datatypes can be MPI_DATATYPE_NULL (MPI_NO_OP) */
static void rma_datatype_add_ref(MPI_Datatype datatype)
{
    if (datatype != MPI_DATATYPE_NULL) {
        MPIR_Datatype_add_ref_if_not_builtin(datatype);
    }
}

static void rma_datatype_release(MPI_Datatype datatype)
{
    if (datatype != MPI_DATATYPE_NULL) {
        MPIR_Datatype_release_if_not_builtin(datatype);
    }
}

/* Runs on the progress thread after the issue: drops what new_rma's caller held */
static void release_rma(struct handoff_task *t)
{
    rma_datatype_release(t->u.rma.origin_datatype);
    rma_datatype_release(t->u.rma.result_datatype);
}

static int issue_rput(struct handoff_task *t)
{
    struct handoff_rma *a = &t->u.rma;
    int mpi_errno = MPID_Rput(a->origin_addr, a->origin_count, a->origin_datatype,
                              a->target_rank, a->target_disp, a->target_count,
                              a->target_datatype, a->win, &t->req);
    release_rma(t);
    return mpi_errno;
}

static int issue_rget(struct handoff_task *t)
{
    struct handoff_rma *a = &t->u.rma;
    int mpi_errno = MPID_Rget((void *) a->origin_addr, a->origin_count, a->origin_datatype,
                              a->target_rank, a->target_disp, a->target_count,
                              a->target_datatype, a->win, &t->req);
    release_rma(t);
    return mpi_errno;
}

static int issue_raccumulate(struct handoff_task *t)
{
    struct handoff_rma *a = &t->u.rma;
    int mpi_errno = MPID_Raccumulate(a->origin_addr, a->origin_count, a->origin_datatype,
                                     a->target_rank, a->target_disp, a->target_count,
                                     a->target_datatype, a->op, a->win, &t->req);
    release_rma(t);
    return mpi_errno;
}

static int issue_rget_accumulate(struct handoff_task *t)
{
    struct handoff_rma *a = &t->u.rma;
    int mpi_errno = MPID_Rget_accumulate(a->origin_addr, a->origin_count, a->origin_datatype,
                                         a->result_addr, a->result_count, a->result_datatype,
                                         a->target_rank, a->target_disp, a->target_count,
                                         a->target_datatype, a->op, a->win, &t->req);
    release_rma(t);
    return mpi_errno;
}

/* Takes a task with a handoff request for an RMA operation on win; the caller fills in the
 * origin and result, then pushes it with push_rma */
static int new_rma(int (*issue) (struct handoff_task * t), int target_rank,
                   MPI_Aint target_disp, MPI_Aint target_count, MPI_Datatype target_datatype,
                   MPIR_Win * win, struct handoff_task **task, MPIR_Request ** request)
{
    struct handoff_task *t;
    int mpi_errno = MPII_async_handoff_new_nonblocking(MPIR_REQUEST_KIND__RMA, win->comm_ptr,
                                                       target_datatype, &t, request);
    if (mpi_errno == MPI_SUCCESS) {
        struct handoff_rma *a = &t->u.rma;
        t->issue = issue;
        a->origin_datatype = MPI_DATATYPE_NULL;
        a->result_datatype = MPI_DATATYPE_NULL;
        a->target_rank = target_rank;
        a->target_disp = target_disp;
        a->target_count = target_count;
        a->target_datatype = target_datatype;
        a->win = win;
        *task = t;
    }
    return mpi_errno;
}

static void push_rma(struct handoff_task *t)
{
    rma_datatype_add_ref(t->u.rma.origin_datatype);
    rma_datatype_add_ref(t->u.rma.result_datatype);
    MPII_async_handoff_push(t);
}

int MPIR_async_handoff_rput(const void *origin_addr, MPI_Aint origin_count,
                            MPI_Datatype origin_datatype, int target_rank, MPI_Aint target_disp,
                            MPI_Aint target_count, MPI_Datatype target_datatype, MPIR_Win * win,
                            MPIR_Request ** request)
{
    struct handoff_task *t;
    int mpi_errno = new_rma(issue_rput, target_rank, target_disp, target_count, target_datatype,
                            win, &t, request);
    if (mpi_errno == MPI_SUCCESS) {
        t->u.rma.origin_addr = origin_addr;
        t->u.rma.origin_count = origin_count;
        t->u.rma.origin_datatype = origin_datatype;
        push_rma(t);
    }
    return mpi_errno;
}

int MPIR_async_handoff_rget(void *origin_addr, MPI_Aint origin_count,
                            MPI_Datatype origin_datatype, int target_rank, MPI_Aint target_disp,
                            MPI_Aint target_count, MPI_Datatype target_datatype, MPIR_Win * win,
                            MPIR_Request ** request)
{
    struct handoff_task *t;
    int mpi_errno = new_rma(issue_rget, target_rank, target_disp, target_count, target_datatype,
                            win, &t, request);
    if (mpi_errno == MPI_SUCCESS) {
        t->u.rma.origin_addr = origin_addr;
        t->u.rma.origin_count = origin_count;
        t->u.rma.origin_datatype = origin_datatype;
        push_rma(t);
    }
    return mpi_errno;
}

int MPIR_async_handoff_raccumulate(const void *origin_addr, MPI_Aint origin_count,
                                   MPI_Datatype origin_datatype, int target_rank,
                                   MPI_Aint target_disp, MPI_Aint target_count,
                                   MPI_Datatype target_datatype, MPI_Op op, MPIR_Win * win,
                                   MPIR_Request ** request)
{
    struct handoff_task *t;
    int mpi_errno = new_rma(issue_raccumulate, target_rank, target_disp, target_count,
                            target_datatype, win, &t, request);
    if (mpi_errno == MPI_SUCCESS) {
        t->u.rma.origin_addr = origin_addr;
        t->u.rma.origin_count = origin_count;
        t->u.rma.origin_datatype = origin_datatype;
        t->u.rma.op = op;
        push_rma(t);
    }
    return mpi_errno;
}

int MPIR_async_handoff_rget_accumulate(const void *origin_addr, MPI_Aint origin_count,
                                       MPI_Datatype origin_datatype, void *result_addr,
                                       MPI_Aint result_count, MPI_Datatype result_datatype,
                                       int target_rank, MPI_Aint target_disp,
                                       MPI_Aint target_count, MPI_Datatype target_datatype,
                                       MPI_Op op, MPIR_Win * win, MPIR_Request ** request)
{
    struct handoff_task *t;
    int mpi_errno = new_rma(issue_rget_accumulate, target_rank, target_disp, target_count,
                            target_datatype, win, &t, request);
    if (mpi_errno == MPI_SUCCESS) {
        t->u.rma.origin_addr = origin_addr;
        t->u.rma.origin_count = origin_count;
        t->u.rma.origin_datatype = origin_datatype;
        t->u.rma.result_addr = result_addr;
        t->u.rma.result_count = result_count;
        t->u.rma.result_datatype = result_datatype;
        t->u.rma.op = op;
        push_rma(t);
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
