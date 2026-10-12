/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SOCK_TYPES_H_INCLUDED
#define SOCK_TYPES_H_INCLUDED

#include "mpidimpl.h"

typedef struct {
    int listen_fd;
    MPIDI_SOCK_name_t name;     /* address of this process */
} MPIDI_SOCK_global_t;

extern MPIDI_SOCK_global_t MPIDI_SOCK_global;

#endif /* SOCK_TYPES_H_INCLUDED */
