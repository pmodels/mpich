/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* The compiled selection (a msg_size table per comm, collective and restriction_key) against the
 * tree walk: a tuning file splits allreduce on msg_size many times, with negated splits, a
 * restriction that depends on the call in the set (inplace) and one in a free subtree
 * (commutative), and a leaf that takes its parameters from parameter trees, which split again
 * inside the leaf's msg_size range and one of which is for in-place calls only. The calls cross
 * every split with and without MPI_IN_PLACE, with a commutative and a non-commutative op, on
 * several comms, and MPIR_CVAR_COLL_SELECTION_CROSS_CHECK aborts if the compiled selection and the
 * walk differ. */

#include "mpitest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The built-in sets of allreduce with restrictions that hold on a host buffer (the -0 set aside)
 * leave them out again, so that every call ends in the -0 set below. */
static const char *json =
    "{\n"
    "  \"name=allreduce-intra-1c\": {\"any\": \"dispatch(1c)\"},\n"
    "  \"name=allreduce-intra-20c\": {\"any\": \"dispatch(20c)\"},\n"
    "  \"name=allreduce-intra-20d\": {\"any\": \"dispatch(20d)\"},\n"
    "  \"name=allreduce-intra-21c\": {\"any\": \"dispatch(21c)\"},\n"
    "  \"name=allreduce-intra-21d\": {\"any\": \"dispatch(21d)\"},\n"
    "  \"name=allreduce-intra-0\": {\n"
    "    \"msg_size<=16\": {\"algorithm=MPIR_Allreduce_intra_recursive_doubling\": {}},\n"
    "    \"msg_size<64\": {\"algorithm=MPIR_Allreduce_intra_recursive_doubling\": {}},\n"
    "    \"msg_size>8192\": {\n"
    "      \"inplace\": {\"algorithm=MPIR_Allreduce_intra_recexch\": {\"k\": 2, \"single_phase_recv\": 0}},\n"
    "      \"any\": \"call=csel-test-big\"\n"
    "    },\n"
    "    \"!msg_size(256)\": {\"algorithm=MPIR_Allreduce_intra_recexch\": {}},\n"
    "    \"any\": {\"algorithm=MPIR_Allreduce_intra_recursive_doubling\": {}}\n"
    "  },\n"
    "  \"name=csel-test-big\": {\n"
    "    \"msg_size(65536)\": {\n"
    "      \"commutative\": {\"algorithm=MPIR_Allreduce_intra_ring\": {}},\n"
    "      \"any\": {\"algorithm=MPIR_Allreduce_intra_recursive_doubling\": {}}\n"
    "    },\n"
    "    \"any\": {\"algorithm=MPIR_Allreduce_intra_recexch\": {\"k\": 3, \"single_phase_recv\": 0}}\n"
    "  },\n"
    "  \"name=params-MPIR_Allreduce_intra_recexch-0\": {\n"
    "    \"msg_size(64)\": {\"k\": 2, \"single_phase_recv\": 1},\n"
    "    \"comm_size(3)\": {\"k\": 3, \"single_phase_recv\": 0},\n"
    "    \"msg_size>4096\": {\"k\": 4, \"single_phase_recv\": 1},\n"
    "    \"any\": {\"k\": 4, \"single_phase_recv\": 0}\n"
    "  },\n"
    "  \"name=params-MPIR_Allreduce_intra_recexch-1\": {\n"
    "    \"msg_size(400)\": {\"k\": 2, \"single_phase_recv\": 0},\n"
    "    \"any\": {\"k\": 3, \"single_phase_recv\": 1}\n" "  }\n" "}\n";

/* a sum declared non-commutative */
static void my_sum(void *in, void *inout, int *len, MPI_Datatype * dtype)
{
    int *a = in, *b = inout;
    for (int i = 0; i < *len; i++) {
        b[i] += a[i];
    }
}

static int test_allreduce(MPI_Comm comm, int count, MPI_Op op, int inplace, int *buf, int *out)
{
    int errs = 0;
    int rank, size;
    MPI_Comm_rank(comm, &rank);
    MPI_Comm_size(comm, &size);

    for (int i = 0; i < count; i++) {
        buf[i] = rank + i;
    }
    if (inplace) {
        MPI_Allreduce(MPI_IN_PLACE, buf, count, MPI_INT, op, comm);
        out = buf;
    } else {
        MPI_Allreduce(buf, out, count, MPI_INT, op, comm);
    }
    for (int i = 0; i < count; i++) {
        int expect = size * (size - 1) / 2 + size * i;
        if (out[i] != expect) {
            if (errs < 5) {
                printf("count %d inplace %d: out[%d] = %d, expected %d\n", count, inplace, i,
                       out[i], expect);
            }
            errs++;
        }
    }
    return errs;
}

int main(int argc, char *argv[])
{
    int errs = 0;

    /* the tuning file and the check are read in MPI_Init */
    char path[] = "/tmp/csel_compiled_XXXXXX";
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

    /* counts of MPI_INT on both sides of every msg_size split: 16, 63, 256, 8192, 65536 bytes, and
     * 400 and 4096 bytes in the parameter trees */
    int counts[] = { 0, 1, 3, 4, 5, 15, 16, 17, 63, 64, 65, 99, 100, 101, 1023, 1024, 1025,
        2047, 2048, 2049, 4096, 16383, 16384, 16385, 20000
    };
    int ncounts = sizeof(counts) / sizeof(counts[0]);
    int max_count = counts[ncounts - 1];
    int *buf = malloc(max_count * sizeof(int));
    int *out = malloc(max_count * sizeof(int));

    MPI_Op noncomm;
    MPI_Op_create(my_sum, 0, &noncomm);

    /* the last one leaves out rank 0: 3 of the 4 processes */
    int world_rank;
    MPI_Comm_rank(MPI_COMM_WORLD, &world_rank);
    MPI_Comm comms[3] = { MPI_COMM_WORLD, MPI_COMM_NULL, MPI_COMM_NULL };
    MPI_Comm_dup(MPI_COMM_WORLD, &comms[1]);
    MPI_Comm_split(MPI_COMM_WORLD, world_rank == 0 ? MPI_UNDEFINED : 1, 0, &comms[2]);

    /* twice, so the second round uses the tables the first one built */
    for (int round = 0; round < 2; round++) {
        for (int c = 0; c < 3; c++) {
            if (comms[c] == MPI_COMM_NULL) {
                continue;
            }
            for (int k = 0; k < ncounts; k++) {
                for (int inplace = 0; inplace < 2; inplace++) {
                    errs += test_allreduce(comms[c], counts[k], MPI_SUM, inplace, buf, out);
                    errs += test_allreduce(comms[c], counts[k], noncomm, inplace, buf, out);
                }
            }
        }
    }

    MPI_Comm_free(&comms[1]);
    if (comms[2] != MPI_COMM_NULL) {
        MPI_Comm_free(&comms[2]);
    }
    MPI_Op_free(&noncomm);
    free(buf);
    free(out);

    MTest_Finalize(errs);
    return MTestReturnValue(errs);
}
