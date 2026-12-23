/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "adio.h"
#include "adio_extern.h"
#include "ad_tuning.h"

#include <pthread.h>
/* Function for running in another thread for doing the file reading while the
 * main thread is doing data aggregation - useful only when multiple rounds are
 * needed due to file size relative to the read buffer size and number of
 * aggregators */

void *ADIOI_IO_Thread_Func(void *vptr_args)
{
    ADIOI_IO_ThreadFuncData *args = (ADIOI_IO_ThreadFuncData *) vptr_args;

    ADIOI_Assert(args->size == (int) (args->size));

    if (args->io_kind == ADIOI_READ) {
        ADIO_ReadContig(args->fd, args->buf, args->size, MPI_BYTE,
                        ADIO_EXPLICIT_OFFSET, args->offset, args->status, &(args->error_code));
    } else {
        ADIO_WriteContig(args->fd, args->buf, args->size, MPI_BYTE,
                         ADIO_EXPLICIT_OFFSET, args->offset, args->status, &(args->error_code));
    }
    pthread_exit(&(args->error_code));
    return NULL;
}

/* ROMIO_PTHREADIO=N keeps up to N writes in flight (1 if it is 0, i.e.
 * pthreadio is off and the helper is not used).  The caller fills a free
 * buffer while they run, so it needs depth + 1 buffers, used in turn: write k
 * from buffer k % (depth + 1).  A buffer is reused only after the write that
 * last used it has been waited for, because the oldest write is always waited
 * for first. */
void ADIOI_IO_Thread_init(ADIOI_IO_Thread * t)
{
    t->depth = MPL_MAX(1, MPL_MIN(romio_pthreadio, ADIOI_IO_THREAD_MAX_DEPTH));
    t->head = 0;
    t->n = 0;
}

/* Wait for the oldest write in flight and return its error code. */
static int wait_oldest(ADIOI_IO_Thread * t)
{
    ADIOI_IO_Thread_slot *s = &t->slot[t->head];

    pthread_join(s->thread, NULL);
    t->head = (t->head + 1) % t->depth;
    t->n--;
    return s->args.error_code;
}

/* Make room for one more write: if depth writes are in flight, wait for the
 * oldest.  Returns its error code. */
int ADIOI_IO_Thread_ready(ADIOI_IO_Thread * t)
{
    if (t->n < t->depth)
        return MPI_SUCCESS;
    return wait_oldest(t);
}

/* Wait for every write in flight and return the first error code. */
int ADIOI_IO_Thread_wait(ADIOI_IO_Thread * t)
{
    int err = MPI_SUCCESS, e;

    while (t->n) {
        e = wait_oldest(t);
        if (err == MPI_SUCCESS)
            err = e;
    }
    return err;
}

/* Write size bytes of buf at offset in a background thread, once there is
 * room in the ring.  The caller must not touch buf until this write has been
 * waited for.  If no thread can be created, the write is done synchronously.
 * Returns the first error of a completed write or of this one; nothing is
 * written if a completed write failed. */
int ADIOI_IO_Thread_start(ADIOI_IO_Thread * t, ADIO_File fd, char *buf,
                          MPI_Count size, ADIO_Offset offset)
{
    ADIOI_IO_Thread_slot *s;
    int err;

    err = ADIOI_IO_Thread_ready(t);
    if (err != MPI_SUCCESS)
        return err;

    s = &t->slot[(t->head + t->n) % t->depth];
    s->args.fd = fd;
    s->args.io_kind = ADIOI_WRITE;
    s->args.buf = buf;
    s->args.size = size;
    s->args.offset = offset;
    s->args.status = &s->status;
    s->args.error_code = MPI_SUCCESS;

    if (pthread_create(&s->thread, NULL, ADIOI_IO_Thread_Func, &s->args) == 0) {
        t->n++;
        return MPI_SUCCESS;
    }
    ADIO_WriteContig(fd, buf, size, MPI_BYTE, ADIO_EXPLICIT_OFFSET, offset, &s->status, &err);
    return err;
}

/* With ROMIO_PTHREADIO, the writes run in the background and the data
 * exchange of the two-phase write becomes the limit: receiving into a
 * derived datatype makes MPI unpack every piece into the collective buffer
 * in one thread.  When the pieces are fragmented, the drivers instead
 * receive each sender's data contiguously into a staging buffer with
 * ADIOI_Stage_irecv() and copy the pieces into place with a few threads
 * with ADIOI_Stage_scatter(). */
#define ADIOI_STAGE_MAX_THREADS 16

/* Use the staging buffer for this round?  Only if some sender's data is in
 * more than one piece (npieces > nsrcs) and it all fits. */
int ADIOI_Stage_use(ADIO_File fd, ADIOI_Stage * st, MPI_Count npieces, int nsrcs, MPI_Count total)
{
    return st->buf != NULL && !fd->atomicity && npieces > nsrcs && total <= st->size;
}

/* Post the receive of each sender's recv_size[i] bytes, using
 * requests[0 .. nsrcs - 1]: into the derived datatypes recv_types[] (built on
 * absolute addresses) if the round is not staged, otherwise contiguously into
 * the staging buffer. */
