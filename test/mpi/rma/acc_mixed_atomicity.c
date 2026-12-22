/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* Concurrent MPI_SUM updates of the same locations must be atomic whichever call they come from and
 * whatever their layout. All processes but rank 0 update the window of rank 0 at the same
 * time, each starting with a different kind of call, and no update may be lost. */

#include "mpi.h"
#include "mpitest.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

#define COUNT 512
#define ITER 40000

enum { ACC, ACC_NONCONTIG, GET_ACC, NUM_KINDS };

int main(int argc, char *argv[])
{
    int rank, size, errs = 0;
    MPI_Win win;
    MPI_Info info;
    MPI_Datatype strided;
    int64_t *base;

    MTest_Init(&argc, &argv);
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);

    MPI_Info_create(&info);
    MPI_Info_set(info, "which_accumulate_ops", "sum");
    MPI_Win_allocate(rank == 0 ? COUNT * sizeof(int64_t) : 0, sizeof(int64_t), info,
                     MPI_COMM_WORLD, &base, &win);
    MPI_Info_free(&info);

    MPI_Type_vector(COUNT, 1, 2, MPI_INT64_T, &strided);
    MPI_Type_commit(&strided);

    if (rank == 0) {
        MPI_Win_lock(MPI_LOCK_EXCLUSIVE, 0, 0, win);
        for (int i = 0; i < COUNT; i++)
            base[i] = 0;
        MPI_Win_unlock(0, win);
    }
    MPI_Barrier(MPI_COMM_WORLD);

    if (rank != 0) {
        int64_t *ones = malloc(2 * COUNT * sizeof(int64_t));
        int64_t *result = malloc(COUNT * sizeof(int64_t));
        for (int i = 0; i < 2 * COUNT; i++)
            ones[i] = 1;

        MPI_Win_lock_all(0, win);
        for (int iter = 0; iter < ITER; iter++) {
            switch ((iter + rank) % NUM_KINDS) {
                case ACC:
                    MPI_Accumulate(ones, COUNT, MPI_INT64_T, 0, 0, COUNT, MPI_INT64_T, MPI_SUM,
                                   win);
                    break;
                case ACC_NONCONTIG:
                    MPI_Accumulate(ones, 1, strided, 0, 0, COUNT, MPI_INT64_T, MPI_SUM, win);
                    break;
                case GET_ACC:
                    MPI_Get_accumulate(ones, COUNT, MPI_INT64_T, result, COUNT, MPI_INT64_T, 0, 0,
                                       COUNT, MPI_INT64_T, MPI_SUM, win);
                    break;
            }
            MPI_Win_flush_local(0, win);
        }
        MPI_Win_unlock_all(win);
        free(ones);
        free(result);
    }
    MPI_Barrier(MPI_COMM_WORLD);

    if (rank == 0) {
        int64_t expected = (int64_t) ITER * (size - 1);
        MPI_Win_lock(MPI_LOCK_SHARED, 0, 0, win);
        for (int i = 0; i < COUNT; i++) {
            if (base[i] != expected) {
                errs++;
                if (errs < 10) {
                    fprintf(stderr, "base[%d] is %ld, expected %ld\n", i, (long) base[i],
                            (long) expected);
                }
            }
        }
        MPI_Win_unlock(0, win);
    }

    MPI_Type_free(&strided);
    MPI_Win_free(&win);

    MTest_Finalize(errs);
    return MTestReturnValue(errs);
}
