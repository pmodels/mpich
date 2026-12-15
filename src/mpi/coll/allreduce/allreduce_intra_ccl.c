/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpiimpl.h"

/* Allreduce by a CCL (NCCL or RCCL, see MPIR_CCL_allreduce_backend). The gpu_coll and
 * ccl_supported restrictions guarantee device buffers on all ranks and an op and datatype
 * that the CCL supports. */
int MPIR_Allreduce_intra_ccl(const void *sendbuf, void *recvbuf, MPI_Aint count,
                             MPI_Datatype datatype, MPI_Op op, MPIR_Comm * comm_ptr, int coll_attr)
{
#ifdef ENABLE_CCLCOMM
    switch (MPIR_CCL_allreduce_backend()) {
#ifdef ENABLE_NCCL
        case MPIR_CCL_NCCL:
            return MPIR_NCCL_Allreduce(sendbuf, recvbuf, count, datatype, op, comm_ptr, coll_attr);
#endif
#ifdef ENABLE_RCCL
        case MPIR_CCL_RCCL:
            return MPIR_RCCL_Allreduce(sendbuf, recvbuf, count, datatype, op, comm_ptr, coll_attr);
#endif
        default:
            break;
    }
#endif
    MPIR_Assert(0);
    return MPI_ERR_INTERN;
}
