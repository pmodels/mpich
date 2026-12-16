/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef POSIX_EAGER_FLEXLANE_TYPES_H_INCLUDED
#define POSIX_EAGER_FLEXLANE_TYPES_H_INCLUDED

#include <mpidimpl.h>
#include "mpidu_init_shm.h"

/* flexlane: a posix eager transport of per-pair lanes and shared slabs.
 *
 * Lanes. Every ordered pair of local processes (s -> r) has a lane, a byte ring of lane_bytes
 * that only s writes and only r reads. A message, or a segment of a pipelined message, is one
 * record of variable length; a record starts on a cache line and spans a multiple of 64 bytes.
 *   Publish: the sender writes the record, then its stamp = (epoch << 32) | (its position). The
 *   receiver takes the record at its head only if the stamp is the one it expects there, so a
 *   stale record (an earlier lap, or an earlier slab session) is never taken for a new one. The
 *   receiver never writes into a record line; a stale record is also caught by checking its type,
 *   span and sequence number.
 *   Consume: the receiver stores (epoch << 32) | head in the lane's consumed counter, a cache line
 *   only it writes, once cons_batch bytes are held back or when it finds the lane empty. The
 *   sender reads the counter only when its known free space is short.
 *   A record that would cross the end of the ring is preceded by a SKIP record to the end.
 *
 * Slabs. A node-wide pool of slab_num slabs of slab_bytes. A sender claims a free slab for one
 * receiver (a session, with its own epoch), uses it as a byte ring like a lane, and releases it
 * once all its records are consumed and it stayed unused for a while. Messages larger than a lane
 * record, and pipeline segments, go to the slab first; the lane takes them, cut to fit, when no
 * slab is available. Messages that fit a lane record go to the lane first.
 *
 * Order. A message from s to r may be in the lane or in a slab. Every record carries the
 * sender's per-receiver sequence number; the receiver delivers in sequence order.
 *
 * Discovery. A sender sets its byte in the receiver's doorbell after writing a lane record; the
 * receiver scans its doorbell, clears the set bytes, and drains those lanes. Before that, it
 * polls the attached slabs (one cache line, the attach mask), the lanes of peers it expects a
 * reply from (MPIDI_POSIX_EAGER_FLAG_EXPECT_REPLY), and the lanes of senders with posted
 * receives. Without the doorbell, a few other lanes are polled round robin.
 *
 * Each (src_vci, dst_vci) pair has its own transport: lanes, doorbells and slabs. */

typedef struct MPIDI_POSIX_flexlane_rec {
    MPL_atomic_uint64_t stamp;
    uint32_t len;               /* payload bytes (am header + data) */
    uint32_t seq;
    uint16_t flags;             /* MPIDI_POSIX_EAGER_FLAG_xxx given to eager_send */
    uint8_t type;               /* MPIDI_POSIX_FLEXLANE_REC_xxx */
    uint8_t pad;
    uint32_t span;              /* ring bytes taken by this record, multiple of 64 */
    MPIDI_POSIX_am_header_t am_header;
} MPIDI_POSIX_flexlane_rec_t;

#define MPIDI_POSIX_FLEXLANE_REC_HDR 0  /* first (or only) segment of a message */
#define MPIDI_POSIX_FLEXLANE_REC_DATA 1 /* later segment of a pipelined message */
#define MPIDI_POSIX_FLEXLANE_REC_SKIP 2 /* padding to the end of the ring */

#define MPIDI_POSIX_FLEXLANE_REC_HDR_SIZE \
    MPL_ROUND_UP_ALIGN(sizeof(MPIDI_POSIX_flexlane_rec_t), MAX_ALIGNMENT)
#define MPIDI_POSIX_FLEXLANE_REC_PAYLOAD(rec) ((char *) (rec) + MPIDI_POSIX_FLEXLANE_REC_HDR_SIZE)
#define MPIDI_POSIX_FLEXLANE_STAMP(epoch, pos) (((uint64_t) (epoch) << 32) | (uint32_t) (pos))
#define MPIDI_POSIX_FLEXLANE_SPAN_ALIGN 64

/* the epoch of the lanes; a slab session uses 2 and up */
#define MPIDI_POSIX_FLEXLANE_LANE_EPOCH 1

/* smallest data chunk worth a pipeline segment, in a lane and in a slab */
#define MPIDI_POSIX_FLEXLANE_LANE_MIN_CHUNK 1024
#define MPIDI_POSIX_FLEXLANE_SLAB_MIN_CHUNK 4096

/* consumed counter of a lane or slab: (epoch << 32) | position consumed up to */
typedef struct MPIDI_POSIX_flexlane_cons {
    MPL_atomic_uint64_t consumed;
    char pad[MPIDU_SHM_CACHE_LINE_LEN - sizeof(MPL_atomic_uint64_t)];
} MPIDI_POSIX_flexlane_cons_t;

