/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "mpidu_init_shm.h"

int MPIDI_CMA_init_local(void)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    bool cma_happy = false;

    /* check ptrace permission. ref: https://www.kernel.org/doc/Documentation/security/Yama.txt */
    int fd = open("/proc/sys/kernel/yama/ptrace_scope", O_RDONLY);
    char buffer = 0;
    if (fd >= 0) {
        int ret = read(fd, &buffer, 1);
        if (ret >= 0) {
            if (buffer == '0') {
                cma_happy = true;
            }
        }
    } else {
        /* if we cannot open the yama files, it means Yama security module is not loaded. There
         * is not ptrace scope control and CMA should always work. */
        cma_happy = true;
    }

    if (!cma_happy) {
        /* MPIDI_CMA_comm_bootstrap makes the setting consistent across the node */
        MPIR_CVAR_CH4_CMA_ENABLE = 0;
    }

    MPIR_FUNC_EXIT;
    return mpi_errno;
}

struct cma_probe {
    int enabled;
    pid_t pid;
    uint64_t *cookie_addr;
    uint64_t cookie;
};

static bool probe_peers(const struct cma_probe *probes, int local_size, int local_rank);

/* The kernel may refuse CMA for reasons we can't query, e.g. processes in separate user
 * namespaces (containers), so try it between all local processes. Disable CMA on the whole
 * node if it doesn't work for any of them. */
int MPIDI_CMA_comm_bootstrap(MPIR_Comm * comm)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;
    MPIR_CHKLMEM_DECL();

    if (comm->num_local > 1) {
        MPIR_Comm *node_comm = MPIR_Comm_get_node_comm(comm);
        MPIR_Assert(node_comm);
        int local_size = node_comm->local_size;
        int local_rank = node_comm->rank;

        /* unique among local processes and, very likely, among concurrent jobs */
        MPL_time_t now;
        long long int ticks;
        MPL_wtime(&now);
        MPL_wtime_to_ticks(&now, &ticks);
        uint64_t cookie = ((uint64_t) ticks << 16) + local_rank;

        struct cma_probe my_probe = {
            .enabled = MPIR_CVAR_CH4_CMA_ENABLE,
            .pid = getpid(),
            .cookie_addr = &cookie,
            .cookie = cookie,
        };
        struct cma_probe *probes;
        MPIR_CHKLMEM_MALLOC(probes, local_size * sizeof(struct cma_probe));

        /* NOTE: always participate in case CMA is disabled inconsistently */
        mpi_errno = MPIR_Allgather_fallback(&my_probe, sizeof(struct cma_probe),
                                            MPIR_BYTE_INTERNAL, probes, sizeof(struct cma_probe),
                                            MPIR_BYTE_INTERNAL, node_comm, MPIR_COLL_ATTR_SYNC);
        MPIR_ERR_CHECK(mpi_errno);

        int cma_happy = probe_peers(probes, local_size, local_rank);
        /* This also keeps cookie on the stack until all peers have read it */
        mpi_errno = MPIR_Allreduce_fallback(MPI_IN_PLACE, &cma_happy, 1, MPIR_INT_INTERNAL,
                                            MPI_MIN, node_comm, MPIR_COLL_ATTR_SYNC);
        MPIR_ERR_CHECK(mpi_errno);

        if (!cma_happy) {
            MPIR_CVAR_CH4_CMA_ENABLE = 0;
        }
    }

  fn_exit:
    MPIR_CHKLMEM_FREEALL();
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static bool probe_peers(const struct cma_probe *probes, int local_size, int local_rank)
{
    for (int i = 0; i < local_size; i++) {
        if (!probes[i].enabled) {
            return false;
        }
    }

    for (int i = 0; i < local_size; i++) {
        if (i == local_rank) {
            continue;
        }
        uint64_t val = 0;
        struct iovec dst = {.iov_base = &val,.iov_len = sizeof(val) };
        struct iovec src = {.iov_base = probes[i].cookie_addr,.iov_len = sizeof(val) };
        ssize_t cnt = process_vm_readv(probes[i].pid, &dst, 1, &src, 1, 0);
        /* With separate PID namespaces, the pid may name a different process here, so a
         * successful read is not enough. */
        if (cnt != sizeof(val) || val != probes[i].cookie) {
            return false;
        }
    }
    return true;
}

int MPIDI_CMA_mpi_finalize_hook(void)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    MPIR_FUNC_EXIT;
    return mpi_errno;
}
