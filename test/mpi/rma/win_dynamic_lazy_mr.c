/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* Put, get and accumulate on a dynamic window while regions are attached, detached and
 * attached again, possibly at the same address with a different size. With
 * MPIR_CVAR_CH4_RMA_DWIN_LAZY_REPEAT on (the default), it checks that MRs sent lazily to the
 * origins are revoked at detach. */

#include "mpitest.h"

#ifdef MULTI_TESTS
#define run rma_win_dynamic_lazy_mr
int run(const char *arg);
#endif

static int check_round(MPI_Win win, int *buf, int count, MPI_Aint * addrs, int round, int iters)
{
    int errors = 0;
    int rank, nproc;

    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &nproc);
    int right = (rank + 1) % nproc;
    int left = (rank + nproc - 1) % nproc;

    int *src = malloc(count * sizeof(int));
    int *dst = malloc(count * sizeof(int));

    MPI_Win_lock_all(0, win);
    for (int iter = 0; iter < iters; iter++) {
        /* write my values into the right neighbor's region, then read them back */
        for (int i = 0; i < count; i++)
            src[i] = round * 1000000 + iter * 1000 + rank + i;
        MPI_Put(src, count, MPI_INT, right, addrs[right], count, MPI_INT, win);
        MPI_Win_flush(right, win);
        MPI_Get(dst, count, MPI_INT, right, addrs[right], count, MPI_INT, win);
        MPI_Win_flush(right, win);
        for (int i = 0; i < count; i++) {
            if (dst[i] != src[i]) {
                if (errors < 10)
                    printf("%d: round %d iter %d: got %d at %d from %d, expected %d\n",
                           rank, round, iter, dst[i], i, right, src[i]);
                errors++;
            }
        }
    }
    MPI_Win_unlock_all(win);
    MPI_Barrier(MPI_COMM_WORLD);

    /* the left neighbor wrote the last values into my region */
    for (int i = 0; i < count; i++) {
        int expected = round * 1000000 + (iters - 1) * 1000 + left + i;
        if (buf[i] != expected) {
            if (errors < 10)
                printf("%d: round %d: buf[%d] = %d, expected %d\n", rank, round, i, buf[i],
                       expected);
            errors++;
        }
    }

    /* every rank adds to element 0 at every rank: accumulates stay correct whether or
     * not the origin holds the MR */
    MPI_Barrier(MPI_COMM_WORLD);
    buf[0] = 0;
    MPI_Barrier(MPI_COMM_WORLD);
    int one = 1;
    MPI_Win_lock_all(0, win);
    for (int iter = 0; iter < iters; iter++) {
        for (int target = 0; target < nproc; target++)
            MPI_Accumulate(&one, 1, MPI_INT, target, addrs[target], 1, MPI_INT, MPI_SUM, win);
        MPI_Win_flush_all(win);
    }
    MPI_Win_unlock_all(win);
    MPI_Barrier(MPI_COMM_WORLD);
    if (buf[0] != iters * nproc) {
        printf("%d: round %d: sum %d, expected %d\n", rank, round, buf[0], iters * nproc);
        errors++;
    }

    free(src);
    free(dst);
    return errors;
}

int run(const char *arg)
{
    int errors = 0;
    int rank, nproc;
    MPI_Win win;

    MTestArgList *head = MTestArgListCreate_arg(arg);
    int rounds = MTestArgListGetInt_with_default(head, "rounds", 6);
    int iters = MTestArgListGetInt_with_default(head, "iters", 10);
    MTestArgListDestroy(head);

    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &nproc);
    MPI_Aint *addrs = malloc(nproc * sizeof(MPI_Aint));

    MPI_Win_create_dynamic(MPI_INFO_NULL, MPI_COMM_WORLD, &win);

    for (int round = 0; round < rounds; round++) {
        /* sizes alternate, so a region may come back at the same address with a
         * different size */
        int count = (round % 2) ? 1000 : 100;
        int *buf = calloc(count, sizeof(int));

        MPI_Win_attach(win, buf, count * sizeof(int));
        MPI_Get_address(buf, &addrs[rank]);
        MPI_Allgather(MPI_IN_PLACE, 0, MPI_DATATYPE_NULL, addrs, 1, MPI_AINT, MPI_COMM_WORLD);

        errors += check_round(win, buf, count, addrs, round, iters);

        /* the barrier lets the origins process the detach before the next access */
        MPI_Win_detach(win, buf);
        MPI_Barrier(MPI_COMM_WORLD);
        free(buf);
    }

    /* free right after a detach */
    int *buf = calloc(10, sizeof(int));
    MPI_Win_attach(win, buf, 10 * sizeof(int));
    MPI_Win_detach(win, buf);
    MPI_Win_free(&win);
    free(buf);

    free(addrs);
    return errors;
}
