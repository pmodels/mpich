/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include "mpitest.h"

#ifdef MULTI_TESTS
#define run rma_win_comm_free
int run(const char *arg);
#endif

/* Free the communicator used to create a window while the window is live, then create
 * a second window on a new communicator, which may reuse the context id of the freed
 * one. Both windows must still work, also after the other one is freed. */

static int check_get(MPI_Win win, const char *name, int rank, int target, int expected)
{
    int got = -1;

    MPI_Win_lock_all(0, win);
    MPI_Get(&got, 1, MPI_INT, target, 0, 1, MPI_INT, win);
    MPI_Win_unlock_all(win);

    if (got != expected) {
        printf("[%d] %s: got %d, expected %d\n", rank, name, got, expected);
        return 1;
    }
    return 0;
}

int run(const char *arg)
{
    int errs = 0;
    int rank, size;

    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);
    int target = (rank + 1) % size;

    int buf1 = 100 + rank;
    int buf2 = 200 + rank;
    MPI_Comm comm1, comm2;
    MPI_Win win1, win2;

    MPI_Comm_dup(MPI_COMM_WORLD, &comm1);
    MPI_Win_create(&buf1, sizeof(int), sizeof(int), MPI_INFO_NULL, comm1, &win1);
    MPI_Comm_free(&comm1);

    MPI_Comm_dup(MPI_COMM_WORLD, &comm2);
    MPI_Win_create(&buf2, sizeof(int), sizeof(int), MPI_INFO_NULL, comm2, &win2);
    MPI_Comm_free(&comm2);

    errs += check_get(win1, "win1", rank, target, 100 + target);
    errs += check_get(win2, "win2", rank, target, 200 + target);

    MPI_Win_free(&win1);
    errs += check_get(win2, "win2 after freeing win1", rank, target, 200 + target);

    MPI_Win_free(&win2);

    return errs;
}
