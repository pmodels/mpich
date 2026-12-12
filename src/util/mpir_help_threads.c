/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpiimpl.h"

/*
=== BEGIN_MPI_T_CVAR_INFO_BLOCK ===
cvars:
    - name        : MPIR_CVAR_HELP_THREADS
      category    : THREADS
      type        : int
      default     : -1
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        The number of helper threads in each process. Helper threads run internal work such as
        large memory copies in the background, and sleep when there is none. 0 disables them.
        The default, -1, uses one for each physical core that the process is bound to, except the
        first core. If the processes on a node share their cores, each process only counts its
        part of them. The helper threads are bound to cores only if the process has its own cores.

    - name        : MPIR_CVAR_HELP_THREADS_IDLE
      category    : THREADS
      type        : enum
      default     : sleep
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : |-
        How the helper threads wait for work.
        sleep  - stay awake for MPIR_CVAR_HELP_THREADS_LINGER_US, then sleep in the kernel
        umwait - never sleep, but wait with the umwait instruction. They start faster, but keep
                 their cores. Same as sleep if the CPU does not support it.

    - name        : MPIR_CVAR_HELP_THREADS_LINGER_US
      category    : THREADS
      type        : int
      default     : 200
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        How long, in microseconds, an idle helper thread stays awake before it sleeps. It speeds
        up work that comes in quick succession.

    - name        : MPIR_CVAR_COPY_ENGINE
      category    : THREADS
      type        : enum
      default     : auto
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : |-
        The engine for asynchronous copies between host buffers, such as in the receive of a large
        intranode message with XPMEM.
        auto    - threads if there are helper threads
        none    - the calling thread copies
        threads - helper threads copy, see MPIR_CVAR_HELP_THREADS

    - name        : MPIR_CVAR_COPY_ENGINE_MIN_SIZE
      category    : THREADS
      type        : int
      default     : 4194304
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        The size in bytes of the smallest copy that uses the copy engine. Smaller copies are done
        by the calling thread.

    - name        : MPIR_CVAR_COPY_ENGINE_MAX_HELPERS
      category    : THREADS
      type        : int
      default     : 0
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_LOCAL
      description : >-
        The largest number of helper threads that work on the same copy. 0 means all of them. A
        few helpers per process may be enough to saturate the memory bandwidth when all processes
        on the node copy at the same time.

=== END_MPI_T_CVAR_INFO_BLOCK ===
*/

MPI_Aint MPIR_Copy_engine_min_size = MPIR_AINT_MAX;

static int init_pool(void);
static int init_copy_engine(void);

int MPIR_Help_threads_init(void)
{
    int mpi_errno = MPI_SUCCESS;

    bool has_client = (MPIR_CVAR_COPY_ENGINE != MPIR_CVAR_COPY_ENGINE_none);
    if (MPIR_CVAR_HELP_THREADS > 0 || (MPIR_CVAR_HELP_THREADS < 0 && has_client)) {
        mpi_errno = init_pool();
        MPIR_ERR_CHECK(mpi_errno);
    }
    if (MPIR_CVAR_COPY_ENGINE != MPIR_CVAR_COPY_ENGINE_none) {
        mpi_errno = init_copy_engine();
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIR_Help_threads_finalize(void)
{
    MPIR_Copy_engine_min_size = MPIR_AINT_MAX;
    MPL_copyeng_finalize();
    MPL_ht_finalize();
    return MPI_SUCCESS;
}

static int init_pool(void)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_CHKLMEM_DECL();

    int num_cores = MPIR_hwtopo_get_bound_cores(NULL, 0);
    int max_procs = MPIR_hwtopo_get_max_disjoint_procs();
    int local_size = MPIR_Process.local_size;

    /* If there are not enough cpus for separate bindings, assume that all local processes have the
     * same one, which is the case when they are not bound. */
    int num_own_cores = (local_size > max_procs) ? num_cores / local_size : num_cores;
    int num_helpers = MPIR_CVAR_HELP_THREADS;
    if (num_helpers < 0) {
        num_helpers = num_own_cores - 1;
    }
    if (num_helpers <= 0) {
        goto fn_exit;
    }

    /* Bind the helpers only if the process has its own cores. Otherwise a helper may be bound to
     * the core where the main thread of this or another process runs, and the scheduler can't move
     * it away. */
    int *cpus = NULL;
    if (max_procs > 1 && local_size <= max_procs) {
        int *core_cpus;
        MPIR_CHKLMEM_MALLOC(core_cpus, num_cores * sizeof(int));
        MPIR_hwtopo_get_bound_cores(core_cpus, num_cores);
        MPIR_CHKLMEM_MALLOC(cpus, num_helpers * sizeof(int));
        for (int i = 0; i < num_helpers; i++) {
            /* leave the first core to the main thread, unless the user asks for more helpers */
            cpus[i] = core_cpus[(i + 1) % num_cores];
        }
    }

    MPL_ht_config_t config = {
        .num_helpers = num_helpers,
        .cpus = cpus,
        .idle = (MPIR_CVAR_HELP_THREADS_IDLE == MPIR_CVAR_HELP_THREADS_IDLE_umwait) ?
            MPL_HT_IDLE_UMWAIT : MPL_HT_IDLE_SLEEP,
        .linger_us = MPIR_CVAR_HELP_THREADS_LINGER_US,
    };
    /* Not fatal: without helpers the calling thread does the work */
    MPL_ht_init(&config);

  fn_exit:
    MPIR_CHKLMEM_FREEALL();
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static int init_copy_engine(void)
{
    MPL_copyeng_config_t config = {
        .backend = (MPIR_CVAR_COPY_ENGINE == MPIR_CVAR_COPY_ENGINE_threads) ?
            MPL_COPYENG_THREADS : MPL_COPYENG_AUTO,
        .max_helpers = MPIR_CVAR_COPY_ENGINE_MAX_HELPERS,
    };
    /* It fails if there are no helpers, e.g. because the process has a single core */
    if (MPL_copyeng_init(&config) == MPL_SUCCESS) {
        MPIR_Copy_engine_min_size = MPL_MAX(MPIR_CVAR_COPY_ENGINE_MIN_SIZE, 1);
    }
    return MPI_SUCCESS;
}

void MPIR_Copy_engine_icopy(void *dst, const void *src, MPI_Aint size, MPIR_gpu_req * req)
{
    req->type = MPIR_NULL_REQUEST;

    /* The handle is copied by value, but the helpers need the request to stay in place */
    MPL_copyeng_req_t *copyeng_req = MPL_malloc(sizeof(*copyeng_req), MPL_MEM_OTHER);
    if (!copyeng_req) {
        return;
    }
    if (MPL_copyeng_icopy(dst, src, size, copyeng_req) != MPL_SUCCESS) {
        MPL_free(copyeng_req);
        return;
    }
    req->type = MPIR_COPY_ENGINE_REQUEST;
    req->u.copyeng_req = copyeng_req;
}

void MPIR_Help_threads_dump_summary(void)
{
    printf("==== helper threads ====\n");
    printf("number of helper threads: %d\n", MPL_ht_num_helpers());
    if (MPL_copyeng_get_backend() == MPL_COPYENG_THREADS) {
        printf("copy engine: threads, min size %ld\n", (long) MPIR_Copy_engine_min_size);
    } else {
        printf("copy engine: none\n");
    }
}
