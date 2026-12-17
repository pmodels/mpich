/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpiimpl.h"

#ifdef ENABLE_CCLCOMM

/* the CCL the ccl allreduce uses: the one MPIR_CVAR_ALLREDUCE_CCL names if it is built in;
 * for auto, NCCL if built in, else RCCL */
MPIR_CCL_backend_e MPIR_CCL_allreduce_backend(void)
{
    switch (MPIR_CVAR_ALLREDUCE_CCL) {
        case MPIR_CVAR_ALLREDUCE_CCL_nccl:
#ifdef ENABLE_NCCL
            return MPIR_CCL_NCCL;
#endif
            break;
        case MPIR_CVAR_ALLREDUCE_CCL_rccl:
#ifdef ENABLE_RCCL
            return MPIR_CCL_RCCL;
#endif
            break;
        default:
#if defined(ENABLE_NCCL)
            return MPIR_CCL_NCCL;
#elif defined(ENABLE_RCCL)
            return MPIR_CCL_RCCL;
#endif
            break;
    }
    return MPIR_CCL_NONE;
}

bool MPIR_CCL_allreduce_is_supported(MPI_Datatype datatype, MPI_Op op)
{
    switch (MPIR_CCL_allreduce_backend()) {
#ifdef ENABLE_NCCL
        case MPIR_CCL_NCCL:
            return MPIR_NCCL_check_op_datatype(datatype, op);
#endif
#ifdef ENABLE_RCCL
        case MPIR_CCL_RCCL:
            return MPIR_RCCL_check_op_datatype(datatype, op);
#endif
        default:
            return false;
    }
}

#endif /* ENABLE_CCLCOMM */
