/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpitest.h"
#include <string.h>
#include <stddef.h>
#include <stdint.h>

/* Test noncontiguous pack and unpack, and accumulate, with predefined types of 16 bytes or more.
 * The types are optional; the unsupported ones are skipped. */

/* alignment of int64_t in a struct */
struct align8 {
    char c;
    int64_t x;
};
#define ALIGN8 ((int) offsetof(struct align8, x))

#define MAX_SIZE 32
#define NUM_ELEMS 64

static void enable_fortran_types(void);
static int test_pack(MPI_Datatype type, int size, const char *name);
static int test_struct_extent(MPI_Datatype type, int size, int alignment, const char *name);
static int test_accumulate(void);

int main(int argc, char **argv)
{
    int errs = 0;
    /* *INDENT-OFF* */
    struct {
        MPI_Datatype type;
        int size;
        int alignment;
        const char *name;
    } types[] = {
        {MPI_INTEGER16, 16, 16, "MPI_INTEGER16"},
        {MPI_LOGICAL16, 16, 16, "MPI_LOGICAL16"},
        {MPI_REAL16, 16, 16, "MPI_REAL16"},
        {MPI_COMPLEX32, 32, 16, "MPI_COMPLEX32"},
        {MPI_2INTEGER, 16, ALIGN8, "MPI_2INTEGER"},
    };
    /* *INDENT-ON* */

    MTest_Init(&argc, &argv);
    MPI_Comm_set_errhandler(MPI_COMM_WORLD, MPI_ERRORS_RETURN);
    MPI_Comm_set_errhandler(MPI_COMM_SELF, MPI_ERRORS_RETURN);
    enable_fortran_types();

    for (int i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        int size;
        if (types[i].type == MPI_DATATYPE_NULL ||
            MPI_Type_size(types[i].type, &size) != MPI_SUCCESS || size != types[i].size) {
            MTestPrintfMsg(1, "%s is not supported\n", types[i].name);
            continue;
        }
        errs += test_pack(types[i].type, size, types[i].name);
        errs += test_struct_extent(types[i].type, size, types[i].alignment, types[i].name);
        if (types[i].type == MPI_INTEGER16) {
            errs += test_accumulate();
        }
    }

    MTest_Finalize(errs);
    return MTestReturnValue(errs);
}

/* Without Fortran, a C program has to enable the types. It fails harmlessly if Fortran did it. */
static void enable_fortran_types(void)
{
#if MTEST_HAVE_MIN_MPI_VERSION(5,0)
    const char *infos[][2] = {
        {"mpi_character_size", "1"},
        {"mpi_logical_size", "8"},
        {"mpi_integer_size", "8"},
        {"mpi_real_size", "4"},
        {"mpi_double_precision_size", "8"},
        {"mpi_logical16_supported", "true"},
        {"mpi_integer16_supported", "true"},
        {"mpi_real16_supported", "true"},
        {"mpi_complex32_supported", "true"},
    };
    MPI_Info info;

    MPI_Info_create(&info);
    for (int i = 0; i < sizeof(infos) / sizeof(infos[0]); i++) {
        MPI_Info_set(info, infos[i][0], infos[i][1]);
    }
    MPI_Abi_set_fortran_info(info);
    MPI_Info_free(&info);
#endif
}

/* pack one dtype from buf, compare with the elements in idx, unpack and compare again */
static int check_pack(MPI_Datatype dtype, int size, int n, const int *idx, const char *name,
                      const char *desc)
{
    int errs = 0;
    char buf[NUM_ELEMS * MAX_SIZE], packed[NUM_ELEMS * MAX_SIZE];
    char result[NUM_ELEMS * MAX_SIZE], expect[NUM_ELEMS * MAX_SIZE];

    for (int i = 0; i < sizeof(buf); i++) {
        buf[i] = (char) (i * 7 + i / 251 + 1);
    }

    int pos = 0;
    memset(packed, 0, sizeof(packed));
    MPI_Pack(buf, 1, dtype, packed, sizeof(packed), &pos, MPI_COMM_SELF);
    if (pos != n * size) {
        printf("%s %s: packed %d bytes, expected %d\n", name, desc, pos, n * size);
        errs++;
    }

    memset(expect, 0, sizeof(expect));
    for (int i = 0; i < n; i++) {
        if (memcmp(packed + i * size, buf + idx[i] * size, size) != 0) {
            printf("%s %s: wrong packed data in element %d\n", name, desc, i);
            errs++;
        }
        memcpy(expect + idx[i] * size, buf + idx[i] * size, size);
    }

    pos = 0;
    memset(result, 0, sizeof(result));
    MPI_Unpack(packed, n * size, &pos, result, 1, dtype, MPI_COMM_SELF);
    if (memcmp(result, expect, sizeof(result)) != 0) {
        printf("%s %s: wrong unpacked data\n", name, desc);
        errs++;
    }

    return errs;
}

