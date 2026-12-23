/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpiimpl.h"
#include "recexchalgo.h"
#include "iallgatherv.h"

static int MPIR_TSP_Iallgatherv_sched_intra_recexch_data_exchange(int rank, int nranks, int k,
                                                                  int p_of_k, int log_pofk, int T,
                                                                  void *recvbuf,
                                                                  MPI_Datatype recvtype,
                                                                  MPI_Aint recv_extent,
                                                                  const MPI_Aint * recvcounts,
                                                                  const MPI_Aint * displs,
                                                                  MPIR_Comm * comm,
                                                                  MPIR_TSP_sched_t sched)
{
    int mpi_errno = MPI_SUCCESS;
    int partner, offset, count;
    int i, vtx_id;
    MPIR_FUNC_ENTER;

    /* get the partner with whom I should exchange data */
    partner = MPII_Recexchalgo_reverse_digits_step2(rank, nranks, k);

    if (rank != partner) {
        /* calculate offset and count of the data to be sent to the partner */
        MPII_Recexchalgo_get_count_and_offset(rank, 0, k, nranks, &count, &offset);

        MPI_Aint send_offset = displs[offset] * recv_extent;
        MPI_Aint send_count = 0;
        for (i = 0; i < count; i++)
            send_count += recvcounts[offset + i];
        MPL_DBG_MSG_FMT(MPIR_DBG_COLL, VERBOSE,
                        (MPL_DBG_FDEST, "data exchange with %d send_offset %ld count %ld\n",
                         partner, (long) send_offset, (long) send_count));
        /* send my data to partner */
        mpi_errno =
            MPIR_TSP_sched_isend(((char *) recvbuf + send_offset), send_count, recvtype, partner,
                                 comm, sched, 0, NULL, &vtx_id);
        MPIR_ERR_CHECK(mpi_errno);

        /* calculate offset and count of the data to be received from the partner */
        MPII_Recexchalgo_get_count_and_offset(partner, 0, k, nranks, &count, &offset);
        MPI_Aint recv_offset = displs[offset] * recv_extent;
        MPI_Aint recv_count = 0;
        for (i = 0; i < count; i++)
            recv_count += recvcounts[offset + i];
        MPL_DBG_MSG_FMT(MPIR_DBG_COLL, VERBOSE,
                        (MPL_DBG_FDEST, "data exchange with %d recv_offset %ld count %ld\n",
                         partner, (long) recv_offset, (long) recv_count));
        /* recv data from my partner */
        mpi_errno = MPIR_TSP_sched_irecv(((char *) recvbuf + recv_offset), recv_count, recvtype,
                                         partner, comm, sched, 0, NULL, &vtx_id);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}


static int MPIR_TSP_Iallgatherv_sched_intra_recexch_step1(int step1_sendto, int *step1_recvfrom,
                                                          int step1_nrecvs, int is_inplace,
                                                          int rank, const void *sendbuf,
                                                          MPI_Aint sendcount,
                                                          MPI_Datatype sendtype,
                                                          void *recvbuf, MPI_Aint recv_extent,
                                                          const MPI_Aint * recvcounts,
                                                          const MPI_Aint * displs,
                                                          MPI_Datatype recvtype, int n_invtcs,
                                                          int *invtx, MPIR_Comm * comm,
                                                          MPIR_TSP_sched_t sched)
{
    int mpi_errno = MPI_SUCCESS;
    int i, vtx_id;
    MPIR_FUNC_ENTER;

    if (step1_sendto != -1) {   /* non-participating rank sends the data to a participating rank */
        if (is_inplace) {
            sendbuf = (char *) recvbuf + displs[rank] * recv_extent;
            sendcount = recvcounts[rank];
            sendtype = recvtype;
        }
        mpi_errno =
            MPIR_TSP_sched_isend(sendbuf, sendcount, sendtype, step1_sendto, comm, sched, 0, NULL,
                                 &vtx_id);
        MPIR_ERR_CHECK(mpi_errno);
    } else {
        for (i = 0; i < step1_nrecvs; i++) {    /* participating rank gets the data from non-participating rank */
            MPI_Aint recv_offset = displs[step1_recvfrom[i]] * recv_extent;
            mpi_errno =
                MPIR_TSP_sched_irecv(((char *) recvbuf + recv_offset),
                                     recvcounts[step1_recvfrom[i]], recvtype, step1_recvfrom[i],
                                     comm, sched, n_invtcs, invtx, &vtx_id);
            MPIR_ERR_CHECK(mpi_errno);
        }
    }

  fn_exit:
    return mpi_errno;
    MPIR_FUNC_EXIT;
  fn_fail:
    goto fn_exit;
}


int MPIR_TSP_Iallgatherv_sched_intra_recexch_step2(int step1_sendto, int step2_nphases,
                                                   int **step2_nbrs, int rank, int nranks, int k,
                                                   int p_of_k, int log_pofk, int T, int *nrecvs_,
                                                   int **recv_id_, void *recvbuf,
                                                   MPI_Aint recv_extent,
                                                   const MPI_Aint * recvcounts,
                                                   const MPI_Aint * displs, MPI_Datatype recvtype,
                                                   int is_dist_halving, MPIR_Comm * comm,
                                                   MPIR_TSP_sched_t sched)
{
    int mpi_errno = MPI_SUCCESS;
    int phase, i, j, count, nbr, offset, rank_for_offset;
    MPI_Aint x;
    int vtx_id;
    int *recv_id = *recv_id_;
    int nrecvs = 0;
    MPIR_FUNC_ENTER;

    if (is_dist_halving == 1) {
        phase = step2_nphases - 1;
    } else {
        phase = 0;
    }

    for (j = 0; j < step2_nphases && step1_sendto == -1; j++) {
        /* send data to all the neighbors */
        for (i = 0; i < k - 1; i++) {
            nbr = step2_nbrs[phase][i];
            if (is_dist_halving == 1)
                rank_for_offset = MPII_Recexchalgo_reverse_digits_step2(rank, nranks, k);
            else
                rank_for_offset = rank;
            MPII_Recexchalgo_get_count_and_offset(rank_for_offset, j, k, nranks, &count, &offset);
            MPI_Aint send_offset = displs[offset] * recv_extent;
            MPI_Aint send_count = 0;
            for (x = 0; x < count; x++)
                send_count += recvcounts[offset + x];
            mpi_errno = MPIR_TSP_sched_isend(((char *) recvbuf + send_offset), send_count, recvtype,
                                             nbr, comm, sched, nrecvs, recv_id, &vtx_id);
            MPIR_ERR_CHECK(mpi_errno);
            MPL_DBG_MSG_FMT(MPIR_DBG_COLL, VERBOSE,
                            (MPL_DBG_FDEST,
                             "phase %d nbr is %d send offset %ld count %ld depend on %d \n",
                             phase, nbr, (long) send_offset, (long) count, ((k - 1) * j)));
        }
        /* receive from the neighbors */
        for (i = 0; i < k - 1; i++) {
            nbr = step2_nbrs[phase][i];
            if (is_dist_halving == 1)
                rank_for_offset = MPII_Recexchalgo_reverse_digits_step2(nbr, nranks, k);
            else
                rank_for_offset = nbr;
            MPII_Recexchalgo_get_count_and_offset(rank_for_offset, j, k, nranks, &count, &offset);
            MPI_Aint recv_offset = displs[offset] * recv_extent;
            MPI_Aint recv_count = 0;
            for (x = 0; x < count; x++)
                recv_count += recvcounts[offset + x];
            mpi_errno =
                MPIR_TSP_sched_irecv(((char *) recvbuf + recv_offset), recv_count, recvtype,
                                     nbr, comm, sched, 0, NULL, &vtx_id);
            MPIR_ERR_CHECK(mpi_errno);

            recv_id[j * (k - 1) + i] = vtx_id;
            nrecvs++;
            MPL_DBG_MSG_FMT(MPIR_DBG_COLL, VERBOSE,
                            (MPL_DBG_FDEST,
                             "phase %d recv from %d recv offset %ld cur_count %ld recv returns id[%d] %d\n",
                             phase, nbr, (long) recv_offset, (long) count, j * (k - 1) + i,
                             recv_id[j * (k - 1) + i]));
        }
        if (is_dist_halving == 1)
            phase--;
        else
            phase++;
    }

    *nrecvs_ = nrecvs;

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}


static int MPIR_TSP_Iallgatherv_sched_intra_recexch_step3(int step1_sendto, int *step1_recvfrom,
                                                          int step1_nrecvs, int step2_nphases,
                                                          void *recvbuf,
                                                          const MPI_Aint * recvcounts, int nranks,
                                                          int k, int nrecvs, int *recv_id,
                                                          MPI_Datatype recvtype, MPIR_Comm * comm,
                                                          MPIR_TSP_sched_t sched)
{
    int mpi_errno = MPI_SUCCESS;
    MPI_Aint total_count = 0;
    int i, vtx_id;
    MPIR_FUNC_ENTER;

    /* calculate the total count */
    for (i = 0; i < nranks; i++)
        total_count += recvcounts[i];

    if (step1_sendto != -1) {
        mpi_errno =
            MPIR_TSP_sched_irecv(recvbuf, total_count, recvtype, step1_sendto, comm, sched, 0,
                                 NULL, &vtx_id);
        MPIR_ERR_CHECK(mpi_errno);
    }

    for (i = 0; i < step1_nrecvs; i++) {
        mpi_errno = MPIR_TSP_sched_isend(recvbuf, total_count, recvtype, step1_recvfrom[i],
                                         comm, sched, nrecvs, recv_id, &vtx_id);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Routine to schedule a recursive exchange based allgather */
static int MPIR_TSP_Iallgatherv_sched_intra_recexch(const void *sendbuf, MPI_Aint sendcount,
                                                    MPI_Datatype sendtype, void *recvbuf,
                                                    const MPI_Aint * recvcounts,
                                                    const MPI_Aint * displs, MPI_Datatype recvtype,
                                                    MPIR_Comm * comm, int is_dist_halving, int k,
                                                    MPIR_TSP_sched_t sched)
{
    int mpi_errno = MPI_SUCCESS;
    int is_inplace, i;
    int nranks, rank;
    MPI_Aint recv_extent;
    int step1_sendto = -1, step2_nphases = 0, step1_nrecvs = 0, p_of_k, T;
    int dtcopy_id, n_invtcs = 0, invtx;
    int is_instep2, log_pofk;
    int *step1_recvfrom = NULL;
    int **step2_nbrs = NULL;
    int nrecvs;
    int *recv_id = NULL;
    void *user_recvbuf = NULL;
    const MPI_Aint *user_displs = NULL;
    MPI_Aint *tmp_displs = NULL;

    MPIR_FUNC_ENTER;

    is_inplace = (sendbuf == MPI_IN_PLACE);
    MPIR_COMM_RANK_SIZE(comm, rank, nranks);

    MPIR_Datatype_get_extent_macro(recvtype, recv_extent);

    /* The algorithm sends and receives ranges of consecutive blocks. When the blocks of the user
     * are not consecutive in rank order, receive into a temporary buffer. */
    if (!MPII_Iallgatherv_is_displs_ordered(nranks, recvcounts, displs)) {
        MPI_Aint total_count = 0;
        tmp_displs = (MPI_Aint *) MPL_malloc(nranks * sizeof(MPI_Aint), MPL_MEM_COLL);
        MPIR_ERR_CHKANDJUMP(!tmp_displs, mpi_errno, MPI_ERR_OTHER, "**nomem");
        for (i = 0; i < nranks; i++) {
            tmp_displs[i] = total_count;
            total_count += recvcounts[i];
        }

        if (is_inplace) {
            sendbuf = (char *) recvbuf + displs[rank] * recv_extent;
            sendcount = recvcounts[rank];
            sendtype = recvtype;
            is_inplace = 0;
        }

        user_recvbuf = recvbuf;
        user_displs = displs;
        recvbuf = MPIR_TSP_sched_alloc_buffer(total_count, recvtype, sched);
        MPIR_ERR_CHKANDJUMP(!recvbuf, mpi_errno, MPI_ERR_OTHER, "**nomem");
        displs = tmp_displs;
    }

    /* get the neighbors, the function allocates the required memory */
    MPII_Recexchalgo_get_neighbors(rank, nranks, &k, &step1_sendto,
                                   &step1_recvfrom, &step1_nrecvs,
                                   &step2_nbrs, &step2_nphases, &p_of_k, &T);
    is_instep2 = (step1_sendto == -1);  /* whether this rank participates in Step 2 */
    log_pofk = step2_nphases;
    recv_id = (int *) MPL_malloc(sizeof(int) * ((step2_nphases * (k - 1)) + 1), MPL_MEM_COLL);

    if (!is_inplace && is_instep2) {
        /* copy the data to recvbuf but only if you are a rank participating in Step 2 */
        mpi_errno =
            MPIR_TSP_sched_localcopy(sendbuf, sendcount, sendtype,
                                     (char *) recvbuf + displs[rank] * recv_extent,
                                     recvcounts[rank], recvtype, sched, 0, NULL, &dtcopy_id);
        MPIR_ERR_CHECK(mpi_errno);
        invtx = dtcopy_id;
        n_invtcs = 1;
    } else {
        n_invtcs = 0;
    }

    /* Step 1 */
    MPIR_TSP_Iallgatherv_sched_intra_recexch_step1(step1_sendto, step1_recvfrom, step1_nrecvs,
                                                   is_inplace, rank, sendbuf, sendcount,
                                                   sendtype, recvbuf, recv_extent, recvcounts,
                                                   displs, recvtype, n_invtcs, &invtx, comm, sched);
    mpi_errno = MPIR_TSP_sched_fence(sched);
    MPIR_ERR_CHECK(mpi_errno);

    /* For distance halving algorithm, exchange the data with digit reversed partner
     * so that finally the data is in the correct order. */
    if (is_dist_halving == 1) {
        if (step1_sendto == -1) {
            MPIR_TSP_Iallgatherv_sched_intra_recexch_data_exchange(rank, nranks, k, p_of_k,
                                                                   log_pofk, T, recvbuf, recvtype,
                                                                   recv_extent, recvcounts, displs,
                                                                   comm, sched);
            mpi_errno = MPIR_TSP_sched_fence(sched);
            MPIR_ERR_CHECK(mpi_errno);
        }
    }

    /* Step2 */
    MPIR_TSP_Iallgatherv_sched_intra_recexch_step2(step1_sendto, step2_nphases, step2_nbrs, rank,
                                                   nranks, k, p_of_k, log_pofk, T, &nrecvs,
                                                   &recv_id, recvbuf, recv_extent, recvcounts,
                                                   displs, recvtype, is_dist_halving, comm, sched);

    /* Step 3: This is reverse of Step 1. Ranks that participated in Step 2
     * send the data to non-partcipating ranks */
    MPIR_TSP_Iallgatherv_sched_intra_recexch_step3(step1_sendto, step1_recvfrom, step1_nrecvs,
                                                   step2_nphases, recvbuf, recvcounts, nranks, k,
                                                   nrecvs, recv_id, recvtype, comm, sched);

    if (tmp_displs) {
        mpi_errno = MPIR_TSP_sched_fence(sched);
        MPIR_ERR_CHECK(mpi_errno);
        for (i = 0; i < nranks; i++) {
            if (recvcounts[i] == 0)
                continue;
            mpi_errno =
                MPIR_TSP_sched_localcopy((char *) recvbuf + tmp_displs[i] * recv_extent,
                                         recvcounts[i], recvtype,
                                         (char *) user_recvbuf + user_displs[i] * recv_extent,
                                         recvcounts[i], recvtype, sched, 0, NULL, &dtcopy_id);
            MPIR_ERR_CHECK(mpi_errno);
        }
    }

  fn_exit:
    /* free the memory */
    for (i = 0; i < step2_nphases; i++)
        MPL_free(step2_nbrs[i]);
    MPL_free(step2_nbrs);
    MPL_free(step1_recvfrom);
    MPL_free(recv_id);
    MPL_free(tmp_displs);

    MPIR_FUNC_EXIT;

    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIR_TSP_Iallgatherv_sched_intra_recexch_doubling(const void *sendbuf, MPI_Aint sendcount,
                                                      MPI_Datatype sendtype, void *recvbuf,
                                                      const MPI_Aint * recvcounts,
                                                      const MPI_Aint * displs,
                                                      MPI_Datatype recvtype, MPIR_Comm * comm,
                                                      int k, MPIR_TSP_sched_t sched)
{
    return MPIR_TSP_Iallgatherv_sched_intra_recexch(sendbuf, sendcount, sendtype,
                                                    recvbuf, recvcounts, displs, recvtype, comm,
                                                    0, k, sched);

}

int MPIR_TSP_Iallgatherv_sched_intra_recexch_halving(const void *sendbuf, MPI_Aint sendcount,
                                                     MPI_Datatype sendtype, void *recvbuf,
                                                     const MPI_Aint * recvcounts,
                                                     const MPI_Aint * displs, MPI_Datatype recvtype,
                                                     MPIR_Comm * comm, int k,
                                                     MPIR_TSP_sched_t sched)
{
    return MPIR_TSP_Iallgatherv_sched_intra_recexch(sendbuf, sendcount, sendtype,
                                                    recvbuf, recvcounts, displs, recvtype, comm,
                                                    1, k, sched);

}
