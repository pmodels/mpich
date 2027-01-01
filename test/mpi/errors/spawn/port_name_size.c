/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpi.h"
#include <stdio.h>
#include <string.h>
#include "mpitest.h"

/* Test that a "port_name_size" hint that is too small for the port name is an error in
 * MPI_Open_port and MPI_Lookup_name. */

int main(int argc, char *argv[])
{
    int errs = 0;
    const char *serv_name = "port_name_size_test";
    const char *sizes[] = { "0", "1", "4" };
    char port_name[MPI_MAX_PORT_NAME], buf[MPI_MAX_PORT_NAME];
    char size_str[20];
    MPI_Info info;

    MTest_Init(&argc, &argv);
    MPI_Comm_set_errhandler(MPI_COMM_WORLD, MPI_ERRORS_RETURN);
    MPI_Comm_set_errhandler(MPI_COMM_SELF, MPI_ERRORS_RETURN);

    MPI_Info_create(&info);
    MPI_Open_port(MPI_INFO_NULL, port_name);
    MPI_Publish_name(serv_name, MPI_INFO_NULL, port_name);

    for (int i = 0; i < 3; i++) {
        MPI_Info_set(info, "port_name_size", sizes[i]);
        if (MPI_Open_port(info, buf) == MPI_SUCCESS) {
            errs++;
            printf("MPI_Open_port succeeded with port_name_size=%s\n", sizes[i]);
        }
        if (MPI_Lookup_name(serv_name, info, buf) == MPI_SUCCESS) {
            errs++;
            printf("MPI_Lookup_name succeeded with port_name_size=%s\n", sizes[i]);
        }
    }

    /* a size that is just enough */
    snprintf(size_str, sizeof(size_str), "%d", (int) strlen(port_name) + 1);
    MPI_Info_set(info, "port_name_size", size_str);
    if (MPI_Lookup_name(serv_name, info, buf) != MPI_SUCCESS || strcmp(buf, port_name) != 0) {
        errs++;
        printf("MPI_Lookup_name failed with port_name_size=%s\n", size_str);
    }

    MPI_Unpublish_name(serv_name, MPI_INFO_NULL, port_name);
    MPI_Close_port(port_name);
    MPI_Info_free(&info);

    MTest_Finalize(errs);
    return MTestReturnValue(errs);
}
