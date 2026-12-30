/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef POSIX_EAGER_FLEXLANE_SEND_H_INCLUDED
#define POSIX_EAGER_FLEXLANE_SEND_H_INCLUDED

#include "flexlane_impl.h"

/* a message sent in one piece must fit a lane record, so that it always makes progress through
 * the lane; larger messages are pipelined */
MPL_STATIC_INLINE_PREFIX size_t MPIDI_POSIX_eager_payload_limit(void)
{
    return (size_t) MPIDI_POSIX_flexlane_global.lane_max_payload;
}

MPL_STATIC_INLINE_PREFIX size_t MPIDI_POSIX_eager_eager_limit(void)
{
    return MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_EAGER_LIMIT;
}

#define MPIDI_POSIX_FLEXLANE_SENT 0
#define MPIDI_POSIX_FLEXLANE_TOO_BIG 1
#define MPIDI_POSIX_FLEXLANE_FULL 2

/* a message, or a later segment of a pipelined one, to send. whole: the posix layer sends it in
 * one piece, so it cannot be cut. */
typedef struct MPIDI_POSIX_flexlane_msg {
    int dst;
    int flags;
    bool whole;
    MPI_Aint hdr_sz;            /* am header, rounded to MAX_ALIGNMENT (0 for a later segment) */
    MPI_Aint data_left;
    MPIDI_POSIX_am_header_t *msg_hdr;
    const void *am_hdr;
    MPI_Aint am_hdr_sz;
    const void *buf;
    MPI_Aint count;
    MPI_Datatype datatype;
    MPI_Aint offset;
    MPI_Aint *bytes_sent;
} MPIDI_POSIX_flexlane_msg_t;

/* Push a record line out of my private caches to the shared L3 after publishing it, so that the
 * receiver reads it from L3 rather than snooping my core. A hint: no effect on correctness, and a
 * NOP on x86 processors without CLDEMOTE. */
MPIDI_POSIX_FLEXLANE_INLINE void MPIDI_POSIX_flexlane_demote(const char *rec, uint32_t span)
{
#if defined(__x86_64__)
    for (uint32_t o = 0; o < span; o += MPIDI_POSIX_FLEXLANE_SPAN_ALIGN) {
        __asm__ __volatile__("cldemote (%0)"::"r"(rec + o):"memory");
    }
#endif
}

/* Whether to demote the record about to be written at position pos with up to bytes bytes, as
 * MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_DEMOTE says. Demoting helps a receiver that waits for the record
 * and slows a sender that streams; with auto, a large record is demoted only when the receiver
 * has (almost) caught up. Checked before writing: a large record takes long enough to write that
 * the receiver of a stream catches up in the meantime. */
MPIDI_POSIX_FLEXLANE_INLINE bool MPIDI_POSIX_flexlane_want_demote(MPIDI_POSIX_flexlane_cons_t *
                                                                  cons, uint32_t epoch,
                                                                  uint32_t pos, MPI_Aint bytes)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    switch (g->demote) {
        case MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_DEMOTE_never:
            return false;
        case MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_DEMOTE_always:
            return true;
        default:
            return bytes <= g->demote_size ||
                pos - MPIDI_POSIX_flexlane_consumed(cons, epoch) <= g->demote_size;
    }
}

/* write the message as one record into a byte ring (lane or slab). max_payload: largest record
 * payload; min_data: smallest data chunk worth a pipeline segment. */
