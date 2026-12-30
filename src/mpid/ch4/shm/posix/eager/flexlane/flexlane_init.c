/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "flexlane_noinline.h"

/*
=== BEGIN_MPI_T_CVAR_INFO_BLOCK ===

cvars:
    - name        : MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_LANE_SIZE
      category    : CH4
      type        : int
      default     : 8192
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Size in bytes of the lane of each ordered pair of local processes (a power of two, at
        least 4096).

    - name        : MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_LANE_MAX_MSG
      category    : CH4
      type        : int
      default     : 1024
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Largest message (am header and data) sent in one piece, as one lane record; capped at
        half the lane. Larger messages are pipelined through a slab or the lane.

    - name        : MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_EAGER_LIMIT
      category    : CH4
      type        : int
      default     : 8192
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Largest message (am header and data) sent eagerly; larger messages use rendezvous.

    - name        : MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_SLAB_NUM
      category    : CH4
      type        : int
      default     : 32
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Number of slabs shared by all processes on the node (at most 64, 0 disables them). A
        sender claims a slab for one receiver for messages larger than a lane record.

    - name        : MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_SLAB_SIZE
      category    : CH4
      type        : int
      default     : 524288
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Size of a slab in bytes (a power of two, at least 32768).

    - name        : MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_SLAB_IDLE_POLLS
      category    : CH4
      type        : int
      default     : 100
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        The owner of a slab releases it after this many of its own progress polls in which all
        its records were consumed.

    - name        : MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_CONS_BATCH
      category    : CH4
      type        : int
      default     : 4096
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        The receiver publishes its consumed position of a lane or slab after this many bytes of
        records (0: after every record), and whenever it finds the lane or slab empty.

    - name        : MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_DOORBELL
      category    : CH4
      type        : boolean
      default     : true
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        A sender sets its byte in the receiver's doorbell after writing a lane record; the
        receiver drains the lanes whose doorbell rang. Without it, the receiver polls a few
        lanes round robin on every progress call.

    - name        : MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_BATCH_SIZE
      category    : CH4
      type        : int
      default     : 4
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Without the doorbell, the number of lanes polled round robin per progress call.

    - name        : MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_POLL_CACHE_SIZE
      category    : CH4
      type        : int
      default     : 3
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Number of senders with posted receives whose lanes are polled first.

    - name        : MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_EXPECT_REPLY
      category    : CH4
      type        : boolean
      default     : true
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        After sending a message that expects a reply (rendezvous RTS, synchronous send), poll
        the lane of that peer first until the reply arrives.

    - name        : MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_EXPECT_SIZE
      category    : CH4
      type        : int
      default     : 8
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Maximum number of peers with expected replies whose lanes are polled first.

    - name        : MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_DEMOTE
      category    : CH4
      type        : enum
      default     : auto
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : |-
        Whether a sender demotes the lines of a record to the shared L3 after publishing it
        (cldemote, x86), so that the receiver reads them there instead of from the sender's core.
        It lowers latency, but costs the sender time per line, which lowers the bandwidth of a
        streaming sender.
        auto   - demote records up to MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_DEMOTE_SIZE bytes, and larger
                 records only when the receiver has at most that many bytes left to consume
        always - demote every record
        never  - demote no record

    - name        : MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_DEMOTE_SIZE
      category    : CH4
      type        : int
      default     : 1024
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Size in bytes for MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_DEMOTE=auto: the largest record that is
        always demoted, and the most unconsumed bytes ahead of a larger record that is demoted.

=== END_MPI_T_CVAR_INFO_BLOCK ===
*/

MPIDI_POSIX_flexlane_global_t MPIDI_POSIX_flexlane_global;

/* compute the layout of one transport's shared memory, once */
static void set_layout(int local_size)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    if (g->shm_size) {
        return;
    }

    g->lane_bytes = MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_LANE_SIZE;
    MPIR_Assertp(g->lane_bytes >= 4096 && MPL_is_pof2(g->lane_bytes));
    g->lane_max_seg = (MPI_Aint) g->lane_bytes / 2 - MPIDI_POSIX_FLEXLANE_REC_HDR_SIZE;
    g->lane_max_payload = MPL_MIN((MPI_Aint) MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_LANE_MAX_MSG,
                                  g->lane_max_seg);
    g->slab_num = MPL_MIN(MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_SLAB_NUM, MPIDI_POSIX_FLEXLANE_SLAB_MAX);
    g->slab_num = MPL_MAX(g->slab_num, 0);
    g->slab_bytes = MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_SLAB_SIZE;
    g->slab_max_seg = (MPI_Aint) g->slab_bytes / 2 - MPIDI_POSIX_FLEXLANE_REC_HDR_SIZE;
    g->db_stride = MPL_ROUND_UP_ALIGN(local_size, 64);

    /* lanes | consumed counters | doorbells | slab headers | slabs | attach masks */
    size_t size = (size_t) local_size * local_size * g->lane_bytes;
    g->cons_offset = size;
    size += (size_t) local_size *local_size * sizeof(MPIDI_POSIX_flexlane_cons_t);
    g->db_offset = size;
    size += (size_t) local_size *g->db_stride;
    if (g->slab_num > 0) {
        MPIR_Assertp(g->slab_bytes >= 32768 && MPL_is_pof2(g->slab_bytes));
        size = MPL_ROUND_UP_ALIGN(size, 4096);
        g->slab_offset = size;
        size += (size_t) g->slab_num * sizeof(MPIDI_POSIX_flexlane_slab_hdr_t);
        size = MPL_ROUND_UP_ALIGN(size, 4096);
        size += (size_t) g->slab_num * g->slab_bytes;
        g->attach_offset = size;
        size += (size_t) local_size *sizeof(MPIDI_POSIX_flexlane_attach_t);
    }
    g->shm_size = MPL_ROUND_UP_ALIGN(size, 4096);
}

