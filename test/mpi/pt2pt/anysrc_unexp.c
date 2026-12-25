/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpitest.h"

#ifdef MULTI_TESTS
#define run pt2pt_anysrc_unexp
int run(const char *arg);
#endif

/* Post an MPI_ANY_SOURCE receive when its message has already arrived. Receiving
 * the second message (TAG_SYNC) first makes sure that the first one is unexpected. */

#define ITER 100
#define TAG_DATA 1
#define TAG_SYNC 2

int run(const char *arg)
{
    int errs = 0;
    int rank;

    MPI_Comm_rank(MPI_COMM_WORLD, &rank);

    for (int i = 0; i < ITER; i++) {
        if (rank == 1) {
            MPI_Send(&i, 1, MPI_INT, 0, TAG_DATA, MPI_COMM_WORLD);
            MPI_Send(NULL, 0, MPI_INT, 0, TAG_SYNC, MPI_COMM_WORLD);
        } else if (rank == 0) {
            int val = -1;
            MPI_Status status;
            MPI_Recv(NULL, 0, MPI_INT, 1, TAG_SYNC, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
            MPI_Recv(&val, 1, MPI_INT, MPI_ANY_SOURCE, TAG_DATA, MPI_COMM_WORLD, &status);
            if (val != i || status.MPI_SOURCE != 1 || status.MPI_TAG != TAG_DATA) {
                printf("iter %d: got val %d, source %d, tag %d\n", i, val,
                       status.MPI_SOURCE, status.MPI_TAG);
                errs++;
            }
        }
    }

    return errs;
}