MPIDI_POSIX_FLEXLANE_INLINE int MPIDI_POSIX_flexlane_write(MPIDI_POSIX_flexlane_transport_t * t,
                                                           char *base, uint32_t size,
                                                           MPIDI_POSIX_flexlane_cons_t * cons,
                                                           uint32_t * tail, uint32_t * reclaim,
                                                           uint32_t epoch, MPI_Aint max_payload,
                                                           MPI_Aint min_data,
                                                           MPIDI_POSIX_flexlane_msg_t * m)
{
    const uint32_t sa = MPIDI_POSIX_FLEXLANE_SPAN_ALIGN;
    const MPI_Aint rh = MPIDI_POSIX_FLEXLANE_REC_HDR_SIZE;
    MPI_Aint want = m->hdr_sz + m->data_left;
    MPI_Aint need = want;
    if (!m->whole) {
        /* never ask for more than a record can hold, or a segment that must go through the lane
         * would wait forever */
        MPI_Aint chunk = MPL_MIN(min_data, max_payload - m->hdr_sz);
        need = m->hdr_sz + MPL_MIN(m->data_left, MPL_MAX(chunk, 1));
    }
    if (need > max_payload) {
        return MPIDI_POSIX_FLEXLANE_TOO_BIG;
    }
    want = MPL_MIN(want, max_payload);
    const bool demote = MPIDI_POSIX_flexlane_want_demote(cons, epoch, *tail, rh + want);

    uint32_t free_bytes = size - (*tail - *reclaim);
    uint32_t phys = *tail & (size - 1);
    uint32_t contig = size - phys;
    uint32_t need_span = (uint32_t) MPL_ROUND_UP_ALIGN(rh + need, sa);
    uint32_t want_span = (uint32_t) MPL_ROUND_UP_ALIGN(rh + want, sa);
    /* read the receiver's consumed counter only when the known free space is short */
    if (free_bytes < ((want_span <= contig) ? want_span : contig + want_span)) {
        *reclaim = MPIDI_POSIX_flexlane_consumed(cons, epoch);
        free_bytes = size - (*tail - *reclaim);
    }
    if (need_span > contig) {
        /* wrap: a SKIP record to the end of the ring, then start over at 0 */
        if (contig + need_span > free_bytes) {
            return MPIDI_POSIX_FLEXLANE_FULL;
        }
        MPIDI_POSIX_flexlane_rec_t *skip = MPIDI_POSIX_flexlane_rec_at(base, size, *tail);
        skip->type = MPIDI_POSIX_FLEXLANE_REC_SKIP;
        skip->span = contig;
        MPL_atomic_release_store_uint64(&skip->stamp, MPIDI_POSIX_FLEXLANE_STAMP(epoch, *tail));
        *tail += contig;
        free_bytes -= contig;
        contig = size;
    }
    MPI_Aint room = (MPI_Aint) (MPL_MIN(contig, free_bytes) & ~(sa - 1)) - rh;
    if (room < need) {
        return MPIDI_POSIX_FLEXLANE_FULL;
    }
    MPI_Aint cap = MPL_MIN(room, want);

    MPIDI_POSIX_flexlane_rec_t *rec = MPIDI_POSIX_flexlane_rec_at(base, size, *tail);
    char *payload = MPIDI_POSIX_FLEXLANE_REC_PAYLOAD(rec);
    if (m->am_hdr && rh + m->hdr_sz >= MPIDI_POSIX_FLEXLANE_SPAN_ALIGN) {
        /* Write line 0 of the record last, in one burst: the receiver polls it for the stamp,
         * and a line 0 written first and finished last can be taken by the receiver in between,
         * which makes the sender fetch it again. Line 0 (record header and the start of the am
         * header) is built locally; the rest of the am header and the data go to lines 1.. first;
         * then line 0 except the stamp; then the stamp. */
        union {
            MPIDI_POSIX_flexlane_rec_t r;
            char b[MPIDI_POSIX_FLEXLANE_SPAN_ALIGN];
        } l0 __attribute__ ((aligned(MPIDI_POSIX_FLEXLANE_SPAN_ALIGN)));
        const MPI_Aint first = MPIDI_POSIX_FLEXLANE_SPAN_ALIGN - rh;    /* am header bytes in line 0 */
        l0.r.type = MPIDI_POSIX_FLEXLANE_REC_HDR;
        l0.r.pad = 0;
        l0.r.am_header = *m->msg_hdr;
        l0.r.am_header.am_hdr_sz = m->hdr_sz;
        if (m->am_hdr_sz <= first) {
            memcpy(l0.b + rh, m->am_hdr, m->am_hdr_sz);
        } else {
            memcpy(l0.b + rh, m->am_hdr, first);
            memcpy((char *) rec + MPIDI_POSIX_FLEXLANE_SPAN_ALIGN, (const char *) m->am_hdr + first,
                   m->am_hdr_sz - first);
        }
        MPI_Aint packed = 0;
        /* bytes_sent is NULL for a header-only message (see posix_am.h) */
        if (m->bytes_sent) {
            MPIR_Typerep_pack(m->buf, m->count, m->datatype, m->offset, payload + m->hdr_sz,
                              cap - m->hdr_sz, &packed, MPIR_TYPEREP_FLAG_NONE);
            *m->bytes_sent = packed;
        }
        l0.r.len = (uint32_t) (m->hdr_sz + packed);
        l0.r.seq = t->next_seq[m->dst]++;
        l0.r.flags = (uint16_t) m->flags;
        l0.r.span = (uint32_t) MPL_ROUND_UP_ALIGN(rh + l0.r.len, sa);
        memcpy((char *) rec + sizeof(rec->stamp), l0.b + sizeof(rec->stamp),
               MPIDI_POSIX_FLEXLANE_SPAN_ALIGN - sizeof(rec->stamp));
        MPL_atomic_release_store_uint64(&rec->stamp, MPIDI_POSIX_FLEXLANE_STAMP(epoch, *tail));
        if (demote) {
            MPIDI_POSIX_flexlane_demote((const char *) rec, l0.r.span);
        }
        *tail += l0.r.span;
        return MPIDI_POSIX_FLEXLANE_SENT;
    }
    if (m->am_hdr) {
        rec->type = MPIDI_POSIX_FLEXLANE_REC_HDR;
        rec->am_header = *m->msg_hdr;
        rec->am_header.am_hdr_sz = m->hdr_sz;
        MPIR_Typerep_copy(payload, m->am_hdr, m->am_hdr_sz, MPIR_TYPEREP_FLAG_NONE);
    } else {
        rec->type = MPIDI_POSIX_FLEXLANE_REC_DATA;
    }
    MPI_Aint packed = 0;
    /* bytes_sent is NULL for a header-only message (see posix_am.h) */
    if (m->bytes_sent) {
        MPIR_Typerep_pack(m->buf, m->count, m->datatype, m->offset, payload + m->hdr_sz,
                          cap - m->hdr_sz, &packed, MPIR_TYPEREP_FLAG_NONE);
        *m->bytes_sent = packed;
    }
    rec->len = (uint32_t) (m->hdr_sz + packed);
    rec->seq = t->next_seq[m->dst]++;
    rec->flags = (uint16_t) m->flags;
    rec->span = (uint32_t) MPL_ROUND_UP_ALIGN(rh + rec->len, sa);
    uint32_t span = rec->span;
    MPL_atomic_release_store_uint64(&rec->stamp, MPIDI_POSIX_FLEXLANE_STAMP(epoch, *tail));
    if (demote) {
        MPIDI_POSIX_flexlane_demote((const char *) rec, span);
    }
    *tail += span;
    return MPIDI_POSIX_FLEXLANE_SENT;
}

