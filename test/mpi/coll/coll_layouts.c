/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpitest.h"
#include <string.h>

#ifdef MULTI_TESTS
#define run coll_coll_layouts
int run(const char *arg);
#endif

/* The type signatures of a collective must match across ranks, but every rank is
 * free to choose the layout of its own buffers. Test collectives where the ranks
 * describe the same data with different datatypes, and where all of them use the
 * same noncontiguous one.
 *
 * Each rank sends or receives blocks of 4 * n ints, with one of these layouts:
 *   0: (4 * n, MPI_INT)
 *   1: (1, one contiguous block)
 *   2: (4 * n, an int followed by a gap)
 *   3: (4 * n, a gap followed by an int), i.e. a nonzero true_lb
 *   4: (n, one column of a matrix with 4 rows). The extent is one int, so the
 *      true extent is larger than the extent and the elements interleave.
 *
 * Usage: coll_layouts [-n=<n>] [-nonblocking=1]
 */

#define NLAYOUTS 5
#define UNUSED -1

typedef struct {
    MPI_Datatype type;
    MPI_Aint count;             /* elements per block */
    int blklen;                 /* ints per element */
    MPI_Aint extent;            /* in ints */
    MPI_Aint first, stride;     /* int j of element i is at i * extent + first + j * stride */
    MPI_Aint span;              /* ints in a buffer of nblks blocks */
} layout_t;

static int errs;

/* the layout of a buffer with nblks blocks of 4 * n ints */
static layout_t make_layout(int kind, int n, int nblks)
{
    layout_t l = { MPI_DATATYPE_NULL, 4 * n, 1, 1, 0, 1, 0 };
    MPI_Datatype tmp;
    MPI_Aint disp = 0;
    int one = 1;

    switch (kind) {
        case 0:
            MPI_Type_dup(MPI_INT, &l.type);
            break;
        case 1:
            l.count = 1;
            l.blklen = l.extent = 4 * n;
            MPI_Type_contiguous(4 * n, MPI_INT, &l.type);
            break;
        case 2:
        case 3:
            l.extent = 2;
            l.first = (kind == 3);
            disp = l.first * sizeof(int);
            MPI_Type_create_hindexed(1, &one, &disp, MPI_INT, &tmp);
            MPI_Type_create_resized(tmp, 0, 2 * sizeof(int), &l.type);
            MPI_Type_free(&tmp);
            break;
        case 4:
            l.count = n;
            l.blklen = 4;
            l.stride = (MPI_Aint) n *nblks;
            MPI_Type_vector(4, 1, n * nblks, MPI_INT, &tmp);
            MPI_Type_create_resized(tmp, 0, sizeof(int), &l.type);
            MPI_Type_free(&tmp);
            break;
    }
    MPI_Type_commit(&l.type);
    l.span = (nblks * l.count - 1) * l.extent + l.first + (l.blklen - 1) * l.stride + 1;
    return l;
}

/* index in the buffer of int k of block b */
static MPI_Aint pos(const layout_t * l, int b, int k)
{
    return (b * l->count + k / l->blklen) * l->extent + l->first + (k % l->blklen) * l->stride;
}

static int *new_buf(const layout_t * l)
{
    int *buf = malloc(l->span * sizeof(int));
    for (MPI_Aint i = 0; i < l->span; i++)
        buf[i] = UNUSED;
    return buf;
}

/* the value of int k of the block that goes from rank src to rank dst */
static int value(int src, int dst, int k)
{
    return src * 1000003 + dst * 1009 + k;
}

/* check the nblks blocks of buf, and that nothing else was written. The block b
 * comes from rank (src < 0 ? b : src). */
static void check(const char *name, int *buf, const layout_t * l, int n, int nblks, int src,
                  int dst, int kind)
{
    int bad = 0;
    for (int b = 0; b < nblks; b++) {
        for (int k = 0; k < 4 * n; k++) {
            MPI_Aint i = pos(l, b, k);
            bad += (buf[i] != value(src < 0 ? b : src, dst, k));
            buf[i] = UNUSED;
        }
    }
    for (MPI_Aint i = 0; i < l->span; i++)
        bad += (buf[i] != UNUSED);
    if (bad) {
        errs++;
        if (errs < 10)
            printf("%s: %d wrong ints with receive layout %d\n", name, bad, kind);
    }
}

#define CALL(coll, icoll, ...) \
    do { \
        if (nonblocking) { \
            MPI_Request req; \
            icoll(__VA_ARGS__, &req); \
            MPI_Wait(&req, MPI_STATUS_IGNORE); \
        } else { \
            coll(__VA_ARGS__); \
        } \
    } while (0)

