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

/* Close all connections and free the poll array */
int MPIDI_SOCK_conn_finalize(void)
{
    for (int i = 1; i < MPIDI_SOCK_global.num_pollfds; i++) {
        MPIDI_SOCK_conn_t *conn = MPIDI_SOCK_global.conns[i];
        MPIDI_SOCK_conn_close(conn);
        MPL_free(conn);
    }
    MPL_free(MPIDI_SOCK_global.pollfds);
    MPL_free(MPIDI_SOCK_global.conns);
    MPIDI_SOCK_global.pollfds = NULL;
    MPIDI_SOCK_global.conns = NULL;
    MPIDI_SOCK_global.num_pollfds = 0;

    return MPI_SUCCESS;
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
    conn->recv_state = MPIDI_SOCK_RECV_HELLO;
    conn->recv_need = sizeof(MPIDI_SOCK_hello_t);

    int idx = MPIDI_SOCK_global.num_pollfds++;
    conn->poll_idx = idx;
    MPIDI_SOCK_global.conns[idx] = conn;
    MPIDI_SOCK_global.pollfds[idx].fd = fd;
    /* an outgoing connection is polled for POLLOUT only while its send queue is not empty */
    MPIDI_SOCK_global.pollfds[idx].events = is_outgoing ? 0 : POLLIN;
    MPIDI_SOCK_global.pollfds[idx].revents = 0;

    *conn_p = conn;

  fn_exit:
    return mpi_errno;
  fn_fail:
    MPL_free(conn);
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

/* Open the outgoing connection to a process.
 *
 * The connect is blocking. It completes once the connection is in the listen
 * queue of the peer, so it does not depend on the peer calling accept. The
 * hello message is written before the socket is made non-blocking; it always
 * fits in the empty socket buffer. */
int MPIDI_SOCK_conn_connect(MPIDI_av_entry_t * av, MPIDI_SOCK_conn_t ** conn_p)
{
    int mpi_errno = MPI_SUCCESS;
    char strerrbuf[MPIR_STRERROR_BUF_SIZE] ATTRIBUTE((unused));
    int fd = -1;

    MPIDI_SOCK_name_t *name = &MPIDI_SOCK_AV(av).name;
    MPIR_ERR_CHKANDJUMP(name->port == 0, mpi_errno, MPI_ERR_OTHER, "**ch4_sock_noaddr");

    fd = MPL_socket();
    MPIR_ERR_CHKANDJUMP2(fd < 0, mpi_errno, MPI_ERR_OTHER, "**sock_create", "**sock_create %s %d",
                         MPIR_Strerror(errno, strerrbuf, MPIR_STRERROR_BUF_SIZE), errno);

    char addr_str[MPIDI_SOCK_PEER_STR_LEN - 16];
    MPL_sockaddr_to_str(&name->saddr, addr_str, sizeof(addr_str));

    int ret;
    do {
        ret = MPL_connect(fd, &name->saddr, name->port);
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

    /* messages are written in one piece, don't delay them */
    int one = 1;
    ret = setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    MPIR_ERR_CHKANDJUMP2(ret != 0, mpi_errno, MPI_ERR_OTHER, "**setsockopt", "**setsockopt %s %d",
                         MPIR_Strerror(errno, strerrbuf, MPIR_STRERROR_BUF_SIZE), errno);

    mpi_errno = add_conn(fd, true, conn_p);
    MPIR_ERR_CHECK(mpi_errno);
    snprintf((*conn_p)->peer, MPIDI_SOCK_PEER_STR_LEN, "%s port %d", addr_str, name->port);

    MPIDI_SOCK_AV(av).conn = *conn_p;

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

        MPIDI_SOCK_conn_t *conn;
        mpi_errno = add_conn(fd, false, &conn);
        MPIR_ERR_CHECK(mpi_errno);
        /* the connection owns fd now */
        fd = -1;
        MPL_sockaddr_to_str(&addr, conn->peer, MPIDI_SOCK_PEER_STR_LEN);
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    if (fd >= 0) {
        close(fd);
    }
    goto fn_exit;
}