/* the lane (me -> dst) */
MPIDI_POSIX_FLEXLANE_INLINE int MPIDI_POSIX_flexlane_lane_send(MPIDI_POSIX_flexlane_transport_t *
                                                               t, MPIDI_POSIX_flexlane_msg_t * m,
                                                               MPI_Aint max_payload)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    size_t lane = (size_t) g->local_rank * g->local_size + m->dst;
    int rc = MPIDI_POSIX_flexlane_write(t, t->lane_base + lane * g->lane_bytes, g->lane_bytes,
                                        &t->lane_cons[lane], &t->lane_tail[m->dst],
                                        &t->lane_reclaim[m->dst],
                                        MPIDI_POSIX_FLEXLANE_LANE_EPOCH, max_payload,
                                        MPIDI_POSIX_FLEXLANE_LANE_MIN_CHUNK, m);
    if (rc == MPIDI_POSIX_FLEXLANE_SENT && g->db_on) {
        /* ring the receiver's doorbell, after the record's stamp. MPL has no byte atomics. */
        __atomic_store_n(&t->db_base[(size_t) m->dst * g->db_stride + g->local_rank], 1,
                         __ATOMIC_RELEASE);
    }
    return rc;
}

/* claim a free slab for dst; returns its index or -1 */
static inline int MPIDI_POSIX_flexlane_slab_claim(MPIDI_POSIX_flexlane_transport_t * t, int dst)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    int me = g->local_rank;
    /* start with the slabs first-touched by processes near me (same NUMA node, usually) */
    int start = (int) ((size_t) me * g->slab_num / g->local_size);
    for (int i = 0; i < g->slab_num; i++) {
        int j = (start + i) % g->slab_num;
        MPL_atomic_uint64_t *state = &t->slab_hdr[j].state;
        uint64_t st = MPL_atomic_load_uint64(state);
        if (MPIDI_POSIX_FLEXLANE_SLAB_SEND(st) >= 0) {
            continue;
        }
        uint32_t epoch = MPIDI_POSIX_FLEXLANE_SLAB_EPOCH(st) + 1;
        if (epoch <= MPIDI_POSIX_FLEXLANE_LANE_EPOCH) {
            epoch = MPIDI_POSIX_FLEXLANE_LANE_EPOCH + 1;        /* 0 never stamps a record */
        }
        if (MPL_atomic_cas_uint64(state, st, MPIDI_POSIX_FLEXLANE_SLAB_MAKE(me, dst, epoch)) == st) {
            /* attach before the first record */
            MPIDI_POSIX_flexlane_mask_update(&t->attach[dst].mask, (uint64_t) 1 << j,
                                             ~(uint64_t) 0);
            t->my_slab[dst] = (int8_t) j;
            t->slab_owned |= (uint64_t) 1 << j;
            t->slab_tail[j] = 0;
            t->slab_reclaim[j] = 0;
            t->slab_epoch[j] = epoch;
            t->slab_dst[j] = (int16_t) dst;
            t->slab_idle[j] = 0;
            return j;
        }
    }
    return -1;
}

