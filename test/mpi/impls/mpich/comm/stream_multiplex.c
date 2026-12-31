/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpitest.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <mpi.h>

#define CHECK_MPI_ERROR \
    do { \
        if (mpi_errno != MPI_SUCCESS) { \
            MTestPrintError(mpi_errno); \
            errs++; \
            goto fn_exit; \
        } \
    } while (0)

#define N 4
/* for a rendezvous send, may need e.g. MPIR_CVAR_CH4_OFI_EAGER_THRESHOLD=16384 */
#define LARGE_COUNT (64 * 1024)

int rank, size;

static int test_stream_send(MPI_Comm stream_comm, int src_idx, int dst_idx, MPIX_Stream * streams);
static int wait_streams(int count, MPI_Request * reqs, MPIX_Stream * streams,
                        MPI_Status * statuses);
static int sync_streams(int peer, MPIX_Stream * streams);
static int check_streams(MPI_Comm stream_comm, int n, MPIX_Stream * streams);
static int test_asymmetric(MPIX_Stream * streams);
static int test_any_source(MPI_Comm stream_comm, MPIX_Stream * streams);

int main(int argc, char **argv)
{
    int errs = 0;
    int mpi_errno;

    MTest_Init(&argc, &argv);

    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);

    if (size < 2) {
        printf("This test requires at least 2 processes\n");
        errs++;
        goto fn_exit;
    }

    MPI_Comm_set_errhandler(MPI_COMM_WORLD, MPI_ERRORS_RETURN);

    MPIX_Stream streams[N + 1];
    for (int i = 0; i < N; i++) {
        mpi_errno = MPIX_Stream_create(MPI_INFO_NULL, &streams[i]);
        if (mpi_errno != MPI_SUCCESS) {
            MTestPrintfMsg(1, "MPIX_Stream_create returns error: %x\n", mpi_errno);
            goto fn_exit;
        }
    }
    streams[N] = MPIX_STREAM_NULL;

    MPI_Comm stream_comm;
    mpi_errno = MPIX_Stream_comm_create_multiplex(MPI_COMM_WORLD, N + 1, streams, &stream_comm);
    CHECK_MPI_ERROR;

    errs += check_streams(stream_comm, N + 1, streams);

    /* Test stream to stream send/recv */
    for (int i = 0; i < N + 1; i++) {
        errs += test_stream_send(stream_comm, 0, i, streams);
        errs += test_stream_send(stream_comm, i, 0, streams);
    }

    /* test coll (MPI_Allreduce) */
    errs += MTestTestIntracomm(stream_comm);

    mpi_errno = MPI_Comm_free(&stream_comm);
    CHECK_MPI_ERROR;

    errs += test_asymmetric(streams);

    /* single stream comm, with a different stream on each process */
    mpi_errno = MPIX_Stream_comm_create(MPI_COMM_WORLD, streams[rank % N], &stream_comm);
    CHECK_MPI_ERROR;
    errs += test_any_source(stream_comm, streams);
    mpi_errno = MPI_Comm_free(&stream_comm);
    CHECK_MPI_ERROR;

    for (int i = 0; i < N; i++) {
        mpi_errno = MPIX_Stream_free(&streams[i]);
        CHECK_MPI_ERROR;
    }

  fn_exit:
    MTest_Finalize(errs);
    return MTestReturnValue(errs);
}

static int test_stream_send(MPI_Comm stream_comm, int src_idx, int dst_idx, MPIX_Stream * streams)
{
    int errs = 0;
    int mpi_errno;

    int src = 0;
    int dst = 1;
    int tag = 1;
#define DATA_VAL 42

    MTestPrintfMsg(1, "Test Multiplex Stream Send: src_idx = %d, dst_idx=%d\n", src_idx, dst_idx);
    /* test send/recv */
    if (rank == src) {
        MPI_Request reqs[2];
        int send_data = DATA_VAL;
        mpi_errno = MPIX_Stream_isend(&send_data, 1, MPI_INT, dst, tag, stream_comm,
                                      src_idx, dst_idx, &reqs[0]);
        CHECK_MPI_ERROR;

        int data = -1;
        mpi_errno = MPIX_Stream_irecv(&data, 1, MPI_INT, dst, tag, stream_comm,
                                      src_idx, dst_idx, &reqs[1]);
        CHECK_MPI_ERROR;

        errs += wait_streams(2, reqs, streams, MPI_STATUSES_IGNORE);

        if (data != DATA_VAL) {
            printf("Expect receive data = %d, got %d\n", DATA_VAL, data);
            errs++;
        }
        errs += sync_streams(dst, streams);
    } else if (rank == dst) {
        int data = -1;
        mpi_errno = MPIX_Stream_recv(&data, 1, MPI_INT, src, tag, stream_comm,
                                     src_idx, dst_idx, MPI_STATUS_IGNORE);
        CHECK_MPI_ERROR;
        if (data != DATA_VAL) {
            printf("Expect receive data = %d, got %d\n", DATA_VAL, data);
            errs++;
        }

        mpi_errno = MPIX_Stream_send(&data, 1, MPI_INT, src, tag, stream_comm, src_idx, dst_idx);
        CHECK_MPI_ERROR;
        errs += sync_streams(src, streams);
    }


  fn_exit:
    return errs;
}

