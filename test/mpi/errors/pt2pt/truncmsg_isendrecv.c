/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <stdlib.h>
#include "mpi.h"
#include "mpitest.h"

/* Test that MPI_Isendrecv reports a truncated receive */

static int test_isendrecv(int len)
{
    int errs = 0;
    int rank, err, errclass;
    MPI_Request req;

    MPI_Comm_rank(MPI_COMM_WORLD, &rank);

    int *sendbuf = calloc(len, sizeof(int));
    int *recvbuf = calloc(len, sizeof(int));

    err = MPI_Isendrecv(sendbuf, len, MPI_INT, 1 - rank, 0,
                        recvbuf, len / 2, MPI_INT, 1 - rank, 0, MPI_COMM_WORLD, &req);
    if (err == MPI_SUCCESS) {
        err = MPI_Wait(&req, MPI_STATUS_IGNORE);
    }

    MPI_Error_class(err, &errclass);
    if (errclass != MPI_ERR_TRUNCATE) {
        errs++;
        printf("rank %d: len %d: expected MPI_ERR_TRUNCATE, got error class %d\n",
               rank, len, errclass);
    }

    free(sendbuf);
    free(recvbuf);
    return errs;
}

int main(int argc, char *argv[])
{
    int errs = 0;
    int rank;

    MTest_Init(&argc, &argv);
    MPI_Comm_set_errhandler(MPI_COMM_WORLD, MPI_ERRORS_RETURN);
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);

    if (rank < 2) {
        errs += test_isendrecv(2);
        errs += test_isendrecv(100000);
    }

    MTest_Finalize(errs);
    return MTestReturnValue(errs);
}
