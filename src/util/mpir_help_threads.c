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
        The largest number of helper threads in each process. Helper threads run internal work
        such as large memory copies in the background. They are created when they are first needed,
        sleep when there is no work, and may run on any core of the node. 0 disables them. The
        default, -1, is the number of cores of the node divided by the number of local processes,
        minus one for the main thread.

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

static void init_pool(void);
static void init_copy_engine(void);

int MPIR_Help_threads_init(void)
{
    /* Not fatal if any of them fails: the calling thread then does the work */
    init_pool();
    if (MPIR_CVAR_COPY_ENGINE != MPIR_CVAR_COPY_ENGINE_none) {
        init_copy_engine();
    }
    return MPI_SUCCESS;
}

int MPIR_Help_threads_finalize(void)
{
    MPIR_Copy_engine_min_size = MPIR_AINT_MAX;
    MPL_copyeng_finalize();
    MPL_ht_finalize();
    return MPI_SUCCESS;
}

static void init_pool(void)
{
    int max_helpers = MPIR_CVAR_HELP_THREADS;
    if (max_helpers < 0) {
        max_helpers = MPIR_hwtopo_get_num_cores() / MPIR_Process.local_size - 1;
    }
    if (max_helpers > 0) {
        MPL_ht_config_t config = {
            .max_helpers = max_helpers,
            .idle = (MPIR_CVAR_HELP_THREADS_IDLE == MPIR_CVAR_HELP_THREADS_IDLE_umwait) ?
                MPL_HT_IDLE_UMWAIT : MPL_HT_IDLE_SLEEP,
            .linger_us = MPIR_CVAR_HELP_THREADS_LINGER_US,
        };
        MPL_ht_init(&config);
    }
}

static void init_copy_engine(void)
{
    MPL_copyeng_config_t config = {
        .backend = (MPIR_CVAR_COPY_ENGINE == MPIR_CVAR_COPY_ENGINE_threads) ?
            MPL_COPYENG_THREADS : MPL_COPYENG_AUTO,
        .max_helpers = MPIR_CVAR_COPY_ENGINE_MAX_HELPERS,
    };
    /* It fails if there can be no helpers, e.g. because there are as many processes as cores */
    if (MPL_copyeng_init(&config) == MPL_SUCCESS) {
        MPIR_Copy_engine_min_size = MPL_MAX(MPIR_CVAR_COPY_ENGINE_MIN_SIZE, 1);
    }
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
    printf("max number of helper threads: %d\n", MPL_ht_max_helpers());
    if (MPL_copyeng_get_backend() == MPL_COPYENG_THREADS) {
        printf("copy engine: threads, min size %ld\n", (long) MPIR_Copy_engine_min_size);
    } else {
        printf("copy engine: none\n");
    }
}
