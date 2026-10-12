/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SOCK_IMPL_H_INCLUDED
#define SOCK_IMPL_H_INCLUDED

#include <mpidimpl.h>
#include "sock_types.h"
#include "mpidch4r.h"
#include "ch4_impl.h"

#define MPIDI_SOCK_AV(av)     ((av)->netmod.sock)

int MPIDI_SOCK_comm_addr_exchange(MPIR_Comm * comm);

/* sock_conn.c */
int MPIDI_SOCK_conn_init(void);
int MPIDI_SOCK_conn_finalize(void);
int MPIDI_SOCK_conn_connect(MPIDI_av_entry_t * av, MPIDI_SOCK_conn_t ** conn_p);
int MPIDI_SOCK_conn_accept(void);
void MPIDI_SOCK_conn_close(MPIDI_SOCK_conn_t * conn);
int MPIDI_SOCK_set_nonblock(int fd);

/* sock_io.c */
int MPIDI_SOCK_progress(int *made_progress);

#endif /* SOCK_IMPL_H_INCLUDED */
