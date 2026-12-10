/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef POSIX_EAGER_FLEXLANE_RECV_H_INCLUDED
#define POSIX_EAGER_FLEXLANE_RECV_H_INCLUDED

#include "flexlane_impl.h"

/* publish the consumed position of a lane or slab */
MPIDI_POSIX_FLEXLANE_INLINE void MPIDI_POSIX_flexlane_publish(MPIDI_POSIX_flexlane_cons_t * cons,
                                                              uint32_t * pub, uint32_t head,
                                                              uint32_t epoch)
{
    *pub = head;
    /* release: our reads of the records are done before the sender may reuse their space */
    MPL_atomic_release_store_uint64(&cons->consumed, MPIDI_POSIX_FLEXLANE_STAMP(epoch, head));
}

/* Take the record at the head of a byte ring from sender s if it is published (its stamp is the
 * one expected at the head in this epoch) and is the next message in sequence from s. SKIP
 * records are consumed on the way. */
MPIDI_POSIX_FLEXLANE_INLINE bool
MPIDI_POSIX_flexlane_read(MPIDI_POSIX_flexlane_transport_t * t, char *base, uint32_t size,
                          MPIDI_POSIX_flexlane_cons_t * cons, uint32_t * head, uint32_t * pub,
                          uint32_t epoch, int s, MPIDI_POSIX_eager_recv_transaction_t * transaction)
{
    while (1) {
        MPIDI_POSIX_flexlane_rec_t *rec = MPIDI_POSIX_flexlane_rec_at(base, size, *head);
        if (MPL_atomic_acquire_load_uint64(&rec->stamp) != MPIDI_POSIX_FLEXLANE_STAMP(epoch, *head)) {
            /* nothing more to read: publish what the batched commits held back */
            if (*pub != *head) {
                MPIDI_POSIX_flexlane_publish(cons, pub, *head, epoch);
            }
            return false;
        }
        /* The sender does not clear the slot at the head, so it may hold old bytes; a real
         * record also has a valid type and span, a SKIP reaches the end of the ring, and a
         * message record carries the expected seq (checked below). */
        uint32_t room = size - (*head & (size - 1));
        if (rec->span == 0 || (rec->span & (MPIDI_POSIX_FLEXLANE_SPAN_ALIGN - 1)) ||
            rec->span > room ||
            (rec->type == MPIDI_POSIX_FLEXLANE_REC_SKIP ? rec->span != room :
             (rec->type > MPIDI_POSIX_FLEXLANE_REC_DATA ||
              rec->span < MPIDI_POSIX_FLEXLANE_REC_HDR_SIZE + rec->len))) {
            return false;
        }
        if (rec->type == MPIDI_POSIX_FLEXLANE_REC_SKIP) {
            *head += rec->span;
            MPIDI_POSIX_flexlane_publish(cons, pub, *head, epoch);
            continue;
        }
        if (rec->seq != t->expected[s]) {
            /* an older message from s is in another ring; leave this record for later */
            if (*pub != *head) {
                MPIDI_POSIX_flexlane_publish(cons, pub, *head, epoch);
            }
            return false;
        }
        transaction->msg_hdr = (rec->type == MPIDI_POSIX_FLEXLANE_REC_HDR) ? &rec->am_header : NULL;
        transaction->payload = MPIDI_POSIX_FLEXLANE_REC_PAYLOAD(rec);
        transaction->payload_sz = rec->len;
        transaction->src_local_rank = s;
        transaction->transport.flexlane.transport = t;
        transaction->transport.flexlane.rec = rec;
        transaction->transport.flexlane.cons = cons;
        transaction->transport.flexlane.head = head;
        transaction->transport.flexlane.pub = pub;
        transaction->transport.flexlane.epoch = epoch;
        return true;
    }
}

/* the lane (src -> me) */
MPIDI_POSIX_FLEXLANE_INLINE bool
MPIDI_POSIX_flexlane_lane_take(MPIDI_POSIX_flexlane_transport_t * t, int src,
                               MPIDI_POSIX_eager_recv_transaction_t * transaction)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    size_t lane = (size_t) src * g->local_size + g->local_rank;
    return MPIDI_POSIX_flexlane_read(t, t->lane_base + lane * g->lane_bytes, g->lane_bytes,
                                     &t->lane_cons[lane], &t->lane_head[src], &t->lane_pub[src],
                                     MPIDI_POSIX_FLEXLANE_LANE_EPOCH, src, transaction);
}

