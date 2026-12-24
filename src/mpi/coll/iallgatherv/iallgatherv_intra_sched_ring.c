/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpiimpl.h"

/* Run the ring on bytes. The pipeline chunks must be the same on all ranks, but the ranks may
 * use datatypes with different sizes and layouts, so they can only be a number of bytes. */
static int iallgatherv_sched_ring_bytes(const void *sendbuf, MPI_Aint sendcount,
                                        MPI_Datatype sendtype, void *recvbuf,
                                        const MPI_Aint recvcounts[], const MPI_Aint displs[],
                                        MPI_Datatype recvtype, MPIR_Comm * comm_ptr, MPIR_Sched_t s)
{
    int mpi_errno = MPI_SUCCESS;
    int comm_size, rank, is_contig;
    MPI_Aint extent, size, true_lb, total;
    MPI_Aint *byte_counts, *byte_displs;
    char *buf;
    MPIR_CHKLMEM_DECL();

    MPIR_COMM_RANK_SIZE(comm_ptr, rank, comm_size);
    MPIR_Datatype_get_extent_macro(recvtype, extent);
    MPIR_Datatype_get_size_macro(recvtype, size);
    MPIR_Datatype_get_true_lb(recvtype, &true_lb);
    MPIR_Datatype_is_contig(recvtype, &is_contig);

    MPIR_CHKLMEM_MALLOC(byte_counts, comm_size * sizeof(MPI_Aint));
    MPIR_CHKLMEM_MALLOC(byte_displs, comm_size * sizeof(MPI_Aint));
    total = 0;
    for (int i = 0; i < comm_size; i++) {
        byte_counts[i] = recvcounts[i] * size;
        byte_displs[i] = is_contig ? displs[i] * extent : total;
        total += byte_counts[i];
    }

    /* a noncontiguous recvbuf is received packed */
    if (is_contig) {
        buf = (char *) recvbuf + true_lb;
    } else {
        buf = MPIR_Sched_alloc_state(s, total);
        MPIR_ERR_CHKANDJUMP(!buf, mpi_errno, MPI_ERR_OTHER, "**nomem");
    }

    if (sendbuf != MPI_IN_PLACE) {
        mpi_errno = MPIR_Sched_copy(sendbuf, sendcount, sendtype, buf + byte_displs[rank],
                                    byte_counts[rank], MPIR_BYTE_INTERNAL, s);
        MPIR_ERR_CHECK(mpi_errno);
        MPIR_SCHED_BARRIER(s);
    } else if (!is_contig) {
        mpi_errno = MPIR_Sched_copy((char *) recvbuf + displs[rank] * extent, recvcounts[rank],
                                    recvtype, buf + byte_displs[rank], byte_counts[rank],
                                    MPIR_BYTE_INTERNAL, s);
        MPIR_ERR_CHECK(mpi_errno);
        MPIR_SCHED_BARRIER(s);
    }

    mpi_errno = MPIR_Iallgatherv_intra_sched_ring(MPI_IN_PLACE, 0, MPI_DATATYPE_NULL, buf,
                                                  byte_counts, byte_displs, MPIR_BYTE_INTERNAL,
                                                  comm_ptr, s);
    MPIR_ERR_CHECK(mpi_errno);

    if (!is_contig) {
        for (int i = 0; i < comm_size; i++) {
            mpi_errno = MPIR_Sched_copy(buf + byte_displs[i], byte_counts[i], MPIR_BYTE_INTERNAL,
                                        (char *) recvbuf + displs[i] * extent, recvcounts[i],
                                        recvtype, s);
            MPIR_ERR_CHECK(mpi_errno);
        }
    }

  fn_exit:
    MPIR_CHKLMEM_FREEALL();
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIR_Iallgatherv_intra_sched_ring(const void *sendbuf, MPI_Aint sendcount,
                                      MPI_Datatype sendtype, void *recvbuf,
                                      const MPI_Aint recvcounts[], const MPI_Aint displs[],
                                      MPI_Datatype recvtype, MPIR_Comm * comm_ptr, MPIR_Sched_t s)
{
    int mpi_errno = MPI_SUCCESS;
    int i;
    MPI_Aint recvtype_extent, recvtype_size, total_count;
    int rank, comm_size;
    int left, right;
    char *sbuf = NULL;
    char *rbuf = NULL;

    MPIR_COMM_RANK_SIZE(comm_ptr, rank, comm_size);
    MPIR_Datatype_get_extent_macro(recvtype, recvtype_extent);
    MPIR_Datatype_get_size_macro(recvtype, recvtype_size);

    total_count = 0;
    for (i = 0; i < comm_size; i++)
        total_count += recvcounts[i];

    if (total_count == 0 || recvtype_size == 0)
        goto fn_exit;

    MPI_Aint torecv, tosend, min, max;
    min = max = recvcounts[0];
    for (i = 1; i < comm_size; i++) {
        min = MPL_MIN(min, recvcounts[i]);
        max = MPL_MAX(max, recvcounts[i]);
    }
    /* the pipeline size is in bytes. A chunk has at least the bytes of the smallest block. */
    if (MPIR_CVAR_ALLGATHERV_PIPELINE_MSG_SIZE <= 0)
        min = max;      /* pipeline is disabled */
    else if (min * recvtype_size < MPIR_CVAR_ALLGATHERV_PIPELINE_MSG_SIZE)
        min = MPIR_CVAR_ALLGATHERV_PIPELINE_MSG_SIZE / recvtype_size;
    if (recvtype == MPIR_BYTE_INTERNAL) {
        min = MPL_MAX(min, 1);
    } else if (max > min) {
        mpi_errno = iallgatherv_sched_ring_bytes(sendbuf, sendcount, sendtype, recvbuf,
                                                 recvcounts, displs, recvtype, comm_ptr, s);
        goto fn_exit;
    }

    if (sendbuf != MPI_IN_PLACE) {
        /* First, load the "local" version in the recvbuf. */
        mpi_errno = MPIR_Sched_copy(sendbuf, sendcount, sendtype,
                                    ((char *) recvbuf + displs[rank] * recvtype_extent),
                                    recvcounts[rank], recvtype, s);
        MPIR_ERR_CHECK(mpi_errno);
        MPIR_SCHED_BARRIER(s);
    }

    left = (comm_size + rank - 1) % comm_size;
    right = (rank + 1) % comm_size;

    torecv = total_count - recvcounts[rank];
    tosend = total_count - recvcounts[right];

    MPI_Aint soffset, roffset;
    int sidx, ridx;
    sidx = rank;
    ridx = left;
    soffset = 0;
    roffset = 0;
    while (tosend || torecv) {  /* While we have data to send or receive */
        MPI_Aint sendnow, recvnow;
        sendnow = ((recvcounts[sidx] - soffset) > min) ? min : (recvcounts[sidx] - soffset);
        recvnow = ((recvcounts[ridx] - roffset) > min) ? min : (recvcounts[ridx] - roffset);
        sbuf = (char *) recvbuf + ((displs[sidx] + soffset) * recvtype_extent);
        rbuf = (char *) recvbuf + ((displs[ridx] + roffset) * recvtype_extent);

        /* Protect against wrap-around of indices */
        if (!tosend)
            sendnow = 0;
        if (!torecv)
            recvnow = 0;

        /* Communicate */
        if (recvnow) {  /* If there's no data to send, just do a recv call */
            mpi_errno = MPIR_Sched_recv(rbuf, recvnow, recvtype, left, comm_ptr, s);
            MPIR_ERR_CHECK(mpi_errno);
            torecv -= recvnow;
        }
        if (sendnow) {  /* If there's no data to receive, just do a send call */
            mpi_errno = MPIR_Sched_send(sbuf, sendnow, recvtype, right, comm_ptr, s);
            MPIR_ERR_CHECK(mpi_errno);
            tosend -= sendnow;
        }
        MPIR_SCHED_BARRIER(s);

        soffset += sendnow;
        roffset += recvnow;
        if (soffset == recvcounts[sidx]) {
            soffset = 0;
            sidx = (sidx + comm_size - 1) % comm_size;
        }
        if (roffset == recvcounts[ridx]) {
            roffset = 0;
            ridx = (ridx + comm_size - 1) % comm_size;
        }
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}
