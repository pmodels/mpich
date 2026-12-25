/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpiimpl.h"
#include "async_handoff_impl.h"

/* See mpir_async_handoff.h. Any thread pushes tasks onto a lock-free stack; a progress
 * hook, run only on the async progress thread, takes them in push order and issues them
 * through their issue functions (mpir_async_handoff_ops.c). The hook never reports
 * progress, so the progress loop goes on to poll the shm and netmod in the same pass.
 * How a task completes depends on its mode:
 *
 * Blocking operations handoff design:
 *
 *     ---- user thread ----
 *     MPID_Send(args):
 *         task t on my stack {args, done = 0}
 *         push(task_stack, &t)
 *         while (!t.done) pause()              // private flag: no progress, no lock
 *         return t.mpi_errno
 *
 *     ---- async thread, every progress pass ----
 *     handoff_progress():
 *         // 1. issue new tasks, move to pending
 *         for t in swap(task_stack) in push order:
 *             issue(t)                         // MPID_Isend/MPID_Irecv
 *             pending.push(t)
 *
 *         // 2. scan pending for completions
 *         for t in pending:                    // at most one per blocked user thread
 *             if (is_complete(t.req)):
 *                 pending.remove(t)
 *                 t.mpi_errno = completion_processing(t.req); free(t.req)
 *                 t.done = 1                   // last touch: the caller's frame goes away
 *
 * Nonblocking operations handoff design:
 *
 *     ---- user thread ----
 *     MPID_Isend(args, &request):
 *         t = malloc task {args}               // the handoff request is its first member
 *         t.hreq.cc = 1; t.hreq.cc_ptr = &t.hreq.cc
 *         t.hreq.handle = handle-table entry   // refs: user + task
 *         push(task_stack, t)
 *         request = &t.hreq                    // returns at once
 *
 *     MPI_Wait(hreq):
 *         while (!is_complete(hreq)) pause()   // reads *hreq.cc_ptr; skips progress
 *         // on completion, is_complete copies t.req.status into hreq.status
 *
 *     MPI_Request_free(hreq):                  // last reference
 *         clear the handle entry
 *         if (hreq.cc_ptr != &hreq.cc)         // a real request exists
 *             push(release_stack, t)           // its free takes the VCI lock: leave it
 *         else free(t)
 *
 *     ---- async thread, every progress pass ----
 *     handoff_progress():
 *         // 1. issue new tasks, switch cc_ptr, forget them
 *         for t in swap(task_stack) in push order:
 *             t.req = issue(t)                 // MPID_Isend/MPID_Irecv
 *             if (error or !t.req)
 *                 t.hreq.status.MPI_ERROR = error; t.hreq.cc--   // complete it ourselves
 *             else
 *                 write_barrier()              // t.req visible before the switch
 *                 t.hreq.cc_ptr = t.req.cc_ptr // waiters now see the real counter
 *             drop the task's reference        // last touch of t
 *
 *         // 2. free released requests, under the VCI it polls
 *         for t in swap(release_stack):
 *             free(t.req); free(t)
 *
 * Split operations: blocking tasks with no real request. The hook calls the task's start
 * when it issues the task and keeps the task in pending; each pass then calls its test,
 * and the task finishes, like a blocking one, once the test reports done or fails.
 *
 * Fire-and-forget: the task is malloc'ed with its state after it; the hook issues it and
 * frees it, and nobody waits on it.
 *
 * Persistent start: the caller marks the persistent request active and incomplete and
 * waits on it. MPID_Startall, run by the hook, points its cc_ptr at the real
 * request; with nothing issued (MPI_PROC_NULL), the hook completes it.
 */

/* Lock-free stack pushed by any thread and swapped out whole by the progress thread.
 * Every pushing thread writes the head, so it has a cache line to itself. */
struct task_stack {
    MPL_atomic_ptr_t head;
} MPL_ATTR_ALIGNED(MPL_CACHELINE_SIZE);

static struct task_stack task_stack = { MPL_ATOMIC_PTR_T_INITIALIZER(NULL) };

/* freed handoff requests whose real request the progress thread is to release */
static struct task_stack release_stack = { MPL_ATOMIC_PTR_T_INITIALIZER(NULL) };