/* whether the lane (src -> me) has a published record (or a SKIP) at my head */
MPIDI_POSIX_FLEXLANE_INLINE bool
MPIDI_POSIX_flexlane_lane_has_record(MPIDI_POSIX_flexlane_transport_t * t, int src)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    size_t lane = (size_t) src * g->local_size + g->local_rank;
    MPIDI_POSIX_flexlane_rec_t *rec =
        MPIDI_POSIX_flexlane_rec_at(t->lane_base + lane * g->lane_bytes, g->lane_bytes,
                                    t->lane_head[src]);
    return MPL_atomic_acquire_load_uint64(&rec->stamp) ==
        MPIDI_POSIX_FLEXLANE_STAMP(MPIDI_POSIX_FLEXLANE_LANE_EPOCH, t->lane_head[src]);
}

/* the lane from src on any transport into vci */
MPIDI_POSIX_FLEXLANE_INLINE bool
MPIDI_POSIX_flexlane_peer_take(int vci, int src, MPIDI_POSIX_eager_recv_transaction_t * transaction)
{
    for (int vci_src = 0; vci_src < MPIDI_POSIX_flexlane_global.max_vcis; vci_src++) {
        MPIDI_POSIX_flexlane_transport_t *t = MPIDI_POSIX_flexlane_transport(vci_src, vci);
        if (MPIDI_POSIX_flexlane_lane_take(t, src, transaction)) {
            transaction->src_vci = vci_src;
            return true;
        }
    }
    return false;
}

/* Doorbell: take a message from the lanes whose doorbell rang (the pending list); then scan the
 * doorbell bytes, clear the set ones, fence, and add their senders to the pending list. A sender
 * leaves the list once its lane is empty; a later record rings again. */
MPIDI_POSIX_FLEXLANE_INLINE bool
MPIDI_POSIX_flexlane_db_poll(MPIDI_POSIX_flexlane_transport_t * t,
                             MPIDI_POSIX_eager_recv_transaction_t * transaction)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < t->pend_n;) {
            int s = t->pend_list[i];
            if (MPIDI_POSIX_flexlane_lane_take(t, s, transaction)) {
                return true;
            }
            if (!MPIDI_POSIX_flexlane_lane_has_record(t, s)) {
                /* empty. A record that waits for an older message in a slab stays. */
                t->pend_in[s] = 0;
                t->pend_list[i] = t->pend_list[--t->pend_n];
                continue;
            }
            i++;
        }
        if (pass == 1) {
            break;
        }
        /* scan my doorbell, 8 senders at a time */
        uint8_t *db = t->db_base + (size_t) g->local_rank * g->db_stride;
        int found = 0;
        for (unsigned w = 0; w < g->db_stride; w += 8) {
            uint64_t v = __atomic_load_n((uint64_t *) (db + w), __ATOMIC_RELAXED);
            while (v) {
                int b = __builtin_ctzll(v) / 8;
                v &= ~((uint64_t) 0xff << (8 * b));
                int s = (int) w + b;
                __atomic_store_n(&db[s], 0, __ATOMIC_RELAXED);
                if (!t->pend_in[s]) {
                    t->pend_in[s] = 1;
                    t->pend_list[t->pend_n++] = (int16_t) s;
                }
                found++;
            }
        }
        if (!found) {
            break;
        }
        /* the clears must be visible before we look at the lanes: a record published before a
         * sender's doorbell store that our clear overwrote is then seen below */
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
    }
    return false;
}

