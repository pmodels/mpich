/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "gpu_types.h"
#include "ipc_noinline.h"       /* MPIDI_FD_comm_bootstrap */
#include <fcntl.h>
#include <unistd.h>

int MPIDI_GPU_init_local(void)
{
    int mpi_errno = MPI_SUCCESS;

    int device_count;
    int my_max_dev_id;
    int my_max_subdev_id;

    MPIDI_GPUI_global.initialized = 0;

    if (MPIR_CVAR_ENABLE_GPU) {
        int mpl_err = MPL_gpu_get_dev_count(&device_count, &my_max_dev_id, &my_max_subdev_id);
        MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER,
                            "**gpu_get_dev_count");

        MPIDI_GPUI_global.local_device_count = device_count;
        mpi_errno = MPIDI_GPU_ipc_cache_init();
        MPIR_ERR_CHECK(mpi_errno);

        MPIDI_GPUI_global.initialized = 1;
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

#ifdef MPL_HAVE_ZE
/* Turn off GPU IPC on the node if pidfd doesn't work between its processes */
static int check_ze_pidfd(MPIR_Comm * comm)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_CHKLMEM_DECL();

    MPIR_Comm *node_comm = MPIR_Comm_get_node_comm(comm);
    int local_size = node_comm->local_size;
    int local_rank = node_comm->rank;

    struct pidfd_info {
        pid_t pid;
        int fd;
    } *infos;
    int test_fd = -1;

    if (local_size == 1) {
        goto fn_exit;
    }

    MPIR_CHKLMEM_MALLOC(infos, local_size * sizeof(struct pidfd_info));

    /* any open fd will do */
    test_fd = open("/dev/null", O_RDONLY);
    infos[local_rank].pid = getpid();
    infos[local_rank].fd = test_fd;
    mpi_errno = MPIR_Allgather_fallback(MPI_IN_PLACE, sizeof(struct pidfd_info), MPIR_BYTE_INTERNAL,
                                        infos, sizeof(struct pidfd_info), MPIR_BYTE_INTERNAL,
                                        node_comm, MPIR_COLL_ATTR_SYNC);
    MPIR_ERR_CHECK(mpi_errno);

    /* Testing the next rank is enough: whatever separates the processes (e.g. containers)
     * separates some pair of neighbors in the ring. */
    struct pidfd_info *next = &infos[(local_rank + 1) % local_size];
    int my_ok = MPL_gpu_info.enable_ipc && MPL_ze_test_pidfd(next->pid, next->fd);

    /* this also keeps test_fd open until everyone has tested */
    int all_ok;
    mpi_errno = MPIR_Allreduce_fallback(&my_ok, &all_ok, 1, MPIR_INT_INTERNAL, MPI_MIN,
                                        node_comm, MPIR_COLL_ATTR_SYNC);
    MPIR_ERR_CHECK(mpi_errno);

    if (!all_ok) {
        MPL_gpu_info.enable_ipc = false;
        if (local_rank == 0) {
            fprintf(stderr, "Warning: ZE GPU IPC is disabled because pidfd_getfd does not work "
                    "between local processes%s.\n",
                    MPL_ze_has_drmfd()? "" : ", and MPICH was built without drmfd support "
                    "(libdrm headers not found)");
        }
    }

  fn_exit:
    if (test_fd != -1) {
        close(test_fd);
    }
    MPIR_CHKLMEM_FREEALL();
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}
#endif

int MPIDI_GPU_comm_bootstrap(MPIR_Comm * comm)
{
    int mpi_errno = MPI_SUCCESS;

    if (MPIR_Process.local_size == 1) {
        goto fn_exit;
    }
#ifdef MPL_HAVE_ZE
    if (MPIR_CVAR_CH4_IPC_ZE_SHAREABLE_HANDLE == MPIR_CVAR_CH4_IPC_ZE_SHAREABLE_HANDLE_drmfd) {
        /* share the device fds among local processes */
        mpi_errno = MPIDI_FD_comm_bootstrap(comm);
        MPIR_ERR_CHECK(mpi_errno);
    } else if (MPIR_CVAR_CH4_IPC_ZE_SHAREABLE_HANDLE == MPIR_CVAR_CH4_IPC_ZE_SHAREABLE_HANDLE_pidfd) {
        mpi_errno = check_ze_pidfd(comm);
        MPIR_ERR_CHECK(mpi_errno);
    }
#endif

    /* extra just to silence potential unused-label warnings */
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}
