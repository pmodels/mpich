/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "mpidch4r.h"
#include "mpidig_win.h"

enum {
    SHM_WIN_OPTIONAL,
    SHM_WIN_REQUIRED,
};

static void parse_info_accu_ops_str(const char *str, uint32_t * ops_ptr);
static void get_info_accu_ops_str(uint32_t val, char *buf, size_t maxlen);
static int win_set_info(MPIR_Win * win, MPIR_Info * info, bool is_init);
static int win_init(MPI_Aint length, int disp_unit, MPIR_Win ** win_ptr, MPIR_Info * info,
                    MPIR_Comm * comm_ptr, int create_flavor, int model);
static int win_finalize(MPIR_Win ** win_ptr);
static int win_shm_alloc_impl(MPI_Aint size, int disp_unit, MPIR_Comm * comm_ptr, void **base_ptr,
                              MPIR_Win ** win_ptr, int shm_option);

static void parse_info_accu_ops_str(const char *str, uint32_t * ops_ptr)
{
    uint32_t ops = 0;
    char *value, *token, *savePtr = NULL;

    value = (char *) str;
    /* str can never be NULL. */
    MPIR_Assert(value);

    /* handle special value */
    if (!strncmp(value, "none", strlen("none"))) {
        *ops_ptr = 0;
        return;
    } else if (!strncmp(value, "any_op", strlen("any_op"))) {
        /* add all ops */
        int op_index;
        for (op_index = 0; op_index < MPIDIG_ACCU_NUM_OP; op_index++)
            ops |= (1 << op_index);
        *ops_ptr = ops;
        return;
    }

    token = (char *) strtok_r(value, ",", &savePtr);
    while (token != NULL) {
        /* Use OP_NULL for special cswap */
        if (!strncmp(token, "cswap", strlen("cswap")) ||
            !strncmp(token, "compare_and_swap", strlen("compare_and_swap"))) {
            ops |= (1 << MPIDIU_win_acc_op_get_index(MPI_OP_NULL));
        } else {
            /* search other reduce op by short name */
            MPI_Op op = MPIR_Op_builtin_search_by_shortname(token);
            MPIR_Assert(op != MPI_OP_NULL);
            ops |= (1 << MPIDIU_win_acc_op_get_index(op));
        }

        token = (char *) strtok_r(NULL, ",", &savePtr);
    }

    /* update info only when any valid value is set */
    if (ops)
        *ops_ptr = ops;
}

static void get_info_accu_ops_str(uint32_t val, char *buf, size_t maxlen)
{
    int c = 0, op_index;
    for (op_index = 0; op_index < MPIDIG_ACCU_NUM_OP; op_index++) {
        if (val & (1 << op_index)) {
            MPIR_Assert(c < maxlen);
            if (op_index == 0) {
                c += snprintf(buf + c, maxlen - c, "%scswap", (c > 0) ? "," : "");
            } else {
                MPI_Op op = MPIDIU_win_acc_get_op(op_index);
                const char *short_name = MPIR_Op_builtin_get_shortname(op);
                c += snprintf(buf + c, maxlen - c, "%s%s", (c > 0) ? "," : "", short_name);
            }
        }
    }

    if (c == 0)
        strncpy(buf, "none", maxlen);
}

static void parse_info_perf_preference_str(const char *str, int *preference_ptr)
{
    int preference = 0;
    char *value, *token, *savePtr = NULL;

    value = (char *) str;
    /* str can never be NULL. */
    MPIR_Assert(value);

    token = (char *) strtok_r(value, ",", &savePtr);
    while (token != NULL) {
        if (!strncmp(token, "lat", strlen("lat"))) {
            preference |= (1 << MPIDIG_RMA_LAT_PREFERRED);
        } else if (!strncmp(token, "mr", strlen("mr"))) {
            preference |= (1 << MPIDIG_RMA_MR_PREFERRED);
        }

        token = (char *) strtok_r(NULL, ",", &savePtr);
    }

    /* update info only when any valid value is set */
    if (preference)
        *preference_ptr = preference;
}

static void get_info_perf_preference_str(int val, char *buf, size_t maxlen)
{
    int c = 0;

    if (val & (1 << MPIDIG_RMA_LAT_PREFERRED)) {
        c += snprintf(buf, maxlen, "lat");
    }
    if (val & (1 << MPIDIG_RMA_MR_PREFERRED)) {
        MPIR_Assert(c < maxlen);
        c += snprintf(buf + c, maxlen - c, "%smr", (c > 0) ? "," : "");
    }
}

static void update_winattr_after_set_info(MPIR_Win * win)
{
    if (MPIDIG_WIN(win, info_args).disable_shm_accumulate)
        MPIDI_WIN(win, winattr) |= MPIDI_WINATTR_ACCU_NO_SHM;
    else
        MPIDI_WIN(win, winattr) &= ~((unsigned) MPIDI_WINATTR_ACCU_NO_SHM);

    if (MPIDIG_WIN(win, info_args).accumulate_ops == MPIDIG_ACCU_SAME_OP_NO_OP)
        MPIDI_WIN(win, winattr) |= MPIDI_WINATTR_ACCU_SAME_OP_NO_OP;
    else
        MPIDI_WIN(win, winattr) &= ~((unsigned) MPIDI_WINATTR_ACCU_SAME_OP_NO_OP);

    if ((MPIDIG_WIN(win, info_args).perf_preference & (1 << MPIDIG_RMA_LAT_PREFERRED)) &&
        !(MPIDIG_WIN(win, info_args).perf_preference & (1 << MPIDIG_RMA_MR_PREFERRED))) {
        MPIDI_WIN(win, winattr) &= ~((unsigned) MPIDI_WINATTR_MR_PREFERRED);
    } else {
        MPIDI_WIN(win, winattr) |= MPIDI_WINATTR_MR_PREFERRED;
    }
}

#define INFO_GET_BOOL(info, key, var) do { \
    const char *_val = MPIR_Info_lookup(info, key); \
    if (_val) { \
        if (!strcmp(_val, "true")) \
            var = 1; \
        else if (!strcmp(_val, "false")) \
            var = 0; \
    } \
} while (0)