/* A completed send may still need progress on its stream to be delivered. Waiting on other requests
 * does not provide it, not even in the same MPI_Waitall, so progress all the streams.
 */
static int wait_streams(int count, MPI_Request * reqs, MPIX_Stream * streams, MPI_Status * statuses)
{
    int errs = 0;
    int mpi_errno;

    int done = 0;
    while (!done) {
        /* the last one is MPIX_STREAM_NULL */
        for (int i = 0; i < N + 1; i++) {
            mpi_errno = MPIX_Stream_progress(streams[i]);
            CHECK_MPI_ERROR;
        }
        mpi_errno = MPI_Testall(count, reqs, &done, statuses);
        CHECK_MPI_ERROR;
    }

  fn_exit:
    return errs;
}

/* Return when both this process and the peer have received everything */
static int sync_streams(int peer, MPIX_Stream * streams)
{
    int errs = 0;
    int mpi_errno;

    MPI_Request reqs[2];
    mpi_errno = MPI_Irecv(NULL, 0, MPI_INT, peer, 0, MPI_COMM_WORLD, &reqs[0]);
    CHECK_MPI_ERROR;
    mpi_errno = MPI_Isend(NULL, 0, MPI_INT, peer, 0, MPI_COMM_WORLD, &reqs[1]);
    CHECK_MPI_ERROR;
    errs += wait_streams(2, reqs, streams, MPI_STATUSES_IGNORE);

  fn_exit:
    return errs;
}

static int check_streams(MPI_Comm stream_comm, int n, MPIX_Stream * streams)
{
    int errs = 0;

    for (int i = 0; i < n; i++) {
        MPIX_Stream stream;
        MPIX_Comm_get_stream(stream_comm, i, &stream);
        if (stream != streams[i]) {
            printf("MPIX_Comm_get_stream (idx=%d) did not return expected stream\n", i);
            errs++;
        }
    }

    return errs;
}

static void set_buf(int *buf, int count, int val)
{
    for (int i = 0; i < count; i++) {
        buf[i] = val;
    }
}

static int check_recv(int *buf, int count, int tag, int source, MPI_Status * status)
{
    int errs = 0;

    if (status->MPI_SOURCE != source || status->MPI_TAG != tag) {
        printf("Expect source = %d, tag = %d, got %d, %d\n", source, tag, status->MPI_SOURCE,
               status->MPI_TAG);
        errs++;
    }
    for (int i = 0; i < count; i++) {
        if (buf[i] != tag) {
            printf("Expect receive data[%d] = %d, got %d\n", i, tag, buf[i]);
            errs++;
            break;
        }
    }

    return errs;
}

/* Every process attaches a different number of streams, in a different order. Rank 0 sends
 * between each pair of streams with every other process, which receives with the actual source,
 * with MPI_ANY_SOURCE, and with MPI_ANY_SOURCE for a large message.
 */
