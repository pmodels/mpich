/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpi.h"
#include <stdio.h>
#include <string.h>
#include "mpitest.h"

/*
 * Collectives among processes with different thread levels, which MPI allows in one MPI_COMM_WORLD.
 * The test spawns the processes, since each one has to know its level before MPI_Init_thread.
 */

/* enough calls for the algorithms that are only used after a few calls on a communicator */
#define NCALLS 20

enum { BCAST, REDUCE, ALLREDUCE, BARRIER, NUM_COLLS };
static const char *names[NUM_COLLS] = { "MPI_Bcast", "MPI_Reduce", "MPI_Allreduce", "MPI_Barrier" };

static int test_coll(int coll, MPI_Comm comm)
{
    int errs = 0;
    int rank, size;

    MPI_Comm_rank(comm, &rank);
    MPI_Comm_size(comm, &size);

    for (int i = 0; i < NCALLS; i++) {
        int expected = i, val = -1;
        switch (coll) {
            case BCAST:
                if (rank == 0) {
                    val = i;
                }
                MPI_Bcast(&val, 1, MPI_INT, 0, comm);
                break;
            case REDUCE:
                expected = (rank == 0) ? i * size : -1;
                MPI_Reduce(&i, &val, 1, MPI_INT, MPI_SUM, 0, comm);
                break;
            case ALLREDUCE:
                expected = i * size;
                MPI_Allreduce(&i, &val, 1, MPI_INT, MPI_SUM, comm);
                break;
            case BARRIER:
                expected = -1;
                MPI_Barrier(comm);
                break;
        }
        if (val != expected) {
            printf("[%d] %s, call %d: got %d, expected %d\n", rank, names[coll], i, val, expected);
            fflush(stdout);
            errs++;
        }
    }

    return errs;
}

static int spawn_and_test(const char *first_level, int num_first, const char *last_level,
                          int num_last)
{
    char cmd[] = "./mixed_levels";
    char *cmds[2] = { cmd, cmd };
    char *first_argv[2] = { (char *) first_level, NULL };
    char *last_argv[2] = { (char *) last_level, NULL };
    char **argvs[2] = { first_argv, last_argv };
    int maxprocs[2] = { num_first, num_last };
    MPI_Info infos[2] = { MPI_INFO_NULL, MPI_INFO_NULL };
    MPI_Comm children;
    int errs = 0;

    MPI_Comm_spawn_multiple(2, cmds, argvs, maxprocs, infos, 0, MPI_COMM_SELF, &children,
                            MPI_ERRCODES_IGNORE);
    MPI_Reduce(NULL, &errs, 1, MPI_INT, MPI_SUM, MPI_ROOT, children);
    MPI_Comm_disconnect(&children);

    return errs;
}

int main(int argc, char *argv[])
{
    int errs = 0;
    int level = MPI_THREAD_SINGLE;
    int provided, can_spawn;
    MPI_Comm parent;

    if (argc > 1 && strcmp(argv[1], "multiple") == 0) {
        level = MPI_THREAD_MULTIPLE;
    }
    MTest_Init_thread(&argc, &argv, level, &provided);

    MPI_Comm_get_parent(&parent);
    if (parent != MPI_COMM_NULL) {
        /* the test needs MPI_THREAD_MULTIPLE in exactly the ranks that ask for it */
        if ((provided == MPI_THREAD_MULTIPLE) != (level == MPI_THREAD_MULTIPLE)) {
            printf("asked for thread level %d, got %d\n", level, provided);
            fflush(stdout);
            errs++;
        }
        for (int coll = 0; coll < NUM_COLLS; coll++) {
            MPI_Comm comm;
            MPI_Comm_dup(MPI_COMM_WORLD, &comm);
            errs += test_coll(coll, comm);
            MPI_Comm_free(&comm);
        }
        MPI_Reduce(&errs, NULL, 1, MPI_INT, MPI_SUM, 0, parent);
        MPI_Comm_disconnect(&parent);
        MPI_Finalize();
        return MTestReturnValue(errs);
    }

    errs += MTestSpawnPossible(&can_spawn);
    if (can_spawn) {
        errs += spawn_and_test("multiple", 1, "single", 3);
        errs += spawn_and_test("single", 3, "multiple", 1);
    }

    MTest_Finalize(errs);
    return MTestReturnValue(errs);
}
