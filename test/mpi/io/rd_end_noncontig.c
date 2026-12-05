#include "mpitest.h"

#ifdef MULTI_TESTS
#define run io_rd_end_noncontig
int run(const char *arg);
#endif

#include "mpi.h"
#include <stdio.h>

/* Companion to rd_end.c for the noncontiguous read path.
 *
 * rd_end.c verifies that a contiguous MPI_File_read_all reading past EOF
 * reports, in the status, only the bytes actually read. This test checks the
 * same guarantee for a noncontiguous access, which is served by
 * ADIOI_GEN_ReadStrided rather than ADIOI_GEN_ReadContig.
 *
 * A short file (FILE_INTS ints) is read through a strided (noncontiguous)
 * memory datatype that asks for more elements than the file contains. The
 * count reported by MPI_Get_count must be the number of elements actually
 * available (FILE_INTS), not the number requested.
 */

#define FILE_INTS  4
#define READ_INTS  10
static const char *filename = "test_rd_end_noncontig.ord";

int run(const char *arg)
{
    int errs = 0;
    int rank, size;
    MPI_File fh;
    MPI_Status status;
    MPI_Datatype strided;

    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);

    /* rank 0 creates the short file */
    if (rank == 0) {
        int values[FILE_INTS];
        for (int i = 0; i < FILE_INTS; i++)
            values[i] = i + 1;
        MPI_File_open(MPI_COMM_SELF, filename, MPI_MODE_CREATE | MPI_MODE_WRONLY,
                      MPI_INFO_NULL, &fh);
        MPI_File_set_errhandler(fh, MPI_ERRORS_ARE_FATAL);
        MPI_File_write(fh, values, FILE_INTS, MPI_INT, MPI_STATUS_IGNORE);
        MPI_File_close(&fh);
    }
    MPI_Barrier(MPI_COMM_WORLD);

    /* noncontiguous (strided) memory type: READ_INTS blocks of 1 int, stride 2 */
    MPI_Type_vector(READ_INTS, 1, 2, MPI_INT, &strided);
    MPI_Type_commit(&strided);

    int buf[READ_INTS * 2];
    for (int i = 0; i < READ_INTS * 2; i++)
        buf[i] = -1;

    MPI_File_open(MPI_COMM_SELF, filename, MPI_MODE_RDONLY, MPI_INFO_NULL, &fh);
    MPI_File_set_errhandler(fh, MPI_ERRORS_ARE_FATAL);
    MPI_File_set_view(fh, 0, MPI_INT, MPI_INT, "native", MPI_INFO_NULL);

    /* request READ_INTS ints through the strided type; only FILE_INTS exist */
    MPI_File_read(fh, buf, 1, strided, &status);

    int count = -1;
    MPI_Get_count(&status, MPI_INT, &count);
    if (count != FILE_INTS) {
        fprintf(stderr, "%d: count was %d; expected %d (status must reflect "
                "bytes actually read at EOF)\n", rank, count, FILE_INTS);
        errs++;
    }

    MPI_File_close(&fh);
    MPI_Type_free(&strided);

    MPI_Barrier(MPI_COMM_WORLD);
    if (rank == 0)
        MPI_File_delete(filename, MPI_INFO_NULL);

    return errs;
}