static int init_transport(void *slab, int vci_src, int vci_dst)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    int rank = g->local_rank;
    int size = g->local_size;

    MPIDI_POSIX_flexlane_transport_t *t = MPL_calloc(1, sizeof(*t), MPL_MEM_SHM);
    MPIR_ERR_CHKANDJUMP(!t, mpi_errno, MPI_ERR_OTHER, "**nomem");
    g->transports[vci_src][vci_dst] = t;

    t->lane_base = (char *) slab;
    t->lane_cons = (void *) ((char *) slab + g->cons_offset);
    t->db_base = (uint8_t *) slab + g->db_offset;

    t->lane_tail = MPL_calloc(size, sizeof(uint32_t), MPL_MEM_SHM);
    t->lane_reclaim = MPL_calloc(size, sizeof(uint32_t), MPL_MEM_SHM);
    t->next_seq = MPL_calloc(size, sizeof(uint32_t), MPL_MEM_SHM);
    t->my_slab = MPL_malloc(size, MPL_MEM_SHM);
    t->lane_head = MPL_calloc(size, sizeof(uint32_t), MPL_MEM_SHM);
    t->lane_pub = MPL_calloc(size, sizeof(uint32_t), MPL_MEM_SHM);
    t->expected = MPL_calloc(size, sizeof(uint32_t), MPL_MEM_SHM);
    t->pend_list = MPL_malloc(sizeof(int16_t) * size, MPL_MEM_SHM);
    t->pend_in = MPL_calloc(size, 1, MPL_MEM_SHM);
    MPIR_ERR_CHKANDJUMP(!t->lane_tail || !t->lane_reclaim || !t->next_seq || !t->my_slab ||
                        !t->lane_head || !t->lane_pub || !t->expected || !t->pend_list ||
                        !t->pend_in, mpi_errno, MPI_ERR_OTHER, "**nomem");
    memset(t->my_slab, -1, size);
    for (int j = 0; j < MPIDI_POSIX_FLEXLANE_SLAB_MAX; j++) {
        t->slab_session[j] = -1;
    }

    /* First touch, so that each page sits on the NUMA node of the process that writes it: my
     * outgoing lanes, the consumed counters of my incoming lanes, my doorbell, my attach mask,
     * and my share of the slabs. */
    memset(t->lane_base + (size_t) rank * size * g->lane_bytes, 0, (size_t) size * g->lane_bytes);
    for (int i = 0; i < size; i++) {
        memset(&t->lane_cons[(size_t) i * size + rank], 0, sizeof(MPIDI_POSIX_flexlane_cons_t));
    }
    memset(t->db_base + (size_t) rank * g->db_stride, 0, g->db_stride);
    if (g->slab_num > 0) {
        char *p = (char *) slab + g->slab_offset;
        t->slab_hdr = (void *) p;
        p += (size_t) g->slab_num * sizeof(MPIDI_POSIX_flexlane_slab_hdr_t);
        t->slab_base = (char *) slab + MPL_ROUND_UP_ALIGN((size_t) (p - (char *) slab), 4096);
        t->attach = (void *) ((char *) slab + g->attach_offset);
        for (int j = 0; j < g->slab_num; j++) {
            if ((int) ((size_t) j * size / g->slab_num) == rank) {
                memset(&t->slab_hdr[j], 0, sizeof(MPIDI_POSIX_flexlane_slab_hdr_t));
                memset(t->slab_base + (size_t) j * g->slab_bytes, 0, g->slab_bytes);
            }
        }
        memset(&t->attach[rank], 0, sizeof(MPIDI_POSIX_flexlane_attach_t));
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static void free_transport(int vci_src, int vci_dst)
{
    MPIDI_POSIX_flexlane_transport_t *t = MPIDI_POSIX_flexlane_global.transports[vci_src][vci_dst];
    if (t) {
        MPL_free(t->lane_tail);
        MPL_free(t->lane_reclaim);
        MPL_free(t->next_seq);
        MPL_free(t->my_slab);
        MPL_free(t->lane_head);
        MPL_free(t->lane_pub);
        MPL_free(t->expected);
        MPL_free(t->pend_list);
        MPL_free(t->pend_in);
        MPL_free(t);
        MPIDI_POSIX_flexlane_global.transports[vci_src][vci_dst] = NULL;
    }
}

static int init_expect(int vci)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;
    MPIDI_POSIX_flexlane_expect_t *e = &g->expect[vci];

    e->cnt = MPL_calloc(g->local_size, sizeof(uint16_t), MPL_MEM_SHM);
    e->list = MPL_malloc(sizeof(int16_t) * MPL_MAX(g->exp_max, 1), MPL_MEM_SHM);
    MPIR_ERR_CHKANDJUMP(!e->cnt || !e->list, mpi_errno, MPI_ERR_OTHER, "**nomem");
    e->n = 0;

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPI_Aint MPIDI_POSIX_flexlane_shm_size(int local_size)
{
    set_layout(local_size);
    return (MPI_Aint) MPIDI_POSIX_flexlane_global.shm_size;
}

MPI_Aint MPIDI_POSIX_flexlane_shm_vci_size(int local_size, int max_vci)
{
    set_layout(local_size);
    return (MPI_Aint) (MPIDI_POSIX_flexlane_global.shm_size * max_vci * max_vci);
}

int MPIDI_POSIX_flexlane_init(void *slab, int rank, int size)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;

    MPIR_FUNC_ENTER;

    /* ranks are kept in int16_t lists and 16-bit fields of the slab state */
    MPIR_Assertp(size < INT16_MAX);

    set_layout(size);
    g->local_rank = rank;
    g->local_size = size;
    g->max_vcis = 1;
    g->slab_idle_max = MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_SLAB_IDLE_POLLS;
    g->cons_batch = MPL_MAX(MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_CONS_BATCH, 0);
    g->db_on = MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_DOORBELL;
    g->batch_size = MPL_MAX(MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_BATCH_SIZE, 1);
    g->expect_on = MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_EXPECT_REPLY;
    g->exp_max = MPL_MIN(MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_EXPECT_SIZE, size);
    g->demote = MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_DEMOTE;
    g->demote_size = (uint32_t) MPL_MAX(MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_DEMOTE_SIZE, 0);
    g->poll_cache_size = MPL_MAX(MPIR_CVAR_CH4_SHM_POSIX_FLEXLANE_POLL_CACHE_SIZE, 0);
    g->poll_cache = MPL_malloc(sizeof(int16_t) * MPL_MAX(g->poll_cache_size, 1), MPL_MEM_SHM);
    MPIR_ERR_CHKANDJUMP(!g->poll_cache, mpi_errno, MPI_ERR_OTHER, "**nomem");
    for (int i = 0; i < g->poll_cache_size; i++) {
        g->poll_cache[i] = -1;
    }

    g->root_slab = slab;
    mpi_errno = init_transport(slab, 0, 0);
    MPIR_ERR_CHECK(mpi_errno);
    mpi_errno = init_expect(0);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_POSIX_flexlane_set_vcis(void *slab, MPIR_Comm * comm, int max_vcis)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;

    MPIR_FUNC_ENTER;

    MPIR_Assert(g->all_vci_slab == NULL);
    g->all_vci_slab = slab;

    for (int vci_src = 0; vci_src < max_vcis; vci_src++) {
        for (int vci_dst = 0; vci_dst < max_vcis; vci_dst++) {
            if (vci_src == 0 && vci_dst == 0) {
                continue;
            }
            void *p = (char *) slab + (size_t) (vci_src * max_vcis + vci_dst) * g->shm_size;
            mpi_errno = init_transport(p, vci_src, vci_dst);
            MPIR_ERR_CHECK(mpi_errno);
        }
    }
    for (int vci = 1; vci < max_vcis; vci++) {
        mpi_errno = init_expect(vci);
        MPIR_ERR_CHECK(mpi_errno);
    }

    MPIR_Comm *node_comm = MPIR_Comm_get_node_comm(comm);
    MPIR_Assert(node_comm);

    mpi_errno = MPIR_Barrier_fallback(node_comm, MPIR_COLL_ATTR_SYNC);
    MPIR_ERR_CHECK(mpi_errno);

    g->max_vcis = max_vcis;

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDI_POSIX_flexlane_finalize(void)
{
    MPIDI_POSIX_flexlane_global_t *g = &MPIDI_POSIX_flexlane_global;

    MPIR_FUNC_ENTER;

    for (int vci_src = 0; vci_src < MPIDI_CH4_MAX_VCIS; vci_src++) {
        for (int vci_dst = 0; vci_dst < MPIDI_CH4_MAX_VCIS; vci_dst++) {
            free_transport(vci_src, vci_dst);
        }
    }
    for (int vci = 0; vci < MPIDI_CH4_MAX_VCIS; vci++) {
        MPL_free(g->expect[vci].cnt);
        MPL_free(g->expect[vci].list);
        g->expect[vci].cnt = NULL;
        g->expect[vci].list = NULL;
    }
    MPL_free(g->poll_cache);
    g->poll_cache = NULL;
    g->root_slab = NULL;
    g->all_vci_slab = NULL;
    g->max_vcis = 0;

    MPIR_FUNC_EXIT;
    return MPI_SUCCESS;
}
