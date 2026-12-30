/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* UCC in the collective selection: the general algorithm MPIDI_common_ucc_coll and its restriction
 * ucc_check, see src/mpi/coll/coll_algorithms.txt. The restriction is checked before the algorithm
 * is selected, so a call that UCC still refuses is an error. */

#include "mpiimpl.h"
#include "coll_csel.h"
#ifdef HAVE_UCC
#include "mpid_ucc.h"
#include "mpid_ucc_dtypes.h"

static bool is_coll_supported(MPIR_Csel_coll_sig_s * coll_sig);
#endif

bool MPIDI_common_ucc_check(MPIR_Csel_coll_sig_s * coll_sig, bool * is_comm_const)
{
#ifdef HAVE_UCC
    MPIR_Comm *comm_ptr = coll_sig->comm_ptr;

    /* a subcomm has no device state */
    if (!MPIDI_common_ucc_priv.ucc_enabled || (comm_ptr->attr & MPIR_COMM_ATTR__SUBCOMM)) {
        *is_comm_const = true;
        return false;
    }

    /* depends on the datatype and op, and collectives can run before the comm has its ucc_team */
    *is_comm_const = false;
    return MPIDI_common_ucc_priv.ucc_initialized && comm_ptr->ucc_priv.ucc_initialized &&
        is_coll_supported(coll_sig);
#else
    *is_comm_const = true;
    return false;
#endif
}

#ifdef HAVE_UCC

static bool has_coll_type(ucc_coll_type_t coll_type)
{
    return MPIDI_common_ucc_priv.ucc_lib_attr.coll_types & coll_type;
}

/* The wrappers pack the datatypes that UCC does not have, if they consist of a single basic type.
 * The answer does not depend on the count, which can differ between ranks. */
static bool is_dtype_supported(MPI_Datatype datatype)
{
    if (mpidi_mpi_dtype_to_ucc_dtype(datatype) != MPIDI_COMMON_UCC_DTYPE_UNSUPPORTED) {
        return true;
    }
    if (MPIDI_common_ucc_priv.dtype_packing_disabled) {
        return false;
    }

    MPI_Aint size;
    MPIR_Datatype_get_size_macro(datatype, size);
    if (size == 0) {
        return true;
    }

    MPI_Datatype basic_type = MPI_DATATYPE_NULL;
    MPIR_Datatype_get_basic_type(datatype, basic_type);
    return mpidi_mpi_dtype_to_ucc_dtype(basic_type) != MPIDI_COMMON_UCC_DTYPE_UNSUPPORTED;
}

/* the datatypes of a reduction are not packed */
static bool is_reduction_supported(MPI_Datatype datatype, MPI_Op op)
{
    return mpidi_mpi_dtype_to_ucc_dtype(datatype) != MPIDI_COMMON_UCC_DTYPE_UNSUPPORTED &&
        mpidi_mpi_op_to_ucc_reduction_op(op) != MPIDI_COMMON_UCC_REDUCTION_OP_UNSUPPORTED;
}

/* only the datatypes that are significant on this rank */
#define SEND_DTYPE_SUPPORTED(args) \
    ((args).sendbuf == MPI_IN_PLACE || is_dtype_supported((args).sendtype))
#define RECV_DTYPE_SUPPORTED(args) \
    ((args).recvbuf == MPI_IN_PLACE || is_dtype_supported((args).recvtype))
#define GATHER_DTYPES_SUPPORTED(args, rank) \
    (SEND_DTYPE_SUPPORTED(args) && ((args).root != (rank) || is_dtype_supported((args).recvtype)))
#define SCATTER_DTYPES_SUPPORTED(args, rank) \
    (RECV_DTYPE_SUPPORTED(args) && ((args).root != (rank) || is_dtype_supported((args).sendtype)))