static int win_set_info(MPIR_Win * win, MPIR_Info * info, bool is_init)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    const char *val;

    INFO_GET_BOOL(info, "no_locks", MPIDIG_WIN(win, info_args).no_locks);

    val = MPIR_Info_lookup(info, "accumulate_ordering");
    if (val && strcmp(val, "none") == 0) {
        /* For MPI-3, "none" means no ordering and is not default. */
        MPIDIG_WIN(win, info_args).accumulate_ordering = 0;
    } else if (val) {
        int save_ordering = MPIDIG_WIN(win, info_args).accumulate_ordering;
        MPIDIG_WIN(win, info_args).accumulate_ordering = 0;

        char *value, *token, *savePtr = NULL;
        value = MPL_strdup(val);
        token = (char *) strtok_r(value, ",", &savePtr);

        while (token) {
            if (!memcmp(token, "rar", 3))
                MPIDIG_WIN(win, info_args).accumulate_ordering =
                    (MPIDIG_WIN(win, info_args).accumulate_ordering | MPIDIG_ACCU_ORDER_RAR);
            else if (!memcmp(token, "raw", 3))
                MPIDIG_WIN(win, info_args).accumulate_ordering =
                    (MPIDIG_WIN(win, info_args).accumulate_ordering | MPIDIG_ACCU_ORDER_RAW);
            else if (!memcmp(token, "war", 3))
                MPIDIG_WIN(win, info_args).accumulate_ordering =
                    (MPIDIG_WIN(win, info_args).accumulate_ordering | MPIDIG_ACCU_ORDER_WAR);
            else if (!memcmp(token, "waw", 3))
                MPIDIG_WIN(win, info_args).accumulate_ordering =
                    (MPIDIG_WIN(win, info_args).accumulate_ordering | MPIDIG_ACCU_ORDER_WAW);
            else
                MPIR_ERR_SETANDSTMT(mpi_errno, MPI_ERR_ARG, goto fn_fail, "**info");

            token = (char *) strtok_r(NULL, ",", &savePtr);
        }

        if (MPIDIG_WIN(win, info_args).accumulate_ordering == 0)
            MPIDIG_WIN(win, info_args).accumulate_ordering = save_ordering;

        MPL_free(value);
    }

    val = MPIR_Info_lookup(info, "accumulate_ops");
    if (val) {
        if (!strcmp(val, "same_op"))
            MPIDIG_WIN(win, info_args).accumulate_ops = MPIDIG_ACCU_SAME_OP;
        else if (!strcmp(val, "same_op_no_op"))
            MPIDIG_WIN(win, info_args).accumulate_ops = MPIDIG_ACCU_SAME_OP_NO_OP;
    }

    INFO_GET_BOOL(info, "same_disp_unit", MPIDIG_WIN(win, info_args).same_disp_unit);
    INFO_GET_BOOL(info, "same_size", MPIDIG_WIN(win, info_args).same_size);
    INFO_GET_BOOL(info, "symheap_required", MPIDIG_WIN(win, info_args).symheap_required);
    if (MPIDIG_WIN(win, info_args).symheap_required) {
        /* symheap requires alloc_shared_noncontig */
        MPIDIG_WIN(win, info_args).alloc_shared_noncontig = 1;
    }
    INFO_GET_BOOL(info, "alloc_shared_noncontig",
                  MPIDIG_WIN(win, info_args).alloc_shared_noncontig);
    INFO_GET_BOOL(info, "alloc_shm", MPIDIG_WIN(win, info_args).alloc_shm);
    INFO_GET_BOOL(info, "optimized_mr", MPIDIG_WIN(win, info_args).optimized_mr);

    /* We allow the user to set the following atomics hint only at window init time,
     * all future updates by win_set_info are ignored. This is because we do not
     * have a good way to ensure all outstanding atomic ops have been completed
     * on all processes especially in passive-target epochs. */
    val = MPIR_Info_lookup(info, "which_accumulate_ops");
    if (val) {
        parse_info_accu_ops_str(val, &MPIDIG_WIN(win, info_args).which_accumulate_ops);
    }

    INFO_GET_BOOL(info, "accumulate_noncontig_dtype",
                  MPIDIG_WIN(win, info_args).accumulate_noncontig_dtype);

    val = MPIR_Info_lookup(info, "accumulate_max_bytes");
    if (val) {
        if (!strcmp(val, "unlimited") || !strcmp(val, "-1"))
            MPIDIG_WIN(win, info_args).accumulate_max_bytes = -1;
        else {
            long max_bytes = atol(val);
            if (max_bytes >= 0)
                MPIDIG_WIN(win, info_args).accumulate_max_bytes = max_bytes;
        }
    }

    INFO_GET_BOOL(info, "disable_shm_accumulate",
                  MPIDIG_WIN(win, info_args).disable_shm_accumulate);

    val = MPIR_Info_lookup(info, "perf_preference");
    if (val) {
        parse_info_perf_preference_str(val, &MPIDIG_WIN(win, info_args).perf_preference);
    }

    val = MPIR_Info_lookup(info, "mpi_accumulate_granularity");
    if (val) {
        int value = atoi(val);
        if (value > 0) {
            MPIDIG_WIN(win, info_args).accumulate_granularity = value;
        } else {
            MPIDIG_WIN(win, info_args).accumulate_granularity = 0;
        }
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static int win_init(MPI_Aint length, int disp_unit, MPIR_Win ** win_ptr, MPIR_Info * info,
                    MPIR_Comm * comm_ptr, int create_flavor, int model)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Win *win = (MPIR_Win *) MPIR_Handle_obj_alloc(&MPIR_Win_mem);
    MPIDIG_win_target_t *targets = NULL;
    MPIR_Comm *win_comm_ptr;

    MPIR_FUNC_ENTER;

    MPIR_ERR_CHKANDSTMT(win == NULL, mpi_errno, MPI_ERR_NO_MEM, goto fn_fail, "**nomem");
    *win_ptr = win;

    memset(&win->dev.am, 0, sizeof(MPIDIG_win_t));

    MPIR_Info *tmp_info;
    mpi_errno = MPIR_Info_alloc(&tmp_info);
    MPIR_ERR_CHECK(mpi_errno);
    mpi_errno = MPIR_Info_push(tmp_info, "inherit_vci", "true");
    MPIR_ERR_CHECK(mpi_errno);

    /* Duplicate the original communicator here to avoid having collisions
     * between internal collectives */
    mpi_errno = MPIR_Comm_dup_with_info_impl(comm_ptr, tmp_info, &win_comm_ptr);
    MPIR_ERR_CHECK(mpi_errno);

    mpi_errno = MPIR_Info_free_impl(tmp_info);
    MPIR_ERR_CHECK(mpi_errno);

    MPIDIG_WIN(win, targets) = targets;

    {
        int thr_err;
        MPID_Thread_mutex_create(&win->mutex, &thr_err);
        MPIR_Assert(thr_err == 0);
    }

    win->errhandler = NULL;
    win->base = NULL;
    win->size = length;
    win->disp_unit = disp_unit;
    win->create_flavor = create_flavor;
    win->model = model;
    win->copyCreateFlavor = 0;
    win->copyModel = 0;
    win->attributes = NULL;
    win->comm_ptr = win_comm_ptr;
    win->copyDispUnit = 0;
    win->copySize = 0;
    MPIDIG_WIN(win, shared_table) = NULL;
    MPIDIG_WIN(win, sync).assert_mode = 0;

    /* Initialize the info (hint) flags per window */
    MPIDIG_WIN(win, info_args).no_locks = 0;
    MPIDIG_WIN(win, info_args).accumulate_ordering = (MPIDIG_ACCU_ORDER_RAR |
                                                      MPIDIG_ACCU_ORDER_RAW |
                                                      MPIDIG_ACCU_ORDER_WAR |
                                                      MPIDIG_ACCU_ORDER_WAW);
    MPIDIG_WIN(win, info_args).accumulate_ops = MPIDIG_ACCU_SAME_OP_NO_OP;
    MPIDIG_WIN(win, info_args).same_size = 0;
    MPIDIG_WIN(win, info_args).same_disp_unit = 0;
    MPIDIG_WIN(win, info_args).alloc_shared_noncontig = 0;
    if (win->create_flavor == MPI_WIN_FLAVOR_ALLOCATE
        || win->create_flavor == MPI_WIN_FLAVOR_SHARED) {
        MPIDIG_WIN(win, info_args).alloc_shm = 1;
    } else {
        MPIDIG_WIN(win, info_args).alloc_shm = 0;
    }

    /* default any op */
    int op_index;
    MPIDIG_WIN(win, info_args).which_accumulate_ops = 0;
    for (op_index = 0; op_index < MPIDIG_ACCU_NUM_OP; op_index++)
        MPIDIG_WIN(win, info_args).which_accumulate_ops |= (1 << op_index);
    MPIDIG_WIN(win, info_args).accumulate_noncontig_dtype = true;
    MPIDIG_WIN(win, info_args).accumulate_max_bytes = -1;
    MPIDIG_WIN(win, info_args).disable_shm_accumulate = false;
    MPIDIG_WIN(win, info_args).optimized_mr = false;
    MPIDIG_WIN(win, info_args).accumulate_granularity = 0;
    MPIDIG_WIN(win, info_args).symheap_required = 0;

    if ((info != NULL) && ((int *) info != (int *) MPI_INFO_NULL)) {
        mpi_errno = win_set_info(win, info, TRUE /* is_init */);
        MPIR_ERR_CHECK(mpi_errno);
    }


    MPIDIG_WIN(win, mmap_sz) = 0;
    MPIDIG_WIN(win, mmap_addr) = NULL;

    MPIR_cc_set(&MPIDIG_WIN(win, local_cmpl_cnts), 0);
    MPIR_cc_set(&MPIDIG_WIN(win, remote_cmpl_cnts), 0);
    MPIR_cc_set(&MPIDIG_WIN(win, remote_acc_cmpl_cnts), 0);

    /* win->comm_ptr is private to the window, so its context id is unique among live windows */
    MPIDIG_WIN(win, win_id) = win->comm_ptr->context_id;
    MPIDIU_map_set(MPIDI_global.win_map, MPIDIG_WIN(win, win_id), win, MPL_MEM_RMA);

    if (comm_ptr->stream_comm_type == MPIR_STREAM_COMM_NONE) {
        MPIDI_WIN(win, am_vci) = MPIDI_get_vci(SRC_VCI_FROM_SENDER, win->comm_ptr, 0, 0, 0);
        MPIDI_WIN(win, vci_table) = NULL;
    } else if (comm_ptr->stream_comm_type == MPIR_STREAM_COMM_SINGLE) {
        int *vci_table = MPL_malloc(comm_ptr->local_size * sizeof(int), MPL_MEM_OTHER);
        for (int i = 0; i < comm_ptr->local_size; i++) {
            vci_table[i] = comm_ptr->stream_comm.single.vci_table[i];
        }
        MPIDI_WIN(win, am_vci) = vci_table[comm_ptr->rank];
        MPIDI_WIN(win, vci_table) = vci_table;
    } else if (comm_ptr->stream_comm_type == MPIR_STREAM_COMM_MULTIPLEX) {
        int *vci_table = MPL_malloc(comm_ptr->local_size * sizeof(int), MPL_MEM_OTHER);
        for (int i = 0; i < comm_ptr->local_size; i++) {
            int displ = comm_ptr->stream_comm.multiplex.vci_displs[i];
            vci_table[i] = comm_ptr->stream_comm.multiplex.vci_table[displ];
        }
        MPIDI_WIN(win, am_vci) = vci_table[comm_ptr->rank];
        MPIDI_WIN(win, vci_table) = vci_table;
    } else {
        MPIR_Assert(0);
    }

    /* set winattr for performance optimization at fast path:
     * - check if comm is COMM_WORLD or dup of COMM_WORLD
     * - check if disable_shm_accumulate hint is set
     * - check if SAME_OP_NO_OP is set for accumulates */
    MPIDI_WIN(win, winattr) = 0;
    MPIDI_WIN(win, handoff_errno) = MPI_SUCCESS;

    if (MPIR_Process.comm_world) {
        int comm_compare_result = MPI_UNEQUAL;
        mpi_errno = MPIR_Comm_compare_impl(comm_ptr, MPIR_Process.comm_world, &comm_compare_result);
        MPIR_ERR_CHECK(mpi_errno);

        if (comm_compare_result == MPI_CONGRUENT || comm_compare_result == MPI_IDENT)
            MPIDI_WIN(win, winattr) |= MPIDI_WINATTR_DIRECT_INTRA_COMM;
    }

    update_winattr_after_set_info(win);

    /* If no local processes on each node, set ACCU_NO_SHM to enable native atomics */
    bool no_local = false, all_no_local = false;
    if (!comm_ptr->node_comm)
        no_local = true;

    mpi_errno = MPIR_Allreduce_fallback(&no_local, &all_no_local, 1, MPIR_C_BOOL_INTERNAL,
                                        MPI_LAND, comm_ptr, MPIR_COLL_ATTR_SYNC);
    MPIR_ERR_CHECK(mpi_errno);
    if (all_no_local)
        MPIDI_WIN(win, winattr) |= MPIDI_WINATTR_ACCU_NO_SHM;

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static int win_finalize(MPIR_Win ** win_ptr)
{
    int mpi_errno = MPI_SUCCESS;
    int all_completed = 0;
    MPIR_Win *win = *win_ptr;
    MPIR_FUNC_ENTER;

    /* All local outstanding OPs should have been completed. */
    MPIR_Assert(MPIR_cc_get(MPIDIG_WIN(win, local_cmpl_cnts)) == 0);
    MPIR_Assert(MPIR_cc_get(MPIDIG_WIN(win, remote_cmpl_cnts)) == 0);
    MPIR_Assert(MPIR_cc_get(MPIDIG_WIN(win, remote_acc_cmpl_cnts)) == 0);

    /* Make progress till all OPs have been completed */
    do {
        bool all_local_completed, all_remote_completed;

        /* NOTE: MPID_Win_free does not take on locks */
        mpi_errno = MPID_Progress_test(NULL);
        MPIR_ERR_CHECK(mpi_errno);

        all_local_completed = MPIDIG_win_check_all_targets_local_completed(win);
        all_remote_completed = MPIDIG_win_check_all_targets_remote_completed(win);

        /* Local completion counter might be updated later than remote completion
         * (at request completion), so we need to check it before release entire
         * window. */
        all_completed = (MPIR_cc_get(MPIDIG_WIN(win, local_cmpl_cnts)) == 0) &&
            (MPIR_cc_get(MPIDIG_WIN(win, remote_cmpl_cnts)) == 0) &&
            (MPIR_cc_get(MPIDIG_WIN(win, remote_acc_cmpl_cnts)) == 0) &&
            all_local_completed && all_remote_completed;
    } while (all_completed != 1);

    MPL_free(MPIDI_WIN(win, vci_table));

    MPIDIG_dwin_free(win);

    mpi_errno = MPIDI_NM_mpi_win_free_hook(win);
    MPIR_ERR_CHECK(mpi_errno);

#ifndef MPIDI_CH4_DIRECT_NETMOD
    mpi_errno = MPIDI_SHM_mpi_win_free_hook(win);
    MPIR_ERR_CHECK(mpi_errno);
#endif

    MPIDIG_win_target_cleanall(win);
    MPIDIG_win_hash_clear(win);
    MPL_free((void *) MPIDIG_WIN(win, sync).pw.posted);

    if (win->create_flavor == MPI_WIN_FLAVOR_ALLOCATE ||
        win->create_flavor == MPI_WIN_FLAVOR_SHARED) {
        /* if more than one process on a node, we use shared memory by default */
        if (MPIDIG_WIN(win, mmap_addr)) {
            mpi_errno = MPIDU_shm_free(MPIDIG_WIN(win, mmap_addr));
            MPIR_ERR_CHECK(mpi_errno);

            /* if shared memory allocation fails or zero size window, free the table at allocation. */
            MPL_free(MPIDIG_WIN(win, shared_table));
        } else
            MPL_free(win->base);
    }

    MPIDIU_map_erase(MPIDI_global.win_map, MPIDIG_WIN(win, win_id));

    MPIR_Comm_release(win->comm_ptr);
    {
        int thr_err;
        MPID_Thread_mutex_destroy(&win->mutex, &thr_err);
        MPIR_Assert(thr_err == 0);
    }
    MPIR_Handle_obj_free(&MPIR_Win_mem, win);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Allocate RMA window over shared memory region. Used by both win_allocate
 * and win_allocate_shared.
 *
 * This routine allocates window memory region on each node from shared
 * memory, and initializes the shared_table structure that stores each
 * node process's size, disp_unit, and start address for shm RMA operations
 * and query routine.*/

static int need_symmheap(MPIR_Win * win, MPIR_Comm * comm_ptr, MPI_Aint size, bool has_local,
                         bool * flag_out);
static int init_shared_table(MPIR_Win * win, MPIR_Comm * shm_comm_ptr,
                             MPI_Aint size, int disp_unit);
static void update_shared_table(MPIR_Win * win, int local_size, int local_rank, void **base_ptr);

static int win_shm_alloc_impl(MPI_Aint size, int disp_unit, MPIR_Comm * comm_ptr, void **base_ptr,
                              MPIR_Win ** win_ptr, int shm_option)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Win *win = *win_ptr;

    MPIR_CHKPMEM_DECL();
    MPIR_FUNC_ENTER;

    bool shm_mapped = false;

    MPIR_Comm *shm_comm_ptr = comm_ptr->node_comm;
    bool has_local = (shm_comm_ptr && shm_comm_ptr->local_size > 1);

    /* Should we try symmetric heap? */
    bool global_symheap_flag;
    mpi_errno = need_symmheap(win, comm_ptr, size, has_local, &global_symheap_flag);
    MPIR_ERR_CHECK(mpi_errno);

    /* initialize shared_table and get total size on a node for shared memory allocation. */
    if (has_local) {
        mpi_errno = init_shared_table(win, shm_comm_ptr, size, disp_unit);
        MPIR_ERR_CHECK(mpi_errno);

        /* if all processes give zero size on a single node window, simply return. */
        if (MPIDIG_WIN(win, mmap_sz) == 0 && shm_comm_ptr->local_size == comm_ptr->local_size) {
            *base_ptr = NULL;
            goto fn_exit;
        }
    } else {
        MPIDIG_WIN(win, mmap_sz) = size;
    }

    /* first try global symmetric heap segment allocation */
    if (global_symheap_flag) {
        MPI_Aint my_offset = 0;
        MPIDIG_win_shared_info_t *shared_table = MPIDIG_WIN(win, shared_table);
        for (int i = 0; i < shm_comm_ptr->rank; i++) {
            if (MPIDIG_WIN(win, info_args).alloc_shared_noncontig) {
                my_offset += MPIDU_shm_get_mapsize(shared_table[i].size, NULL);
            } else {
                my_offset += shared_table[i].size;
            }
        }

        int rc = MPIDU_shm_alloc_symm_all(comm_ptr, MPIDIG_WIN(win, mmap_sz), my_offset,
                                          &MPIDIG_WIN(win, mmap_addr));
        if (rc == MPI_SUCCESS) {
            shm_mapped = true;
        } else {
            /* if symheap_required, then we need fail here */
            mpi_errno = rc;
            goto fn_fail;
        }
    }

    if (!shm_mapped) {
        /* if this node has zero size, we are done. */
        if (MPIDIG_WIN(win, mmap_sz) == 0) {
            *base_ptr = NULL;
            goto fn_exit;
        }
        /* single process do not need shared memory, just malloc */
        if (!has_local) {
            MPIR_CHKPMEM_MALLOC(*base_ptr, size, MPL_MEM_SHM);
            MPL_VG_MEM_INIT(*base_ptr, size);
            goto fn_exit;
        }

        /* normal shm segment allocation */
        int rc = MPIDU_shm_alloc(shm_comm_ptr, MPIDIG_WIN(win, mmap_sz),
                                 &MPIDIG_WIN(win, mmap_addr));
        if (rc == MPI_SUCCESS) {
            shm_mapped = true;
        }
    }

    if (shm_mapped) {
        if (has_local) {
            update_shared_table(win, shm_comm_ptr->local_size, shm_comm_ptr->rank, base_ptr);
        }
        goto fn_exit;
    }

    /* still no shm */
    if (shm_option == SHM_WIN_REQUIRED) {
        /* throw error here if shm allocation is required but fails */
        MPIR_ERR_SETANDJUMP(mpi_errno, MPI_ERR_OTHER, "**alloc_shar_mem");
    } else {
        /* just malloc at this point */
        MPIR_CHKPMEM_MALLOC(*base_ptr, size, MPL_MEM_SHM);
        MPL_VG_MEM_INIT(*base_ptr, size);
        goto fn_exit;
    }

  fn_exit:
    /* free shared_table if no shm segment allocated */
    if (has_local && !shm_mapped) {
        MPL_free(MPIDIG_WIN(win, shared_table));
        MPIDIG_WIN(win, shared_table) = NULL;
    }
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    MPIR_CHKPMEM_REAP();
    goto fn_exit;
}

/* global symm heap can be successful only when any of the following conditions meet.
 * Thus, we can skip unnecessary global symm heap retry based on condition check.
 * - no shared memory node (i.e., single process per node)
 * - size of each process on the shared memory node is page aligned,
 *   thus all process can be assigned to a page aligned start address.
 * - user sets alloc_shared_noncontig=true, thus we can internally make
 *   the size aligned on each process.
 */
static int need_symmheap(MPIR_Win * win, MPIR_Comm * comm_ptr, MPI_Aint size, bool has_local,
                         bool * flag_out)
{
    int mpi_errno = MPI_SUCCESS;

    if (!MPIDIG_WIN(win, info_args).symheap_required) {
        *flag_out = false;
        goto fn_exit;
    }

    /* single process can't tell symmheap anyway */
    if (comm_ptr->local_size == 1) {
        *flag_out = false;
        goto fn_fail;
    }

    bool symheap_flag;
    /* if my size is not page aligned and noncontig is disabled, skip global symheap. */
    if (size != MPIDU_shm_get_mapsize(size, NULL) &&
        !MPIDIG_WIN(win, info_args).alloc_shared_noncontig) {
        symheap_flag = false;
    } else {
        symheap_flag = true;
    }
    mpi_errno = MPIR_Allreduce_fallback(&symheap_flag, flag_out, 1, MPIR_C_BOOL_INTERNAL,
                                        MPI_LAND, comm_ptr, MPIR_COLL_ATTR_SYNC);
    MPIR_ERR_CHECK(mpi_errno);

    if (!(*flag_out)) {
        MPIR_ERR_SETANDJUMP(mpi_errno, MPI_ERR_OTHER, "**winsymheap");
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static int init_shared_table(MPIR_Win * win, MPIR_Comm * shm_comm_ptr, MPI_Aint size, int disp_unit)
{
    int mpi_errno = MPI_SUCCESS;

    MPIDIG_win_shared_info_t *shared_table;
    shared_table = MPL_malloc(sizeof(MPIDIG_win_shared_info_t) * shm_comm_ptr->local_size,
                              MPL_MEM_SHM);
    MPIR_ERR_CHKANDJUMP(!shared_table, mpi_errno, MPI_ERR_OTHER, "**nomem");

    shared_table[shm_comm_ptr->rank].size = size;
    shared_table[shm_comm_ptr->rank].disp_unit = disp_unit;
    shared_table[shm_comm_ptr->rank].shm_base_addr = NULL;

    MPIR_T_PVAR_TIMER_START(RMA, rma_wincreate_allgather);
    mpi_errno = MPIR_Allgather_fallback(MPI_IN_PLACE, 0, MPI_DATATYPE_NULL, shared_table,
                                        sizeof(MPIDIG_win_shared_info_t), MPIR_BYTE_INTERNAL,
                                        shm_comm_ptr, MPIR_COLL_ATTR_SYNC);
    MPIR_T_PVAR_TIMER_END(RMA, rma_wincreate_allgather);
    MPIR_ERR_CHECK(mpi_errno);

    MPI_Aint total_shm_size = 0;
    for (int i = 0; i < shm_comm_ptr->local_size; i++) {
        if (MPIDIG_WIN(win, info_args).alloc_shared_noncontig) {
            total_shm_size += MPIDU_shm_get_mapsize(shared_table[i].size, NULL);
        } else {
            total_shm_size += shared_table[i].size;
        }
    }

    /* because MPI_shm follows a create & attach mode, we need to set the
     * size of entire shared memory segment on each node as the size of
     * each process. */
    MPIDIG_WIN(win, mmap_sz) = MPIDU_shm_get_mapsize(total_shm_size, NULL);
    MPIDIG_WIN(win, shared_table) = shared_table;

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static void update_shared_table(MPIR_Win * win, int local_size, int local_rank, void **base_ptr)
{
    MPIDIG_win_shared_info_t *shared_table = MPIDIG_WIN(win, shared_table);
    char *cur_base = (char *) MPIDIG_WIN(win, mmap_addr);
    for (int i = 0; i < local_size; i++) {
        if (shared_table[i].size) {
            shared_table[i].shm_base_addr = cur_base;
        } else {
            shared_table[i].shm_base_addr = NULL;
        }

        if (MPIDIG_WIN(win, info_args).alloc_shared_noncontig) {
            cur_base += MPIDU_shm_get_mapsize(shared_table[i].size, NULL);
        } else {
            cur_base += shared_table[i].size;
        }
    }
    *base_ptr = shared_table[local_rank].shm_base_addr;
}

int MPIDIG_RMA_Init_sync_pvars(void)
{
    int mpi_errno = MPI_SUCCESS;
    /* rma_winlock_getlocallock */
    MPIR_T_PVAR_TIMER_REGISTER_STATIC(RMA,
                                      MPI_DOUBLE,
                                      rma_winlock_getlocallock,
                                      MPI_T_VERBOSITY_MPIDEV_DETAIL,
                                      MPI_T_BIND_NO_OBJECT,
                                      MPIR_T_PVAR_FLAG_READONLY,
                                      "RMA", "WIN_LOCK:Get local lock (in seconds)");

    /* rma_wincreate_allgather */
    MPIR_T_PVAR_TIMER_REGISTER_STATIC(RMA,
                                      MPI_DOUBLE,
                                      rma_wincreate_allgather,
                                      MPI_T_VERBOSITY_MPIDEV_DETAIL,
                                      MPI_T_BIND_NO_OBJECT,
                                      MPIR_T_PVAR_FLAG_READONLY,
                                      "RMA", "WIN_CREATE:Allgather (in seconds)");

    /* rma_amhdr_set */
    MPIR_T_PVAR_TIMER_REGISTER_STATIC(RMA,
                                      MPI_DOUBLE,
                                      rma_amhdr_set,
                                      MPI_T_VERBOSITY_MPIDEV_DETAIL,
                                      MPI_T_BIND_NO_OBJECT,
                                      MPIR_T_PVAR_FLAG_READONLY,
                                      "RMA", "Set fields in AM Handler (in seconds)");

    return mpi_errno;
}

int MPIDIG_mpi_win_set_info(MPIR_Win * win, MPIR_Info * info)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    mpi_errno = win_set_info(win, info, FALSE /* is_init */);
    MPIR_ERR_CHECK(mpi_errno);

    /* Do not update winattr except for info set at window creation.
     * Because it will change RMA's behavior which requires collective synchronization. */

    mpi_errno = MPIR_Barrier_fallback(win->comm_ptr, MPIR_COLL_ATTR_SYNC);
  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDIG_mpi_win_get_info(MPIR_Win * win, MPIR_Info ** info_p_p)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    mpi_errno = MPIR_Info_alloc(info_p_p);
    if (MPI_SUCCESS != mpi_errno) {
        *info_p_p = NULL;
        MPIR_ERR_POP(mpi_errno);
    }

    if (MPIDIG_WIN(win, info_args).no_locks)
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "no_locks", "true");
    else
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "no_locks", "false");

    MPIR_ERR_CHECK(mpi_errno);

    {
#define BUFSIZE 32
        char buf[BUFSIZE];
        int c = 0;

        MPL_COMPILE_TIME_ASSERT(BUFSIZE >= 16); /* maximum: strlen("rar,raw,war,waw") + 1 */

        if (MPIDIG_WIN(win, info_args).accumulate_ordering & MPIDIG_ACCU_ORDER_RAR)
            c += snprintf(buf, BUFSIZE, "rar");

        if (MPIDIG_WIN(win, info_args).accumulate_ordering & MPIDIG_ACCU_ORDER_RAW)
            c += snprintf(buf + c, BUFSIZE - c, "%sraw", (c > 0) ? "," : "");

        if (MPIDIG_WIN(win, info_args).accumulate_ordering & MPIDIG_ACCU_ORDER_WAR)
            c += snprintf(buf + c, BUFSIZE - c, "%swar", (c > 0) ? "," : "");

        if (MPIDIG_WIN(win, info_args).accumulate_ordering & MPIDIG_ACCU_ORDER_WAW)
            c += snprintf(buf + c, BUFSIZE - c, "%swaw", (c > 0) ? "," : "");

        if (c == 0) {
            strncpy(buf, "none", BUFSIZE);
        }

        mpi_errno = MPIR_Info_set_impl(*info_p_p, "accumulate_ordering", buf);
        MPIR_ERR_CHECK(mpi_errno);
#undef BUFSIZE
    }

    if (MPIDIG_WIN(win, info_args).accumulate_ops == MPIDIG_ACCU_SAME_OP)
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "accumulate_ops", "same_op");
    else
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "accumulate_ops", "same_op_no_op");

    MPIR_ERR_CHECK(mpi_errno);

    if (MPIDIG_WIN(win, info_args).alloc_shared_noncontig)
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "alloc_shared_noncontig", "true");
    else
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "alloc_shared_noncontig", "false");

    MPIR_ERR_CHECK(mpi_errno);

    if (MPIDIG_WIN(win, info_args).same_size)
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "same_size", "true");
    else
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "same_size", "false");

    MPIR_ERR_CHECK(mpi_errno);

    if (MPIDIG_WIN(win, info_args).same_disp_unit)
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "same_disp_unit", "true");
    else
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "same_disp_unit", "false");

    MPIR_ERR_CHECK(mpi_errno);

    if (MPIDIG_WIN(win, info_args).alloc_shm)
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "alloc_shm", "true");
    else
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "alloc_shm", "false");

    MPIR_ERR_CHECK(mpi_errno);

    {   /* Keep buf as a local variable for which_accumulate_ops key. */
        char buf[128];
        get_info_accu_ops_str(MPIDIG_WIN(win, info_args).which_accumulate_ops, &buf[0],
                              sizeof(buf));
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "which_accumulate_ops", buf);
        MPIR_ERR_CHECK(mpi_errno);
    }

    if (MPIDIG_WIN(win, info_args).accumulate_noncontig_dtype)
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "accumulate_noncontig_dtype", "true");
    else
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "accumulate_noncontig_dtype", "false");
    MPIR_ERR_CHECK(mpi_errno);

    if (MPIDIG_WIN(win, info_args).accumulate_max_bytes >= 0) {
        char buf[32];           /* make sure 64-bit integer can fit */
        snprintf(buf, sizeof(buf), "%ld", (long) MPIDIG_WIN(win, info_args).accumulate_max_bytes);
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "accumulate_max_bytes", buf);
    } else
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "accumulate_max_bytes", "unlimited");
    MPIR_ERR_CHECK(mpi_errno);

    if (MPIDIG_WIN(win, info_args).disable_shm_accumulate)
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "disable_shm_accumulate", "true");
    else
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "disable_shm_accumulate", "false");
    MPIR_ERR_CHECK(mpi_errno);

    {   /* Keep buf as a local variable for perf_preference key. */
        char buf[128];
        get_info_perf_preference_str(MPIDIG_WIN(win, info_args).perf_preference, &buf[0],
                                     sizeof(buf));
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "perf_preference", buf);
        MPIR_ERR_CHECK(mpi_errno);
    }

    if (MPIDIG_WIN(win, info_args).optimized_mr) {
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "optimized_mr", "true");
    } else {
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "optimized_mr", "false");
    }
    MPIR_ERR_CHECK(mpi_errno);

    if (MPIDIG_WIN(win, info_args).symheap_required)
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "symheap_required", "true");
    else
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "symheap_required", "false");

    MPIR_ERR_CHECK(mpi_errno);

    if (win->comm_ptr) {
        char *memory_alloc_kinds;
        MPIR_get_memory_kinds_from_comm(win->comm_ptr, &memory_alloc_kinds);
        mpi_errno = MPIR_Info_set_impl(*info_p_p, "mpi_memory_alloc_kinds", memory_alloc_kinds);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    if (*info_p_p != NULL) {
        MPIR_Info_free_impl(*info_p_p);
        *info_p_p = NULL;
    }
    goto fn_exit;
}