static int test_asymmetric(MPIX_Stream * streams)
{
    int errs = 0;
    int mpi_errno;

    /* rank 0 has 2 streams, rank 1 has 3 streams, ... */
#define NUM_LOCAL(r) (2 + (r) % N)
    int n = NUM_LOCAL(rank);
    MPIX_Stream local_streams[N + 1];
    for (int i = 0; i < n; i++) {
        local_streams[i] = streams[(rank + i) % (N + 1)];
    }

    MPI_Comm stream_comm;
    mpi_errno = MPIX_Stream_comm_create_multiplex(MPI_COMM_WORLD, n, local_streams, &stream_comm);
    CHECK_MPI_ERROR;

    errs += check_streams(stream_comm, n, local_streams);

    int *buf = malloc(LARGE_COUNT * sizeof(int));
    int num_peers = (rank == 0) ? size - 1 : 1;
    for (int p = 0; p < num_peers; p++) {
        int peer = (rank == 0) ? p + 1 : 0;
        for (int i = 0; i < NUM_LOCAL(0); i++) {
            for (int j = 0; j < NUM_LOCAL(rank == 0 ? peer : rank); j++) {
                for (int k = 0; k < 3; k++) {
                    bool any = (k > 0);
                    int count = (k == 2) ? LARGE_COUNT : 1;
                    int tag = i * 100 + j * 10 + k;
                    if (rank == 0) {
                        set_buf(buf, count, tag);
                        MPI_Request req;
                        mpi_errno = MPIX_Stream_isend(buf, count, MPI_INT, peer, tag, stream_comm,
                                                      i, j, &req);
                        CHECK_MPI_ERROR;
                        errs += wait_streams(1, &req, streams, MPI_STATUSES_IGNORE);
                    } else {
                        MPI_Status status;
                        set_buf(buf, count, -1);
                        mpi_errno = MPIX_Stream_recv(buf, count, MPI_INT,
                                                     any ? MPI_ANY_SOURCE : peer,
                                                     any ? MPI_ANY_TAG : tag, stream_comm, i, j,
                                                     &status);
                        CHECK_MPI_ERROR;
                        errs += check_recv(buf, count, tag, peer, &status);
                    }
                    errs += sync_streams(peer, streams);
                }
            }
        }
    }

    free(buf);

    errs += test_any_source(stream_comm, streams);

    /* MPI_PROC_NULL */
    MPI_Request reqs[2];
    MPI_Status status;
    int dummy = 0;
    mpi_errno = MPIX_Stream_isend(&dummy, 1, MPI_INT, MPI_PROC_NULL, 0, stream_comm,
                                  0, 0, &reqs[0]);
    CHECK_MPI_ERROR;
    mpi_errno = MPIX_Stream_irecv(&dummy, 1, MPI_INT, MPI_PROC_NULL, 0, stream_comm,
                                  0, 0, &reqs[1]);
    CHECK_MPI_ERROR;
    mpi_errno = MPI_Waitall(2, reqs, MPI_STATUSES_IGNORE);
    CHECK_MPI_ERROR;
    mpi_errno = MPIX_Stream_recv(&dummy, 1, MPI_INT, MPI_PROC_NULL, 0, stream_comm, 0, 0, &status);
    CHECK_MPI_ERROR;
    if (status.MPI_SOURCE != MPI_PROC_NULL) {
        printf("Expect status.MPI_SOURCE = MPI_PROC_NULL, got %d\n", status.MPI_SOURCE);
        errs++;
    }

    mpi_errno = MPI_Comm_free(&stream_comm);
    CHECK_MPI_ERROR;

  fn_exit:
    return errs;
}

/* The receiver replies to synchronous and rendezvous sends, for which it needs the stream of the
 * actual source. Rank 0 receives from every other process with MPI_ANY_SOURCE.
 */
static int test_any_source(MPI_Comm stream_comm, MPIX_Stream * streams)
{
    int errs = 0;
    int mpi_errno;

    int *buf = malloc(LARGE_COUNT * sizeof(int));
    for (int large = 0; large < 2; large++) {
        int count = large ? LARGE_COUNT : 1;
        int num_msgs = (rank == 0) ? size - 1 : 1;
        for (int i = 0; i < num_msgs; i++) {
            MPI_Request req;
            MPI_Status status;
            if (rank == 0) {
                set_buf(buf, count, -1);
                mpi_errno = MPI_Irecv(buf, count, MPI_INT, MPI_ANY_SOURCE, MPI_ANY_TAG,
                                      stream_comm, &req);
            } else {
                /* use the rank as the tag, so the receiver can check the source */
                set_buf(buf, count, rank);
                mpi_errno = MPI_Issend(buf, count, MPI_INT, 0, rank, stream_comm, &req);
            }
            CHECK_MPI_ERROR;
            errs += wait_streams(1, &req, streams, &status);
            if (rank == 0) {
                errs += check_recv(buf, count, status.MPI_TAG, status.MPI_TAG, &status);
            }
        }
        for (int i = 0; i < num_msgs; i++) {
            errs += sync_streams((rank == 0) ? i + 1 : 0, streams);
        }
    }
    free(buf);

  fn_exit:
    return errs;
}
