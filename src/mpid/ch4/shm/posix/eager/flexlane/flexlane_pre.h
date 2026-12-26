/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef POSIX_EAGER_FLEXLANE_PRE_H_INCLUDED
#define POSIX_EAGER_FLEXLANE_PRE_H_INCLUDED

typedef struct MPIDI_POSIX_eager_flexlane_recv_transaction {
    void *transport;            /* MPIDI_POSIX_flexlane_transport_t */
    void *rec;                  /* MPIDI_POSIX_flexlane_rec_t, in a lane or a slab */
    void *cons;                 /* MPIDI_POSIX_flexlane_cons_t of that lane or slab */
    uint32_t *head;
    uint32_t *pub;
    uint32_t epoch;
} MPIDI_POSIX_eager_flexlane_recv_transaction_t;

#endif /* POSIX_EAGER_FLEXLANE_PRE_H_INCLUDED */