int MPIDIG_mpi_win_free(MPIR_Win ** win_ptr)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Win *win = *win_ptr;
    MPIR_FUNC_ENTER;

    MPIDIG_ACCESS_EPOCH_CHECK_NONE(win, mpi_errno, return mpi_errno);
    MPIDIG_EXPOSURE_EPOCH_CHECK_NONE(win, mpi_errno, return mpi_errno);

    mpi_errno = MPIR_Barrier_fallback(win->comm_ptr, MPIR_COLL_ATTR_SYNC);
    if (mpi_errno != MPI_SUCCESS)
        goto fn_fail;

    win_finalize(win_ptr);
  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDIG_mpi_win_create(void *base, MPI_Aint length, int disp_unit, MPIR_Info * info,
                          MPIR_Comm * comm_ptr, MPIR_Win ** win_ptr)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Win *win;

    MPIR_FUNC_ENTER;

    mpi_errno = win_init(length, disp_unit, win_ptr, info, comm_ptr, MPI_WIN_FLAVOR_CREATE,
                         MPI_WIN_UNIFIED);

    if (mpi_errno != MPI_SUCCESS)
        goto fn_fail;

    win = *win_ptr;
    win->base = base;

    mpi_errno = MPIDI_NM_mpi_win_create_hook(win);
    MPIR_ERR_CHECK(mpi_errno);