static struct handoff_task *pending_tasks;      /* issued blocking tasks; progress thread only */
/* Set while handoff_progress runs. An issued task can poll progress itself (a bsend
 * waits for buffer space), and the nested call must not issue the next task inside it:
 * that would break the issue order and can relock what the task holds. */
static bool in_handoff_progress;
static int handoff_hook_id = -1;

/* MPIR_async_handoff_drain asks for DRAIN_REQUESTED; the progress thread answers with
 * DRAIN_DONE once no task is left */
enum { DRAIN_NONE, DRAIN_REQUESTED, DRAIN_DONE };
static MPL_atomic_int_t drain_state = MPL_ATOMIC_INT_T_INITIALIZER(DRAIN_NONE);

static int handoff_progress(int vci, int *made_progress);

int MPIR_async_handoff_init(void)
{
    int mpi_errno = MPI_SUCCESS;

    mpi_errno = MPIR_Progress_hook_register(-1, handoff_progress, &handoff_hook_id);
    MPIR_ERR_CHECK(mpi_errno);
    MPIR_Progress_hook_activate(handoff_hook_id);

    MPII_async_handoff_request_init();

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIR_async_handoff_finalize(void)
{
    if (handoff_hook_id >= 0) {
        MPIR_Assert(MPL_atomic_relaxed_load_ptr(&task_stack.head) == NULL &&
                    MPL_atomic_relaxed_load_ptr(&release_stack.head) == NULL &&
                    pending_tasks == NULL);
        MPIR_Progress_hook_deactivate(handoff_hook_id);
        MPIR_Progress_hook_deregister(handoff_hook_id);
        handoff_hook_id = -1;

        MPII_async_handoff_request_finalize();
    }
    return MPI_SUCCESS;
}

/* Waits until the progress thread has issued every task, finished every blocking one
 * and released the real requests of freed handoff requests, before the thread stops */
void MPIR_async_handoff_drain(void)
{
    MPL_atomic_release_store_int(&drain_state, DRAIN_REQUESTED);
    while (MPL_atomic_acquire_load_int(&drain_state) != DRAIN_DONE) {
        MPL_thread_yield();
    }
    MPL_atomic_relaxed_store_int(&drain_state, DRAIN_NONE);
}

/* ---- caller side ---- */

static void stack_push(struct task_stack *stack, struct handoff_task *t)
{
    void *head;
    do {
        head = MPL_atomic_relaxed_load_ptr(&stack->head);
        t->next = head;
    } while (MPL_atomic_cas_ptr(&stack->head, head, t) != head);
}

void MPII_async_handoff_push(struct handoff_task *t)
{
    stack_push(&task_stack, t);
}

static void cpu_pause(void)
{
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("yield");
#else
    MPL_atomic_compiler_barrier();
#endif
}

/* Pushes a stack-held task and waits for the progress thread to finish it. The progress
 * thread is the only one polling, so spin on the flag instead. */
static int run_and_wait(struct handoff_task *t, enum handoff_mode mode, MPI_Status * status)
{
    t->mode = mode;
    t->req = NULL;
    t->status = status;
    MPL_atomic_relaxed_store_int(&t->done, 0);

    stack_push(&task_stack, t);
    while (!MPL_atomic_acquire_load_int(&t->done)) {
        cpu_pause();
    }
    return t->mpi_errno;
}

int MPII_async_handoff_run_blocking(struct handoff_task *t, MPI_Status * status)
{
    return run_and_wait(t, HANDOFF_BLOCKING, status);
}

int MPII_async_handoff_run_split(struct handoff_task *t)
{
    return run_and_wait(t, HANDOFF_SPLIT, MPI_STATUS_IGNORE);
}

/* Takes a task with a fresh handoff request; the caller fills in issue and u, then
 * pushes it */
int MPII_async_handoff_new_nonblocking(MPIR_Request_kind_t kind, MPIR_Comm * comm,
                                       MPI_Datatype datatype, struct handoff_task **task,
                                       MPIR_Request ** request)
{
    int mpi_errno = MPI_SUCCESS;

    /* two references: the caller's, and the task's until it is issued */
    MPIR_Request *req = MPIR_async_handoff_request_create(kind, 2, sizeof(struct handoff_task));
    MPIR_ERR_CHKANDJUMP(!req, mpi_errno, MPI_ERR_OTHER, "**nomemreq");
    /* the request is the first member of the task */
    struct handoff_task *t = (struct handoff_task *) req;

    /* req->comm keeps comm alive until the task is issued; the datatype needs its own */
    req->comm = comm;
    MPIR_Comm_add_ref(comm);
    MPIR_Datatype_add_ref_if_not_builtin(datatype);
    t->datatype = datatype;
    t->mode = HANDOFF_NONBLOCKING;
    t->req = NULL;

    *task = t;
    *request = req;

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Takes a task for the start of preq and marks preq active and incomplete until the
 * progress thread has started it; the caller fills in issue, then pushes it */
int MPII_async_handoff_new_pstart(MPIR_Request * preq, struct handoff_task **task)
{
    int mpi_errno = MPI_SUCCESS;

    struct handoff_task *t = MPL_malloc(sizeof(struct handoff_task), MPL_MEM_OTHER);
    MPIR_ERR_CHKANDJUMP(!t, mpi_errno, MPI_ERR_OTHER, "**nomem");

    preq->u.persist.is_active = true;
    preq->u.persist.real_request = NULL;
    preq->cc_ptr = &preq->cc;
    MPIR_cc_set(&preq->cc, 1);
    /* the task's reference, released after the start */
    MPIR_Request_add_ref(preq);

    t->mode = HANDOFF_PSTART;
    t->u.pstart.preq = preq;
    *task = t;

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* ---- handoff requests ---- */

/* Copies the status of the real request into a completed handoff request whose cc_ptr
 * was switched; called by MPIR_Request_is_complete after its read barrier, which makes
 * t->req visible */
void MPIR_async_handoff_request_sync(MPIR_Request * req)
{
    struct handoff_task *t = (struct handoff_task *) req;
    req->status = t->req->status;
}

/* Called when the last reference of a handoff request is released */
void MPIR_async_handoff_request_free(MPIR_Request * req)
{
    struct handoff_task *t = (struct handoff_task *) req;

    MPII_async_handoff_request_unmap(req);
    if (req->comm) {
        MPIR_Comm_release(req->comm);
    }
    /* The progress thread switches cc_ptr before it drops the task's reference, and
     * references are released with atomic decrements, so the thread releasing the last
     * one sees the switch. */
    if (req->cc_ptr != &req->cc) {
        /* the progress thread frees the real request, so this thread takes no vci lock */
        stack_push(&release_stack, t);
    } else {
        MPL_free(t);
    }
}

/* ---- progress thread side ---- */

/* Blocking: hands the task's result back; the task must not be touched after done is
 * set */
static void finish_task(struct handoff_task *t, int mpi_errno)
{
    if (mpi_errno == MPI_SUCCESS && t->req) {
        mpi_errno = MPIR_Request_completion_processing(t->req, t->status);
    }
    if (t->req) {
        MPIR_Request_free(t->req);
    }
    t->mpi_errno = mpi_errno;
    MPL_atomic_release_store_int(&t->done, 1);
}

/* Nonblocking: passes an issued real request, or the issue error, to the handoff
 * request */
static void hand_over(struct handoff_task *t, int mpi_errno)
{
    MPIR_Request *req = &t->req_head;

    if (mpi_errno || t->req == NULL) {
        /* nothing to wait for: complete the handoff request itself */
        req->status.MPI_ERROR = mpi_errno;
        /* an atomic decrement, so the status is visible before the request completes */
        int incomplete;
        MPIR_cc_decr(&req->cc, &incomplete);
    } else {
        /* From here on, a waiting thread checks the real request's completion counter.
         * The write barrier orders the store of t->req before the switch of cc_ptr; it
         * pairs with the read barrier in MPIR_Request_is_complete. A waiter that
         * still sees the old cc_ptr reads the handoff request's own counter, which stays
         * at 1, so a late view only delays it; waiters reload cc_ptr on each check (see
         * the compiler barrier in MPIDI_progress_test). */
        MPL_atomic_write_barrier();
        req->cc_ptr = t->req->cc_ptr;
    }
    /* drops the task's reference; the request may be freed after this */
    MPIR_Request_free(req);
}

/* Persistent start: completes preq when nothing was issued (MPI_PROC_NULL) */
static void finish_pstart(struct handoff_task *t)
{
    MPIR_Request *preq = t->u.pstart.preq;

    if (preq->cc_ptr == &preq->cc && !MPIR_cc_is_complete(&preq->cc)) {
        int incomplete;
        MPIR_cc_decr(&preq->cc, &incomplete);
    }
    /* drops the task's reference */
    MPIR_Request_free(preq);
    MPL_free(t);
}

static void issue_task(struct handoff_task *t)
{
    int mpi_errno = t->issue(t);
    if (mpi_errno) {
        t->req = NULL;
    }

    switch (t->mode) {
        case HANDOFF_BLOCKING:
            if (mpi_errno || t->req == NULL) {
                /* failed, or nothing to wait for (a probe) */
                finish_task(t, mpi_errno);
            } else {
                t->next = pending_tasks;
                pending_tasks = t;
            }
            break;
        case HANDOFF_NONBLOCKING:
            MPIR_Datatype_release_if_not_builtin(t->datatype);
            hand_over(t, mpi_errno);
            break;
        case HANDOFF_PSTART:
            finish_pstart(t);
            break;
        case HANDOFF_FORGET:
            MPL_free(t);
            break;
        case HANDOFF_SPLIT:
            if (mpi_errno) {
                finish_task(t, mpi_errno);
            } else {
                t->next = pending_tasks;
                pending_tasks = t;
            }
            break;
    }
}

/* Takes all new tasks, and issues them in the order they were pushed */
static void issue_new_tasks(void)
{
    if (MPL_atomic_relaxed_load_ptr(&task_stack.head) == NULL) {
        return;
    }

    struct handoff_task *t = MPL_atomic_swap_ptr(&task_stack.head, NULL);
    struct handoff_task *fifo = NULL;
    while (t) {
        struct handoff_task *next = t->next;
        t->next = fifo;
        fifo = t;
        t = next;
    }
    while (fifo) {
        t = fifo;
        fifo = fifo->next;
        issue_task(t);
    }
}

static void poll_pending_tasks(void)
{
    struct handoff_task **pp = &pending_tasks;
    while (*pp) {
        struct handoff_task *t = *pp;
        int mpi_errno = MPI_SUCCESS;
        bool done;
        if (t->mode == HANDOFF_SPLIT) {
            mpi_errno = t->u.split.test(t->u.split.state, &done);
        } else {
            done = MPIR_Request_is_complete(t->req);
        }
        if (mpi_errno || done) {
            *pp = t->next;
            finish_task(t, mpi_errno);
        } else {
            pp = &t->next;
        }
    }
}

static void release_freed_requests(void)
{
    if (MPL_atomic_relaxed_load_ptr(&release_stack.head) == NULL) {
        return;
    }

    struct handoff_task *t = MPL_atomic_swap_ptr(&release_stack.head, NULL);
    while (t) {
        struct handoff_task *next = t->next;
        MPIR_Request_free(t->req);
        MPL_free(t);
        t = next;
    }
}

static int handoff_progress(int vci, int *made_progress)
{
    if (!MPIR_is_progress_thread || in_handoff_progress) {
        return MPI_SUCCESS;
    }
    in_handoff_progress = true;

    issue_new_tasks();
    poll_pending_tasks();
    release_freed_requests();
    /* answer MPIR_async_handoff_drain once nothing is left */
    if (MPL_atomic_relaxed_load_int(&drain_state) == DRAIN_REQUESTED && pending_tasks == NULL &&
        MPL_atomic_relaxed_load_ptr(&task_stack.head) == NULL &&
        MPL_atomic_relaxed_load_ptr(&release_stack.head) == NULL) {
        MPL_atomic_release_store_int(&drain_state, DRAIN_DONE);
    }

    in_handoff_progress = false;
    return MPI_SUCCESS;
}
