/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "sock_impl.h"
#include <sys/uio.h>

/* limit on the messages read from one connection in one progress call, so
 * that a busy connection does not starve the others */
#define MAX_RECV_PER_CONN 16

#define RBUF_SIZE 65536

static int sock_writev(MPIDI_SOCK_conn_t * conn, struct iovec *iov, int iov_cnt,
                       MPI_Aint * p_written);
static int conn_flush(MPIDI_SOCK_conn_t * conn, int *made_progress);
static int conn_recv(MPIDI_SOCK_conn_t * conn, int *made_progress);

/* Send an active message to a process, connecting to it on the first send.
 * See MPIDI_SOCK_conn_send. */
int MPIDI_SOCK_send(MPIDI_av_entry_t * av, int handler_id, const void *am_hdr, MPI_Aint am_hdr_sz,
                    const void *data, MPI_Aint data_sz, void *pack_buf,
                    int src_vci, int dst_vci, MPIR_Request * sreq)
{
    int mpi_errno = MPI_SUCCESS;

#ifdef MPICH_DEBUG_MUTEX
    MPID_THREAD_ASSERT_IN_VCI(0);
#endif
    MPIR_Assert(src_vci == 0 && dst_vci == 0);

    MPIDI_SOCK_peer_t *peer = MPIDI_SOCK_AV(av).peer;
    if (!peer) {
        mpi_errno = MPIDI_SOCK_peer_get(&MPIDI_SOCK_AV(av).name, &peer);
        MPIR_ERR_CHECK(mpi_errno);
        MPIDI_SOCK_AV(av).peer = peer;
    }
    if (!peer->conn) {
        mpi_errno = MPIDI_SOCK_conn_connect(peer);
        MPIR_ERR_CHECK(mpi_errno);
    }

    /* it takes over pack_buf */
    mpi_errno = MPIDI_SOCK_conn_send(peer->conn, handler_id, am_hdr, am_hdr_sz, data, data_sz,
                                     pack_buf, src_vci, dst_vci, sreq);
    pack_buf = NULL;
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    return mpi_errno;
  fn_fail:
    MPL_free(pack_buf);
    goto fn_exit;
}

/* Send a message on a connection. Write it right away if the connection has
 * nothing queued and the socket takes it, otherwise queue what is left.
 *
 * am_hdr is copied if the message is queued. data must stay valid until the
 * message is sent: it is either the user buffer, in which case sreq is not
 * NULL, or pack_buf, which is freed here once the message is sent. */