#ifndef MPIDI_CH4_DIRECT_NETMOD
    mpi_errno = MPIDI_SHM_mpi_win_create_hook(win);
    MPIR_ERR_CHECK(mpi_errno);
#endif

    mpi_errno = MPIR_Barrier_fallback(win->comm_ptr, MPIR_COLL_ATTR_SYNC);

    if (mpi_errno != MPI_SUCCESS)
        goto fn_fail;

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDIG_mpi_win_attach(MPIR_Win * win, void *base, MPI_Aint size)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    MPIR_ERR_CHKANDSTMT((win->create_flavor != MPI_WIN_FLAVOR_DYNAMIC), mpi_errno,
                        MPI_ERR_RMA_FLAVOR, goto fn_fail, "**rmaflavor");

    mpi_errno = MPIDIG_dwin_attach(win, base, size);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDIG_mpi_win_allocate_shared(MPI_Aint size, int disp_unit, MPIR_Info * info_ptr,
                                   MPIR_Comm * comm_ptr, void **base_ptr, MPIR_Win ** win_ptr)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Win *win = NULL;
    MPIR_FUNC_ENTER;

    /* return error if not all processes are on the same shared memory domain */
    if (comm_ptr->local_size > 1 &&
        (comm_ptr->node_comm == NULL || comm_ptr->node_comm->local_size < comm_ptr->local_size)) {
        *win_ptr = NULL;
        MPIR_ERR_SETANDJUMP(mpi_errno, MPI_ERR_OTHER, "**winallocnotshared");
    }

    mpi_errno = win_init(size, disp_unit, win_ptr, info_ptr, comm_ptr, MPI_WIN_FLAVOR_SHARED,
                         MPI_WIN_UNIFIED);
    MPIR_ERR_CHECK(mpi_errno);

    mpi_errno = win_shm_alloc_impl(size, disp_unit, comm_ptr, base_ptr, win_ptr, SHM_WIN_REQUIRED);
    MPIR_ERR_CHECK(mpi_errno);

    win = *win_ptr;
    win->base = *base_ptr;
    win->size = size;

    mpi_errno = MPIDI_NM_mpi_win_allocate_shared_hook(win);
    MPIR_ERR_CHECK(mpi_errno);

