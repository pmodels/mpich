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
 */

/* Lock-free stack pushed by any thread and swapped out whole by the progress thread.
 * Every pushing thread writes the head, so it has a cache line to itself. */
struct task_stack {
    MPL_atomic_ptr_t head;
} MPL_ATTR_ALIGNED(MPL_CACHELINE_SIZE);

static struct task_stack task_stack = { MPL_ATOMIC_PTR_T_INITIALIZER(NULL) };

static struct handoff_task *pending_tasks;      /* issued tasks; progress thread only */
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
        MPIR_Assert(MPL_atomic_relaxed_load_ptr(&task_stack.head) == NULL && pending_tasks == NULL);
        MPIR_Progress_hook_deactivate(handoff_hook_id);
        MPIR_Progress_hook_deregister(handoff_hook_id);
        handoff_hook_id = -1;

        MPII_async_handoff_request_finalize();
    }
    return MPI_SUCCESS;
}

/* Waits until the progress thread has finished every task before the thread stops */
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
int MPII_async_handoff_run_blocking(struct handoff_task *t, MPI_Status * status)
{
    t->req = NULL;
    t->status = status;
    MPL_atomic_relaxed_store_int(&t->done, 0);

    stack_push(&task_stack, t);
    while (!MPL_atomic_acquire_load_int(&t->done)) {
        cpu_pause();
    }
    return t->mpi_errno;
}

/* ---- handoff requests ---- */

/* Called when the last reference of a handoff request is released */
void MPIR_async_handoff_request_free(MPIR_Request * req)
{
    MPII_async_handoff_request_unmap(req);
    if (req->comm) {
        MPIR_Comm_release(req->comm);
    }
    MPL_free(req);
}

/* ---- progress thread side ---- */

/* Hands the task's result back; the task must not be touched after done is set */
static void finish_task(struct handoff_task *t, int mpi_errno)
{
    if (mpi_errno == MPI_SUCCESS) {
        mpi_errno = MPIR_Request_completion_processing(t->req, t->status);
    }
    if (t->req) {
        MPIR_Request_free(t->req);
    }
    t->mpi_errno = mpi_errno;
    MPL_atomic_release_store_int(&t->done, 1);
}

static void issue_task(struct handoff_task *t)
{
    int mpi_errno = t->issue(t);
    if (mpi_errno) {
        t->req = NULL;
        finish_task(t, mpi_errno);
    } else {
        t->next = pending_tasks;
        pending_tasks = t;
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
        if (MPIR_Request_is_complete(t->req)) {
            *pp = t->next;
            finish_task(t, MPI_SUCCESS);
        } else {
            pp = &t->next;
        }
    }
}

static int handoff_progress(int vci, int *made_progress)
{
    if (!MPIR_is_progress_thread) {
        return MPI_SUCCESS;
    }

    issue_new_tasks();
    poll_pending_tasks();
    /* answer MPIR_async_handoff_drain once nothing is left */
    if (MPL_atomic_relaxed_load_int(&drain_state) == DRAIN_REQUESTED && pending_tasks == NULL &&
        MPL_atomic_relaxed_load_ptr(&task_stack.head) == NULL) {
        MPL_atomic_release_store_int(&drain_state, DRAIN_DONE);
    }

    return MPI_SUCCESS;
}
