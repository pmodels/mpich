/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "sock_impl.h"
#include <fcntl.h>
#include <unistd.h>
#include <netinet/in.h>
#include <netinet/tcp.h>

static int add_conn(int fd, bool is_outgoing, MPIDI_SOCK_conn_t ** conn_p);
static int set_nodelay(int fd);
static int send_hello(int fd);

int MPIDI_SOCK_set_nonblock(int fd)
{
    int mpi_errno = MPI_SUCCESS;
    char strerrbuf[MPIR_STRERROR_BUF_SIZE] ATTRIBUTE((unused));

    int flags = fcntl(fd, F_GETFL, 0);
    int ret = (flags == -1) ? -1 : fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    MPIR_ERR_CHKANDJUMP2(ret == -1, mpi_errno, MPI_ERR_OTHER, "**ch4_sock_nonblock",
                         "**ch4_sock_nonblock %s %d",
                         MPIR_Strerror(errno, strerrbuf, MPIR_STRERROR_BUF_SIZE), errno);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Fix the buffer sizes of a new socket if MPIR_CVAR_SOCKET_BUFFER_SIZE asks
 * for it. Call it before connect or listen, so that TCP can use them for the
 * window; accepted sockets inherit them from the listening socket. */
int MPIDI_SOCK_set_bufsize(int fd)
{
    int mpi_errno = MPI_SUCCESS;
    char strerrbuf[MPIR_STRERROR_BUF_SIZE] ATTRIBUTE((unused));

    int size = MPIR_CVAR_SOCKET_BUFFER_SIZE;
    if (size > 0) {
        int ret = setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
        if (ret == 0) {
            ret = setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size));
        }
        MPIR_ERR_CHKANDJUMP2(ret != 0, mpi_errno, MPI_ERR_OTHER, "**setsockopt",
                             "**setsockopt %s %d",
                             MPIR_Strerror(errno, strerrbuf, MPIR_STRERROR_BUF_SIZE), errno);
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Set up the poll array with the listening socket in slot 0 */
int MPIDI_SOCK_conn_init(void)
{
    int mpi_errno = MPI_SUCCESS;

    MPIDI_SOCK_global.max_pollfds = 16;
    MPIDI_SOCK_global.pollfds = MPL_malloc(MPIDI_SOCK_global.max_pollfds * sizeof(struct pollfd),
                                           MPL_MEM_OTHER);
    MPIR_ERR_CHKANDJUMP(!MPIDI_SOCK_global.pollfds, mpi_errno, MPI_ERR_OTHER, "**nomem");
    MPIDI_SOCK_global.conns = MPL_malloc(MPIDI_SOCK_global.max_pollfds *
                                         sizeof(MPIDI_SOCK_conn_t *), MPL_MEM_OTHER);
    MPIR_ERR_CHKANDJUMP(!MPIDI_SOCK_global.conns, mpi_errno, MPI_ERR_OTHER, "**nomem");

    MPIDI_SOCK_global.pollfds[0].fd = MPIDI_SOCK_global.listen_fd;
    MPIDI_SOCK_global.pollfds[0].events = POLLIN;
    MPIDI_SOCK_global.pollfds[0].revents = 0;
    MPIDI_SOCK_global.conns[0] = NULL;
    MPIDI_SOCK_global.num_pollfds = 1;

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Close all connections, free the poll array and the peers */
int MPIDI_SOCK_conn_finalize(void)
{
    for (int i = 1; i < MPIDI_SOCK_global.num_pollfds; i++) {
        MPIDI_SOCK_conn_t *conn = MPIDI_SOCK_global.conns[i];
        MPIDI_SOCK_conn_close(conn);
        MPL_free(conn);
    }

    MPIDI_SOCK_peer_t *peer, *tmp;
    HASH_ITER(hh, MPIDI_SOCK_global.peers, peer, tmp) {
        HASH_DEL(MPIDI_SOCK_global.peers, peer);
        MPL_free(peer);
    }
    MPL_free(MPIDI_SOCK_global.pollfds);
    MPL_free(MPIDI_SOCK_global.conns);
    MPIDI_SOCK_global.pollfds = NULL;
    MPIDI_SOCK_global.conns = NULL;
    MPIDI_SOCK_global.num_pollfds = 0;

    return MPI_SUCCESS;
}

/* Find the peer of a name, creating it if it is new */
int MPIDI_SOCK_peer_get(const MPIDI_SOCK_name_t * name, MPIDI_SOCK_peer_t ** peer_p)
{
    int mpi_errno = MPI_SUCCESS;

    MPIDI_SOCK_peer_t *peer;
    HASH_FIND(hh, MPIDI_SOCK_global.peers, name, sizeof(MPIDI_SOCK_name_t), peer);
    if (!peer) {
        peer = MPL_calloc(1, sizeof(MPIDI_SOCK_peer_t), MPL_MEM_ADDRESS);
        MPIR_ERR_CHKANDJUMP(!peer, mpi_errno, MPI_ERR_OTHER, "**nomem");
        peer->name = *name;
        HASH_ADD(hh, MPIDI_SOCK_global.peers, name, sizeof(MPIDI_SOCK_name_t), peer,
                 MPL_MEM_ADDRESS);
    }
    *peer_p = peer;

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Poll for input unless reading is paused, and for output while there is
 * something to write */
void MPIDI_SOCK_conn_update_events(MPIDI_SOCK_conn_t * conn)
{
    short events = 0;
    if (!conn->recv_paused) {
        events |= POLLIN;
    }
    if (conn->sendq_head) {
        events |= POLLOUT;
    }
    MPIDI_SOCK_global.pollfds[conn->poll_idx].events = events;
}

/* Close the socket of a connection. The connection keeps its slot in the poll
 * array, where a negative fd is ignored by poll. */
void MPIDI_SOCK_conn_close(MPIDI_SOCK_conn_t * conn)
{
    if (conn->fd >= 0) {
        close(conn->fd);
        conn->fd = -1;
        MPIDI_SOCK_global.pollfds[conn->poll_idx].fd = -1;
    }
    MPL_free(conn->recv_buf);
    conn->recv_buf = NULL;
    MPL_free(conn->recv_chunk);
    conn->recv_chunk = NULL;
    MPL_free(conn->rbuf);
    conn->rbuf = NULL;
    conn->rbuf_pos = conn->rbuf_len = 0;
    while (conn->sendq_head) {
        MPIDI_SOCK_sendq_elem_t *elem = conn->sendq_head;
        conn->sendq_head = elem->next;
        MPL_free(elem->hdr_buf);
        MPL_free(elem->pack_buf);
        MPL_free(elem);
    }
    conn->sendq_tail = NULL;
}

/* Create a connection for a connected socket and add it to the poll array.
 * NOTE: this may reallocate MPIDI_SOCK_global.pollfds and conns. */
static int add_conn(int fd, bool is_outgoing, MPIDI_SOCK_conn_t ** conn_p)
{
    int mpi_errno = MPI_SUCCESS;

    MPIDI_SOCK_conn_t *conn = MPL_calloc(1, sizeof(MPIDI_SOCK_conn_t), MPL_MEM_OTHER);
    MPIR_ERR_CHKANDJUMP(!conn, mpi_errno, MPI_ERR_OTHER, "**nomem");

    if (MPIDI_SOCK_global.num_pollfds == MPIDI_SOCK_global.max_pollfds) {
        int n = MPIDI_SOCK_global.max_pollfds * 2;
        void *p = MPL_realloc(MPIDI_SOCK_global.pollfds, n * sizeof(struct pollfd), MPL_MEM_OTHER);
        MPIR_ERR_CHKANDJUMP(!p, mpi_errno, MPI_ERR_OTHER, "**nomem");
        MPIDI_SOCK_global.pollfds = p;
        p = MPL_realloc(MPIDI_SOCK_global.conns, n * sizeof(MPIDI_SOCK_conn_t *), MPL_MEM_OTHER);
        MPIR_ERR_CHKANDJUMP(!p, mpi_errno, MPI_ERR_OTHER, "**nomem");
        MPIDI_SOCK_global.conns = p;
        MPIDI_SOCK_global.max_pollfds = n;
    }

    conn->fd = fd;
    conn->is_outgoing = is_outgoing;
    if (is_outgoing) {
        conn->recv_state = MPIDI_SOCK_RECV_HDR;
        conn->recv_need = sizeof(MPIDI_SOCK_am_header_t);
    } else {
        conn->recv_state = MPIDI_SOCK_RECV_HELLO;
        conn->recv_need = sizeof(MPIDI_SOCK_hello_t);
    }

    int idx = MPIDI_SOCK_global.num_pollfds++;
    conn->poll_idx = idx;
    MPIDI_SOCK_global.conns[idx] = conn;
    MPIDI_SOCK_global.pollfds[idx].fd = fd;
    MPIDI_SOCK_global.pollfds[idx].revents = 0;
    MPIDI_SOCK_conn_update_events(conn);

    *conn_p = conn;

  fn_exit:
    return mpi_errno;
  fn_fail:
    MPL_free(conn);
    goto fn_exit;
}

/* Messages are written in one piece, don't delay them */
static int set_nodelay(int fd)
{
    int mpi_errno = MPI_SUCCESS;
    char strerrbuf[MPIR_STRERROR_BUF_SIZE] ATTRIBUTE((unused));

    int one = 1;
    int ret = setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    MPIR_ERR_CHKANDJUMP2(ret != 0, mpi_errno, MPI_ERR_OTHER, "**setsockopt", "**setsockopt %s %d",
                         MPIR_Strerror(errno, strerrbuf, MPIR_STRERROR_BUF_SIZE), errno);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Write the hello message to a socket that was just connected and is still
 * blocking. Returns 0 on success, with errno set otherwise. */
static int send_hello(int fd)
{
    MPIDI_SOCK_hello_t hello;
    memset(&hello, 0, sizeof(hello));
    hello.magic = MPIDI_SOCK_HELLO_MAGIC;
    hello.version = MPIDI_SOCK_HELLO_VERSION;
    hello.name = MPIDI_SOCK_global.name;

    const char *p = (const char *) &hello;
    size_t left = sizeof(hello);
    while (left > 0) {
        ssize_t n = send(fd, p, left, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        p += n;
        left -= n;
    }
    return 0;
}

/* Open a connection to a process and make it the one we send on.
 *
 * The connect is blocking. It completes once the connection is in the listen
 * queue of the peer, so it does not depend on the peer calling accept. The
 * hello message is written before the socket is made non-blocking; it always
 * fits in the empty socket buffer. */
int MPIDI_SOCK_conn_connect(MPIDI_SOCK_peer_t * peer)
{
    int mpi_errno = MPI_SUCCESS;
    char strerrbuf[MPIR_STRERROR_BUF_SIZE] ATTRIBUTE((unused));
    int fd = -1;

    MPIDI_SOCK_name_t *name = &peer->name;
    MPIR_ERR_CHKANDJUMP(name->port == 0, mpi_errno, MPI_ERR_OTHER, "**ch4_sock_noaddr");

    fd = MPL_socket();
    MPIR_ERR_CHKANDJUMP2(fd < 0, mpi_errno, MPI_ERR_OTHER, "**sock_create", "**sock_create %s %d",
                         MPIR_Strerror(errno, strerrbuf, MPIR_STRERROR_BUF_SIZE), errno);
    mpi_errno = MPIDI_SOCK_set_bufsize(fd);
    MPIR_ERR_CHECK(mpi_errno);

    char addr_str[MPIDI_SOCK_PEER_STR_LEN - 16];
    MPL_sockaddr_to_str(&name->saddr, addr_str, sizeof(addr_str));

    /* MPL_connect writes the port into the address; keep name, a hash key, intact */
    MPL_sockaddr_t saddr = name->saddr;
    int ret;
    do {
        ret = MPL_connect(fd, &saddr, name->port);
    } while (ret != 0 && errno == EINTR);
    if (ret == 0) {
        ret = send_hello(fd);
    }
    if (ret != 0) {
        MPIR_ERR_SETANDJUMP4(mpi_errno, MPI_ERR_OTHER, "**ch4_sock_connect",
                             "**ch4_sock_connect %s %d %s %d", addr_str, name->port,
                             MPIR_Strerror(errno, strerrbuf, MPIR_STRERROR_BUF_SIZE), errno);
    }

    mpi_errno = MPIDI_SOCK_set_nonblock(fd);
    MPIR_ERR_CHECK(mpi_errno);
    mpi_errno = set_nodelay(fd);
    MPIR_ERR_CHECK(mpi_errno);

    MPIDI_SOCK_conn_t *conn;
    mpi_errno = add_conn(fd, true, &conn);
    MPIR_ERR_CHECK(mpi_errno);
    snprintf(conn->peer_str, MPIDI_SOCK_PEER_STR_LEN, "%s port %d", addr_str, name->port);

    conn->peer = peer;
    peer->conn = conn;

  fn_exit:
    return mpi_errno;
  fn_fail:
    if (fd >= 0) {
        close(fd);
    }
    goto fn_exit;
}

/* Accept all the connections that are waiting on the listening socket */
int MPIDI_SOCK_conn_accept(void)
{
    int mpi_errno = MPI_SUCCESS;
    char strerrbuf[MPIR_STRERROR_BUF_SIZE] ATTRIBUTE((unused));
    int fd = -1;

    while (true) {
        MPL_sockaddr_t addr;
        socklen_t addr_len = sizeof(addr);
        memset(&addr, 0, sizeof(addr));
        fd = accept(MPIDI_SOCK_global.listen_fd, (struct sockaddr *) &addr, &addr_len);
        if (fd < 0) {
            if (errno == EINTR || errno == ECONNABORTED) {
                continue;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            MPIR_ERR_SETANDJUMP2(mpi_errno, MPI_ERR_OTHER, "**ch4_sock_accept",
                                 "**ch4_sock_accept %s %d",
                                 MPIR_Strerror(errno, strerrbuf, MPIR_STRERROR_BUF_SIZE), errno);
        }

        mpi_errno = MPIDI_SOCK_set_nonblock(fd);
        MPIR_ERR_CHECK(mpi_errno);
        mpi_errno = set_nodelay(fd);
        MPIR_ERR_CHECK(mpi_errno);

        MPIDI_SOCK_conn_t *conn;
        mpi_errno = add_conn(fd, false, &conn);
        MPIR_ERR_CHECK(mpi_errno);
        /* the connection owns fd now */
        fd = -1;
        MPL_sockaddr_to_str(&addr, conn->peer_str, MPIDI_SOCK_PEER_STR_LEN);
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    if (fd >= 0) {
        close(fd);
    }
    goto fn_exit;
}

/* The hello of an accepted connection names the process that connected. Make
 * the connection the one we send on to that process, unless we already have
 * one: then both processes connected at the same time, and the connection made
 * by the process with the lower name is kept. Both processes come to the same
 * decision when each reads the hello of the other. */
int MPIDI_SOCK_conn_hello(MPIDI_SOCK_conn_t * conn, const MPIDI_SOCK_name_t * name)
{
    int mpi_errno = MPI_SUCCESS;

    int cmp = memcmp(&MPIDI_SOCK_global.name, name, sizeof(MPIDI_SOCK_name_t));
    if (cmp == 0) {
        /* we connected to ourselves; this end only receives */
        goto fn_exit;
    }

    MPIDI_SOCK_peer_t *peer;
    mpi_errno = MPIDI_SOCK_peer_get(name, &peer);
    MPIR_ERR_CHECK(mpi_errno);
    conn->peer = peer;

    MPIDI_SOCK_conn_t *own = peer->conn;
    if (!own) {
        peer->conn = conn;
    } else if (!own->is_outgoing) {
        /* not expected: the peer connected a second time. Only receive on it. */
    } else if (cmp < 0) {
        /* ours is kept, the peer will switch to it */
        conn->is_loser = true;
    } else {
        /* the peer's is kept: end ours and switch */
        mpi_errno = MPIDI_SOCK_conn_send(own, MPIDI_SOCK_SWITCH_HANDLER_ID, NULL, 0, NULL, 0,
                                         NULL, 0, 0, NULL);
        MPIR_ERR_CHECK(mpi_errno);
        peer->conn = conn;
        mpi_errno = MPIDI_SOCK_conn_send(conn, MPIDI_SOCK_SWITCHED_HANDLER_ID, NULL, 0, NULL, 0,
                                         NULL, 0, 0, NULL);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}