#ifndef MPIDI_CH4_DIRECT_NETMOD
    mpi_errno = MPIDI_SHM_mpi_win_allocate_shared_hook(win);
    MPIR_ERR_CHECK(mpi_errno);
#endif

    mpi_errno = MPIR_Barrier_fallback(comm_ptr, MPIR_COLL_ATTR_SYNC);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    if (win_ptr && *win_ptr)
        win_finalize(win_ptr);
    goto fn_exit;
}

int MPIDIG_mpi_win_detach(MPIR_Win * win, const void *base)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;
    MPIR_ERR_CHKANDSTMT((win->create_flavor != MPI_WIN_FLAVOR_DYNAMIC), mpi_errno,
                        MPI_ERR_RMA_FLAVOR, goto fn_fail, "**rmaflavor");

    mpi_errno = MPIDIG_dwin_detach(win, base);
    MPIR_ERR_CHECK(mpi_errno);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIDIG_mpi_win_allocate(MPI_Aint size, int disp_unit, MPIR_Info * info, MPIR_Comm * comm,
                            void *baseptr, MPIR_Win ** win_ptr)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Win *win;
    void **base_ptr = (void **) baseptr;

    MPIR_FUNC_ENTER;

    mpi_errno = win_init(size, disp_unit, win_ptr, info, comm, MPI_WIN_FLAVOR_ALLOCATE,
                         MPI_WIN_UNIFIED);

    if (mpi_errno != MPI_SUCCESS)
        goto fn_fail;

    mpi_errno = win_shm_alloc_impl(size, disp_unit, comm, base_ptr, win_ptr, SHM_WIN_OPTIONAL);
    if (mpi_errno != MPI_SUCCESS)
        goto fn_fail;

    win = *win_ptr;
    win->base = *(void **) baseptr;
    win->size = size;

    mpi_errno = MPIDI_NM_mpi_win_allocate_hook(win);
    MPIR_ERR_CHECK(mpi_errno);