void ADIOI_Stage_irecv(ADIO_File fd, ADIOI_Stage * st, int staged, MPI_Datatype * recv_types,
                       MPI_Count * recv_size, int nprocs, int nsrcs, int iter,
                       MPI_Request * requests)
{
    MPI_Count pos = 0;
    int i, j = 0;

    if (!staged) {
        for (i = 0; i < nprocs; i++) {
            if (recv_size[i]) {
                MPI_Irecv(MPI_BOTTOM, 1, recv_types[j], i, ADIOI_COLL_TAG(i, iter), fd->comm,
                          requests + j);
                j++;
            }
        }
        return;
    }
    st->nsrcs = nsrcs;
    st->srcs = (int *) ADIOI_Malloc((nsrcs + 1) * sizeof(int));
    st->pos = (MPI_Count *) ADIOI_Malloc((nsrcs + 1) * sizeof(MPI_Count));
    for (i = 0; i < nprocs; i++) {
        if (recv_size[i]) {
            st->srcs[j] = i;
            st->pos[j] = pos;
            MPI_Irecv_c(st->buf + pos, recv_size[i], MPI_BYTE, i, ADIOI_COLL_TAG(i, iter),
                        fd->comm, requests + j);
            pos += recv_size[i];
            j++;
        }
    }
}

typedef struct {
    ADIOI_Stage *st;
    ADIOI_Access *others_req;
    MPI_Count *count, *start_pos, *partial_recv;
    int tid, nthreads;
} stage_scatter_args;

static void *stage_scatter_func(void *vargs)
{
    stage_scatter_args *a = (stage_scatter_args *) vargs;
    ADIOI_Stage *st = a->st;

    for (int j = a->tid; j < st->nsrcs; j += a->nthreads) {
        int i = st->srcs[j];
        char *p = st->buf + st->pos[j];
        MPI_Count k, len, end = a->start_pos[i] + a->count[i];

        for (k = a->start_pos[i]; k < end; k++) {
            len = a->others_req[i].lens[k];
            /* the last piece may be received only in part */
            if (k == end - 1 && a->partial_recv && a->partial_recv[i])
                len = a->partial_recv[i];
            memcpy((char *) (uintptr_t) a->others_req[i].mem_ptrs[k], p, (size_t) len);
            p += len;
        }
    }
    return NULL;
}

/* Once the receives posted by ADIOI_Stage_irecv() have completed, copy each
 * sender's pieces from the staging buffer to their places in the collective
 * buffer (others_req[i].mem_ptrs), with ROMIO_PTHREADIO_SCATTER threads.  A
 * thread that cannot be created leaves its share to the calling thread.
 * partial_recv may be NULL. */
void ADIOI_Stage_scatter(ADIOI_Stage * st, ADIOI_Access * others_req, MPI_Count * count,
                         MPI_Count * start_pos, MPI_Count * partial_recv)
{
    pthread_t threads[ADIOI_STAGE_MAX_THREADS];
    stage_scatter_args args[ADIOI_STAGE_MAX_THREADS];
    int created[ADIOI_STAGE_MAX_THREADS];
    int t, nthreads;

    nthreads = MPL_MIN(MPL_MIN(romio_pthreadio_scatter, ADIOI_STAGE_MAX_THREADS), st->nsrcs);

    for (t = 0; t < nthreads; t++) {
        args[t].st = st;
        args[t].others_req = others_req;
        args[t].count = count;
        args[t].start_pos = start_pos;
        args[t].partial_recv = partial_recv;
        args[t].tid = t;
        args[t].nthreads = nthreads;
    }
    for (t = 1; t < nthreads; t++)
        created[t] = (pthread_create(&threads[t], NULL, stage_scatter_func, &args[t]) == 0);
    if (nthreads > 0)
        stage_scatter_func(&args[0]);
    for (t = 1; t < nthreads; t++) {
        if (created[t])
            pthread_join(threads[t], NULL);
        else
            stage_scatter_func(&args[t]);
    }
    ADIOI_Free(st->srcs);
    ADIOI_Free(st->pos);
    st->srcs = NULL;
    st->pos = NULL;
}

/* Allocate a staging buffer of size bytes if ROMIO_PTHREADIO and
 * ROMIO_PTHREADIO_SCATTER are set; otherwise st->buf stays NULL and the
 * drivers receive into derived datatypes as before. */
void ADIOI_Stage_init(ADIOI_Stage * st, MPI_Count size)
{
    st->buf = NULL;
    st->size = 0;
    st->srcs = NULL;
    st->pos = NULL;
    st->nsrcs = 0;
    if (romio_pthreadio && romio_pthreadio_scatter && size > 0) {
        st->buf = (char *) ADIOI_Malloc(size);
        st->size = size;
    }
}

void ADIOI_Stage_free(ADIOI_Stage * st)
{
    if (st->buf)
        ADIOI_Free(st->buf);
    st->buf = NULL;
}