static bool is_coll_supported(MPIR_Csel_coll_sig_s * coll_sig)
{
    int rank = coll_sig->comm_ptr->rank;

    switch (coll_sig->coll_type) {
        case MPIR_CSEL_COLL_TYPE__INTRA_BARRIER:
            return has_coll_type(UCC_COLL_TYPE_BARRIER);
        case MPIR_CSEL_COLL_TYPE__INTRA_BCAST:
            return has_coll_type(UCC_COLL_TYPE_BCAST) &&
                is_dtype_supported(coll_sig->u.bcast.datatype);
        case MPIR_CSEL_COLL_TYPE__INTRA_GATHER:
            return has_coll_type(UCC_COLL_TYPE_GATHER) &&
                GATHER_DTYPES_SUPPORTED(coll_sig->u.gather, rank);
        case MPIR_CSEL_COLL_TYPE__INTRA_GATHERV:
            return has_coll_type(UCC_COLL_TYPE_GATHERV) &&
                GATHER_DTYPES_SUPPORTED(coll_sig->u.gatherv, rank);
        case MPIR_CSEL_COLL_TYPE__INTRA_SCATTER:
            /* UCC has scatter for device buffers only, but coll_types does not tell: it includes
             * the transport for single-process teams, which has every collective */
            return has_coll_type(UCC_COLL_TYPE_SCATTER) &&
                (coll_sig->flags & MPIR_COLL_SIG_FLAG__GPU_COLL) &&
                SCATTER_DTYPES_SUPPORTED(coll_sig->u.scatter, rank);
        case MPIR_CSEL_COLL_TYPE__INTRA_SCATTERV:
            return has_coll_type(UCC_COLL_TYPE_SCATTERV) &&
                SCATTER_DTYPES_SUPPORTED(coll_sig->u.scatterv, rank);
        case MPIR_CSEL_COLL_TYPE__INTRA_ALLGATHER:
            return has_coll_type(UCC_COLL_TYPE_ALLGATHER) &&
                SEND_DTYPE_SUPPORTED(coll_sig->u.allgather) &&
                RECV_DTYPE_SUPPORTED(coll_sig->u.allgather);
        case MPIR_CSEL_COLL_TYPE__INTRA_ALLGATHERV:
            return has_coll_type(UCC_COLL_TYPE_ALLGATHERV) &&
                SEND_DTYPE_SUPPORTED(coll_sig->u.allgatherv) &&
                RECV_DTYPE_SUPPORTED(coll_sig->u.allgatherv);
        case MPIR_CSEL_COLL_TYPE__INTRA_ALLTOALL:
            return has_coll_type(UCC_COLL_TYPE_ALLTOALL) &&
                coll_sig->u.alltoall.sendbuf != MPI_IN_PLACE &&
                SEND_DTYPE_SUPPORTED(coll_sig->u.alltoall) &&
                RECV_DTYPE_SUPPORTED(coll_sig->u.alltoall);
        case MPIR_CSEL_COLL_TYPE__INTRA_ALLTOALLV:
            return has_coll_type(UCC_COLL_TYPE_ALLTOALLV) &&
                coll_sig->u.alltoallv.sendbuf != MPI_IN_PLACE &&
                SEND_DTYPE_SUPPORTED(coll_sig->u.alltoallv) &&
                RECV_DTYPE_SUPPORTED(coll_sig->u.alltoallv);
        case MPIR_CSEL_COLL_TYPE__INTRA_REDUCE:
            return has_coll_type(UCC_COLL_TYPE_REDUCE) &&
                is_reduction_supported(coll_sig->u.reduce.datatype, coll_sig->u.reduce.op);
        case MPIR_CSEL_COLL_TYPE__INTRA_ALLREDUCE:
            return has_coll_type(UCC_COLL_TYPE_ALLREDUCE) &&
                is_reduction_supported(coll_sig->u.allreduce.datatype, coll_sig->u.allreduce.op);
        case MPIR_CSEL_COLL_TYPE__INTRA_REDUCE_SCATTER:
            return has_coll_type(UCC_COLL_TYPE_REDUCE_SCATTERV) &&
                coll_sig->u.reduce_scatter.sendbuf != MPI_IN_PLACE &&
                is_reduction_supported(coll_sig->u.reduce_scatter.datatype,
                                       coll_sig->u.reduce_scatter.op);
        case MPIR_CSEL_COLL_TYPE__INTRA_REDUCE_SCATTER_BLOCK:
            return has_coll_type(UCC_COLL_TYPE_REDUCE_SCATTER) &&
                coll_sig->u.reduce_scatter_block.sendbuf != MPI_IN_PLACE &&
                is_reduction_supported(coll_sig->u.reduce_scatter_block.datatype,
                                       coll_sig->u.reduce_scatter_block.op);
        default:
            return false;
    }
}

