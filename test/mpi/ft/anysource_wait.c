/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include <mpi.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

/*
 * This test makes sure that MPI_Waitall, MPI_Waitany and MPI_Waitsome return
 * when a process fails while they are blocked on MPI_ANY_SOURCE receives, and
 * that the receives still work after the failure is acknowledged. Each wait
 * uses up one process, which exits after rank 0 has entered the wait. */

#define NUM_REQS 2
#define TAG_RECV 0
#define TAG_EXIT 1

static void check_class(const char *name, int err, int expected)
{
    int ec;
    MPI_Error_class(err, &ec);
    if (ec != expected) {
        fprintf(stderr, "%s: expected error class %d, got %d\n", name, expected, ec);
        MPI_Abort(MPI_COMM_WORLD, 1);
    }
}

static void let_exit(int rank)
{
    int err = MPI_Send(NULL, 0, MPI_INT, rank, TAG_EXIT, MPI_COMM_WORLD);
    check_class("MPI_Send", err, MPI_SUCCESS);
}

int main(int argc, char **argv)
{
    int rank, size, err;

    MPI_Init(&argc, &argv);
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);
    if (size != 4) {
        fprintf(stderr, "Must run with 4 processes\n");
        MPI_Abort(MPI_COMM_WORLD, 1);
    }

    MPI_Comm_set_errhandler(MPI_COMM_WORLD, MPI_ERRORS_RETURN);

    if (rank != 0) {
        MPI_Recv(NULL, 0, MPI_INT, 0, TAG_EXIT, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
        /* give rank 0 time to block in the wait */
        sleep(1);
        exit(EXIT_FAILURE);
    }

    int bufs[NUM_REQS];
    int idx, outcount, indices[NUM_REQS];
    MPI_Request reqs[NUM_REQS];
    MPI_Status statuses[NUM_REQS];

    for (int i = 0; i < NUM_REQS; i++) {
        bufs[i] = -1;
        err = MPI_Irecv(&bufs[i], 1, MPI_INT, MPI_ANY_SOURCE, TAG_RECV, MPI_COMM_WORLD, &reqs[i]);
        check_class("MPI_Irecv", err, MPI_SUCCESS);
    }

    let_exit(1);
    err = MPI_Waitall(NUM_REQS, reqs, statuses);
    check_class("MPI_Waitall", err, MPI_ERR_IN_STATUS);
    for (int i = 0; i < NUM_REQS; i++) {
        check_class("MPI_Waitall status", statuses[i].MPI_ERROR, MPIX_ERR_PROC_FAILED_PENDING);
    }
    MPIX_Comm_failure_ack(MPI_COMM_WORLD);

    let_exit(2);
    err = MPI_Waitany(NUM_REQS, reqs, &idx, MPI_STATUS_IGNORE);
    check_class("MPI_Waitany", err, MPIX_ERR_PROC_FAILED_PENDING);
    MPIX_Comm_failure_ack(MPI_COMM_WORLD);

    let_exit(3);
    err = MPI_Waitsome(NUM_REQS, reqs, &outcount, indices, statuses);
    check_class("MPI_Waitsome", err, MPI_ERR_IN_STATUS);
    MPIX_Comm_failure_ack(MPI_COMM_WORLD);

    /* the receives are still pending and can match */
    for (int i = 0; i < NUM_REQS; i++) {
        err = MPI_Send(&i, 1, MPI_INT, 0, TAG_RECV, MPI_COMM_WORLD);
        check_class("MPI_Send to self", err, MPI_SUCCESS);
    }
    err = MPI_Waitall(NUM_REQS, reqs, MPI_STATUSES_IGNORE);
    check_class("MPI_Waitall after ack", err, MPI_SUCCESS);
    for (int i = 0; i < NUM_REQS; i++) {
        if (bufs[i] != i) {
            fprintf(stderr, "Receive %d: expected %d, got %d\n", i, i, bufs[i]);
            MPI_Abort(MPI_COMM_WORLD, 1);
        }
    }

    printf(" No Errors\n");
    fflush(stdout);

    MPI_Finalize();
    return 0;
}
