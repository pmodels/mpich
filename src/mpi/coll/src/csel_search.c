/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* The selection of the algorithm of a collective call, in the trees that csel_load.c loads.
 *
 * MPIR_Csel_select compiles the selection per comm. It walks the trees once, on first use, with
 * everything that is fixed for the comm decided, into a table that maps msg_size to a container.
 * The restrictions that depend on the call (the restriction_mask) are checked on every call; the
 * ones that are true (the restriction_key) find the table.
 *
 * A restriction can become fixed later, e.g. release_gather once its shared memory is there. That
 * changes the mask, and since a key only has meaning together with its mask, the tables are freed
 * and built again as needed.
 *
 * MPIR_Csel_search walks the trees on every call. It is the reference for MPIR_Csel_select, see
 * MPIR_CVAR_COLL_SELECTION_CROSS_CHECK. */

#include "mpiimpl.h"
#include "coll_csel.h"

/* where MPIR_Csel_search starts: the dispatch, leaving nothing out */
static MPIR_Csel_node_s csel_dispatch_node = {.type = CSEL_NODE_TYPE__OPERATOR__DISPATCH };

MPII_Csel_container_s *MPIR_Csel_search(MPIR_Csel_coll_sig_s * coll_sig)
{
    /* A search follows the same path whenever it enters a subtree, so one that
     * makes more call= jumps than there are subtrees loops forever. */
    unsigned ncalls = 0;
    struct csel_dispatch_state state = { false, 0, 0 };

    MPIR_Csel_node_s *node = &csel_dispatch_node;
    while (node) {
        switch (node->type) {
            case CSEL_NODE_TYPE__OPERATOR__CALL:
                if (++ncalls > MPII_Csel_num_trees()) {
                    return NULL;
                }
                node = MPII_Csel_get_tree_by_idx(node->u.call.tree_idx);
                break;

            case CSEL_NODE_TYPE__OPERATOR__DISPATCH:{
                    if (++ncalls > MPII_Csel_num_trees()) {
                        return NULL;
                    }
                    int tree_idx = MPII_Csel_dispatch(coll_sig, node->u.dispatch.drop_mask, &state);
                    if (tree_idx < 0) {
                        return NULL;
                    }
                    node = MPII_Csel_get_tree_by_idx(tree_idx);
                    break;
                }

            case CSEL_NODE_TYPE__OPERATOR__COLLECTIVE:
                if (node->u.collective.coll_type == coll_sig->coll_type)
                    node = node->success;
                else
                    node = node->failure;
                break;

            case CSEL_NODE_TYPE__OPERATOR__ANY:
                node = node->success;
                break;

            case CSEL_NODE_TYPE__CONTAINER:
                if (!node->u.container->use_param_tree) {
                    return node->u.container;
                }
                node = MPII_Csel_get_tree_by_idx(MPII_Csel_find_param_tree(node->u.container->id,
                                                                           &state));
                break;

            case CSEL_NODE_TYPE__ERROR:
                return NULL;

            default:
                node = MPII_Csel_run_condition(node, coll_sig);
                MPIR_Assert(node);
                break;
        }
    }

    /* unreachable, since every object ends with "any" */
    MPIR_Assert(0 && "MPIR_Csel_search failed to find an algorithm");
    return NULL;
}

/* ---- compiled selection per comm ---- */

/* The containers belong to the loaded trees. A table only points at them, so it can be freed at any
 * time. */
struct csel_msg_size_table {
    struct csel_msg_size_table *next;
    unsigned restriction_key;   /* the check results this table was built for */
    int n;                      /* number of msg_size intervals */
    MPI_Aint *upper;            /* ascending, inclusive bounds; the last is MPIR_AINT_MAX */
    MPII_Csel_container_s **out;        /* the container for each interval; NULL: no algorithm */
};