static int test_pack(MPI_Datatype type, int size, const char *name)
{
    int errs = 0;
    int idx[NUM_ELEMS];
    int n;

    for (int blklen = 1; blklen <= 5; blklen++) {
        MPI_Datatype vec, nested;

        MPI_Type_vector(4, blklen, 6, type, &vec);
        MPI_Type_commit(&vec);
        n = 0;
        for (int i = 0; i < 4; i++) {
            for (int j = 0; j < blklen; j++) {
                idx[n++] = i * 6 + j;
            }
        }
        errs += check_pack(vec, size, n, idx, name, "vector");

        MPI_Type_create_hvector(2, 1, 30 * size, vec, &nested);
        MPI_Type_commit(&nested);
        for (int i = 0; i < 4 * blklen; i++) {
            idx[n++] = 30 + idx[i];
        }
        errs += check_pack(nested, size, n, idx, name, "hvector of vector");

        MPI_Type_free(&nested);
        MPI_Type_free(&vec);
    }

    MPI_Datatype dtype, resized;
    int displs[3] = { 9, 0, 4 };
    int blklens[3] = { 3, 1, 2 };

    MPI_Type_create_indexed_block(3, 2, displs, type, &dtype);
    MPI_Type_commit(&dtype);
    n = 0;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 2; j++) {
            idx[n++] = displs[i] + j;
        }
    }
    errs += check_pack(dtype, size, n, idx, name, "indexed_block");
    MPI_Type_free(&dtype);

    MPI_Type_indexed(3, blklens, displs, type, &dtype);
    MPI_Type_commit(&dtype);
    n = 0;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < blklens[i]; j++) {
            idx[n++] = displs[i] + j;
        }
    }
    errs += check_pack(dtype, size, n, idx, name, "indexed");
    MPI_Type_free(&dtype);

    MPI_Type_create_resized(type, 0, 3 * size, &resized);
    MPI_Type_contiguous(5, resized, &dtype);
    MPI_Type_commit(&dtype);
    for (n = 0; n < 5; n++) {
        idx[n] = n * 3;
    }
    errs += check_pack(dtype, size, n, idx, name, "contig of resized");
    MPI_Type_free(&dtype);
    MPI_Type_free(&resized);

    return errs;
}

/* the extent of a struct is padded to the alignment of the type */
static int test_struct_extent(MPI_Datatype type, int size, int alignment, const char *name)
{
    int errs = 0;
    int blklens[2] = { 1, 1 };
    MPI_Aint displs[2] = { 0, size };
    MPI_Datatype types[2] = { type, MPI_INT };
    MPI_Datatype dtype;
    MPI_Aint lb, extent;

    MPI_Type_create_struct(2, blklens, displs, types, &dtype);
    MPI_Type_get_extent(dtype, &lb, &extent);
    if (lb != 0 || extent != size + alignment) {
        printf("struct of %s and MPI_INT: lb %ld extent %ld, expected extent %d\n",
               name, (long) lb, (long) extent, size + alignment);
        errs++;
    }
    MPI_Type_free(&dtype);

    return errs;
}

static int test_accumulate(void)
{
    int errs = 0;
#ifdef __SIZEOF_INT128__
    __int128 big = ((__int128) 0x1122334455667788LL << 64) + 0x0123456789abcdefLL;
    __int128 in[4] = { 5, -1, big, -big };
    __int128 init[4] = { 7, 3, 1, 1 };
    __int128 buf[4];
    MPI_Win win;

    memcpy(buf, init, sizeof(buf));
    MPI_Win_create(buf, sizeof(buf), sizeof(buf[0]), MPI_INFO_NULL, MPI_COMM_SELF, &win);
    MPI_Win_fence(0, win);
    MPI_Accumulate(in, 4, MPI_INTEGER16, 0, 0, 4, MPI_INTEGER16, MPI_SUM, win);
    MPI_Win_fence(0, win);
    for (int i = 0; i < 4; i++) {
        if (buf[i] != in[i] + init[i]) {
            printf("MPI_INTEGER16 accumulate: wrong sum in element %d\n", i);
            errs++;
        }
    }
    MPI_Win_free(&win);
#endif
    return errs;
}
