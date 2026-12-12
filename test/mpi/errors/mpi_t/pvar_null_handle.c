/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* Test that MPI_T functions check their arguments both before and after MPI_Init. */

#include <stdio.h>
#include "mpi.h"
#include "mpitest.h"

static int check_null_handle(MPI_T_pvar_session session, const char *when)
{
    int ret = MPI_T_pvar_start(session, MPI_T_PVAR_HANDLE_NULL);
    if (ret != MPI_T_ERR_INVALID_HANDLE) {
        printf("MPI_T_pvar_start %s MPI_Init returned %d, expect MPI_T_ERR_INVALID_HANDLE\n",
               when, ret);
        return 1;
    }
    return 0;
}

int main(int argc, char *argv[])
{
    int errs = 0;
    int provided;
    MPI_T_pvar_session session;

    MPI_T_init_thread(MPI_THREAD_SINGLE, &provided);
    MPI_T_pvar_session_create(&session);

    errs += check_null_handle(session, "before");
    MTest_Init(&argc, &argv);
    errs += check_null_handle(session, "after");

    MPI_T_pvar_session_free(&session);
    MPI_T_finalize();

    MTest_Finalize(errs);
    return MTestReturnValue(errs);
}
