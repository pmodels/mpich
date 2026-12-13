/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* Test MPI_T_pvar_{start,stop,reset} with MPI_T_PVAR_ALL_HANDLES on a session that has no handles.
 * All of them must return MPI_SUCCESS. The test does not require any pvars.
 */
#include <stdio.h>
#include "mpi.h"
#include "mpitest.h"

#ifdef MULTI_TESTS
#define run mpi_t_pvar_all_handles
int run(const char *arg);
#endif

static int check_success(const char *name, int ret)
{
    if (ret != MPI_SUCCESS) {
        printf("%s returned %d, expect MPI_SUCCESS\n", name, ret);
        return 1;
    }
    return 0;
}

int run(const char *arg)
{
    int errs = 0;
    int provided;
    MPI_T_pvar_session session;

    MPI_T_init_thread(MPI_THREAD_SINGLE, &provided);
    MPI_T_pvar_session_create(&session);

    errs += check_success("MPI_T_pvar_start", MPI_T_pvar_start(session, MPI_T_PVAR_ALL_HANDLES));
    errs += check_success("MPI_T_pvar_stop", MPI_T_pvar_stop(session, MPI_T_PVAR_ALL_HANDLES));
    errs += check_success("MPI_T_pvar_reset", MPI_T_pvar_reset(session, MPI_T_PVAR_ALL_HANDLES));

    MPI_T_pvar_session_free(&session);
    MPI_T_finalize();

    return errs;
}