int MPIDI_SOCK_conn_send(MPIDI_SOCK_conn_t * conn, int handler_id, const void *am_hdr,
                         MPI_Aint am_hdr_sz, const void *data, MPI_Aint data_sz, void *pack_buf,
                         int src_vci, int dst_vci, MPIR_Request * sreq)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_SOCK_sendq_elem_t *elem = NULL;

    MPIR_ERR_CHKANDJUMP1(conn->fd < 0, mpi_errno, MPI_ERR_OTHER, "**ch4_sock_connfailed",
                         "**ch4_sock_connfailed %s", conn->peer_str);

    MPIDI_SOCK_am_header_t hdr;
    hdr.handler_id = handler_id;
    hdr.src_vci = src_vci;
    hdr.dst_vci = dst_vci;
    hdr.am_hdr_sz = am_hdr_sz;
    hdr.data_sz = data_sz;

    MPI_Aint hdr_len = sizeof(hdr) + am_hdr_sz;
    MPI_Aint written = 0;
    if (!conn->sendq_head) {
        struct iovec iov[3];
        iov[0].iov_base = &hdr;
        iov[0].iov_len = sizeof(hdr);
        iov[1].iov_base = (void *) am_hdr;
        iov[1].iov_len = am_hdr_sz;
        iov[2].iov_base = (void *) data;
        iov[2].iov_len = data_sz;

        mpi_errno = sock_writev(conn, iov, 3, &written);
        MPIR_ERR_CHECK(mpi_errno);

        if (written == hdr_len + data_sz) {
            /* all sent */
            MPL_free(pack_buf);
            pack_buf = NULL;
            if (sreq) {
                mpi_errno = MPIDIG_global.origin_cbs[handler_id] (sreq);
                MPIR_ERR_CHECK(mpi_errno);
            }
            goto fn_exit;
        }
    }

    /* queue the rest */
    elem = MPL_malloc(sizeof(MPIDI_SOCK_sendq_elem_t), MPL_MEM_OTHER);
    MPIR_ERR_CHKANDJUMP(!elem, mpi_errno, MPI_ERR_OTHER, "**nomem");
    elem->hdr_buf = MPL_malloc(hdr_len, MPL_MEM_BUFFER);
    MPIR_ERR_CHKANDJUMP(!elem->hdr_buf, mpi_errno, MPI_ERR_OTHER, "**nomem");
    memcpy(elem->hdr_buf, &hdr, sizeof(hdr));
    memcpy((char *) elem->hdr_buf + sizeof(hdr), am_hdr, am_hdr_sz);

    elem->next = NULL;
    elem->sreq = sreq;
    elem->handler_id = handler_id;
    elem->hdr_len = hdr_len;
    elem->data = data;
    elem->data_len = data_sz;
    elem->pack_buf = pack_buf;
    elem->offset = written;

    if (conn->sendq_tail) {
        conn->sendq_tail->next = elem;
    } else {
        conn->sendq_head = elem;
        MPIDI_SOCK_conn_update_events(conn);
    }
    conn->sendq_tail = elem;

  fn_exit:
    return mpi_errno;
  fn_fail:
    MPL_free(elem);
    MPL_free(pack_buf);
    goto fn_exit;
}

