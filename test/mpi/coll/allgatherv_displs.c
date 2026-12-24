/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpitest.h"

#ifdef MULTI_TESTS
#define run coll_allgatherv_displs
int run(const char *arg);
#endif

/* Test allgatherv when the ranks place the received blocks differently. displs only describes
 * the local receive buffer, so it can be in rank order on some ranks and not on others. */

/* even ranks: rank order without gaps; odd ranks: reverse order, with gaps on every other one */
static int set_displs(int rank, int size, const int *recvcounts, int *displs)
{
    int pos = 0;
    for (int i = 0; i < size; i++) {
        int src = (rank % 2) ? size - 1 - i : i;
        displs[src] = pos;
        pos += recvcounts[src] + ((rank % 4 == 3) ? 1 : 0);
    }
    return pos;
}

static int test_allgatherv(MPI_Comm comm, int count, int is_inplace, int is_nonblocking)
{
    int errs = 0;
    int rank, size;

    MPI_Comm_rank(comm, &rank);
    MPI_Comm_size(comm, &size);

    int *recvcounts = (int *) malloc(size * sizeof(int));
    int *displs = (int *) malloc(size * sizeof(int));
    for (int i = 0; i < size; i++) {
        recvcounts[i] = count + i % 3;
    }
    int total = set_displs(rank, size, recvcounts, displs);

    int *sendbuf = (int *) malloc(recvcounts[rank] * sizeof(int));
    int *recvbuf = (int *) malloc(total * sizeof(int));
    for (int i = 0; i < total; i++) {
        recvbuf[i] = -1;
    }
    for (int i = 0; i < recvcounts[rank]; i++) {
        sendbuf[i] = rank * 100000 + i;
        if (is_inplace) {
            recvbuf[displs[rank] + i] = sendbuf[i];
        }
    }

    const void *buf = is_inplace ? MPI_IN_PLACE : sendbuf;
    if (is_nonblocking) {
        MPI_Request req;
        MPI_Iallgatherv(buf, recvcounts[rank], MPI_INT, recvbuf, recvcounts, displs, MPI_INT,
                        comm, &req);
        MPI_Wait(&req, MPI_STATUS_IGNORE);
    } else {
        MPI_Allgatherv(buf, recvcounts[rank], MPI_INT, recvbuf, recvcounts, displs, MPI_INT, comm);
    }

    int num_set = 0, num_expected = 0;
    for (int i = 0; i < size; i++) {
        for (int j = 0; j < recvcounts[i]; j++) {
            int got = recvbuf[displs[i] + j];
            if (got != i * 100000 + j) {
                errs++;
                if (errs < 10) {
                    fprintf(stderr, "[%d] count %d inplace %d nonblocking %d: block %d element %d "
                            "is %d, expected %d\n", rank, count, is_inplace, is_nonblocking, i, j,
                            got, i * 100000 + j);
                }
            }
        }
        num_expected += recvcounts[i];
    }
    /* the gaps must stay untouched */
    for (int i = 0; i < total; i++) {
        num_set += (recvbuf[i] != -1);
    }
    if (num_set != num_expected) {
        errs++;
        fprintf(stderr, "[%d] count %d: %d elements are set, expected %d\n", rank, count, num_set,
                num_expected);
    }

    free(sendbuf);
    free(recvbuf);
    free(recvcounts);
    free(displs);
    return errs;
}

int run(const char *arg)
{
    int errs = 0;
    int counts[] = { 0, 1, 1000, 10000 };
    MPI_Comm comm;

    while (MTestGetIntracommGeneral(&comm, 2, 1)) {
        if (comm == MPI_COMM_NULL)
            continue;
        for (int i = 0; i < 4; i++) {
            for (int is_inplace = 0; is_inplace < 2; is_inplace++) {
                errs += test_allgatherv(comm, counts[i], is_inplace, 0);
                errs += test_allgatherv(comm, counts[i], is_inplace, 1);
            }
        }
        MTestFreeComm(&comm);
    }

    return errs;
}
