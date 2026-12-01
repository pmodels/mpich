/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpitest.h"

#ifdef MULTI_TESTS
#define run pt2pt_many_to_one
int run(const char *arg);
#endif

/*
 * All ranks flood rank 0 with many small messages at once, each carrying
 * its source and sequence number, and rank 0 checks that every message
 * arrives once, intact and in order per source. With many senders
 * outstanding, the shared-memory transport runs out of free cells and the
 * senders contend for the cells that come back. A cell handed to two
 * senders shows up as a corrupted, repeated or lost message (a hang).
 *
 * Run it with enough processes to span NUMA nodes or L3 domains: the posix
 * iqueue takes cells from a queue shared by many senders only for peers
 * that are not topologically local.
 */

#define WINDOW 64
#define MSG_INTS 4
#define TAG 17

int run(const char *arg)
{
    int errs = 0;
    int rank, size;

    MTestArgList *head = MTestArgListCreate_arg(arg);
    int iters = MTestArgListGetInt_with_default(head, "iters", 20000);
    MTestArgListDestroy(head);

    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);

    if (rank == 0) {
        int *expected = calloc(size, sizeof(int));
        int nmsg = (size - 1) * iters;
        int buf[MSG_INTS];
        for (int i = 0; i < nmsg; i++) {
            MPI_Status status;
            MPI_Recv(buf, MSG_INTS, MPI_INT, MPI_ANY_SOURCE, TAG, MPI_COMM_WORLD, &status);
            int src = status.MPI_SOURCE;
            if (buf[0] != src || buf[1] != expected[src] || buf[2] != -src || buf[3] != ~buf[1]) {
                if (errs < 10) {
                    printf("from %d: expected seq %d, got [%d %d %d %d]\n", src,
                           expected[src], buf[0], buf[1], buf[2], buf[3]);
                }
                errs++;
            }
            expected[src]++;
        }
        free(expected);
    } else {
        int bufs[WINDOW][MSG_INTS];
        MPI_Request reqs[WINDOW];
        for (int i = 0; i < iters; i += WINDOW) {
            int n = (iters - i < WINDOW) ? iters - i : WINDOW;
            for (int j = 0; j < n; j++) {
                bufs[j][0] = rank;
                bufs[j][1] = i + j;
                bufs[j][2] = -rank;
                bufs[j][3] = ~(i + j);
                MPI_Isend(bufs[j], MSG_INTS, MPI_INT, 0, TAG, MPI_COMM_WORLD, &reqs[j]);
            }
            MPI_Waitall(n, reqs, MPI_STATUSES_IGNORE);
        }
    }

    MPI_Barrier(MPI_COMM_WORLD);
    return errs;
}
