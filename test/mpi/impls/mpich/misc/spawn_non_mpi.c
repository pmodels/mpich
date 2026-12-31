/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpi.h"
#include <stdio.h>
#include "mpitest.h"

/* Test spawning a program that does not call MPI_Init, using the "mpich_non_mpi" info hint. */

#define NP 2

static int check(const char *name, MPI_Comm intercomm, const int errcodes[], int n)
{
    int errs = 0;
    if (intercomm != MPI_COMM_NULL) {
        errs++;
        printf("%s: intercomm is not MPI_COMM_NULL\n", name);
    }
    for (int i = 0; i < n; i++) {
        if (errcodes[i] != MPI_SUCCESS) {
            errs++;
            printf("%s: errcodes[%d] is %d\n", name, i, errcodes[i]);
        }
    }
    return errs;
}

int main(int argc, char *argv[])
{
    int errs = 0, can_spawn, rank;

    MTest_Init(&argc, &argv);
    errs += MTestSpawnPossible(&can_spawn);

    if (can_spawn) {
        MPI_Info info = MPI_INFO_NULL;
        MPI_Comm intercomm = MPI_COMM_WORLD;
        int errcodes[2 * NP];

        /* info is only significant at root */
        MPI_Comm_rank(MPI_COMM_WORLD, &rank);
        if (rank == 0) {
            MPI_Info_create(&info);
            MPI_Info_set(info, "mpich_non_mpi", "true");
        }

        for (int i = 0; i < 2 * NP; i++) {
            errcodes[i] = -1;
        }
        MPI_Comm_spawn("true", MPI_ARGV_NULL, NP, info, 0, MPI_COMM_WORLD, &intercomm, errcodes);
        errs += check("MPI_Comm_spawn", intercomm, errcodes, NP);

        char *cmds[2] = { (char *) "true", (char *) "true" };
        int maxprocs[2] = { NP, NP };
        MPI_Info infos[2] = { info, info };
        intercomm = MPI_COMM_WORLD;
        for (int i = 0; i < 2 * NP; i++) {
            errcodes[i] = -1;
        }
        MPI_Comm_spawn_multiple(2, cmds, MPI_ARGVS_NULL, maxprocs, infos, 0, MPI_COMM_WORLD,
                                &intercomm, errcodes);
        errs += check("MPI_Comm_spawn_multiple", intercomm, errcodes, 2 * NP);

        intercomm = MPI_COMM_WORLD;
        MPI_Comm_spawn("true", MPI_ARGV_NULL, 1, info, 0, MPI_COMM_WORLD, &intercomm,
                       MPI_ERRCODES_IGNORE);
        errs += check("MPI_ERRCODES_IGNORE", intercomm, NULL, 0);

        if (rank == 0) {
            MPI_Info_free(&info);
        }
    }

    MTest_Finalize(errs);
    return MTestReturnValue(errs);
}