/* slab state word: {sender+1:16, receiver+1:16, epoch:32}; sender+1 == 0 means free */
typedef struct MPIDI_POSIX_flexlane_slab_hdr {
    MPL_atomic_uint64_t state;
    char pad[MPIDU_SHM_CACHE_LINE_LEN - sizeof(MPL_atomic_uint64_t)];
    MPIDI_POSIX_flexlane_cons_t cons;   /* written by the receiver only */
} MPIDI_POSIX_flexlane_slab_hdr_t;

/* per receiver, one cache line polled on every progress call: bit j, slab j is attached */
typedef struct MPIDI_POSIX_flexlane_attach {
    MPL_atomic_uint64_t mask;
    char pad[MPIDU_SHM_CACHE_LINE_LEN - sizeof(MPL_atomic_uint64_t)];
} MPIDI_POSIX_flexlane_attach_t;

#define MPIDI_POSIX_FLEXLANE_SLAB_MAX 64
#define MPIDI_POSIX_FLEXLANE_SLAB_EPOCH(st) ((uint32_t) (st))
#define MPIDI_POSIX_FLEXLANE_SLAB_RECV(st) ((int) (((st) >> 32) & 0xffff) - 1)
#define MPIDI_POSIX_FLEXLANE_SLAB_SEND(st) ((int) (((st) >> 48) & 0xffff) - 1)
#define MPIDI_POSIX_FLEXLANE_SLAB_MAKE(s, r, e) \
    (((uint64_t) ((s) + 1) << 48) | ((uint64_t) ((r) + 1) << 32) | (uint64_t) (uint32_t) (e))
#define MPIDI_POSIX_FLEXLANE_SLAB_FREE(e) ((uint64_t) (uint32_t) (e))

/* the owner of a slab checks for its release every this many progress polls */
#define MPIDI_POSIX_FLEXLANE_OWNER_INTERVAL 32

/* one (src_vci, dst_vci) transport. The sender side is used under the src_vci lock, the
 * receiver side under the dst_vci lock. */
typedef struct MPIDI_POSIX_flexlane_transport {
    /* shared memory */
    char *lane_base;            /* lane (s -> r): lane_base + (s * local_size + r) * lane_bytes */
    MPIDI_POSIX_flexlane_cons_t *lane_cons;     /* [s * local_size + r] */
    uint8_t *db_base;           /* doorbell of r: db_base + r * db_stride, one byte per sender */
    MPIDI_POSIX_flexlane_slab_hdr_t *slab_hdr;  /* [slab_num] */
    char *slab_base;            /* slab j: slab_base + j * slab_bytes */
    MPIDI_POSIX_flexlane_attach_t *attach;      /* [receiver] */

    /* sender side, [receiver] */
    uint32_t *lane_tail;        /* next byte to write (virtual position) */
    uint32_t *lane_reclaim;     /* consumed position last read */
    uint32_t *next_seq;         /* sequence number of the next message */
    int8_t *my_slab;            /* slab held for that receiver, or -1 */
    /* sender side, slabs held */
    uint64_t slab_owned;
    unsigned owner_tick;
    uint32_t slab_tail[MPIDI_POSIX_FLEXLANE_SLAB_MAX];
    uint32_t slab_reclaim[MPIDI_POSIX_FLEXLANE_SLAB_MAX];
    uint32_t slab_epoch[MPIDI_POSIX_FLEXLANE_SLAB_MAX];
    int16_t slab_dst[MPIDI_POSIX_FLEXLANE_SLAB_MAX];
    unsigned slab_idle[MPIDI_POSIX_FLEXLANE_SLAB_MAX];

    /* receiver side, [sender] */
    uint32_t *lane_head;        /* next record to read (virtual position) */
    uint32_t *lane_pub;         /* position last published as consumed */
    uint32_t *expected;         /* sequence number of the next message to deliver */
    int16_t *pend_list;         /* senders whose doorbell rang and whose lane is not empty */
    uint8_t *pend_in;           /* [sender]: in pend_list */
    int pend_n;
    int rr;                     /* round-robin position (without the doorbell) */
    /* receiver side, slab sessions */
    int64_t slab_session[MPIDI_POSIX_FLEXLANE_SLAB_MAX];
    uint32_t slab_head[MPIDI_POSIX_FLEXLANE_SLAB_MAX];
    uint32_t slab_pub[MPIDI_POSIX_FLEXLANE_SLAB_MAX];
} MPIDI_POSIX_flexlane_transport_t;

/* peers a vci expects a reply from: a message sent with MPIDI_POSIX_EAGER_FLAG_EXPECT_REPLY adds
 * its receiver; a message received with MPIDI_POSIX_EAGER_FLAG_REPLY removes its sender. A peer
 * that does not fit in the list is still found through the doorbell. */
