/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* A tuning file that selects an algorithm with {} parameters but has no default parameter tree for
 * it (params-<algorithm>-0) fails to load. */

#include "mpi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *json =
    "{\n"
    "  \"name=bcast-intra-0\": {\"algorithm=MPIR_Bcast_intra_tree\": {}},\n"
    "  \"name=params-MPIR_Bcast_intra_tree-2\":\n"
    "    {\"tree_type\": \"kary\", \"k\": 2, \"is_non_blocking\": 0}\n" "}\n";

int main(int argc, char *argv[])
{
    /* the tuning file is read when MPI is initialized */
    char path[] = "/tmp/csel_param_missing_XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0 || write(fd, json, strlen(json)) != (ssize_t) strlen(json)) {
        printf("cannot write the tuning file %s\n", path);
        return 1;
    }
    close(fd);
    setenv("MPIR_CVAR_COLL_SELECTION_JSON_FILE", path, 1);

    MPI_Session session;
    int mpi_errno = MPI_Session_init(MPI_INFO_NULL, MPI_ERRORS_RETURN, &session);
    unlink(path);

    if (mpi_errno == MPI_SUCCESS) {
        printf("MPI_Session_init succeeded, expected an error\n");
        MPI_Session_finalize(&session);
        return 1;
    }
    printf(" No Errors\n");
    return 0;
}
