/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* Rank 0 starts an access epoch to rank 1 while the posts of the other ranks, which match its
 * second start, have already arrived. The first start must match only the post of rank 1.
 */

#include "mpitest.h"

#ifdef MULTI_TESTS
#define run rma_pscw_early_post
int run(const char *arg);
#endif

#define INIT_VAL -1
#define PUT_VAL 42

int run(const char *arg)
{
    int errs = 0;
    int rank, size;
    MPI_Comm comm = MPI_COMM_WORLD;

    MPI_Comm_rank(comm, &rank);
    MPI_Comm_size(comm, &size);
    if (size < 3) {
        printf("This test requires at least 3 processes\n");
        MPI_Abort(comm, 1);
    }

    int *buf;
    MPI_Win win;
    MPI_Win_allocate(sizeof(int), sizeof(int), MPI_INFO_NULL, comm, &buf, &win);

    int first[] = { 0, 1 };
    MPI_Group world_group, origin, late, early;
    MPI_Comm_group(comm, &world_group);
    MPI_Group_incl(world_group, 1, &first[0], &origin);
    MPI_Group_incl(world_group, 1, &first[1], &late);
    MPI_Group_excl(world_group, 2, first, &early);

    if (rank == 0) {
        int val = PUT_VAL;

        for (int i = 2; i < size; i++)
            MPI_Recv(NULL, 0, MPI_INT, i, 0, comm, MPI_STATUS_IGNORE);
        MPI_Send(NULL, 0, MPI_INT, 1, 0, comm);

        MPI_Win_start(late, 0, win);
        MPI_Put(&val, 1, MPI_INT, 1, 0, 1, MPI_INT, win);
        MPI_Win_complete(win);

        MPI_Win_start(early, 0, win);
        for (int i = 2; i < size; i++)
            MPI_Put(&val, 1, MPI_INT, i, 0, 1, MPI_INT, win);
        MPI_Win_complete(win);
    } else {
        if (rank == 1) {
            MPI_Recv(NULL, 0, MPI_INT, 0, 0, comm, MPI_STATUS_IGNORE);
            /* let rank 0 enter its start; a put issued before the post is overwritten below */
            MTestSleep(1);
        }
        *buf = INIT_VAL;
        MPI_Win_post(origin, 0, win);
        if (rank > 1)
            MPI_Send(NULL, 0, MPI_INT, 0, 0, comm);
        MPI_Win_wait(win);

        if (*buf != PUT_VAL) {
            errs++;
            printf("%d: expected %d, got %d\n", rank, PUT_VAL, *buf);
        }
    }

    MPI_Group_free(&world_group);
    MPI_Group_free(&origin);
    MPI_Group_free(&late);
    MPI_Group_free(&early);
    MPI_Win_free(&win);

    return errs;
}
