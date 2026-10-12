/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SOCK_TYPES_H_INCLUDED
#define SOCK_TYPES_H_INCLUDED

#include "mpidimpl.h"

#include <poll.h>

/* A connection is used in one direction only. An outgoing connection is the
 * one we connected; we only send on it. An incoming connection is the one we
 * accepted; we only receive on it. */
typedef struct MPIDI_SOCK_conn {
    int fd;
    bool is_outgoing;
    int poll_idx;               /* index in MPIDI_SOCK_global.pollfds */
} MPIDI_SOCK_conn_t;

typedef struct {
    int listen_fd;
    MPIDI_SOCK_name_t name;     /* address of this process */

    /* pollfds[0] is the listening socket and conns[0] is NULL. pollfds[i] is
     * the socket of conns[i] for i > 0. */
    struct pollfd *pollfds;
    MPIDI_SOCK_conn_t **conns;
    int num_pollfds;
    int max_pollfds;
} MPIDI_SOCK_global_t;

extern MPIDI_SOCK_global_t MPIDI_SOCK_global;

#endif /* SOCK_TYPES_H_INCLUDED */