/* the slab held for dst (claim one if needed) */
MPIDI_POSIX_FLEXLANE_INLINE int MPIDI_POSIX_flexlane_slab_send(MPIDI_POSIX_flexlane_transport_t *
                                                               t, MPIDI_POSIX_flexlane_msg_t * m)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    int j = t->my_slab[m->dst];
    if (j < 0) {
        j = MPIDI_POSIX_flexlane_slab_claim(t, m->dst);
        if (j < 0) {
            return MPIDI_POSIX_FLEXLANE_FULL;
        }
    }
    int rc = MPIDI_POSIX_flexlane_write(t, t->slab_base + (size_t) j * g->slab_bytes,
                                        g->slab_bytes, &t->slab_hdr[j].cons, &t->slab_tail[j],
                                        &t->slab_reclaim[j], t->slab_epoch[j], g->slab_max_seg,
                                        MPIDI_POSIX_FLEXLANE_SLAB_MIN_CHUNK, m);
    if (rc == MPIDI_POSIX_FLEXLANE_SENT) {
        t->slab_idle[j] = 0;
    }
    return rc;
}

/* Send the next chunk of a message. A message that fits a lane record goes to the lane, then to
 * the slab; a larger message or a later segment goes to the slab, then to the lane, cut to fit.
 * If neither has room, return MPIDI_POSIX_NOK and the caller retries later.
 *
 * grank   - The global rank of the receiving process.
 * msg_hdr, am_hdr, am_hdr_sz - The headers of the first chunk (NULL for a later chunk).
 * buf, count, datatype, offset - The data and the current offset.
 * bytes_sent - Output, the data bytes sent; NULL for a header-only message.
 * flags   - MPIDI_POSIX_EAGER_FLAG_xxx
 */
MPL_STATIC_INLINE_PREFIX int
MPIDI_POSIX_eager_send(int grank, MPIDI_POSIX_am_header_t * msg_hdr, const void *am_hdr,
                       MPI_Aint am_hdr_sz, const void *buf, MPI_Aint count, MPI_Datatype datatype,
                       MPI_Aint offset, int src_vci, int dst_vci, MPI_Aint * bytes_sent, int flags)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    MPIDI_POSIX_flexlane_transport_t *t = MPIDI_POSIX_flexlane_transport(src_vci, dst_vci);
    int ret = MPIDI_POSIX_OK;

    MPIR_FUNC_ENTER;

    MPIDI_POSIX_flexlane_msg_t m;
    m.dst = MPIDI_SHM_global.local_ranks[grank];
    m.flags = flags;
    m.hdr_sz = am_hdr ? MPL_ROUND_UP_ALIGN(am_hdr_sz, MAX_ALIGNMENT) : 0;
    m.data_left = 0;
    if (bytes_sent) {
        MPIDI_Datatype_check_size(datatype, count, m.data_left);
        m.data_left -= offset;
    }
    m.whole = am_hdr && m.hdr_sz + m.data_left <= g->lane_max_payload;
    m.msg_hdr = msg_hdr;
    m.am_hdr = am_hdr;
    m.am_hdr_sz = am_hdr_sz;
    m.buf = buf;
    m.count = count;
    m.datatype = datatype;
    m.offset = offset;
    m.bytes_sent = bytes_sent;

    int rc;
    if (m.whole) {
        rc = MPIDI_POSIX_flexlane_lane_send(t, &m, g->lane_max_payload);
        if (rc != MPIDI_POSIX_FLEXLANE_SENT && g->slab_num) {
            rc = MPIDI_POSIX_flexlane_slab_send(t, &m);
        }
    } else {
        /* the lane takes as much as fits, up to half the lane */
        rc = g->slab_num ? MPIDI_POSIX_flexlane_slab_send(t, &m) : MPIDI_POSIX_FLEXLANE_FULL;
        if (rc != MPIDI_POSIX_FLEXLANE_SENT) {
            rc = MPIDI_POSIX_flexlane_lane_send(t, &m, g->lane_max_seg);
        }
    }

    if (rc != MPIDI_POSIX_FLEXLANE_SENT) {
        ret = MPIDI_POSIX_NOK;
    } else if ((flags & MPIDI_POSIX_EAGER_FLAG_EXPECT_REPLY) && g->expect_on) {
        MPIDI_POSIX_flexlane_expect_add(src_vci, m.dst);
    }

    MPIR_FUNC_EXIT;
    return ret;
}

#endif /* POSIX_EAGER_FLEXLANE_SEND_H_INCLUDED */
