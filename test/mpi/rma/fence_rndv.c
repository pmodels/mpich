/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <stdlib.h>
#include "mpitest.h"

#ifdef MULTI_TESTS
#define run rma_fence_rndv
int run(const char *arg);
#endif

/* Large point-to-point messages followed by gets completed with fence. With the
 * ch4:ofi rendezvous read or write protocol, the rendezvous transfers complete on
 * the same counter that a window without its own counter uses for fence. The
 * testlist forces that path; the gets must have arrived when the fence returns. */

#define MSG_COUNT (128 * 1024)
#define NMSG 2
#define WIN_COUNT (128 * 1024)
#define NGET 16

static double value(int rank, int i)
{
    return rank * 1000.0 + i;
}

int run(const char *arg)
{
    int errs = 0;
    int rank, size;
    MPI_Comm comm = MPI_COMM_WORLD;

    MPI_Comm_rank(comm, &rank);
    MPI_Comm_size(comm, &size);
    int right = (rank + 1) % size;
    int left = (rank + size - 1) % size;

    /* rendezvous traffic: every rank both sends and receives */
    double *sbuf = malloc(MSG_COUNT * sizeof(double));
    double *rbuf = malloc(MSG_COUNT * sizeof(double));
    for (int i = 0; i < MSG_COUNT; i++) {
        sbuf[i] = value(rank, i);
    }
    for (int m = 0; m < NMSG; m++) {
        MPI_Sendrecv(sbuf, MSG_COUNT, MPI_DOUBLE, right, m,
                     rbuf, MSG_COUNT, MPI_DOUBLE, left, m, comm, MPI_STATUS_IGNORE);
        if (rbuf[MSG_COUNT - 1] != value(left, MSG_COUNT - 1)) {
            errs++;
            printf("[%d] message %d: wrong data\n", rank, m);
        }
    }

    double *base;
    MPI_Win win;
    MPI_Win_allocate(WIN_COUNT * sizeof(double), sizeof(double), MPI_INFO_NULL, comm, &base, &win);
    for (int i = 0; i < WIN_COUNT; i++) {
        base[i] = value(rank, i);
    }
    double *getbuf = malloc(WIN_COUNT * sizeof(double));
    for (int i = 0; i < WIN_COUNT; i++) {
        getbuf[i] = -1.0;
    }

    MPI_Win_fence(0, win);
    int chunk = WIN_COUNT / NGET;
    for (int k = 0; k < NGET; k++) {
        MPI_Get(getbuf + k * chunk, chunk, MPI_DOUBLE, right, k * chunk, chunk, MPI_DOUBLE, win);
    }
    MPI_Win_fence(0, win);

    int bad = 0;
    for (int i = 0; i < WIN_COUNT; i++) {
        if (getbuf[i] != value(right, i)) {
            bad++;
        }
    }
    if (bad) {
        errs++;
        printf("[%d] %d of %d elements not arrived after fence\n", rank, bad, WIN_COUNT);
    }

    MPI_Win_free(&win);
    free(getbuf);
    free(sbuf);
    free(rbuf);

    return errs;
}