typedef struct MPIDI_POSIX_flexlane_expect {
    uint16_t *cnt;              /* [peer]: replies still expected */
    int16_t *list;              /* peers with cnt > 0, at most exp_max of them */
    int n;
} MPIDI_POSIX_flexlane_expect_t;

typedef struct MPIDI_POSIX_flexlane_global {
    int local_rank;
    int local_size;
    int max_vcis;

    /* layout of one transport's shared memory */
    size_t shm_size;
    unsigned lane_bytes;
    size_t cons_offset;
    unsigned db_stride;         /* local_size rounded up to 64 */
    size_t db_offset;
    int slab_num;
    unsigned slab_bytes;
    size_t slab_offset;
    size_t attach_offset;

    MPI_Aint lane_max_payload;  /* largest message in one lane record */
    MPI_Aint lane_max_seg;      /* largest pipeline segment in a lane (half the lane) */
    MPI_Aint slab_max_seg;      /* largest record in a slab (half the slab) */
    unsigned slab_idle_max;
    uint32_t cons_batch;
    bool db_on;
    int batch_size;
    bool expect_on;
    int exp_max;
    int demote;                 /* MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_DEMOTE */
    uint32_t demote_size;
    int poll_cache_size;
    int16_t *poll_cache;        /* local ranks with posted receives (a hint) */
    MPIDI_POSIX_flexlane_expect_t expect[MPIDI_CH4_MAX_VCIS];

    void *root_slab;
    void *all_vci_slab;
    MPIDI_POSIX_flexlane_transport_t *transports[MPIDI_CH4_MAX_VCIS][MPIDI_CH4_MAX_VCIS];
} MPIDI_POSIX_flexlane_global_t;

extern MPIDI_POSIX_flexlane_global_t MPIDI_POSIX_flexlane_global;

/* hot-path helpers called from several places in recv_begin; without always_inline the compiler
 * may leave some out of line in the progress loop */
#define MPIDI_POSIX_FLEXLANE_INLINE ATTRIBUTE((always_inline)) static inline

MPIDI_POSIX_FLEXLANE_INLINE MPIDI_POSIX_flexlane_transport_t
    * MPIDI_POSIX_flexlane_transport(int vci_src, int vci_dst)
{
    return MPIDI_POSIX_flexlane_global.transports[vci_src][vci_dst];
}

MPIDI_POSIX_FLEXLANE_INLINE MPIDI_POSIX_flexlane_rec_t *MPIDI_POSIX_flexlane_rec_at(char *base,
                                                                                    uint32_t size,
                                                                                    uint32_t pos)
{
    return (MPIDI_POSIX_flexlane_rec_t *) (base + (pos & (size - 1)));
}

/* what the sender knows has been consumed (0 if the counter is from an earlier session) */
MPIDI_POSIX_FLEXLANE_INLINE uint32_t MPIDI_POSIX_flexlane_consumed(MPIDI_POSIX_flexlane_cons_t * c,
                                                                   uint32_t epoch)
{
    uint64_t v = MPL_atomic_acquire_load_uint64(&c->consumed);
    return ((uint32_t) (v >> 32) == epoch) ? (uint32_t) v : 0;
}

MPIDI_POSIX_FLEXLANE_INLINE void MPIDI_POSIX_flexlane_expect_add(int vci, int peer)
{
    MPIDI_POSIX_flexlane_expect_t *e = &MPIDI_POSIX_flexlane_global.expect[vci];
    if (e->cnt[peer]++ == 0 && e->n < MPIDI_POSIX_flexlane_global.exp_max) {
        e->list[e->n++] = (int16_t) peer;
    }
}

MPIDI_POSIX_FLEXLANE_INLINE void MPIDI_POSIX_flexlane_expect_del(int vci, int peer)
{
    MPIDI_POSIX_flexlane_expect_t *e = &MPIDI_POSIX_flexlane_global.expect[vci];
    if (e->cnt[peer] == 0 || --e->cnt[peer] > 0) {
        return;
    }
    for (int i = 0; i < e->n; i++) {
        if (e->list[i] == peer) {
            e->list[i] = e->list[--e->n];
            break;
        }
    }
}

/* set and clear bits of a receiver's attach mask (slab claim and release only) */
static inline void MPIDI_POSIX_flexlane_mask_update(MPL_atomic_uint64_t * m, uint64_t or_bits,
                                                    uint64_t and_bits)
{
    uint64_t old = MPL_atomic_load_uint64(m);
    while (1) {
        uint64_t prev = MPL_atomic_cas_uint64(m, old, (old | or_bits) & and_bits);
        if (prev == old) {
            break;
        }
        old = prev;
    }
}

#endif /* POSIX_EAGER_FLEXLANE_TYPES_H_INCLUDED */