/* slab j attached to me, only from sender src if src >= 0 */
MPIDI_POSIX_FLEXLANE_INLINE bool
MPIDI_POSIX_flexlane_slab_check(MPIDI_POSIX_flexlane_transport_t * t, int j, int src,
                                MPIDI_POSIX_eager_recv_transaction_t * transaction)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    /* the state changes only at claim and release, so this read normally hits the cache */
    uint64_t st = MPL_atomic_load_uint64(&t->slab_hdr[j].state);
    int s = MPIDI_POSIX_FLEXLANE_SLAB_SEND(st);
    if (s < 0 || MPIDI_POSIX_FLEXLANE_SLAB_RECV(st) != g->local_rank || (src >= 0 && s != src)) {
        return false;
    }
    uint32_t epoch = MPIDI_POSIX_FLEXLANE_SLAB_EPOCH(st);
    if (t->slab_session[j] != (int64_t) epoch) {
        /* a new session on this slab */
        t->slab_session[j] = epoch;
        t->slab_head[j] = 0;
        t->slab_pub[j] = 0;
    }
    return MPIDI_POSIX_flexlane_read(t, t->slab_base + (size_t) j * g->slab_bytes, g->slab_bytes,
                                     &t->slab_hdr[j].cons, &t->slab_head[j], &t->slab_pub[j],
                                     epoch, s, transaction);
}

MPIDI_POSIX_FLEXLANE_INLINE bool
MPIDI_POSIX_flexlane_slab_poll(MPIDI_POSIX_flexlane_transport_t * t, int src,
                               MPIDI_POSIX_eager_recv_transaction_t * transaction)
{
    uint64_t mask = MPL_atomic_load_uint64(&t->attach[MPIDI_POSIX_flexlane_global.local_rank].mask);
    while (mask) {
        int j = __builtin_ctzll(mask);
        mask &= mask - 1;
        if (MPIDI_POSIX_flexlane_slab_check(t, j, src, transaction)) {
            return true;
        }
    }
    return false;
}

/* sender side: release the slabs I hold whose records are all consumed and that stayed unused
 * for slab_idle_max of my polls */
static inline void MPIDI_POSIX_flexlane_owner_check(MPIDI_POSIX_flexlane_transport_t * t)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    uint64_t owned = t->slab_owned;
    while (owned) {
        int j = __builtin_ctzll(owned);
        owned &= owned - 1;
        t->slab_reclaim[j] = MPIDI_POSIX_flexlane_consumed(&t->slab_hdr[j].cons, t->slab_epoch[j]);
        if (t->slab_reclaim[j] != t->slab_tail[j]) {
            t->slab_idle[j] = 0;
            continue;
        }
        if ((t->slab_idle[j] += MPIDI_POSIX_FLEXLANE_OWNER_INTERVAL) < g->slab_idle_max) {
            continue;
        }
        int dst = t->slab_dst[j];
        MPIDI_POSIX_flexlane_mask_update(&t->attach[dst].mask, 0, ~((uint64_t) 1 << j));
        MPL_atomic_release_store_uint64(&t->slab_hdr[j].state,
                                        MPIDI_POSIX_FLEXLANE_SLAB_FREE(t->slab_epoch[j]));
        t->my_slab[dst] = -1;
        t->slab_owned &= ~((uint64_t) 1 << j);
    }
}

/* poll the transports into vci: the attached slabs, the lanes of peers we expect a reply from,
 * of senders with posted receives, then the doorbell (or a batch of lanes round robin) */
MPIDI_POSIX_FLEXLANE_INLINE bool
MPIDI_POSIX_flexlane_poll(int vci, MPIDI_POSIX_eager_recv_transaction_t * transaction)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    int max_vcis = g->max_vcis;

    if (g->slab_num) {
        for (int vci_src = 0; vci_src < max_vcis; vci_src++) {
            if (MPIDI_POSIX_flexlane_slab_poll(MPIDI_POSIX_flexlane_transport(vci_src, vci), -1,
                                               transaction)) {
                transaction->src_vci = vci_src;
                return true;
            }
        }
    }

    MPIDI_POSIX_flexlane_expect_t *e = &g->expect[vci];
    for (int i = 0; i < e->n; i++) {
        if (MPIDI_POSIX_flexlane_peer_take(vci, e->list[i], transaction)) {
            return true;
        }
    }

    for (int i = 0; i < g->poll_cache_size; i++) {
        int r = g->poll_cache[i];
        if (r != -1 && MPIDI_POSIX_flexlane_peer_take(vci, r, transaction)) {
            return true;
        }
    }

    for (int vci_src = 0; vci_src < max_vcis; vci_src++) {
        MPIDI_POSIX_flexlane_transport_t *t = MPIDI_POSIX_flexlane_transport(vci_src, vci);
        if (g->db_on) {
            if (MPIDI_POSIX_flexlane_db_poll(t, transaction)) {
                transaction->src_vci = vci_src;
                return true;
            }
        } else {
            for (int j = 0; j < g->batch_size; j++) {
                t->rr = (t->rr + 1) % g->local_size;
                if (MPIDI_POSIX_flexlane_lane_take(t, t->rr, transaction)) {
                    transaction->src_vci = vci_src;
                    return true;
                }
            }
        }
    }
    return false;
}

