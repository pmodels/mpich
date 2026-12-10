/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef POSIX_EAGER_TRANSACTION_H_INCLUDED
#define POSIX_EAGER_TRANSACTION_H_INCLUDED

#include "posix_eager_pre.h"

/* Hints from the message layer to MPIDI_POSIX_eager_send (flags). A transport may ignore them.
 *   EXPECT_REPLY: the receiver will answer this message with a REPLY message
 *   REPLY:        this message is the answer to an EXPECT_REPLY message from its receiver */
#define MPIDI_POSIX_EAGER_FLAG_NONE         0
#define MPIDI_POSIX_EAGER_FLAG_EXPECT_REPLY 0x1
#define MPIDI_POSIX_EAGER_FLAG_REPLY        0x2

typedef struct MPIDI_POSIX_eager_recv_transaction {

    /* Public */

    void *msg_hdr;

    void *payload;
    size_t payload_sz;          /* 2GB limit */

    int src_local_rank;
    int src_vci;
    int dst_vci;

    /* Private */

    union {
    MPIDI_POSIX_EAGER_RECV_TRANSACTION_DECL} transport;

} MPIDI_POSIX_eager_recv_transaction_t;

#endif /* POSIX_EAGER_TRANSACTION_H_INCLUDED */
