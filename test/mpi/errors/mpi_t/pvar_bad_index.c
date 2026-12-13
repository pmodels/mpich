/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* Test that MPI_T functions return MPI_T_ERR_INVALID_INDEX for an out-of-range pvar_index. */

#include <stdio.h>
#include "mpi.h"
#include "mpitest.h"

static int check_invalid_index(const char *name, int pvar_index, int ret)
{
    if (ret != MPI_T_ERR_INVALID_INDEX) {
        printf("%s with pvar_index %d returned %d, expect MPI_T_ERR_INVALID_INDEX\n",
               name, pvar_index, ret);
        return 1;
    }
    return 0;
}

int main(int argc, char *argv[])
{
    int errs = 0;
    int provided, num_pvar;
    MPI_T_pvar_session session;

    MTest_Init(&argc, &argv);
    MPI_T_init_thread(MPI_THREAD_SINGLE, &provided);
    MPI_T_pvar_session_create(&session);
    MPI_T_pvar_get_num(&num_pvar);

    int bad_index[2] = { -1, num_pvar };
    for (int i = 0; i < 2; i++) {
        int ret, count;
        MPI_T_pvar_handle handle;

        ret = MPI_T_pvar_get_info(bad_index[i], NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                                  NULL, NULL, NULL, NULL);
        errs += check_invalid_index("MPI_T_pvar_get_info", bad_index[i], ret);

        ret = MPI_T_pvar_handle_alloc(session, bad_index[i], NULL, &handle, &count);
        errs += check_invalid_index("MPI_T_pvar_handle_alloc", bad_index[i], ret);
    }

    MPI_T_pvar_session_free(&session);
    MPI_T_finalize();

    MTest_Finalize(errs);
    return MTestReturnValue(errs);
}
