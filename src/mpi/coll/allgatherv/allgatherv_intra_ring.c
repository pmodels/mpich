/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpiimpl.h"

/*
 * Ring Algorithm:
 *
 * In the first step, each process i sends its contribution to process
 * i+1 and receives the contribution from process i-1 (with
 * wrap-around).  From the second step onwards, each process i
 * forwards to process i+1 the data it received from process i-1 in
 * the previous step.  This takes a total of p-1 steps.
 *
 * Cost = (p-1).alpha + n.((p-1)/p).beta
 *
 * This algorithm is preferred to recursive doubling for long messages
 * because we find that this communication pattern (nearest neighbor)
 * performs twice as fast as recursive doubling for long messages (on
 * Myrinet and IBM SP).
 */

/* Run the ring on bytes. The pipeline chunks must be the same on all ranks, but the ranks may
 * use datatypes with different sizes and layouts, so they can only be a number of bytes. */
static int allgatherv_ring_bytes(const void *sendbuf, MPI_Aint sendcount, MPI_Datatype sendtype,
                                 void *recvbuf, const MPI_Aint * recvcounts,
                                 const MPI_Aint * displs, MPI_Datatype recvtype,
                                 MPIR_Comm * comm_ptr, int coll_attr)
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
        MPIR_CHKLMEM_MALLOC(buf, total);
    }

    bool is_inplace = (sendbuf == MPI_IN_PLACE);
    if (is_inplace) {
        sendbuf = (char *) recvbuf + displs[rank] * extent;
        sendcount = recvcounts[rank];
        sendtype = recvtype;
    }
    if (!is_inplace || !is_contig) {
        mpi_errno = MPIR_Localcopy(sendbuf, sendcount, sendtype, buf + byte_displs[rank],
                                   byte_counts[rank], MPIR_BYTE_INTERNAL);
        MPIR_ERR_CHECK(mpi_errno);
    }

    mpi_errno = MPIR_Allgatherv_intra_ring(MPI_IN_PLACE, 0, MPI_DATATYPE_NULL, buf, byte_counts,
                                           byte_displs, MPIR_BYTE_INTERNAL, comm_ptr, coll_attr);
    MPIR_ERR_CHECK(mpi_errno);

    if (!is_contig) {
        for (int i = 0; i < comm_size; i++) {
            mpi_errno = MPIR_Localcopy(buf + byte_displs[i], byte_counts[i], MPIR_BYTE_INTERNAL,
                                       (char *) recvbuf + displs[i] * extent, recvcounts[i],
                                       recvtype);
            MPIR_ERR_CHECK(mpi_errno);
        }
    }

  fn_exit:
    MPIR_CHKLMEM_FREEALL();
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIR_Allgatherv_intra_ring(const void *sendbuf,
                               MPI_Aint sendcount,
                               MPI_Datatype sendtype,
                               void *recvbuf,
                               const MPI_Aint * recvcounts,
                               const MPI_Aint * displs,
                               MPI_Datatype recvtype, MPIR_Comm * comm_ptr, int coll_attr)
{
    int comm_size, rank, i, left, right;
    int mpi_errno = MPI_SUCCESS;
    MPI_Status status;
    MPI_Aint recvtype_extent, recvtype_size;
    MPI_Aint total_count;

    MPIR_COMM_RANK_SIZE(comm_ptr, rank, comm_size);

    total_count = 0;
    for (i = 0; i < comm_size; i++)
        total_count += recvcounts[i];

    MPIR_Datatype_get_extent_macro(recvtype, recvtype_extent);
    MPIR_Datatype_get_size_macro(recvtype, recvtype_size);

    if (total_count == 0 || recvtype_size == 0)
        goto fn_exit;

    MPI_Aint torecv, tosend, max, chunk_count;
    max = recvcounts[0];
    for (i = 1; i < comm_size; i++)
        if (max < recvcounts[i])
            max = recvcounts[i];
    chunk_count = max;
    if (MPIR_CVAR_ALLGATHERV_PIPELINE_MSG_SIZE > 0 &&
        max * recvtype_size > MPIR_CVAR_ALLGATHERV_PIPELINE_MSG_SIZE) {
        if (recvtype != MPIR_BYTE_INTERNAL) {
            mpi_errno = allgatherv_ring_bytes(sendbuf, sendcount, sendtype, recvbuf, recvcounts,
                                              displs, recvtype, comm_ptr, coll_attr);
            goto fn_exit;
        }
        chunk_count = MPIR_CVAR_ALLGATHERV_PIPELINE_MSG_SIZE;
    }

    if (sendbuf != MPI_IN_PLACE) {
        /* First, load the "local" version in the recvbuf. */
        mpi_errno = MPIR_Localcopy(sendbuf, sendcount, sendtype,
                                   ((char *) recvbuf + displs[rank] * recvtype_extent),
                                   recvcounts[rank], recvtype);
        MPIR_ERR_CHECK(mpi_errno);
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
        sendnow = ((recvcounts[sidx] - soffset) >
                   chunk_count) ? chunk_count : (recvcounts[sidx] - soffset);
        recvnow = ((recvcounts[ridx] - roffset) >
                   chunk_count) ? chunk_count : (recvcounts[ridx] - roffset);

        char *sbuf, *rbuf;
        sbuf = (char *) recvbuf + ((displs[sidx] + soffset) * recvtype_extent);
        rbuf = (char *) recvbuf + ((displs[ridx] + roffset) * recvtype_extent);

        /* Protect against wrap-around of indices */
        if (!tosend)
            sendnow = 0;
        if (!torecv)
            recvnow = 0;

        /* Communicate */
        if (!sendnow && !recvnow) {
            /* Don't do anything. This case is possible if two
             * consecutive processes contribute 0 bytes each. */
        } else if (!sendnow) {  /* If there's no data to send, just do a recv call */
            mpi_errno =
                MPIC_Recv(rbuf, recvnow, recvtype, left, MPIR_ALLGATHERV_TAG, comm_ptr, &status);
            MPIR_ERR_CHECK(mpi_errno);
            torecv -= recvnow;
        } else if (!recvnow) {  /* If there's no data to receive, just do a send call */
            mpi_errno =
                MPIC_Send(sbuf, sendnow, recvtype, right, MPIR_ALLGATHERV_TAG, comm_ptr, coll_attr);
            MPIR_ERR_CHECK(mpi_errno);
            tosend -= sendnow;
        } else {        /* There's data to be sent and received */
            mpi_errno = MPIC_Sendrecv(sbuf, sendnow, recvtype, right, MPIR_ALLGATHERV_TAG,
                                      rbuf, recvnow, recvtype, left, MPIR_ALLGATHERV_TAG,
                                      comm_ptr, &status, coll_attr);
            MPIR_ERR_CHECK(mpi_errno);
            tosend -= sendnow;
            torecv -= recvnow;
        }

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
