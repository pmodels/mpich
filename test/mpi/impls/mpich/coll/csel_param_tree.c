/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* Parameter trees of a tuning file: which parameters an algorithm gets. Every bcast selects
 * MPIR_Bcast_intra_tree with {} parameters. Its parameter trees have a valid k only where this
 * test's calls must go, and k = -1, which makes the bcast fail, everywhere else. */

#include "mpitest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BAD "{\"tree_type\": \"kary\", \"k\": -1, \"is_non_blocking\": 0}"
#define GOOD(type, k) "{\"tree_type\": \"" type "\", \"k\": " #k ", \"is_non_blocking\": 0}"

/* The built-in sets with restrictions that hold on a host buffer leave them out again, so that
 * every call ends in the -0 set. The parameter tree -2 is for a pof2 comm, -0 for the others. */
static const char *json =
    "{\n"
    "  \"name=bcast-intra-10\": \"dispatch(10)\",\n"
    "  \"name=bcast-intra-200\": \"dispatch(200)\",\n"
    "  \"name=bcast-intra-210\": \"dispatch(210)\",\n"
    "  \"name=bcast-intra-0\": {\n"
    "    \"msg_size(16384)\": {\"algorithm=MPIR_Bcast_intra_tree\": {}},\n"
    "    \"any\": {\"algorithm=MPIR_Bcast_intra_binomial\": {}}\n"
    "  },\n"
    "  \"name=params-MPIR_Bcast_intra_tree-0\": {\n"
    "    \"comm_size(2)\": " BAD ",\n"
    "    \"comm_size>3\": " BAD ",\n"
    "    \"msg_size(1024)\": " GOOD("kary", 2) ",\n"
    "    \"msg_size>16384\": " BAD ",\n"
    "    \"any\": " GOOD("knomial_1", 3) "\n"
    "  },\n"
    "  \"name=params-MPIR_Bcast_intra_tree-2\": {\n"
    "    \"comm_size(2)\": " GOOD("kary", 1) ",\n"
    "    \"comm_size(3)\": " BAD ",\n"
    "    \"!msg_size(4096)\": {\n"
    "      \"msg_size(4096)\": " BAD ",\n"
    "      \"any\": " GOOD("knomial_2", 4) "\n"
    "    },\n" "    \"any\": " GOOD("knomial_1", 2) "\n" "  }\n" "}\n";

static int test_bcast(MPI_Comm comm, int count, int *buf)
{
    int errs = 0;
    int rank, size;
    MPI_Comm_rank(comm, &rank);
    MPI_Comm_size(comm, &size);

    for (int root = 0; root < size; root++) {
        for (int i = 0; i < count; i++) {
            buf[i] = rank == root ? root + i : -1;
        }
        MPI_Bcast(buf, count, MPI_INT, root, comm);
        for (int i = 0; i < count; i++) {
            if (buf[i] != root + i) {
                if (errs < 5) {
                    printf("size %d count %d root %d: buf[%d] = %d, expected %d\n", size, count,
                           root, i, buf[i], root + i);
                }
                errs++;
            }
        }
    }
    return errs;
}

int main(int argc, char *argv[])
{
    int errs = 0;

    /* the tuning file and the check are read in MPI_Init */
    char path[] = "/tmp/csel_param_tree_XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0 || write(fd, json, strlen(json)) != (ssize_t) strlen(json)) {
        printf("cannot write the tuning file %s\n", path);
        return 1;
    }
    close(fd);
    setenv("MPIR_CVAR_COLL_SELECTION_JSON_FILE", path, 1);
    setenv("MPIR_CVAR_COLL_SELECTION_CROSS_CHECK", "1", 1);

    MTest_Init(&argc, &argv);
    unlink(path);

    /* counts of MPI_INT on both sides of the msg_size splits: 1024, 4096 and 16384 bytes */
    int counts[] = { 0, 1, 255, 256, 257, 1023, 1024, 1025, 4095, 4096, 4097, 10000 };
    int ncounts = sizeof(counts) / sizeof(counts[0]);
    int *buf = malloc(counts[ncounts - 1] * sizeof(int));

    int world_rank;
    MPI_Comm_rank(MPI_COMM_WORLD, &world_rank);

    /* comms of 4, 3 and 2 processes */
    for (int size = 4; size >= 2; size--) {
        MPI_Comm comm;
        MPI_Comm_split(MPI_COMM_WORLD, world_rank < size ? 0 : MPI_UNDEFINED, 0, &comm);
        if (comm == MPI_COMM_NULL) {
            continue;
        }
        for (int k = 0; k < ncounts; k++) {
            errs += test_bcast(comm, counts[k], buf);
        }
        MPI_Comm_free(&comm);
    }

    free(buf);

    MTest_Finalize(errs);
    return MTestReturnValue(errs);
}
