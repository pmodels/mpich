/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* A simple test of the proposed MPI_T_ interface that assumes the
 * presence of two events: "unexp_message_enqueued" and
 * "unexp_message_dequeued".  Some information about these events
 * is queried and then rank 0 sends a message that rank 1 probes before
 * receiving, so it goes through the unexpected queue and triggers the
 * callbacks. Only messages from the same node are guaranteed to trigger
 * the events.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mpi.h"
#include "mpitestconf.h"
#include "mpitest.h"

#define TAG 11

static int errs = 0;
static int num_enqueued = 0;
static int num_dequeued = 0;

static void check_event(MPI_T_event_instance event_instance)
{
    int rank = -1, tag = -1;
    int buf[2] = { -1, -1 };

    MPI_T_event_read(event_instance, 0, &rank);
    MPI_T_event_read(event_instance, 1, &tag);
    if (rank != 0 || tag != TAG) {
        fprintf(stderr, "MPI_T_event_read: got rank %d, tag %d, expect 0, %d\n", rank, tag, TAG);
        errs++;
    }

    MPI_T_event_copy(event_instance, buf);
    if (buf[0] != 0 || buf[1] != TAG) {
        fprintf(stderr, "MPI_T_event_copy: got rank %d, tag %d, expect 0, %d\n",
                buf[0], buf[1], TAG);
        errs++;
    }
}

static void uenq_cb_fn(MPI_T_event_instance event_instance, MPI_T_event_registration er,
                       MPI_T_cb_safety cb_safety, void *user_data)
{
    num_enqueued++;
    check_event(event_instance);
}

static void udeq_cb_fn(MPI_T_event_instance event_instance, MPI_T_event_registration er,
                       MPI_T_cb_safety cb_safety, void *user_data)
{
    num_dequeued++;
    check_event(event_instance);
}

static void recvq_free_cb(MPI_T_event_registration event_registration, MPI_T_cb_safety cb_safety,
                          void *user_data)
{
    return;
}

int main(int argc, char *argv[])
{
    int i;
    int num;
    int rank, size, node_size;
    MPI_Comm node_comm;
    char *name;
    char *desc;
    int verbos;
    MPI_Datatype *dt;
    MPI_Aint *at;
    int num_elements;
    int bind;
    int provided, maxnamelen = 0, maxdesclen = 0, maxne = 0;
    MPI_T_enum enumtype;
    MPI_Info info;
    int uenq_idx = -1, udeq_idx = -1;
    MPI_T_event_registration uenq_er, udeq_er;

    MTest_Init(&argc, &argv);
    MPI_T_init_thread(MPI_THREAD_SINGLE, &provided);

    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);
    if (size != 2) {
        fprintf(stderr, "This test requires 2 processes\n");
        MPI_Abort(MPI_COMM_WORLD, 1);
    }

    MPI_Comm_split_type(MPI_COMM_WORLD, MPI_COMM_TYPE_SHARED, 0, MPI_INFO_NULL, &node_comm);
    MPI_Comm_size(node_comm, &node_size);
    MPI_Comm_free(&node_comm);

    MPI_T_event_get_num(&num);
    if (num == 0) {
        MPI_T_finalize();
        MTest_Finalize(errs);
        return MTestReturnValue(errs);
    }

    for (i = 0; i < num; ++i) {
        int namelen = 0;
        int desclen = 0;
        char fname[5];
        char fdesc[5];
        num_elements = 0;
        MPI_T_event_get_info(i, fname, &namelen, &verbos, NULL, NULL, &num_elements, &enumtype,
                             &info, fdesc, &desclen, &bind);
        if (namelen > maxnamelen)
            maxnamelen = namelen;
        if (desclen > maxdesclen)
            maxdesclen = desclen;
        if (num_elements > maxne)
            maxne = num_elements;
    }

    /* Allocate string buffers */
    name = (char *) malloc(sizeof(char) * maxnamelen);
    desc = (char *) malloc(sizeof(char) * maxdesclen);

    dt = (MPI_Datatype *) malloc(sizeof(MPI_Datatype) * maxne);
    at = (MPI_Aint *) malloc(sizeof(MPI_Aint) * maxne);

    for (i = 0; i < num; ++i) {
        num_elements = maxne;
        MPI_T_event_get_info(i, name, &maxnamelen, &verbos, dt, at, &num_elements, &enumtype, &info,
                             desc, &maxdesclen, &bind);
        if (0 == strcmp(name, "unexp_message_enqueued")) {
            uenq_idx = i;
        } else if (0 == strcmp(name, "unexp_message_dequeued")) {
            udeq_idx = i;
        }
    }

    /* setup handles for the ENQ and DEQ events */
    MPI_T_event_handle_alloc(uenq_idx, NULL, info, &uenq_er);
    MPI_T_event_handle_alloc(udeq_idx, NULL, info, &udeq_er);

    /* register callbacks for the events */
    MPI_T_event_register_callback(uenq_er, MPI_T_CB_REQUIRE_MPI_RESTRICTED, info, NULL,
                                  (MPI_T_event_cb_function *) uenq_cb_fn);
    MPI_T_event_register_callback(udeq_er, MPI_T_CB_REQUIRE_MPI_RESTRICTED, info, NULL,
                                  (MPI_T_event_cb_function *) udeq_cb_fn);

    /* rank 1 receives an unexpected message from rank 0 */
    if (rank == 0) {
        int buf = 1;
        MPI_Send(&buf, 1, MPI_INT, 1, TAG, MPI_COMM_WORLD);
    } else if (rank == 1) {
        int buf;
        MPI_Probe(0, TAG, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
        MPI_Recv(&buf, 1, MPI_INT, 0, TAG, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
        if (node_size == size && (num_enqueued != 1 || num_dequeued != 1)) {
            fprintf(stderr, "Got %d enqueued and %d dequeued events, expect 1 and 1\n",
                    num_enqueued, num_dequeued);
            errs++;
        }
    }

    /* cleanup */
    free(name);
    free(desc);
    free(dt);
    free(at);
    MPI_T_event_handle_free(uenq_er, NULL, (MPI_T_event_free_cb_function *) recvq_free_cb);
    MPI_T_event_handle_free(udeq_er, NULL, (MPI_T_event_free_cb_function *) recvq_free_cb);

    MPI_T_finalize();
    MTest_Finalize(errs);

    return MTestReturnValue(errs);
}