/* per comm, per coll_type: the compiled selection, one msg_size table per restriction_key */
struct csel_selection_table {
    unsigned restriction_mask;  /* the restrictions to check on every call */
    struct csel_msg_size_table *tables; /* one per restriction_key */
};

static struct csel_msg_size_table *build_table(MPIR_Csel_coll_sig_s * coll_sig,
                                               struct csel_selection_table *selection_table);

MPII_Csel_container_s *MPIR_Csel_select(MPIR_Csel_coll_sig_s * coll_sig)
{
    MPIR_Comm *comm = coll_sig->comm_ptr;

    /* no lock: the collectives on a comm are serialized */
    if (!comm->coll.csel_cache) {
        comm->coll.csel_cache = MPL_calloc(MPIR_CSEL_NUM_COLL_TYPES,
                                           sizeof(struct csel_selection_table), MPL_MEM_COLL);
        MPIR_Assertp(comm->coll.csel_cache);
    }
    struct csel_selection_table *selection_table = &comm->coll.csel_cache[coll_sig->coll_type];

    unsigned restriction_key =
        MPIR_Csel_eval_restrictions(coll_sig, selection_table->restriction_mask);

    struct csel_msg_size_table *table = selection_table->tables;
    while (table && table->restriction_key != restriction_key) {
        table = table->next;
    }
    if (!table) {
        table = build_table(coll_sig, selection_table);
    }

    int i = 0;
    /* some collectives do not have a msg_size; their tables have a single interval */
    if (table->n > 1) {
        MPI_Aint msg_size = MPIR_Csel_msg_size(coll_sig);
        while (msg_size > table->upper[i]) {
            i++;
        }
    }
    return table->out[i];
}

static void free_tables(struct csel_selection_table *selection_table);
static void build_walk(struct csel_msg_size_table *table, MPIR_Csel_coll_sig_s * coll_sig,
                       MPIR_Csel_node_s * node, struct csel_dispatch_state state,
                       unsigned ncalls, MPI_Aint lo, MPI_Aint hi);

/* build the table for the restriction_key of coll_sig and add it to selection_table */
static struct csel_msg_size_table *build_table(MPIR_Csel_coll_sig_s * coll_sig,
                                               struct csel_selection_table *selection_table)
{
    unsigned tested = MPII_Csel_tested_restrictions(coll_sig->coll_type);
    unsigned restriction_mask = MPIR_Csel_call_dependent_restrictions(coll_sig, tested);
    if (restriction_mask != selection_table->restriction_mask) {
        /* the keys of the tables were made with the old mask */
        free_tables(selection_table);
        selection_table->restriction_mask = restriction_mask;
    }

    struct csel_msg_size_table *table = MPL_calloc(1, sizeof(*table), MPL_MEM_COLL);
    MPIR_Assertp(table);
    table->restriction_key = MPIR_Csel_eval_restrictions(coll_sig, restriction_mask);

    struct csel_dispatch_state state = { false, 0, 0 };
    build_walk(table, coll_sig, &csel_dispatch_node, state, 0, 0, MPIR_AINT_MAX);

    table->next = selection_table->tables;
    selection_table->tables = table;
    return table;
}

static void append_interval(struct csel_msg_size_table *table, MPI_Aint upper,
                            MPII_Csel_container_s * cnt);

/* Recursively walk the trees as MPIR_Csel_search does, for the msg_size range [lo, hi]. It follows
 * both sides of a msg_size condition, the lower one first, so that the intervals are appended in
 * ascending order. */
