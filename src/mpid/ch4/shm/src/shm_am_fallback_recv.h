/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SHM_AM_FALLBACK_RECV_H_INCLUDED
#define SHM_AM_FALLBACK_RECV_H_INCLUDED

MPL_STATIC_INLINE_PREFIX int MPIDI_SHM_mpi_imrecv(void *buf,
                                                  MPI_Aint count, MPI_Datatype datatype,
                                                  MPIR_Request * message)
{
    int mpi_errno = MPI_SUCCESS;

#if MPICH_THREAD_GRANULARITY == MPICH_THREAD_GRANULARITY__VCI
    int vci = MPIDI_Request_get_vci(message);
#endif
    MPID_THREAD_VCI_ENTER(vci);
    mpi_errno = MPIDIG_mpi_imrecv(buf, count, datatype, message);
    MPID_THREAD_VCI_EXIT(vci);

    return mpi_errno;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_SHM_mpi_irecv(void *buf,
                                                 MPI_Aint count,
                                                 MPI_Datatype datatype,
                                                 int rank,
                                                 int tag,
                                                 MPIR_Comm * comm, int attr,
                                                 MPIR_Request ** request)
{
    int mpi_errno = MPI_SUCCESS;

    bool need_lock;
    int vci;
    if (*request) {
        need_lock = false;
        vci = MPIDI_Request_get_vci(*request);
    } else {
        need_lock = true;
        int vci_src;
        MPIDI_EXPLICIT_VCIS(comm, attr, rank, comm->rank, vci_src, vci);
        (void) vci_src;
        MPID_THREAD_VCI_ENTER(vci);
    }

    int context_offset = MPIR_PT2PT_ATTR_CONTEXT_OFFSET(attr);
    mpi_errno = MPIDIG_mpi_irecv(buf, count, datatype, rank, tag, comm, context_offset,
                                 vci, request, 1, NULL);
    if (need_lock) {
        MPID_THREAD_VCI_EXIT(vci);
    }

    return mpi_errno;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_SHM_mpi_cancel_recv(MPIR_Request * rreq, bool is_anysrc_partner)
{
    return MPIDIG_mpi_cancel_recv(rreq, is_anysrc_partner);
}

#endif /* SHM_AM_FALLBACK_RECV_H_INCLUDED */
