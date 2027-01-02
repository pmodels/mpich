/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpitest.h"
#include <stdint.h>
#include <stdio.h>

#ifdef MULTI_TESTS
#define run coll_allredmany
int run(const char *arg);
#endif

/*
 * This example should be run with 2 or more processes and tests the ability of
 * the implementation to handle a flood of collective operations, including
 * MPI_Allreduce interleaved with MPI_Bcast on an intranode communicator.
 */

int run(const char *arg)
{
    double wscale = 10.0, scale;
    int numprocs, myid, i, errs = 0;

    MPI_Comm_size(MPI_COMM_WORLD, &numprocs);
    MPI_Comm_rank(MPI_COMM_WORLD, &myid);

    for (i = 0; i < 10000; i++) {
        MPI_Allreduce(&wscale, &scale, 1, MPI_DOUBLE, MPI_SUM, MPI_COMM_WORLD);
    }

    /* Regression test for interleaving small MPI_Allreduce with multiple MPI_Bcast calls
     * (intranode release_gather cell reuse race when rank 0 runs ahead during relaxed bcasts). */
    {
        enum { COUNT = 100, ROUNDS = 2000, BCASTS = 3 };
        int64_t inbuf[COUNT], outbuf[COUNT];
        MPI_Comm dup;

        MPI_Comm_dup(MPI_COMM_WORLD, &dup);
        for (i = 0; i < ROUNDS; i++) {
            int k, b;
            for (k = 0; k < COUNT; k++) {
                inbuf[k] = (int64_t) (myid + 1) * (i % 1000) + k;
            }
            MPI_Allreduce(inbuf, outbuf, COUNT, MPI_INT64_T, MPI_SUM, dup);
            int64_t rank_sum = (int64_t) numprocs * (numprocs + 1) / 2;
            for (k = 0; k < COUNT; k++) {
                int64_t expected = rank_sum * (i % 1000) + (int64_t) numprocs * k;
                if (outbuf[k] != expected) {
                    if (errs < 10) {
                        fprintf(stderr,
                                "[%d] round %d allreduce outbuf[%d]=%lld expected %lld\n",
                                myid, i, k, (long long) outbuf[k], (long long) expected);
                    }
                    errs++;
                }
            }
            for (b = 0; b < BCASTS; b++) {
                int val = (myid == 0) ? (i + b) : -1;
                MPI_Bcast(&val, 1, MPI_INT, 0, dup);
                if (val != i + b) {
                    if (errs < 10) {
                        fprintf(stderr,
                                "[%d] round %d bcast %d got %d expected %d\n",
                                myid, i, b, val, i + b);
                    }
                    errs++;
                }
            }
        }
        MPI_Comm_free(&dup);
    }

    return errs;
}