#ifndef MPIDI_CH4_DIRECT_NETMOD
    mpi_errno = MPIDI_SHM_mpi_win_allocate_hook(win);
    MPIR_ERR_CHECK(mpi_errno);
#endif

    mpi_errno = MPIR_Barrier_fallback(comm, MPIR_COLL_ATTR_SYNC);

    if (mpi_errno != MPI_SUCCESS)
        goto fn_fail;

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    if (win_ptr)
        win_finalize(win_ptr);
    goto fn_exit;
}

int MPIDIG_mpi_win_create_dynamic(MPIR_Info * info, MPIR_Comm * comm, MPIR_Win ** win_ptr)
{
    int mpi_errno = MPI_SUCCESS;
    int rc = MPI_SUCCESS;

    MPIR_FUNC_ENTER;

    MPIR_Win *win;

    rc = win_init(0, 1, win_ptr, info, comm, MPI_WIN_FLAVOR_DYNAMIC, MPI_WIN_UNIFIED);

    if (rc != MPI_SUCCESS)
        goto fn_fail;

    win = *win_ptr;
    win->base = MPI_BOTTOM;

    mpi_errno = MPIDIG_dwin_init(win);
    MPIR_ERR_CHECK(mpi_errno);

    mpi_errno = MPIDI_NM_mpi_win_create_dynamic_hook(win);
    MPIR_ERR_CHECK(mpi_errno);

#ifndef MPIDI_CH4_DIRECT_NETMOD
    mpi_errno = MPIDI_SHM_mpi_win_create_dynamic_hook(win);
    MPIR_ERR_CHECK(mpi_errno);
#endif

    mpi_errno = MPIR_Barrier_fallback(comm, MPIR_COLL_ATTR_SYNC);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* ---- synchronization calls handed off to the async progress thread ---- */

struct win_sync_handoff {
    struct MPIDIG_win_sync_call call;
    enum MPIDIG_win_sync_op op;
    struct MPIDIG_win_sync_args args;
    MPIR_Win *win;
};

static int win_sync_handoff_start(void *state)
{
    struct win_sync_handoff *h = state;
    int vci = MPIDI_WIN(h->win, am_vci);

    MPID_THREAD_VCI_ENTER(vci);
    int mpi_errno = MPIDIG_win_sync_start(&h->call, h->op, &h->args, h->win);
    MPID_THREAD_VCI_EXIT(vci);
    return mpi_errno;
}

static int win_sync_handoff_test(void *state, bool * done)
{
    struct win_sync_handoff *h = state;
    int vci = MPIDI_WIN(h->win, am_vci);

    MPID_THREAD_VCI_ENTER(vci);
    int mpi_errno = MPIDIG_win_sync_test(&h->call, done);
    MPID_THREAD_VCI_EXIT(vci);
    if (mpi_errno == MPI_SUCCESS && *done) {
        /* an error of an operation handed off before the call */
        mpi_errno = MPIDI_rma_handoff_take_error(h->win);
    }
    return mpi_errno;
}

int MPIDIG_win_sync_handoff(enum MPIDIG_win_sync_op op, const struct MPIDIG_win_sync_args *args,
                            MPIR_Win * win)
{
    struct win_sync_handoff h;
    h.op = op;
    h.args = *args;
    h.win = win;
    return MPIR_async_handoff_split(win_sync_handoff_start, win_sync_handoff_test, &h);
}
