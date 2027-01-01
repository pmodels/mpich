/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SOCK_TYPES_H_INCLUDED
#define SOCK_TYPES_H_INCLUDED

#include "mpidimpl.h"

#include <poll.h>
#include "uthash.h"

/* Every message on a connection starts with this header, followed by
 * am_hdr_sz bytes of active message header and data_sz bytes of data. */
typedef struct {
    uint16_t handler_id;
    uint8_t src_vci;
    uint8_t dst_vci;
    uint32_t am_hdr_sz;
    uint64_t data_sz;
} MPIDI_SOCK_am_header_t;

/* The first thing the connecting process sends. An accepted connection that
 * does not start with it is not from a sock netmod of the same version and is
 * dropped. name tells the accepting process who connected. */
#define MPIDI_SOCK_HELLO_MAGIC 0x4d50495f534f434bULL    /* "MPI_SOCK" */
#define MPIDI_SOCK_HELLO_VERSION 2

typedef struct {
    uint64_t magic;
    uint32_t version;
    uint32_t reserved;
    MPIDI_SOCK_name_t name;
} MPIDI_SOCK_hello_t;

/* When two processes connect to each other at the same time, the connection
 * made by the process with the lower name is kept. The other process ends its
 * own connection with SWITCH and starts the kept one with SWITCHED. Neither
 * has an am header or data. */
#define MPIDI_SOCK_SWITCH_HANDLER_ID 0xfffe
#define MPIDI_SOCK_SWITCHED_HANDLER_ID 0xfffd

/* handler_id of the messages of MPIDI_SOCK_dynamic_{send,recv,sendrecv}. They
 * are not active messages. Their am header is MPIDI_SOCK_dynamic_hdr_t. */
#define MPIDI_SOCK_DYNAMIC_HANDLER_ID 0xffff

typedef struct {
    int context_id;
    int tag;
} MPIDI_SOCK_dynamic_hdr_t;

/* A received dynamic message that is waiting for its receive */
typedef struct MPIDI_SOCK_dynamic_msg {
    struct MPIDI_SOCK_dynamic_msg *next;
    MPIDI_SOCK_dynamic_hdr_t hdr;
    MPI_Aint data_sz;
    char *buf;                  /* the whole message body, to be freed */
    char *data;                 /* points into buf */
} MPIDI_SOCK_dynamic_msg_t;

/* A message that could not be written to the socket at once */
typedef struct MPIDI_SOCK_sendq_elem {
    struct MPIDI_SOCK_sendq_elem *next;
    MPIR_Request *sreq;         /* NULL if the message has no request (am_send_hdr) */
    int handler_id;
    void *hdr_buf;              /* copy of MPIDI_SOCK_am_header_t and the am header */
    MPI_Aint hdr_len;
    const void *data;           /* user buffer or pack_buf */
    MPI_Aint data_len;
    void *pack_buf;             /* to be freed when the message is sent, or NULL */
    MPI_Aint offset;            /* bytes already written, counting hdr_buf then data */
} MPIDI_SOCK_sendq_elem_t;

/* An accepted connection starts in HELLO, a connected one in HDR. After that,
 * a message is received in one of two ways.
 *   - buffered: HDR -> BODY. The am header and the data are read into
 *     recv_buf and the handler gets both.
 *   - direct: HDR -> AM_HDR -> DATA. Used for messages larger than the eager
 *     size. The handler is called with the am header only and returns the
 *     receive request. The data is then read into the receive buffer. */
typedef enum {
    MPIDI_SOCK_RECV_HELLO,      /* reading MPIDI_SOCK_hello_t */
    MPIDI_SOCK_RECV_HDR,        /* reading MPIDI_SOCK_am_header_t */
    MPIDI_SOCK_RECV_BODY,       /* reading the am header and data */
    MPIDI_SOCK_RECV_AM_HDR,     /* reading the am header */
    MPIDI_SOCK_RECV_DATA        /* reading the data */
} MPIDI_SOCK_recv_state_t;

/* size of the buffer for data that can't be read into the receive buffer directly */
#define MPIDI_SOCK_RECV_CHUNK_SIZE (64 * 1024)

#define MPIDI_SOCK_PEER_STR_LEN 64

struct MPIDI_SOCK_peer;

/* A connection carries messages in both directions. We receive on every
 * connection, but send only on peer->conn. */
typedef struct MPIDI_SOCK_conn {
    int fd;
    bool is_outgoing;           /* we connected it, rather than accepted it */
    int poll_idx;               /* index in MPIDI_SOCK_global.pollfds */
    char peer_str[MPIDI_SOCK_PEER_STR_LEN];     /* address of the peer, for error messages */
    struct MPIDI_SOCK_peer *peer;       /* NULL until the hello on an accepted connection */

    /* For a connect race. A loser is read until its SWITCH and then closed.
     * The kept connection is not read past a SWITCHED that arrives before the
     * loser's SWITCH, so that the messages of the peer stay in order. */
    bool is_loser;
    bool switch_done;           /* the loser's SWITCH has been read */
    bool recv_paused;

    /* messages waiting to be written, in order */
    MPIDI_SOCK_sendq_elem_t *sendq_head;
    MPIDI_SOCK_sendq_elem_t *sendq_tail;

    /* the message being read */
    MPIDI_SOCK_recv_state_t recv_state;
    MPIDI_SOCK_hello_t recv_hello;
    MPIDI_SOCK_am_header_t recv_hdr;
    char *recv_buf;             /* am header, followed by data if buffered */
    MPI_Aint recv_need;         /* bytes to read in the current state */
    MPI_Aint recv_got;          /* bytes read so far in the current state */

    /* in MPIDI_SOCK_RECV_DATA */
    MPIR_Request *recv_rreq;    /* NULL if the handler does not take the data */
    char *recv_direct;          /* read the data here if not NULL, otherwise into recv_chunk */
    char *recv_chunk;           /* MPIDI_SOCK_RECV_CHUNK_SIZE bytes */
    MPI_Aint recv_chunk_len;    /* bytes in recv_chunk not yet handed to the request */

    /* bytes read from the socket but not yet consumed */
    char *rbuf;
    MPI_Aint rbuf_pos;
    MPI_Aint rbuf_len;
} MPIDI_SOCK_conn_t;

/* A remote process, found by its name. AV entries point to it rather than to
 * a connection, since several AV entries may refer to one process and conn
 * changes after a connect race. */
typedef struct MPIDI_SOCK_peer {
    MPIDI_SOCK_name_t name;
    MPIDI_SOCK_conn_t *conn;    /* the connection we send on, NULL until there is one */
    UT_hash_handle hh;
} MPIDI_SOCK_peer_t;

typedef struct {
    int listen_fd;
    MPIDI_SOCK_name_t name;     /* address of this process */
    MPI_Aint eager_size;        /* max size of am header plus data in an eager message */

    /* pollfds[0] is the listening socket and conns[0] is NULL. pollfds[i] is
     * the socket of conns[i] for i > 0. */
    struct pollfd *pollfds;
    MPIDI_SOCK_conn_t **conns;
    int num_pollfds;
    int max_pollfds;
    bool has_buffered;          /* some connection has unread bytes in rbuf */

    MPIDI_SOCK_peer_t *peers;   /* hash table on name */

    /* received dynamic messages, in the order of arrival */
    MPIDI_SOCK_dynamic_msg_t *dynamic_head;
    MPIDI_SOCK_dynamic_msg_t *dynamic_tail;
} MPIDI_SOCK_global_t;

extern MPIDI_SOCK_global_t MPIDI_SOCK_global;

#endif /* SOCK_TYPES_H_INCLUDED */