static void build_walk(struct csel_msg_size_table *table, MPIR_Csel_coll_sig_s * coll_sig,
                       MPIR_Csel_node_s * node, struct csel_dispatch_state state,
                       unsigned ncalls, MPI_Aint lo, MPI_Aint hi)
{
    MPII_Csel_container_s *cnt = NULL;

    while (node) {
        switch (node->type) {
            case CSEL_NODE_TYPE__OPERATOR__CALL:
                if (++ncalls > MPII_Csel_num_trees()) {
                    goto fn_append;
                }
                node = MPII_Csel_get_tree_by_idx(node->u.call.tree_idx);
                break;

            case CSEL_NODE_TYPE__OPERATOR__DISPATCH:
                {
                    if (++ncalls > MPII_Csel_num_trees()) {
                        goto fn_append;
                    }
                    int tree_idx = MPII_Csel_dispatch(coll_sig, node->u.dispatch.drop_mask, &state);
                    if (tree_idx < 0) {
                        goto fn_append;
                    }
                    node = MPII_Csel_get_tree_by_idx(tree_idx);
                    break;
                }

            case CSEL_NODE_TYPE__OPERATOR__COLLECTIVE:
                if (node->u.collective.coll_type == coll_sig->coll_type)
                    node = node->success;
                else
                    node = node->failure;
                break;

            case CSEL_NODE_TYPE__OPERATOR__ANY:
                node = node->success;
                break;

            case CSEL_NODE_TYPE__CONTAINER:
                if (!node->u.container->use_param_tree) {
                    cnt = node->u.container;
                    goto fn_append;
                }
                node = MPII_Csel_get_tree_by_idx(MPII_Csel_find_param_tree(node->u.container->id,
                                                                           &state));
                break;

            case CSEL_NODE_TYPE__ERROR:
                goto fn_append;

            case CSEL_NODE_TYPE__OPERATOR__msg_size:
                {
                    /* msg_size <= thresh, or with negate msg_size > thresh */
                    MPI_Aint thresh = node->u.condition.thresh;
                    bool negate = node->u.condition.negate;
                    MPIR_Csel_node_s *lower = negate ? node->failure : node->success;
                    MPIR_Csel_node_s *higher = negate ? node->success : node->failure;
                    if (thresh >= hi) {
                        node = lower;
                    } else if (thresh < lo) {
                        node = higher;
                    } else {
                        build_walk(table, coll_sig, lower, state, ncalls, lo, thresh);
                        lo = thresh + 1;
                        node = higher;
                    }
                    break;
                }

            default:
                node = MPII_Csel_run_condition(node, coll_sig);
                MPIR_Assert(node);
                break;
        }
    }

    /* unreachable, since every object ends with "any" */
    MPIR_Assert(0 && "build_walk failed to find an algorithm");

  fn_append:
    append_interval(table, hi, cnt);
}

/* append the interval that ends at upper, or extend the last one if it has the same container */
static void append_interval(struct csel_msg_size_table *table, MPI_Aint upper,
                            MPII_Csel_container_s * cnt)
{
    const int chunk = 8;

    if (table->n > 0 && table->out[table->n - 1] == cnt) {
        table->upper[table->n - 1] = upper;
        return;
    }

    if (table->n % chunk == 0) {
        int max = table->n + chunk;
        table->upper = MPL_realloc(table->upper, max * sizeof(*table->upper), MPL_MEM_COLL);
        table->out = MPL_realloc(table->out, max * sizeof(*table->out), MPL_MEM_COLL);
        MPIR_Assertp(table->upper && table->out);
    }
    table->upper[table->n] = upper;
    table->out[table->n] = cnt;
    table->n++;
}

static void free_tables(struct csel_selection_table *selection_table)
{
    while (selection_table->tables) {
        struct csel_msg_size_table *table = selection_table->tables;
        selection_table->tables = table->next;
        MPL_free(table->upper);
        MPL_free(table->out);
        MPL_free(table);
    }
}

void MPII_Csel_comm_free(MPIR_Comm * comm)
{
    if (!comm->coll.csel_cache) {
        return;
    }
    for (int t = 0; t < MPIR_CSEL_NUM_COLL_TYPES; t++) {
        free_tables(&comm->coll.csel_cache[t]);
    }
    MPL_free(comm->coll.csel_cache);
    comm->coll.csel_cache = NULL;
}