/* kind_s and kind_r: the layouts of this rank */
static void test_allgather(MPI_Comm comm, int n, int kind_s, int kind_r, int nonblocking)
{
    int rank, size;
    MPI_Comm_rank(comm, &rank);
    MPI_Comm_size(comm, &size);

    layout_t s = make_layout(kind_s, n, 1), r = make_layout(kind_r, n, size);
    int *sbuf = new_buf(&s), *rbuf = new_buf(&r);

    /* one block to everyone, "dst" is 0 */
    for (int k = 0; k < 4 * n; k++)
        sbuf[pos(&s, 0, k)] = value(rank, 0, k);
    CALL(MPI_Allgather, MPI_Iallgather, sbuf, s.count, s.type, rbuf, r.count, r.type, comm);
    check("allgather", rbuf, &r, n, size, -1, 0, kind_r);

    for (int k = 0; k < 4 * n; k++)
        rbuf[pos(&r, rank, k)] = value(rank, 0, k);
    CALL(MPI_Allgather, MPI_Iallgather, MPI_IN_PLACE, 0, MPI_DATATYPE_NULL, rbuf, r.count, r.type,
         comm);
    check("allgather in place", rbuf, &r, n, size, -1, 0, kind_r);

    free(sbuf);
    free(rbuf);
    MPI_Type_free(&s.type);
    MPI_Type_free(&r.type);
}

/* Even ranks contribute two blocks and odd ranks one: some algorithms only split
 * the messages when their sizes differ. */
static void test_allgatherv(MPI_Comm comm, int n, int kind_s, int kind_r, int nonblocking)
{
    int rank, size;
    MPI_Comm_rank(comm, &rank);
    MPI_Comm_size(comm, &size);

    int nmine = 2 - rank % 2, first = 0, total = 0;
    for (int i = 0; i < size; i++) {
        if (i == rank)
            first = total;
        total += 2 - i % 2;
    }

    layout_t s = make_layout(kind_s, n, nmine), r = make_layout(kind_r, n, total);
    int *sbuf = new_buf(&s), *rbuf = new_buf(&r);
    int *counts = malloc(size * sizeof(int)), *displs = malloc(size * sizeof(int));
    for (int i = 0, b = 0; i < size; i++) {
        counts[i] = (2 - i % 2) * r.count;
        displs[i] = b * r.count;
        b += 2 - i % 2;
    }

    /* "src" is the number of the block */
    for (int b = 0; b < nmine; b++)
        for (int k = 0; k < 4 * n; k++)
            sbuf[pos(&s, b, k)] = value(first + b, 0, k);
    CALL(MPI_Allgatherv, MPI_Iallgatherv, sbuf, nmine * s.count, s.type, rbuf, counts, displs,
         r.type, comm);
    check("allgatherv", rbuf, &r, n, total, -1, 0, kind_r);

    for (int b = first; b < first + nmine; b++)
        for (int k = 0; k < 4 * n; k++)
            rbuf[pos(&r, b, k)] = value(b, 0, k);
    CALL(MPI_Allgatherv, MPI_Iallgatherv, MPI_IN_PLACE, 0, MPI_DATATYPE_NULL, rbuf, counts, displs,
         r.type, comm);
    check("allgatherv in place", rbuf, &r, n, total, -1, 0, kind_r);

    free(counts);
    free(displs);
    free(sbuf);
    free(rbuf);
    MPI_Type_free(&s.type);
    MPI_Type_free(&r.type);
}

static void test_gather(MPI_Comm comm, int n, int kind_s, int kind_r, int root, int nonblocking)
{
    int rank, size;
    MPI_Comm_rank(comm, &rank);
    MPI_Comm_size(comm, &size);

    layout_t s = make_layout(kind_s, n, 1), r = make_layout(kind_r, n, size);
    int *sbuf = new_buf(&s), *rbuf = new_buf(&r);

    for (int k = 0; k < 4 * n; k++)
        sbuf[pos(&s, 0, k)] = value(rank, 0, k);
    CALL(MPI_Gather, MPI_Igather, sbuf, s.count, s.type, rbuf, r.count, r.type, root, comm);
    if (rank == root)
        check("gather", rbuf, &r, n, size, -1, 0, kind_r);

    if (rank == root) {
        for (int k = 0; k < 4 * n; k++)
            rbuf[pos(&r, rank, k)] = value(rank, 0, k);
        CALL(MPI_Gather, MPI_Igather, MPI_IN_PLACE, 0, MPI_DATATYPE_NULL, rbuf, r.count, r.type,
             root, comm);
        check("gather in place", rbuf, &r, n, size, -1, 0, kind_r);
    } else {
        CALL(MPI_Gather, MPI_Igather, sbuf, s.count, s.type, NULL, 0, MPI_DATATYPE_NULL, root,
             comm);
    }

    free(sbuf);
    free(rbuf);
    MPI_Type_free(&s.type);
    MPI_Type_free(&r.type);
}

