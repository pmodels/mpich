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
