/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpid_ucc.h"
#include "mpid_ucc_collops.h"
#include "mpid_ucc_dtypes.h"

static inline ucc_status_t mpidi_ucc_gather_init(const void *sbuf, MPI_Aint scount,
                                                 MPI_Datatype sdtype, void *rbuf, MPI_Aint rcount,
                                                 MPI_Datatype rdtype, int root,
                                                 MPIR_Comm * comm_ptr, MPIDI_common_ucc_req_t * req)
{
    int comm_rank = MPIR_Comm_rank(comm_ptr);
    int comm_size = MPIR_Comm_size(comm_ptr);
    bool is_root = (comm_rank == root);
    bool is_inplace = (sbuf == MPI_IN_PLACE);
    ucc_datatype_t ucc_sdt = MPIDI_COMMON_UCC_DTYPE_NULL;
    ucc_datatype_t ucc_rdt = MPIDI_COMMON_UCC_DTYPE_NULL;

    if (is_root) {
        ucc_rdt = mpidi_mpi_dtype_to_ucc_dtype(rdtype);
        if (!is_inplace) {
            ucc_sdt = mpidi_mpi_dtype_to_ucc_dtype(sdtype);
        }
    } else {
        ucc_sdt = mpidi_mpi_dtype_to_ucc_dtype(sdtype);
    }

    if (ucc_sdt == MPIDI_COMMON_UCC_DTYPE_UNSUPPORTED) {
        MPIDI_COMMON_UCC_VERBOSE_DTYPE_PACKING_TRY_S(gather);
        ucc_sdt =
            mpidi_ucc_dtype_packing_send(sbuf, scount, 1 /* single send chunk */ , sdtype, req);
        MPIDI_COMMON_UCC_VERBOSE_DTYPE_PACKING_RES(gather, ucc_sdt);
    }

    if (ucc_rdt == MPIDI_COMMON_UCC_DTYPE_UNSUPPORTED) {
        MPIDI_COMMON_UCC_VERBOSE_DTYPE_PACKING_TRY_R(gather);
        ucc_rdt = mpidi_ucc_dtype_packing_recv_prep(rbuf, rcount, rdtype, comm_size, req);
        MPIDI_COMMON_UCC_VERBOSE_DTYPE_PACKING_RES(gather, ucc_rdt);
        if (is_root && is_inplace) {
            mpidi_ucc_dtype_packing_recv_inplace(rbuf, comm_rank * rcount, rcount, rdtype,
                                                 comm_rank, req);
        }
    }

    if ((ucc_sdt == MPIDI_COMMON_UCC_DTYPE_UNSUPPORTED) ||
        (ucc_rdt == MPIDI_COMMON_UCC_DTYPE_UNSUPPORTED)) {
        MPIDI_COMMON_UCC_VERBOSE_DTYPE_UNSUPPORTED(gather);
        goto fallback;
    }

    ucc_coll_args_t coll = {
        .mask = 0,
        .flags = 0,
        .coll_type = UCC_COLL_TYPE_GATHER,
        .root = root,
        .src.info = {
                     .buffer = req->sbuf_tmp ? req->sbuf_tmp : (void *) sbuf,
                     .count = req->scounts_tmp ? req->scounts_tmp[0] : scount,
                     .datatype = ucc_sdt,
                     .mem_type = UCC_MEMORY_TYPE_UNKNOWN,
                     }
        ,
        .dst.info = {
                     .buffer = req->rbuf_tmp ? req->rbuf_tmp : rbuf,
                     .count = (req->rcounts_tmp ? req->rcounts_tmp[0] : rcount) * comm_size,
                     .datatype = ucc_rdt,
                     .mem_type = UCC_MEMORY_TYPE_UNKNOWN,
                     }
    };

    if (is_root) {
        if (is_inplace) {

            coll.mask = UCC_COLL_ARGS_FIELD_FLAGS;
            coll.flags = UCC_COLL_ARGS_FLAG_IN_PLACE;

            MPIDI_COMMON_UCC_VERBOSE_COLLOP_POST_REQ(gather, "comm %p, comm_id %u, comm_size %d"
                                                     ", INPLACE, rcount %zu, rdtype %s, root %d (me)",
                                                     (void *) comm_ptr, comm_ptr->context_id,
                                                     comm_size, rcount,
                                                     mpidi_ucc_dtype_to_str(ucc_rdt), root);
        } else {
            MPIDI_COMMON_UCC_VERBOSE_COLLOP_POST_REQ(gather, "comm %p, comm_id %u, comm_size %d"
                                                     ", scount %zu, sdtype %s, rcount %zu, rdtype %s"
                                                     ", root %d (me)",
                                                     (void *) comm_ptr, comm_ptr->context_id,
                                                     comm_size, scount,
                                                     mpidi_ucc_dtype_to_str(ucc_sdt), rcount,
                                                     mpidi_ucc_dtype_to_str(ucc_rdt), root);
        }
    } else {
        MPIDI_COMMON_UCC_VERBOSE_COLLOP_POST_REQ(gather, "comm %p, comm_id %u, comm_size %d"
                                                 ", scount %zu, sdtype %s, root %d",
                                                 (void *) comm_ptr, comm_ptr->context_id,
                                                 comm_size, scount,
                                                 mpidi_ucc_dtype_to_str(ucc_sdt), root);
    }

    MPIDI_COMMON_UCC_REQ_INIT(req, coll, comm_ptr);

    return UCC_OK;
  fallback:
    return UCC_ERR_NOT_SUPPORTED;
}

int MPIDI_common_ucc_gather(const void *sbuf, MPI_Aint scount, MPI_Datatype sdtype, void *rbuf,
                            MPI_Aint rcount, MPI_Datatype rdtype, int root, MPIR_Comm * comm_ptr)
{
    int mpidi_ucc_err = MPIDI_COMMON_UCC_RETVAL_SUCCESS;
    int comm_size = MPIR_Comm_size(comm_ptr);
    MPIDI_common_ucc_req_t req = { 0 };

    MPIDI_COMMON_UCC_WRAPPER_ENTER(gather);

    MPIDI_COMMON_UCC_WRAPPER_EXECUTE(gather, sbuf, scount, sdtype, rbuf, rcount, rdtype, root,
                                     comm_ptr, &req);

    mpidi_ucc_dtype_packing_recv_done(rbuf, rcount, rdtype, comm_size, &req);

    MPIDI_COMMON_UCC_WRAPPER_EXIT(gather);
}
