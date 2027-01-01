/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef GPU_POST_H_INCLUDED
#define GPU_POST_H_INCLUDED

#include "gpu_pre.h"

#ifdef MPIDI_CH4_SHM_ENABLE_GPU
int MPIDI_GPU_ipc_cache_init(void);
int MPIDI_GPU_get_ipc_attr(const void *buf, MPI_Aint count, MPI_Datatype datatype,
                           MPIDI_IPCI_ipc_attr_t * ipc_attr);
int MPIDI_GPU_get_ipc_attr_p2p(const void *buf, MPI_Aint count, MPI_Datatype datatype,
                               MPIDI_IPCI_ipc_attr_t * ipc_attr);
int MPIDI_GPU_get_ipc_attr_win(const void *base, MPI_Aint size, MPIDI_IPCI_ipc_attr_t * ipc_attr);
int MPIDI_GPU_fill_ipc_handle(MPIDI_IPCI_ipc_attr_t * ipc_attr,
                              MPIDI_IPCI_ipc_handle_t * ipc_handle, void **local_handle_out);
int MPIDI_GPU_fill_ipc_handle_cache(MPIDI_IPCI_ipc_attr_t * ipc_attr,
                                    MPIDI_IPCI_ipc_handle_t * ipc_handle,
                                    MPIR_Request * req, int remote_lrank);
int MPIDI_GPU_ipc_get_map_dev(int remote_global_dev_id, int local_dev_id, MPI_Datatype datatype);
int MPIDI_GPU_ipc_handle_map_base(MPIDI_GPU_ipc_handle_t handle, int map_dev_id,
                                  MPL_gpu_map_t * map_out, bool do_mmap);
int MPIDI_GPU_ipc_handle_unmap(MPL_gpu_map_t * map_ptr);
int MPIDI_GPU_ipc_cache_map_addr(void *base_addr, MPL_gpu_map_t map, int lrank);
int MPIDI_GPU_ipc_handle_unmap_base(MPL_gpu_map_t * map_ptr);
int MPIDI_GPU_ipc_local_mmap(void *dev_ptr, MPL_pointer_attr_t * attr,
                             MPI_Aint data_sz, void **host_ptr_out);
int MPIDI_GPU_init_local(void);
int MPIDI_GPU_comm_bootstrap(MPIR_Comm * comm);
int MPIDI_GPU_copy_data_async(MPIDI_IPC_hdr * ipc_hdr, MPIR_Request * rreq, MPI_Aint src_data_sz);
int MPIDI_GPU_write_data_async(MPIDI_IPC_hdr * ipc_hdr, MPIR_Request * sreq);
int MPIDI_GPU_handle_destroy(void *handle);
int MPIDI_GPU_ipc_handle_complete(MPIR_Request * req);
int MPIDI_GPU_ipc_map_complete(MPIR_Request * req);

typedef struct {
    int max_dev_id;
    int max_subdev_id;
} MPIDI_GPU_device_info_t;
#endif

#endif /* GPU_POST_H_INCLUDED */