static void test_scatter(MPI_Comm comm, int n, int kind_s, int kind_r, int root, int nonblocking)
{
    int rank, size;
    MPI_Comm_rank(comm, &rank);
    MPI_Comm_size(comm, &size);

    layout_t s = make_layout(kind_s, n, size), r = make_layout(kind_r, n, 1);
    int *sbuf = new_buf(&s), *rbuf = new_buf(&r);

    for (int b = 0; b < size; b++)
        for (int k = 0; k < 4 * n; k++)
            sbuf[pos(&s, b, k)] = value(rank, b, k);
    CALL(MPI_Scatter, MPI_Iscatter, sbuf, s.count, s.type, rbuf, r.count, r.type, root, comm);
    check("scatter", rbuf, &r, n, 1, root, rank, kind_r);

    if (rank == root) {
        CALL(MPI_Scatter, MPI_Iscatter, sbuf, s.count, s.type, MPI_IN_PLACE, 0, MPI_DATATYPE_NULL,
             root, comm);
    } else {
        CALL(MPI_Scatter, MPI_Iscatter, NULL, 0, MPI_DATATYPE_NULL, rbuf, r.count, r.type, root,
             comm);
        check("scatter in place", rbuf, &r, n, 1, root, rank, kind_r);
    }

    free(sbuf);
    free(rbuf);
    MPI_Type_free(&s.type);
    MPI_Type_free(&r.type);
}

/* alltoall and alltoallv */
static void test_alltoall(MPI_Comm comm, int n, int kind_s, int kind_r, int nonblocking)
{
    int rank, size;
    MPI_Comm_rank(comm, &rank);
    MPI_Comm_size(comm, &size);

    layout_t s = make_layout(kind_s, n, size), r = make_layout(kind_r, n, size);
    int *sbuf = new_buf(&s), *rbuf = new_buf(&r);
    int *scounts = malloc(size * sizeof(int)), *sdispls = malloc(size * sizeof(int));
    int *rcounts = malloc(size * sizeof(int)), *rdispls = malloc(size * sizeof(int));
    for (int b = 0; b < size; b++) {
        scounts[b] = s.count;
        sdispls[b] = b * s.count;
        rcounts[b] = r.count;
        rdispls[b] = b * r.count;
    }

    for (int b = 0; b < size; b++)
        for (int k = 0; k < 4 * n; k++)
            sbuf[pos(&s, b, k)] = value(rank, b, k);
    CALL(MPI_Alltoall, MPI_Ialltoall, sbuf, s.count, s.type, rbuf, r.count, r.type, comm);
    check("alltoall", rbuf, &r, n, size, -1, rank, kind_r);
    CALL(MPI_Alltoallv, MPI_Ialltoallv, sbuf, scounts, sdispls, s.type, rbuf, rcounts, rdispls,
         r.type, comm);
    check("alltoallv", rbuf, &r, n, size, -1, rank, kind_r);

    for (int i = 0; i < 2; i++) {
        for (int b = 0; b < size; b++)
            for (int k = 0; k < 4 * n; k++)
                rbuf[pos(&r, b, k)] = value(rank, b, k);
        if (i == 0) {
            CALL(MPI_Alltoall, MPI_Ialltoall, MPI_IN_PLACE, 0, MPI_DATATYPE_NULL, rbuf, r.count,
                 r.type, comm);
            check("alltoall in place", rbuf, &r, n, size, -1, rank, kind_r);
        } else {
            CALL(MPI_Alltoallv, MPI_Ialltoallv, MPI_IN_PLACE, NULL, NULL, MPI_DATATYPE_NULL, rbuf,
                 rcounts, rdispls, r.type, comm);
            check("alltoallv in place", rbuf, &r, n, size, -1, rank, kind_r);
        }
    }

    free(scounts);
    free(sdispls);
    free(rcounts);
    free(rdispls);
    free(sbuf);
    free(rbuf);
    MPI_Type_free(&s.type);
    MPI_Type_free(&r.type);
}

static void test_layouts(MPI_Comm comm, int n, int kind_s, int kind_r, int nonblocking)
{
    int size;
    MPI_Comm_size(comm, &size);

    test_allgather(comm, n, kind_s, kind_r, nonblocking);
    test_allgatherv(comm, n, kind_s, kind_r, nonblocking);
    test_gather(comm, n, kind_s, kind_r, 0, nonblocking);
    test_gather(comm, n, kind_s, kind_r, size - 1, nonblocking);
    test_scatter(comm, n, kind_s, kind_r, 0, nonblocking);
    test_scatter(comm, n, kind_s, kind_r, size - 1, nonblocking);
    test_alltoall(comm, n, kind_s, kind_r, nonblocking);
}

int run(const char *arg)
{
    int rank;
    MTestArgList *head = MTestArgListCreate_arg(arg);
    int n = MTestArgListGetInt_with_default(head, "n", 3);
    int nonblocking = MTestArgListGetInt_with_default(head, "nonblocking", 0);
    MTestArgListDestroy(head);

    errs = 0;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);

    /* the same layout on all ranks */
    for (int kind = 0; kind < NLAYOUTS; kind++)
        test_layouts(MPI_COMM_WORLD, n, kind, NLAYOUTS - 1 - kind, nonblocking);
    /* a different one on each rank */
    for (int i = 0; i < NLAYOUTS; i++)
        test_layouts(MPI_COMM_WORLD, n, (rank + i) % NLAYOUTS, (2 * rank + i) % NLAYOUTS,
                     nonblocking);

    return errs;
}