MPL_STATIC_INLINE_PREFIX int
MPIDI_POSIX_eager_recv_begin(int vci, MPIDI_POSIX_eager_recv_transaction_t * transaction)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    int ret = MPIDI_POSIX_NOK;

    MPIR_FUNC_ENTER;

    /* the slabs this vci holds as a sender; not on every poll, the check reads lines the
     * receivers write */
    for (int vci_dst = 0; vci_dst < g->max_vcis; vci_dst++) {
        MPIDI_POSIX_flexlane_transport_t *t = MPIDI_POSIX_flexlane_transport(vci, vci_dst);
        if (unlikely(t->slab_owned) && ++t->owner_tick >= MPIDI_POSIX_FLEXLANE_OWNER_INTERVAL) {
            t->owner_tick = 0;
            MPIDI_POSIX_flexlane_owner_check(t);
        }
    }

    if (MPIDI_POSIX_flexlane_poll(vci, transaction)) {
        transaction->dst_vci = vci;
        ret = MPIDI_POSIX_OK;
    }

    MPIR_FUNC_EXIT;
    return ret;
}

MPL_STATIC_INLINE_PREFIX void
MPIDI_POSIX_eager_recv_memcpy(MPIDI_POSIX_eager_recv_transaction_t * transaction,
                              void *dst, const void *src, size_t size)
{
    MPIR_Typerep_copy(dst, src, size, MPIR_TYPEREP_FLAG_NONE);
}

MPL_STATIC_INLINE_PREFIX void
MPIDI_POSIX_eager_recv_commit(MPIDI_POSIX_eager_recv_transaction_t * transaction)
{
    MPIDI_POSIX_flexlane_transport_t *t = transaction->transport.flexlane.transport;
    MPIDI_POSIX_flexlane_rec_t *rec = transaction->transport.flexlane.rec;
    uint32_t *head = transaction->transport.flexlane.head;
    uint32_t *pub = transaction->transport.flexlane.pub;
    int s = transaction->src_local_rank;

    MPIR_FUNC_ENTER;

    if (rec->flags & MPIDI_POSIX_EAGER_FLAG_REPLY) {
        MPIDI_POSIX_flexlane_expect_del(transaction->dst_vci, s);
    }
    *head += rec->span;
    /* publish the consumed position once cons_batch bytes are held back; the rest is published
     * when the ring is found empty */
    if (*head - *pub >= MPIDI_POSIX_flexlane_global.cons_batch) {
        MPIDI_POSIX_flexlane_publish(transaction->transport.flexlane.cons, pub, *head,
                                     transaction->transport.flexlane.epoch);
    }
    t->expected[s]++;

    MPIR_FUNC_EXIT;
}

/* The hooks keep a few local ranks with posted receives, whose lanes are polled early. They
 * are called outside the vci lock, so the list is only a hint. */
MPL_STATIC_INLINE_PREFIX void MPIDI_POSIX_eager_recv_posted_hook(int grank)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    if (grank >= 0) {
        int local_rank = MPIDI_SHM_global.local_ranks[grank];
        for (int i = 0; i < g->poll_cache_size; i++) {
            if (g->poll_cache[i] == -1) {
                g->poll_cache[i] = (int16_t) local_rank;
                break;
            } else if (g->poll_cache[i] == local_rank) {
                break;
            }
        }
    }
}

MPL_STATIC_INLINE_PREFIX void MPIDI_POSIX_eager_recv_completed_hook(int grank)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    if (grank >= 0) {
        int local_rank = MPIDI_SHM_global.local_ranks[grank];
        for (int i = 0; i < g->poll_cache_size; i++) {
            if (g->poll_cache[i] == local_rank) {
                g->poll_cache[i] = -1;
                break;
            }
        }
    }
}

#endif /* POSIX_EAGER_FLEXLANE_RECV_H_INCLUDED */
