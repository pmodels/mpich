/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpitest.h"

/* MPI_Type_size returns MPI_UNDEFINED for optional predefined datatypes that are
 * not supported. It is not an error, so leave the default (fatal) error handler. */

struct type_entry {
    MPI_Datatype type;
    const char *name;
    int size;                   /* 0 skips the size value check as it may depend on the compilers */
};

static struct type_entry types[] = {
    {MPI_CHARACTER, "MPI_CHARACTER", 0},
    {MPI_INTEGER, "MPI_INTEGER", 0},
    {MPI_REAL, "MPI_REAL", 0},
    {MPI_LOGICAL, "MPI_LOGICAL", 0},
    {MPI_COMPLEX, "MPI_COMPLEX", 0},
    {MPI_DOUBLE_PRECISION, "MPI_DOUBLE_PRECISION", 0},
    {MPI_DOUBLE_COMPLEX, "MPI_DOUBLE_COMPLEX", 0},
    {MPI_INTEGER1, "MPI_INTEGER1", 1},
    {MPI_INTEGER2, "MPI_INTEGER2", 2},
    {MPI_INTEGER4, "MPI_INTEGER4", 4},
    {MPI_INTEGER8, "MPI_INTEGER8", 8},
    {MPI_INTEGER16, "MPI_INTEGER16", 16},
    {MPI_REAL2, "MPI_REAL2", 2},
    {MPI_REAL4, "MPI_REAL4", 4},
    {MPI_REAL8, "MPI_REAL8", 8},
    {MPI_REAL16, "MPI_REAL16", 16},
    {MPI_COMPLEX4, "MPI_COMPLEX4", 4},
    {MPI_COMPLEX8, "MPI_COMPLEX8", 8},
    {MPI_COMPLEX16, "MPI_COMPLEX16", 16},
    {MPI_COMPLEX32, "MPI_COMPLEX32", 32},
    {MPI_CXX_BOOL, "MPI_CXX_BOOL", 0},
    {MPI_CXX_FLOAT_COMPLEX, "MPI_CXX_FLOAT_COMPLEX", 0},
    {MPI_CXX_DOUBLE_COMPLEX, "MPI_CXX_DOUBLE_COMPLEX", 0},
    {MPI_CXX_LONG_DOUBLE_COMPLEX, "MPI_CXX_LONG_DOUBLE_COMPLEX", 0},
};

int main(int argc, char *argv[])
{
    int errs = 0;

    MTest_Init(&argc, &argv);

    for (int i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        int size = -1;
        MPI_Type_size(types[i].type, &size);
        if (size != MPI_UNDEFINED && (size <= 0 || (types[i].size && size != types[i].size))) {
            errs++;
            printf("MPI_Type_size: %s has size %d\n", types[i].name, size);
        }

        MPI_Count size_x = -1;
        MPI_Type_size_x(types[i].type, &size_x);
        if (size_x != size) {
            errs++;
            printf("MPI_Type_size_x: %s has size %ld, expect %d\n", types[i].name,
                   (long) size_x, size);
        }
#if MTEST_HAVE_MIN_MPI_VERSION(4,0)
        MPI_Count size_c = -1;
        MPI_Type_size_c(types[i].type, &size_c);
        if (size_c != size) {
            errs++;
            printf("MPI_Type_size_c: %s has size %ld, expect %d\n", types[i].name,
                   (long) size_c, size);
        }
#endif
    }

    MTest_Finalize(errs);
    return MTestReturnValue(errs);
}