#endif /* HAVE_UCC */

int MPIDI_common_ucc_coll(MPIR_Csel_coll_sig_s * coll_sig, MPII_Csel_container_s * cnt)
{
    int mpi_errno = MPI_SUCCESS;

#ifdef HAVE_UCC
    int ret = MPIDI_COMMON_UCC_RETVAL_ERROR;
    MPIR_Comm *comm_ptr = coll_sig->comm_ptr;

    MPIR_COLL_COUNT_ALGO(MPIDI_common_ucc_coll);

    switch (coll_sig->coll_type) {
        case MPIR_CSEL_COLL_TYPE__INTRA_BARRIER:
            ret = MPIDI_common_ucc_barrier(comm_ptr);
            break;
        case MPIR_CSEL_COLL_TYPE__INTRA_BCAST:
            ret = MPIDI_common_ucc_bcast(coll_sig->u.bcast.buffer, coll_sig->u.bcast.count,
                                         coll_sig->u.bcast.datatype, coll_sig->u.bcast.root,
                                         comm_ptr);
            break;
        case MPIR_CSEL_COLL_TYPE__INTRA_GATHER:
            ret = MPIDI_common_ucc_gather(coll_sig->u.gather.sendbuf, coll_sig->u.gather.sendcount,
                                          coll_sig->u.gather.sendtype, coll_sig->u.gather.recvbuf,
                                          coll_sig->u.gather.recvcount,
                                          coll_sig->u.gather.recvtype, coll_sig->u.gather.root,
                                          comm_ptr);
            break;
        case MPIR_CSEL_COLL_TYPE__INTRA_GATHERV:
            ret = MPIDI_common_ucc_gatherv(coll_sig->u.gatherv.sendbuf,
                                           coll_sig->u.gatherv.sendcount,
                                           coll_sig->u.gatherv.sendtype,
                                           coll_sig->u.gatherv.recvbuf,
                                           coll_sig->u.gatherv.recvcounts,
                                           coll_sig->u.gatherv.displs,
                                           coll_sig->u.gatherv.recvtype, coll_sig->u.gatherv.root,
                                           comm_ptr);
            break;
        case MPIR_CSEL_COLL_TYPE__INTRA_SCATTER:
            ret = MPIDI_common_ucc_scatter(coll_sig->u.scatter.sendbuf,
                                           coll_sig->u.scatter.sendcount,
                                           coll_sig->u.scatter.sendtype,
                                           coll_sig->u.scatter.recvbuf,
                                           coll_sig->u.scatter.recvcount,
                                           coll_sig->u.scatter.recvtype, coll_sig->u.scatter.root,
                                           comm_ptr);
            break;
        case MPIR_CSEL_COLL_TYPE__INTRA_SCATTERV:
            ret = MPIDI_common_ucc_scatterv(coll_sig->u.scatterv.sendbuf,
                                            coll_sig->u.scatterv.sendcounts,
                                            coll_sig->u.scatterv.displs,
                                            coll_sig->u.scatterv.sendtype,
                                            coll_sig->u.scatterv.recvbuf,
                                            coll_sig->u.scatterv.recvcount,
                                            coll_sig->u.scatterv.recvtype,
                                            coll_sig->u.scatterv.root, comm_ptr);
            break;
        case MPIR_CSEL_COLL_TYPE__INTRA_ALLGATHER:
            ret = MPIDI_common_ucc_allgather(coll_sig->u.allgather.sendbuf,
                                             coll_sig->u.allgather.sendcount,
                                             coll_sig->u.allgather.sendtype,
                                             coll_sig->u.allgather.recvbuf,
                                             coll_sig->u.allgather.recvcount,
                                             coll_sig->u.allgather.recvtype, comm_ptr);
            break;
        case MPIR_CSEL_COLL_TYPE__INTRA_ALLGATHERV:
            ret = MPIDI_common_ucc_allgatherv(coll_sig->u.allgatherv.sendbuf,
                                              coll_sig->u.allgatherv.sendcount,
                                              coll_sig->u.allgatherv.sendtype,
                                              coll_sig->u.allgatherv.recvbuf,
                                              coll_sig->u.allgatherv.recvcounts,
                                              coll_sig->u.allgatherv.displs,
                                              coll_sig->u.allgatherv.recvtype, comm_ptr);
            break;
        case MPIR_CSEL_COLL_TYPE__INTRA_ALLTOALL:
            ret = MPIDI_common_ucc_alltoall(coll_sig->u.alltoall.sendbuf,
                                            coll_sig->u.alltoall.sendcount,
                                            coll_sig->u.alltoall.sendtype,
                                            coll_sig->u.alltoall.recvbuf,
                                            coll_sig->u.alltoall.recvcount,
                                            coll_sig->u.alltoall.recvtype, comm_ptr);
            break;
        case MPIR_CSEL_COLL_TYPE__INTRA_ALLTOALLV:
            ret = MPIDI_common_ucc_alltoallv(coll_sig->u.alltoallv.sendbuf,
                                             coll_sig->u.alltoallv.sendcounts,
                                             coll_sig->u.alltoallv.sdispls,
                                             coll_sig->u.alltoallv.sendtype,
                                             coll_sig->u.alltoallv.recvbuf,
                                             coll_sig->u.alltoallv.recvcounts,
                                             coll_sig->u.alltoallv.rdispls,
                                             coll_sig->u.alltoallv.recvtype, comm_ptr);
            break;
        case MPIR_CSEL_COLL_TYPE__INTRA_REDUCE:
            ret = MPIDI_common_ucc_reduce(coll_sig->u.reduce.sendbuf, coll_sig->u.reduce.recvbuf,
                                          coll_sig->u.reduce.count, coll_sig->u.reduce.datatype,
                                          coll_sig->u.reduce.op, coll_sig->u.reduce.root, comm_ptr);
            break;
        case MPIR_CSEL_COLL_TYPE__INTRA_ALLREDUCE:
            ret = MPIDI_common_ucc_allreduce(coll_sig->u.allreduce.sendbuf,
                                             coll_sig->u.allreduce.recvbuf,
                                             coll_sig->u.allreduce.count,
                                             coll_sig->u.allreduce.datatype,
                                             coll_sig->u.allreduce.op, comm_ptr);
            break;
        case MPIR_CSEL_COLL_TYPE__INTRA_REDUCE_SCATTER:
            ret = MPIDI_common_ucc_reduce_scatter(coll_sig->u.reduce_scatter.sendbuf,
                                                  coll_sig->u.reduce_scatter.recvbuf,
                                                  coll_sig->u.reduce_scatter.recvcounts,
                                                  coll_sig->u.reduce_scatter.datatype,
                                                  coll_sig->u.reduce_scatter.op, comm_ptr);
            break;
        case MPIR_CSEL_COLL_TYPE__INTRA_REDUCE_SCATTER_BLOCK:
            ret = MPIDI_common_ucc_reduce_scatter_block(coll_sig->u.reduce_scatter_block.sendbuf,
                                                        coll_sig->u.reduce_scatter_block.recvbuf,
                                                        coll_sig->u.reduce_scatter_block.recvcount,
                                                        coll_sig->u.reduce_scatter_block.datatype,
                                                        coll_sig->u.reduce_scatter_block.op,
                                                        comm_ptr);
            break;
        default:
            /* only a JSON file can select ucc for another collective */
            break;
    }
    MPIR_ERR_CHKANDJUMP(ret != MPIDI_COMMON_UCC_RETVAL_SUCCESS, mpi_errno, MPI_ERR_OTHER,
                        "**ucc_collop_failed");
#else
    MPIR_ERR_SETANDJUMP(mpi_errno, MPI_ERR_OTHER, "**nosupport");
#endif

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}