int MPIDI_SOCK_progress(int *made_progress)
{
    int mpi_errno = MPI_SUCCESS;
    char strerrbuf[MPIR_STRERROR_BUF_SIZE] ATTRIBUTE((unused));

    int ret;
    do {
        ret = poll(MPIDI_SOCK_global.pollfds, MPIDI_SOCK_global.num_pollfds, 0);
    } while (ret < 0 && errno == EINTR);
    MPIR_ERR_CHKANDJUMP2(ret < 0, mpi_errno, MPI_ERR_OTHER, "**ch4_sock_poll",
                         "**ch4_sock_poll %s %d",
                         MPIR_Strerror(errno, strerrbuf, MPIR_STRERROR_BUF_SIZE), errno);
    if (ret == 0 && !MPIDI_SOCK_global.has_buffered) {
        goto fn_exit;
    }
    MPIDI_SOCK_global.has_buffered = false;

    /* The handlers below may add connections, which appends to the arrays and
     * may reallocate them. Only look at the entries that were polled and
     * don't keep pointers into the arrays. */
    int num = MPIDI_SOCK_global.num_pollfds;
    for (int i = 1; i < num; i++) {
        short revents = MPIDI_SOCK_global.pollfds[i].revents;
        MPIDI_SOCK_global.pollfds[i].revents = 0;
        MPIDI_SOCK_conn_t *conn = MPIDI_SOCK_global.conns[i];
        if (conn->fd < 0) {
            continue;
        }

        if (revents & POLLOUT) {
            mpi_errno = conn_flush(conn, made_progress);
            MPIR_ERR_CHECK(mpi_errno);
        }
        /* on error or hangup, the read reports it */
        bool has_input = (revents & (POLLIN | POLLHUP | POLLERR)) ||
            (conn->rbuf_pos < conn->rbuf_len && !conn->recv_paused);
        if (has_input && conn->fd >= 0) {
            mpi_errno = conn_recv(conn, made_progress);
            MPIR_ERR_CHECK(mpi_errno);
        }
    }

    if (MPIDI_SOCK_global.pollfds[0].revents) {
        MPIDI_SOCK_global.pollfds[0].revents = 0;
        mpi_errno = MPIDI_SOCK_conn_accept();
        MPIR_ERR_CHECK(mpi_errno);
        *made_progress = 1;
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Write out all queued messages. Keep receiving meanwhile, since the peers
 * may be blocked on us reading. */
int MPIDI_SOCK_flush(void)
{
    int mpi_errno = MPI_SUCCESS;

    while (true) {
        bool pending = false;
        for (int i = 1; i < MPIDI_SOCK_global.num_pollfds; i++) {
            if (MPIDI_SOCK_global.conns[i]->sendq_head) {
                pending = true;
                break;
            }
        }
        if (!pending) {
            break;
        }

        int made_progress = 0;
        mpi_errno = MPIDI_SOCK_progress(&made_progress);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* ---- sending ---- */

/* Write the queued messages of a connection until the socket is full */
static int conn_flush(MPIDI_SOCK_conn_t * conn, int *made_progress)
{
    int mpi_errno = MPI_SUCCESS;

    while (conn->sendq_head) {
        MPIDI_SOCK_sendq_elem_t *elem = conn->sendq_head;

        struct iovec iov[2];
        int iov_cnt = 0;
        if (elem->offset < elem->hdr_len) {
            iov[iov_cnt].iov_base = (char *) elem->hdr_buf + elem->offset;
            iov[iov_cnt].iov_len = elem->hdr_len - elem->offset;
            iov_cnt++;
            if (elem->data_len > 0) {
                iov[iov_cnt].iov_base = (void *) elem->data;
                iov[iov_cnt].iov_len = elem->data_len;
                iov_cnt++;
            }
        } else {
            MPI_Aint data_offset = elem->offset - elem->hdr_len;
            iov[iov_cnt].iov_base = (char *) elem->data + data_offset;
            iov[iov_cnt].iov_len = elem->data_len - data_offset;
            iov_cnt++;
        }

        MPI_Aint written;
        mpi_errno = sock_writev(conn, iov, iov_cnt, &written);
        MPIR_ERR_CHECK(mpi_errno);

        if (written > 0) {
            *made_progress = 1;
        }
        elem->offset += written;
        if (elem->offset < elem->hdr_len + elem->data_len) {
            /* the socket is full */
            break;
        }

        /* Remove the message from the queue before the callback, which may
         * send on this connection. */
        conn->sendq_head = elem->next;
        if (!conn->sendq_head) {
            conn->sendq_tail = NULL;
            MPIDI_SOCK_conn_update_events(conn);
        }

        MPIR_Request *sreq = elem->sreq;
        int handler_id = elem->handler_id;
        MPL_free(elem->hdr_buf);
        MPL_free(elem->pack_buf);
        MPL_free(elem);

        if (sreq) {
            mpi_errno = MPIDIG_global.origin_cbs[handler_id] (sreq);
            MPIR_ERR_CHECK(mpi_errno);
        }
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static void conn_fail(MPIDI_SOCK_conn_t * conn, int mpi_errno);

/* Write as much as the socket takes without blocking. *p_written is 0 if the
 * socket is full. On an error, the connection is failed with conn_fail. */
static int sock_writev(MPIDI_SOCK_conn_t * conn, struct iovec *iov, int iov_cnt,
                       MPI_Aint * p_written)
{
    int mpi_errno = MPI_SUCCESS;
    char strerrbuf[MPIR_STRERROR_BUF_SIZE] ATTRIBUTE((unused));

    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = iov;
    msg.msg_iovlen = iov_cnt;

    ssize_t n;
    do {
        /* MSG_NOSIGNAL: get EPIPE rather than SIGPIPE if the peer is gone */
        n = sendmsg(conn->fd, &msg, MSG_NOSIGNAL);
    } while (n < 0 && errno == EINTR);

    if (n < 0) {
        MPIR_ERR_CHKANDJUMP3(errno != EAGAIN && errno != EWOULDBLOCK, mpi_errno, MPI_ERR_OTHER,
                             "**ch4_sock_write", "**ch4_sock_write %s %s %d", conn->peer_str,
                             MPIR_Strerror(errno, strerrbuf, MPIR_STRERROR_BUF_SIZE), errno);
        n = 0;
    }
    *p_written = n;

  fn_exit:
    return mpi_errno;
  fn_fail:
    conn_fail(conn, mpi_errno);
    goto fn_exit;
}

/* Writing to a connection failed. Close it and complete the requests of its
 * queued messages with the error. Later sends on it fail. */
static void conn_fail(MPIDI_SOCK_conn_t * conn, int mpi_errno)
{
    /* Take the queue first. The callbacks may send on this connection. */
    MPIDI_SOCK_sendq_elem_t *elem = conn->sendq_head;
    conn->sendq_head = NULL;
    conn->sendq_tail = NULL;
    MPIDI_SOCK_conn_close(conn);

    while (elem) {
        MPIDI_SOCK_sendq_elem_t *next = elem->next;
        MPIR_Request *sreq = elem->sreq;
        int handler_id = elem->handler_id;
        MPL_free(elem->hdr_buf);
        MPL_free(elem->pack_buf);
        MPL_free(elem);

        if (sreq) {
            /* Only the class: the error code refers to an entry in the error
             * ring, which does not last for many requests. The caller that
             * ran into the error returns the full one. */
            sreq->status.MPI_ERROR = MPIR_ERR_GET_CLASS(mpi_errno);
            MPIDIG_global.origin_cbs[handler_id] (sreq);
        }
        elem = next;
    }
}

/* ---- receiving ---- */

/* Each connection has a receive state machine that progress resumes: the
 * hello (accepted connections only), the netmod header, then either the am
 * header and data together (buffered) or the am header, the handler and the
 * data (direct). conn_read takes the bytes from the connection's receive
 * buffer. A read error or a close in the middle of a message closes the
 * connection, so that the error is reported once. */

static int recv_bytes(MPIDI_SOCK_conn_t * conn, bool * p_may_read, int *made_progress,
                      bool * p_stop);
static int recv_state_done(MPIDI_SOCK_conn_t * conn, bool * p_msg_done, bool * p_stop);

/* Read from a connection and run the handler of each complete message */
static int conn_recv(MPIDI_SOCK_conn_t * conn, int *made_progress)
{
    int mpi_errno = MPI_SUCCESS;

    int num_msgs = 0;
    bool may_read = true;
    while (num_msgs < MAX_RECV_PER_CONN && !conn->recv_paused) {
        bool stop = false;
        if (conn->recv_got < conn->recv_need) {
            mpi_errno = recv_bytes(conn, &may_read, made_progress, &stop);
            MPIR_ERR_CHECK(mpi_errno);
            if (stop) {
                break;
            }
            if (conn->recv_got < conn->recv_need) {
                continue;
            }
        }

        bool msg_done = false;
        mpi_errno = recv_state_done(conn, &msg_done, &stop);
        MPIR_ERR_CHECK(mpi_errno);
        if (stop) {
            break;
        }
        if (msg_done) {
            num_msgs++;
        }
    }
    if (conn->rbuf_pos < conn->rbuf_len && !conn->recv_paused) {
        MPIDI_SOCK_global.has_buffered = true;
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static ssize_t conn_read(MPIDI_SOCK_conn_t * conn, char *p, MPI_Aint want, bool * p_may_read);

/* Read once toward the bytes of the current state. *p_stop is set when there
 * is nothing more to read now or the connection is closed. */
static int recv_bytes(MPIDI_SOCK_conn_t * conn, bool * p_may_read, int *made_progress,
                      bool * p_stop)
{
    int mpi_errno = MPI_SUCCESS;
    char strerrbuf[MPIR_STRERROR_BUF_SIZE] ATTRIBUTE((unused));

    /* where to read and how much */
    char *p;
    MPI_Aint want = conn->recv_need - conn->recv_got;
    bool is_chunk = false;
    if (conn->recv_state == MPIDI_SOCK_RECV_HELLO) {
        p = (char *) &conn->recv_hello + conn->recv_got;
    } else if (conn->recv_state == MPIDI_SOCK_RECV_HDR) {
        p = (char *) &conn->recv_hdr + conn->recv_got;
    } else if (conn->recv_state == MPIDI_SOCK_RECV_DATA) {
        if (conn->recv_direct) {
            p = conn->recv_direct + conn->recv_got;
        } else {
            is_chunk = true;
            p = conn->recv_chunk + conn->recv_chunk_len;
            want = MPL_MIN(want, MPIDI_SOCK_RECV_CHUNK_SIZE - conn->recv_chunk_len);
        }
    } else {
        p = conn->recv_buf + conn->recv_got;
    }

    ssize_t n = conn_read(conn, p, want, p_may_read);

    if (n < 0) {
        *p_stop = true;
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            goto fn_exit;
        }
        /* close it so that the error is reported once */
        int err = errno;
        bool is_peer = (conn->recv_state != MPIDI_SOCK_RECV_HELLO);
        MPIDI_SOCK_conn_close(conn);
        MPIR_ERR_CHKANDJUMP3(is_peer, mpi_errno, MPI_ERR_OTHER, "**ch4_sock_read",
                             "**ch4_sock_read %s %s %d", conn->peer_str,
                             MPIR_Strerror(err, strerrbuf, MPIR_STRERROR_BUF_SIZE), err);
        goto fn_exit;
    } else if (n == 0) {
        /* The peer closed the connection. That is expected between messages,
         * when the peer finalizes. Before the hello message it is not a peer. */
        *p_stop = true;
        bool in_msg = (conn->recv_state != MPIDI_SOCK_RECV_HELLO &&
                       (conn->recv_state != MPIDI_SOCK_RECV_HDR || conn->recv_got > 0));
        MPIDI_SOCK_conn_close(conn);
        MPIR_ERR_CHKANDJUMP1(in_msg, mpi_errno, MPI_ERR_OTHER, "**ch4_sock_closed",
                             "**ch4_sock_closed %s", conn->peer_str);
        goto fn_exit;
    }

    *made_progress = 1;
    conn->recv_got += n;

    if (is_chunk) {
        /* hand over a chunk when it is full or it is the last one */
        conn->recv_chunk_len += n;
        if (conn->recv_chunk_len == MPIDI_SOCK_RECV_CHUNK_SIZE || conn->recv_got == conn->recv_need) {
            if (conn->recv_rreq) {
                MPIDIG_recv_copy_seg(conn->recv_chunk, conn->recv_chunk_len, conn->recv_rreq);
            }
            conn->recv_chunk_len = 0;
        }
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Read up to want bytes like read(), but through the connection's receive
 * buffer, so that one system call picks up several small messages. Large reads
 * with an empty buffer go straight to p. After a short read the socket is
 * drained, so *p_may_read is cleared and later calls return EAGAIN without a
 * system call. */
static ssize_t conn_read(MPIDI_SOCK_conn_t * conn, char *p, MPI_Aint want, bool * p_may_read)
{
    if (conn->rbuf_pos < conn->rbuf_len) {
        MPI_Aint n = MPL_MIN(want, conn->rbuf_len - conn->rbuf_pos);
        memcpy(p, conn->rbuf + conn->rbuf_pos, n);
        conn->rbuf_pos += n;
        return n;
    }
    if (!*p_may_read) {
        errno = EAGAIN;
        return -1;
    }

    ssize_t n;
    if (want >= RBUF_SIZE) {
        do {
            n = read(conn->fd, p, want);
        } while (n < 0 && errno == EINTR);
        if (n >= 0 && n < want) {
            *p_may_read = false;
        }
        return n;
    }

    if (!conn->rbuf) {
        conn->rbuf = MPL_malloc(RBUF_SIZE, MPL_MEM_BUFFER);
        if (!conn->rbuf) {
            errno = ENOMEM;
            return -1;
        }
    }
    do {
        n = read(conn->fd, conn->rbuf, RBUF_SIZE);
    } while (n < 0 && errno == EINTR);
    if (n <= 0) {
        return n;
    }
    if (n < RBUF_SIZE) {
        *p_may_read = false;
    }
    conn->rbuf_pos = 0;
    conn->rbuf_len = n;
    return conn_read(conn, p, want, p_may_read);
}

static int conn_recv_start_data(MPIDI_SOCK_conn_t * conn);
static int dispatch_message(MPIDI_SOCK_conn_t * conn, bool * p_stop);
static void conn_recv_reset(MPIDI_SOCK_conn_t * conn);

/* All the bytes of the current state are read: move to the next state, or
 * dispatch the message once it is complete. *p_stop is set when the
 * connection is closed. */
static int recv_state_done(MPIDI_SOCK_conn_t * conn, bool * p_msg_done, bool * p_stop)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_SOCK_am_header_t *hdr = &conn->recv_hdr;

    if (conn->recv_state == MPIDI_SOCK_RECV_HELLO) {
        if (conn->recv_hello.magic != MPIDI_SOCK_HELLO_MAGIC ||
            conn->recv_hello.version != MPIDI_SOCK_HELLO_VERSION) {
            /* not one of us, drop it */
            MPIDI_SOCK_conn_close(conn);
            *p_stop = true;
            goto fn_exit;
        }
        conn_recv_reset(conn);
        mpi_errno = MPIDI_SOCK_conn_hello(conn, &conn->recv_hello.name);
        MPIR_ERR_CHECK(mpi_errno);
        goto fn_exit;
    }

    if (conn->recv_state == MPIDI_SOCK_RECV_HDR) {
        /* Large messages are received directly. Dynamic messages are not
         * active messages and are always buffered. */
        MPI_Aint body_sz = hdr->am_hdr_sz + hdr->data_sz;
        bool is_direct = (body_sz > MPIDI_SOCK_global.eager_size &&
                          hdr->handler_id != MPIDI_SOCK_DYNAMIC_HANDLER_ID);

        conn->recv_state = is_direct ? MPIDI_SOCK_RECV_AM_HDR : MPIDI_SOCK_RECV_BODY;
        conn->recv_need = is_direct ? hdr->am_hdr_sz : body_sz;
        conn->recv_got = 0;
        if (conn->recv_need > 0) {
            conn->recv_buf = MPL_malloc(conn->recv_need, MPL_MEM_BUFFER);
            MPIR_ERR_CHKANDJUMP(!conn->recv_buf, mpi_errno, MPI_ERR_OTHER, "**nomem");
            goto fn_exit;
        }
    }

    if (conn->recv_state == MPIDI_SOCK_RECV_AM_HDR) {
        mpi_errno = conn_recv_start_data(conn);
        MPIR_ERR_CHECK(mpi_errno);
        goto fn_exit;
    }

    *p_msg_done = true;
    mpi_errno = dispatch_message(conn, p_stop);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* The am header of a large message is in conn->recv_buf. Run the handler to
 * get the receive request and decide where to read the data. */
static int conn_recv_start_data(MPIDI_SOCK_conn_t * conn)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_SOCK_am_header_t *hdr = &conn->recv_hdr;

    MPIR_Request *rreq = NULL;
    uint32_t attr = MPIDIG_AM_ATTR__IS_ASYNC;   /* is_local = 0 */
    MPIDIG_AM_ATTR_SET_VCIS(attr, hdr->src_vci, hdr->dst_vci);
    mpi_errno = MPIDIG_global.target_msg_cbs[hdr->handler_id] (conn->recv_buf, NULL, hdr->data_sz,
                                                               attr, &rreq);
    MPL_free(conn->recv_buf);
    conn->recv_buf = NULL;
    MPIR_ERR_CHECK(mpi_errno);

    conn->recv_state = MPIDI_SOCK_RECV_DATA;
    conn->recv_need = hdr->data_sz;
    conn->recv_got = 0;
    conn->recv_rreq = rreq;
    conn->recv_direct = NULL;
    conn->recv_chunk_len = 0;

    if (rreq) {
        MPIDIG_recv_setup(rreq);

        void *buf;
        MPI_Aint buf_sz, in_data_sz;
        bool is_contig;
        MPIDIG_get_recv_buffer(&buf, &buf_sz, &is_contig, &in_data_sz, rreq);

        MPL_pointer_attr_t ptr_attr;
        MPIR_GPU_query_pointer_attr(buf, &ptr_attr);
        if (is_contig && (MPI_Aint) hdr->data_sz <= buf_sz && !MPL_gpu_attr_is_dev(&ptr_attr)) {
            /* read into the receive buffer */
            conn->recv_direct = buf;
        }
    }

    if (!conn->recv_direct && !conn->recv_chunk) {
        /* Read the data in chunks and let MPIDIG unpack them, or drop them if
         * there is no request. The chunk buffer is kept for later messages. */
        conn->recv_chunk = MPL_malloc(MPIDI_SOCK_RECV_CHUNK_SIZE, MPL_MEM_BUFFER);
        MPIR_ERR_CHKANDJUMP(!conn->recv_chunk, mpi_errno, MPI_ERR_OTHER, "**nomem");
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Run the handler of a complete message, or complete the receive of a large
 * one. The connection is reset before the handler. The handler does not read
 * from this connection, but keep it consistent. *p_stop is set when the
 * connection is closed. */
static int dispatch_message(MPIDI_SOCK_conn_t * conn, bool * p_stop)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_SOCK_am_header_t *hdr = &conn->recv_hdr;

    if (conn->recv_state == MPIDI_SOCK_RECV_DATA) {
        MPIR_Request *rreq = conn->recv_rreq;
        bool is_direct = (conn->recv_direct != NULL);
        conn_recv_reset(conn);

        if (rreq) {
            if (is_direct) {
                /* we did the copy, set the received size */
                MPIDIG_recv_done(hdr->data_sz, rreq);
            }
            mpi_errno = MPIDIG_REQUEST(rreq, req->target_cmpl_cb) (rreq);
            MPIR_ERR_CHECK(mpi_errno);
        }
        goto fn_exit;
    }

    char *buf = conn->recv_buf;
    conn_recv_reset(conn);

    if (hdr->handler_id == MPIDI_SOCK_SWITCH_HANDLER_ID) {
        /* the last message of a loser */
        MPIR_Assert(conn->is_loser);
        MPIDI_SOCK_conn_t *keeper = conn->peer->conn;
        keeper->switch_done = true;
        if (keeper->recv_paused) {
            keeper->recv_paused = false;
            MPIDI_SOCK_conn_update_events(keeper);
            MPIDI_SOCK_global.has_buffered = true;
        }
        MPIDI_SOCK_conn_close(conn);
        *p_stop = true;
    } else if (hdr->handler_id == MPIDI_SOCK_SWITCHED_HANDLER_ID) {
        /* the first message of the peer on the kept connection; the ones
         * before it on the loser come first */
        if (!conn->switch_done) {
            conn->recv_paused = true;
            MPIDI_SOCK_conn_update_events(conn);
        }
    } else if (hdr->handler_id == MPIDI_SOCK_DYNAMIC_HANDLER_ID) {
        /* the queue takes over buf */
        mpi_errno = MPIDI_SOCK_dynamic_enqueue(hdr, buf);
        MPIR_ERR_CHECK(mpi_errno);
    } else {
        uint32_t attr = 0;      /* is_local = 0, is_async = 0 */
        MPIDIG_AM_ATTR_SET_VCIS(attr, hdr->src_vci, hdr->dst_vci);
        mpi_errno = MPIDIG_global.target_msg_cbs[hdr->handler_id] (buf, buf + hdr->am_hdr_sz,
                                                                   hdr->data_sz, attr, NULL);
        MPL_free(buf);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Start to receive the next message of a connection */
static void conn_recv_reset(MPIDI_SOCK_conn_t * conn)
{
    conn->recv_state = MPIDI_SOCK_RECV_HDR;
    conn->recv_need = sizeof(MPIDI_SOCK_am_header_t);
    conn->recv_got = 0;
    conn->recv_buf = NULL;
    conn->recv_rreq = NULL;
    conn->recv_direct = NULL;
    conn->recv_chunk_len = 0;
}
