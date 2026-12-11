/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpiimpl.h"
#include "mpl.h"
#include "coll_csel.h"
#include <errno.h>
#include <limits.h>

#include "uthash.h"
#include "utarray.h"

#define CSEL_MAX_NAME 128
struct csel_subtree_hash_item {
    char name[CSEL_MAX_NAME];   /* key */
    int tree_idx;
    UT_hash_handle hh;
};

/* what a subtree's name says: a restriction set of coll_type, a parameter tree of algo_id, or a free
 * subtree, reached only by call= */
struct csel_set {
    int coll_type;              /* -1: not a restriction set */
    int algo_id;                /* -1: not a parameter tree */
    unsigned mask;
    unsigned variant_mask;      /* the -xxx variants: tuned under the restrictions xxx_coll */
};

struct csel_subtree {
    MPIR_Csel_node_s *node;
    const MPII_Csel_json_s *json_obj;   /* valid only while loading */
    struct csel_set set;
};

/* a dictionary maps subtree name to index into the utarray csel_subtree */
struct csel_subtree_hash_item *csel_subtree_hash;
/* a dynamic array of (struct csel_subtree) subtrees */
UT_array *csel_subtrees = NULL;

/* ---- csel subtree table per coll_type */
struct csel_tree_entry {
    int tree_idx;
    unsigned mask;
    unsigned variant_mask;
};

struct csel_lookup {
    /* aggregate mask (via OR) over all trees in the tables and the parameter trees they use */
    unsigned aggregate_mask;
    /* the restrictions in aggregate_mask and those tested in the trees that the sets reach */
    unsigned tested_mask;
    /* local trees satisfies some local restrictions, e.g. gpu_local */
    int num_local;
    /* trees with no local restrictions */
    int num_other;
    struct csel_tree_entry *local;
    struct csel_tree_entry *other;
    struct csel_tree_entry tables[];
};

static struct csel_lookup *csel_lookups[MPIR_CSEL_NUM_COLL_TYPES];

/* ---- parameter trees per algorithm */
struct csel_param_trees {
    unsigned aggregate_mask;
    int n;
    struct csel_tree_entry trees[];
};

static struct csel_param_trees *csel_param_trees[MPIR_CSEL_NUM_ALGORITHMS];

static int build_lookups(void);

int MPII_Csel_dispatch(MPIR_Csel_coll_sig_s * coll_sig, unsigned drop_mask,
                       struct csel_dispatch_state *state)
{
    const struct csel_lookup *l = csel_lookups[coll_sig->coll_type];
    if (!l) {
        return -1;
    }

    /* build m if needed */
    if (!state->have_m) {
        state->m = MPIR_Csel_eval_restrictions(coll_sig, l->aggregate_mask);
        /* a _coll and a _local restriction exclude each other */
        if (state->m & MPIR_CSEL_COLL_RESTRICTIONS) {
            state->m &= ~MPIR_CSEL_LOCAL_RESTRICTIONS;
        }
        state->have_m = true;
    }
    /* apply drop_mask */
    state->v |= state->m & drop_mask & MPIR_CSEL_COLL_RESTRICTIONS;
    state->m &= ~drop_mask;

    /* find the first tree whose restrictions hold, and whose variants are among v */
    for (int k = 0; k < l->num_local; k++) {
        /* skip if its mask contains bits that cur state does not satisfy */
        if (!(l->local[k].mask & ~state->m)) {
            return l->local[k].tree_idx;
        }
    }
    for (int k = 0; k < l->num_other; k++) {
        /* also skip if its variant is not in cur state's variant */
        if (!(l->other[k].mask & ~state->m) && !(l->other[k].variant_mask & ~state->v)) {
            return l->other[k].tree_idx;
        }
    }
    return -1;
}

int MPII_Csel_find_param_tree(int algo_id, const struct csel_dispatch_state *state)
{
    const struct csel_param_trees *p = csel_param_trees[algo_id];
    MPIR_Assert(p);
    for (int k = 0; k < p->n; k++) {
        if (!(p->trees[k].mask & ~state->m) && !(p->trees[k].variant_mask & ~state->v)) {
            return p->trees[k].tree_idx;
        }
    }
    MPIR_Assert(0 && "no default parameter tree");
    return -1;
}

static void free_lookups(void)
{
    for (int t = 0; t < MPIR_CSEL_NUM_COLL_TYPES; t++) {
        MPL_free(csel_lookups[t]);
        csel_lookups[t] = NULL;
    }
    for (int a = 0; a < MPIR_CSEL_NUM_ALGORITHMS; a++) {
        MPL_free(csel_param_trees[a]);
        csel_param_trees[a] = NULL;
    }
}

unsigned MPII_Csel_tested_restrictions(int coll_type)
{
    const struct csel_lookup *l = csel_lookups[coll_type];
    return l ? l->tested_mask : 0;
}

static int compare_trees(const void *a, const void *b);
static int build_param_trees(void);
static void add_tested_restrictions(struct csel_lookup *l, MPIR_Csel_node_s * node, int coll_type,
                                    bool * seen);

static int build_lookups(void)
{
    int mpi_errno = MPI_SUCCESS;

    free_lookups();

    int n = utarray_len(csel_subtrees);
    bool *seen = MPL_malloc(MPL_MAX(n, 1) * sizeof(bool), MPL_MEM_COLL);
    MPIR_ERR_CHKANDJUMP(!seen, mpi_errno, MPI_ERR_OTHER, "**nomem");

    mpi_errno = build_param_trees();
    MPIR_ERR_CHECK(mpi_errno);

    for (int t = 0; t < MPIR_CSEL_NUM_COLL_TYPES; t++) {
        unsigned aggregate_mask = 0;
        int num_local = 0, num_other = 0;
        for (int i = 0; i < n; i++) {
            if (MPII_Csel_tree_is_coll_type(i, t)) {
                aggregate_mask |= MPII_Csel_tree_mask(i);
                if (MPII_Csel_tree_is_local(i)) {
                    num_local++;
                } else {
                    num_other++;
                }
            }
        }
        if (num_local + num_other == 0) {
            continue;
        }

        struct csel_lookup *l = MPL_malloc(sizeof(*l) + (num_local + num_other) *
                                           sizeof(struct csel_tree_entry), MPL_MEM_COLL);
        MPIR_ERR_CHKANDJUMP(!l, mpi_errno, MPI_ERR_OTHER, "**nomem");
        csel_lookups[t] = l;
        l->aggregate_mask = aggregate_mask;
        l->num_local = num_local;
        l->num_other = num_other;
        l->local = l->tables;
        l->other = l->tables + num_local;

        int k_local = 0, k_other = 0;
        for (int i = 0; i < n; i++) {
            if (MPII_Csel_tree_is_coll_type(i, t)) {
                struct csel_tree_entry *p = MPII_Csel_tree_is_local(i) ?
                    &l->local[k_local++] : &l->other[k_other++];
                p->tree_idx = i;
                p->mask = MPII_Csel_tree_mask(i);
                p->variant_mask = MPII_Csel_tree_variant_mask(i);
            }
        }
        qsort(l->local, num_local, sizeof(struct csel_tree_entry), compare_trees);
        qsort(l->other, num_other, sizeof(struct csel_tree_entry), compare_trees);

        l->tested_mask = aggregate_mask;
        memset(seen, 0, n * sizeof(bool));
        for (int i = 0; i < n; i++) {
            if (MPII_Csel_tree_is_coll_type(i, t)) {
                add_tested_restrictions(l, MPII_Csel_get_tree_by_idx(i), t, seen);
            }
        }
        l->tested_mask |= l->aggregate_mask;
    }

  fn_fail:
    MPL_free(seen);
    return mpi_errno;
}

static int build_param_trees(void)
{
    int mpi_errno = MPI_SUCCESS;
    int num_trees = MPII_Csel_num_trees();
    int counts[MPIR_CSEL_NUM_ALGORITHMS] = { 0 };

    for (int i = 0; i < num_trees; i++) {
        if (MPII_Csel_tree_algo_id(i) >= 0) {
            counts[MPII_Csel_tree_algo_id(i)]++;
        }
    }
    for (int a = 0; a < MPIR_CSEL_NUM_ALGORITHMS; a++) {
        if (counts[a] == 0) {
            continue;
        }

        struct csel_param_trees *p = MPL_calloc(1, sizeof(*p) + counts[a] *
                                                sizeof(struct csel_tree_entry), MPL_MEM_COLL);
        MPIR_ERR_CHKANDJUMP(!p, mpi_errno, MPI_ERR_OTHER, "**nomem");
        csel_param_trees[a] = p;
        for (int i = 0; i < num_trees; i++) {
            if (MPII_Csel_tree_algo_id(i) == a) {
                p->trees[p->n].tree_idx = i;
                p->trees[p->n].mask = MPII_Csel_tree_mask(i);
                p->trees[p->n].variant_mask = MPII_Csel_tree_variant_mask(i);
                p->aggregate_mask |= MPII_Csel_tree_mask(i);
                p->n++;
            }
        }
        qsort(p->trees, p->n, sizeof(struct csel_tree_entry), compare_trees);
    }

  fn_fail:
    return mpi_errno;
}

/* Recursively add the restrictions tested in node and in the subtrees it calls, on the paths that
 * coll_type can take, and to the aggregate mask those in the names of the parameter trees that the
 * leaves use. seen marks the subtrees visited. */
static void add_tested_restrictions(struct csel_lookup *l, MPIR_Csel_node_s * node, int coll_type,
                                    bool * seen)
{
    while (node) {
        switch (node->type) {
            case CSEL_NODE_TYPE__CONTAINER:
                if (node->u.container->use_param_tree) {
                    l->aggregate_mask |= csel_param_trees[node->u.container->id]->aggregate_mask;
                }
                return;
            case CSEL_NODE_TYPE__ERROR:
            case CSEL_NODE_TYPE__OPERATOR__DISPATCH:
                /* a dispatch goes to a set of coll_type, which the caller visits */
                return;
            case CSEL_NODE_TYPE__OPERATOR__CALL:
                {
                    int tree_idx = node->u.call.tree_idx;
                    if (seen[tree_idx]) {
                        return;
                    }
                    seen[tree_idx] = true;
                    node = MPII_Csel_get_tree_by_idx(tree_idx);
                    break;
                }
            case CSEL_NODE_TYPE__OPERATOR__COLLECTIVE:
                node = node->u.collective.coll_type == coll_type ? node->success : node->failure;
                break;
            case CSEL_NODE_TYPE__OPERATOR__ANY:
                node = node->success;
                break;
            default:
                /* the restrictions are the first conditions: restriction k is node type k */
                if (node->type < MPIR_CSEL_NUM_RESTRICTIONS) {
                    l->tested_mask |= 1u << node->type;
                }
                add_tested_restrictions(l, node->success, coll_type, seen);
                node = node->failure;
                break;
        }
    }
}

/* ---- */

static void add_named_tree(const char *name, const MPII_Csel_json_s * obj);
static void replace_named_tree(int tree_idx, const MPII_Csel_json_s * obj);
static bool is_params_name(const char *name);
static bool is_tree_name_valid(const char *name);
static int parse_named_trees(void);
static void free_tree(MPIR_Csel_node_s * node);

static bool key_is_any(const char *ckey)
{
    if (strcmp(ckey, "any") == 0) {
        return true;
    } else {
        return false;
    }
}

/* "any" ends every list of cases, so a search never falls off the end */
static int check_any_key(const MPII_Csel_json_s * val)
{
    if (key_is_any(val->key) != (val->next == NULL)) {
        return MPII_Csel_json_error(val, val->next ? "\"any\" must be the last key" :
                                    "expect \"any\" as the last key");
    }
    return MPI_SUCCESS;
}

/* Parse the threshold that follows a condition name. "(N)" means the value is
 * at most N. The others are aliases: cond<=N is cond(N), cond<N is cond(N-1),
 * cond>N is !cond(N), and cond>=N is !cond(N-1). Return false if the threshold
 * is malformed or does not fit in an int. */
static bool parse_thresh(const char *s, MPIR_Csel_node_s * node)
{
    bool paren = false;
    int adjust = 0;
    if (s[0] == '(') {
        paren = true;
        s += 1;
    } else if (s[0] == '<' && s[1] == '=') {
        s += 2;
    } else if (s[0] == '<') {
        adjust = -1;
        s += 1;
    } else if (s[0] == '>' && s[1] == '=') {
        adjust = -1;
        node->u.condition.negate = true;
        s += 2;
    } else if (s[0] == '>') {
        node->u.condition.negate = true;
        s += 1;
    } else {
        return false;
    }

    char *end;
    errno = 0;
    long long val = strtoll(s, &end, 10);
    if (end == s || errno == ERANGE) {
        return false;
    }
    if (paren) {
        if (*end != ')') {
            return false;
        }
        end++;
    }
    val += adjust;
    if (*end != '\0' || val < INT_MIN || val > INT_MAX) {
        return false;
    }

    node->u.condition.thresh = (int) val;
    return true;
}

/* parse a condition key, e.g. "pof2", "!pof2", or "comm_size<8", into node */
static int parse_condition(const MPII_Csel_json_s * obj, MPIR_Csel_node_s * node)
{
    const char *ckey = obj->key;
    if (ckey[0] == '!') {
        node->u.condition.negate = true;
        ckey++;
    } else {
        node->u.condition.negate = false;
    }

    for (int i = 0; i < MPIR_CSEL_NUM_CONDITIONS; i++) {
        const char *name = MPIR_Csel_condition_names[i];
        if (MPIR_Csel_condition_has_thresh[i]) {
            int n = strlen(name);
            if (strncmp(ckey, name, n) == 0) {
                node->type = i;
                /* "!cond<N" is ambiguous to read, so "!" only goes with "(N)" */
                if (node->u.condition.negate && (ckey[n] == '<' || ckey[n] == '>')) {
                    return MPII_Csel_json_error(obj, "'!' cannot be used with <, <=, >, or >=");
                }
                if (!parse_thresh(ckey + n, node)) {
                    return MPII_Csel_json_error(obj,
                                                "bad threshold, expect (N), <N, <=N, >N, or >=N");
                }
                return MPI_SUCCESS;
            }
        } else if (strcmp(ckey, name) == 0) {
            node->type = i;
            return MPI_SUCCESS;
        }
    }

    return MPII_Csel_json_error(obj, "unknown condition");
}

/* "dispatch(<mask>)": select the restriction set of the call again, leaving out the
 * restrictions in mask */
static int parse_dispatch(const MPII_Csel_json_s * obj, MPIR_Csel_node_s ** node_out)
{
    const char *hex = obj->u.str + strlen("dispatch(");
    size_t h = strspn(hex, "0123456789abcdef");
    if (h == 0 || h > 8 || hex[0] == '0' || strcmp(hex + h, ")") != 0) {
        return MPII_Csel_json_error(obj, "expect dispatch(<mask>), the restrictions to leave "
                                    "out, nonzero, in lowercase hex without leading zeros");
    }
    unsigned long drop_mask = strtoul(hex, NULL, 16);
    if (drop_mask >> MPIR_CSEL_NUM_RESTRICTIONS) {
        return MPII_Csel_json_error(obj, "dispatch(<mask>) leaves out a bit that is not a "
                                    "restriction");
    }

    MPIR_Csel_node_s *tmp = MPL_calloc(sizeof(MPIR_Csel_node_s), 1, MPL_MEM_COLL);
    tmp->type = CSEL_NODE_TYPE__OPERATOR__DISPATCH;
    tmp->u.dispatch.drop_mask = (unsigned) drop_mask;
    *node_out = tmp;
    return MPI_SUCCESS;
}

static int parse_json_tree(const MPII_Csel_json_s * obj, MPIR_Csel_node_s ** node_out)
{
    int mpi_errno = MPI_SUCCESS;

    /* "error" ends the search without an algorithm */
    if (obj->type == MPII_CSEL_JSON_STRING && strcmp(obj->u.str, "error") == 0) {
        MPIR_Csel_node_s *tmp;
        tmp = MPL_calloc(sizeof(MPIR_Csel_node_s), 1, MPL_MEM_COLL);
        tmp->type = CSEL_NODE_TYPE__ERROR;
        *node_out = tmp;
        return MPI_SUCCESS;
    }

    if (obj->type == MPII_CSEL_JSON_STRING && strncmp(obj->u.str, "dispatch(", 9) == 0) {
        return parse_dispatch(obj, node_out);
    }

    if (obj->type != MPII_CSEL_JSON_OBJECT) {
        if (obj->type != MPII_CSEL_JSON_STRING || strncmp(obj->u.str, "call=", 5) != 0) {
            return MPII_Csel_json_error(obj, "expect an object, a \"call=\" string, or "
                                        "\"error\"");
        }

        int tree_idx = MPII_Csel_name_to_idx(obj->u.str + 5);
        if (tree_idx < 0) {
            return MPII_Csel_json_error(obj, "unknown subtree name");
        }
        if (MPII_Csel_tree_is_reserved(tree_idx)) {
            return MPII_Csel_json_error(obj, "call= names a free subtree; a restriction set is "
                                        "reached with dispatch(<mask>)");
        }
        if (MPII_Csel_tree_algo_id(tree_idx) >= 0) {
            return MPII_Csel_json_error(obj, "call= names a free subtree; a parameter tree is "
                                        "reached from an algorithm with {} parameters");
        }

        MPIR_Csel_node_s *tmp;
        tmp = MPL_calloc(sizeof(MPIR_Csel_node_s), 1, MPL_MEM_COLL);
        tmp->type = CSEL_NODE_TYPE__OPERATOR__CALL;
        tmp->u.call.tree_idx = tree_idx;
        *node_out = tmp;
        return MPI_SUCCESS;
    }

    if (obj->u.child == NULL) {
        return MPII_Csel_json_error(obj, "expect a condition or an \"algorithm=\" key");
    }

    MPIR_Csel_node_s *prevnode = NULL, *node = NULL;

    MPII_CSEL_JSON_FOREACH(obj, val) {
        const char *ckey = val->key;

        MPIR_Csel_node_s *tmp;
        tmp = MPL_calloc(sizeof(MPIR_Csel_node_s), 1, MPL_MEM_COLL);

        if (!strncmp(ckey, "algorithm=", strlen("algorithm="))) {
            const char *s = ckey + strlen("algorithm=");

            /* an algorithm is a leaf, so it cannot have siblings */
            if (val != obj->u.child || val->next) {
                MPL_free(tmp);
                mpi_errno = MPII_Csel_json_error(val, "an \"algorithm=\" key must be the only key "
                                                 "in its object");
                goto fn_fail;
            }

            MPII_Csel_container_s *cnt = MPL_calloc(sizeof(MPII_Csel_container_s), 1, MPL_MEM_COLL);
            tmp->type = CSEL_NODE_TYPE__CONTAINER;
            tmp->u.container = cnt;

            cnt->id = MPIR_CSEL_NUM_ALGORITHMS;
            for (int i = 0; i < MPIR_CSEL_NUM_ALGORITHMS; i++) {
                if (!strcmp(s, MPIR_Coll_algo_names[i])) {
                    cnt->id = i;
                    break;
                }
            }
            if (cnt->id == MPIR_CSEL_NUM_ALGORITHMS) {
                mpi_errno = MPII_Csel_json_error(val, "unknown algorithm");
            } else if (MPIR_Coll_algo_table[cnt->id] == NULL) {
                mpi_errno = MPII_Csel_json_error(val, "disabled algorithm");
            } else if (val->type != MPII_CSEL_JSON_OBJECT) {
                mpi_errno = MPII_Csel_json_error(val, "expect an object of parameters");
            } else {
                mpi_errno = MPII_Csel_parse_container_params(val, cnt);
            }
            if (mpi_errno) {
                free_tree(tmp);
                goto fn_fail;
            }

            node = tmp;
            goto fn_exit;
        }

        mpi_errno = check_any_key(val);
        if (mpi_errno) {
            MPL_free(tmp);
            goto fn_fail;
        }

        /* this node must be an operator type */
        mpi_errno = parse_json_tree(val, &tmp->success);
        if (mpi_errno) {
            MPL_free(tmp);
            goto fn_fail;
        }
        tmp->failure = NULL;

        if (node == NULL)
            node = tmp;
        else if (prevnode != NULL)
            prevnode->failure = tmp;
        prevnode = tmp;

        if (!strncmp(ckey, "collective=", strlen("collective="))) {
            tmp->type = CSEL_NODE_TYPE__OPERATOR__COLLECTIVE;
            const char *s = ckey + strlen("collective=");
            bool flag = false;
            for (int i = 0; i < MPIR_CSEL_NUM_COLL_TYPES; i++) {
                if (!strcmp(s, MPIR_Coll_type_names[i])) {
                    tmp->u.collective.coll_type = i;
                    flag = true;
                    break;
                }
            }
            if (!flag) {
                mpi_errno = MPII_Csel_json_error(val, "unknown collective");
                goto fn_fail;
            }
        } else if (key_is_any(ckey)) {
            tmp->type = CSEL_NODE_TYPE__OPERATOR__ANY;
        } else {
            mpi_errno = parse_condition(val, tmp);
            if (mpi_errno != MPI_SUCCESS) {
                goto fn_fail;
            }
        }
    }

  fn_exit:
    *node_out = node;
    return mpi_errno;
  fn_fail:
    if (node) {
        free_tree(node);
    }
    node = NULL;
    goto fn_exit;
}

static bool is_param_leaf(const MPII_Csel_json_s * obj);

/* Recursively parse a parameter tree of algo_id, e.g.
 *     {"comm_size(16)": {"k": 2}, "any": {"k": 4}}
 * Each leaf becomes a complete container. */
static int parse_param_tree(const MPII_Csel_json_s * obj, int algo_id, MPIR_Csel_node_s ** node_out)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Csel_node_s *head = NULL;

    if (obj->type != MPII_CSEL_JSON_OBJECT || !obj->u.child) {
        return MPII_Csel_json_error(obj, "expect an object of conditions or of all the parameters "
                                    "of the algorithm");
    }

    if (is_param_leaf(obj)) {
        head = MPL_calloc(1, sizeof(MPIR_Csel_node_s), MPL_MEM_COLL);
        head->type = CSEL_NODE_TYPE__CONTAINER;
        head->u.container = MPL_calloc(1, sizeof(MPII_Csel_container_s), MPL_MEM_COLL);
        head->u.container->id = algo_id;
        mpi_errno = MPII_Csel_parse_container_params(obj, head->u.container);
        MPIR_ERR_CHECK(mpi_errno);
        goto fn_exit;
    }

    MPIR_Csel_node_s **tail = &head;
    MPII_CSEL_JSON_FOREACH(obj, val) {
        mpi_errno = check_any_key(val);
        MPIR_ERR_CHECK(mpi_errno);

        MPIR_Csel_node_s *node = MPL_calloc(1, sizeof(MPIR_Csel_node_s), MPL_MEM_COLL);
        *tail = node;
        tail = &node->failure;

        if (key_is_any(val->key)) {
            node->type = CSEL_NODE_TYPE__OPERATOR__ANY;
        } else {
            mpi_errno = parse_condition(val, node);
            MPIR_ERR_CHECK(mpi_errno);
            if (!MPIR_Csel_condition_has_thresh[node->type]) {
                mpi_errno = MPII_Csel_json_error(val, "a parameter tree tests only comm_size, "
                                                 "num_nodes, ppn and msg_size");
                goto fn_fail;
            }
        }
        mpi_errno = parse_param_tree(val, algo_id, &node->success);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    *node_out = head;
    return mpi_errno;
  fn_fail:
    if (head) {
        free_tree(head);
    }
    head = NULL;
    goto fn_exit;
}

/* parameters, e.g. {"k": 4}, rather than conditions: no subtree and no "any" */
static bool is_param_leaf(const MPII_Csel_json_s * obj)
{
    MPII_CSEL_JSON_FOREACH(obj, val) {
        if (val->type == MPII_CSEL_JSON_OBJECT || key_is_any(val->key)) {
            return false;
        }
    }
    return true;
}

static void csel_subtree_dtor(void *item)
{
    struct csel_subtree *p = item;
    MPIR_Assert(p->json_obj == NULL);
    if (p->node) {
        free_tree(p->node);
        p->node = NULL;
    }
}

/* parse a tuning file: a list of "name=xxx": subtree, the restriction sets, the free subtrees they
 * call and the parameter trees */
static int parse_json_names(const MPII_Csel_json_s * obj)
{
    int mpi_errno = MPI_SUCCESS;

    /* the parser always makes the root an object */
    MPIR_Assert(obj->type == MPII_CSEL_JSON_OBJECT);

    if (!csel_subtrees) {
        static UT_icd csel_subtree_icd =
            { sizeof(struct csel_subtree), NULL, NULL, csel_subtree_dtor };
        utarray_new(csel_subtrees, &csel_subtree_icd, MPL_MEM_COLL);
    }

    /* check the names before any tree is replaced */
    MPII_CSEL_JSON_FOREACH(obj, val) {
        if (strncmp(val->key, "name=", 5) != 0) {
            return MPII_Csel_json_error(val, "expect a \"name=\" key: a tuning file defines named "
                                        "subtrees, e.g. \"name=bcast-intra-0\"");
        }
        const char *name = val->key + 5;
        if (strlen(name) >= CSEL_MAX_NAME) {
            return MPII_Csel_json_error(val, "subtree name is too long");
        }
        if (strcmp(name, "auto") == 0) {
            return MPII_Csel_json_error(val, "name=auto is the legacy routing; define the "
                                        "restriction sets, e.g. \"name=bcast-intra-0\"");
        }
        if (strcmp(name, "main") == 0) {
            return MPII_Csel_json_error(val, "there is no main tree: every selection starts at the "
                                        "built-in dispatch, so define the restriction sets, e.g. "
                                        "\"name=bcast-intra-0\"");
        }
        if (!is_tree_name_valid(name) && is_params_name(name)) {
            return MPII_Csel_json_error(val, "malformed parameter tree name: expect "
                                        "params-<algorithm>-<mask>, with a known algorithm and the "
                                        "mask and variants as in a restriction set name, e.g. "
                                        "params-MPIR_Bcast_intra_tree-0");
        }
        if (!is_tree_name_valid(name)) {
            return MPII_Csel_json_error(val, "malformed restriction set name: the mask is in "
                                        "lowercase hex without leading zeros, and a variant "
                                        "-xxx names a restriction xxx_coll, e.g. "
                                        "bcast-intra-210-gpu");
        }
    }

    MPII_CSEL_JSON_FOREACH(obj, val) {
        const char *name = val->key + 5;

        int tree_idx = MPII_Csel_name_to_idx(name);
        if (tree_idx >= 0) {
            replace_named_tree(tree_idx, val);
        } else {
            add_named_tree(name, val);
        }
    }

    mpi_errno = parse_named_trees();
    MPIR_ERR_CHECK(mpi_errno);

    mpi_errno = MPII_Csel_validate();
    MPIR_ERR_CHECK(mpi_errno);

    /* after the validation, which checks the restrictions in the set names */
    mpi_errno = build_lookups();
    MPIR_ERR_CHECK(mpi_errno);

  fn_fail:
    return mpi_errno;
}

int MPIR_Csel_load_buf(const char *json_str)
{
    int mpi_errno = MPI_SUCCESS;

    MPII_Csel_json_s *tree;
    mpi_errno = MPII_Csel_json_parse(json_str, &tree);
    MPIR_ERR_CHECK(mpi_errno);

    mpi_errno = parse_json_names(tree);

    MPII_Csel_json_free(tree);

  fn_fail:
    return mpi_errno;
}

int MPIR_Csel_load_file(const char *json_file)
{
    int mpi_errno = MPI_SUCCESS;
    char *json = NULL;
    long size = -1;

    MPIR_Assert(strcmp(json_file, ""));

    FILE *f = fopen(json_file, "rb");
    MPIR_ERR_CHKANDJUMP1(f == NULL, mpi_errno, MPI_ERR_INTERN, "**opencolltuningfile",
                         "**opencolltuningfile %s", json_file);

    if (fseek(f, 0, SEEK_END) == 0)
        size = ftell(f);
    if (size >= 0 && fseek(f, 0, SEEK_SET) == 0)
        json = MPL_malloc(size + 1, MPL_MEM_COLL);
    size_t nread = json ? fread(json, 1, size, f) : 0;
    fclose(f);
    MPIR_ERR_CHKANDJUMP1(json == NULL || size == 0 || nread != (size_t) size, mpi_errno,
                         MPI_ERR_INTERN, "**readcolltuningfile", "**readcolltuningfile %s",
                         json_file);
    json[size] = '\0';

    mpi_errno = MPIR_Csel_load_buf(json);

  fn_exit:
    MPL_free(json);
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIR_Csel_free(void)
{
    int mpi_errno = MPI_SUCCESS;

    free_lookups();

    utarray_clear(csel_subtrees);
    utarray_free(csel_subtrees);
    csel_subtrees = NULL;

    struct csel_subtree_hash_item *cur, *tmp;
    HASH_ITER(hh, csel_subtree_hash, cur, tmp) {
        HASH_DEL(csel_subtree_hash, cur);
        MPL_free(cur);
    }

    return mpi_errno;
}

void MPIR_Csel_print_tree(MPIR_Csel_node_s * node, int level)
{
    for (int i = 0; i < level; i++) {
        printf("    ");
    }
    if (node->type == CSEL_NODE_TYPE__CONTAINER) {
        printf("Algorithm: %s%s\n", MPIR_Coll_algo_names[node->u.container->id],
               node->u.container->use_param_tree ? " (use parameter tree)" : "");
    } else if (node->type == CSEL_NODE_TYPE__OPERATOR__COLLECTIVE) {
        printf("Collective: %s\n", MPIR_Coll_type_names[node->u.collective.coll_type]);
    } else if (node->type == CSEL_NODE_TYPE__OPERATOR__ANY) {
        printf("ANY\n");
    } else if (node->type == CSEL_NODE_TYPE__ERROR) {
        printf("ERROR\n");
    } else if (node->type == CSEL_NODE_TYPE__OPERATOR__CALL) {
        printf("call: subtree %d\n", node->u.call.tree_idx);
    } else if (node->type == CSEL_NODE_TYPE__OPERATOR__DISPATCH) {
        printf("dispatch(%x)\n", node->u.dispatch.drop_mask);
    } else {
        if (!node->u.condition.negate) {
            if (!node->u.condition.thresh) {
                printf("condition: %s\n", MPIR_Csel_condition_names[node->type]);
            } else {
                printf("condition: %s(%d)\n", MPIR_Csel_condition_names[node->type],
                       node->u.condition.thresh);
            }
        } else {
            if (!node->u.condition.thresh) {
                printf("condition: !%s\n", MPIR_Csel_condition_names[node->type]);
            } else {
                printf("condition: !%s(%d)\n", MPIR_Csel_condition_names[node->type],
                       node->u.condition.thresh);
            }
        }
    }

    if (node->success) {
        MPIR_Csel_print_tree(node->success, level + 1);
    }
    if (node->failure) {
        MPIR_Csel_print_tree(node->failure, level + 1);
    }
}

/* internal routines */

static void free_tree(MPIR_Csel_node_s * node)
{
    if (node->type == CSEL_NODE_TYPE__CONTAINER) {
        MPL_free(node->u.container);
        MPL_free(node);
    } else {
        if (node->success)
            free_tree(node->success);
        if (node->failure)
            free_tree(node->failure);
        MPL_free(node);
    }
}

int MPII_Csel_name_to_idx(const char *name)
{
    struct csel_subtree_hash_item *h;
    HASH_FIND_STR(csel_subtree_hash, name, h);
    if (h) {
        return h->tree_idx;
    } else {
        return -1;
    }
}

MPIR_Csel_node_s *MPII_Csel_get_tree_by_idx(int tree_idx)
{
    struct csel_subtree *p = (void *) utarray_eltptr(csel_subtrees, tree_idx);
    MPIR_Assert(p);
    MPIR_Assert(p->node);
    return p->node;
}

int MPII_Csel_num_trees(void)
{
    return utarray_len(csel_subtrees);
}

const char *MPII_Csel_tree_name(int tree_idx)
{
    struct csel_subtree_hash_item *h, *tmp;
    HASH_ITER(hh, csel_subtree_hash, h, tmp) {
        if (h->tree_idx == tree_idx) {
            return h->name;
        }
    }
    return "?";
}

static const struct csel_set *tree_set(int tree_idx)
{
    struct csel_subtree *p = (void *) utarray_eltptr(csel_subtrees, tree_idx);
    MPIR_Assert(p);
    return &p->set;
}

bool MPII_Csel_tree_is_reserved(int tree_idx)
{
    return tree_set(tree_idx)->coll_type >= 0;
}

bool MPII_Csel_tree_is_coll_type(int tree_idx, int coll_type)
{
    return tree_set(tree_idx)->coll_type == coll_type;
}

int MPII_Csel_tree_algo_id(int tree_idx)
{
    return tree_set(tree_idx)->algo_id;
}

/* a local set is where the dispatch first goes when a _local restriction holds; it swaps the
 * buffers or leaves the local restrictions out with dispatch(<mask>) */
bool MPII_Csel_tree_is_local(int tree_idx)
{
    return MPII_Csel_tree_is_reserved(tree_idx) &&
        (tree_set(tree_idx)->mask & MPIR_CSEL_LOCAL_RESTRICTIONS);
}

unsigned MPII_Csel_tree_variant_mask(int tree_idx)
{
    return tree_set(tree_idx)->variant_mask;
}

unsigned MPII_Csel_tree_mask(int tree_idx)
{
    return tree_set(tree_idx)->mask;
}

/* the restriction xxx_coll of a variant -xxx, or -1 */
static int variant_bit(const char *variant, size_t len)
{
    for (int k = 0; k < MPIR_CSEL_NUM_RESTRICTIONS; k++) {
        const char *rname = MPIR_Csel_condition_names[k];
        if ((MPIR_CSEL_COLL_RESTRICTIONS & (1u << k)) && strncmp(rname, variant, len) == 0 &&
            strcmp(rname + len, "_coll") == 0) {
            return k;
        }
    }
    return -1;
}

/* Parse <mask in hex>[-xxx ...], the end of a name, into set's mask and variant_mask. Return false
 * unless the mask is in lowercase hex without leading zeros and the variants name _coll
 * restrictions, in the order of their bits. */
static bool parse_mask(const char *hex, struct csel_set *set)
{
    size_t h = strspn(hex, "0123456789abcdefABCDEF");
    const char *rest = hex + h;

    char buf[100];
    unsigned long mask = h <= 8 ? strtoul(hex, NULL, 16) : 0;
    snprintf(buf, sizeof(buf), "%lx", mask);
    if (h > 8 || strlen(buf) != h || strncmp(buf, hex, h) != 0) {
        return false;
    }
    int last = -1;
    while (*rest) {
        if (*rest != '-') {
            return false;
        }
        rest++;
        size_t len = strcspn(rest, "-");
        int k = variant_bit(rest, len);
        if (k <= last) {
            return false;
        }
        set->variant_mask |= 1u << k;
        last = k;
        rest += len;
    }

    set->mask = (unsigned) mask;
    return true;
}

#define PARAMS_PREFIX "params-"

static bool is_params_name(const char *name)
{
    return strncmp(name, PARAMS_PREFIX, strlen(PARAMS_PREFIX)) == 0;
}

/* params-<algorithm>-<mask in hex>[-xxx ...] */
static bool parse_params_name(const char *name, struct csel_set *set)
{
    const char *algo = name + strlen(PARAMS_PREFIX);
    size_t len = strcspn(algo, "-");
    if (algo[len] != '-') {
        return false;
    }
    for (int i = 0; i < MPIR_CSEL_NUM_ALGORITHMS; i++) {
        if (strncmp(MPIR_Coll_algo_names[i], algo, len) == 0 && !MPIR_Coll_algo_names[i][len]) {
            set->algo_id = i;
            return parse_mask(algo + len + 1, set);
        }
    }
    return false;
}

/* Classify a subtree name. A name of the reserved form, <coll>-<intra|inter>-<hex digits>, alone
 * or followed by "-", is a restriction set, and each "-xxx" after the mask is a variant: a set
 * tuned under the restriction xxx_coll. It is malformed, and parse_set_name returns false, unless
 * parse_mask accepts the mask and the variants. MPII_Csel_validate checks its restrictions. A name
 * that starts with params- is a parameter tree, with the same rules. */
static bool parse_set_name(const char *name, struct csel_set *set)
{
    set->coll_type = -1;
    set->algo_id = -1;
    set->mask = 0;
    set->variant_mask = 0;

    if (is_params_name(name)) {
        return parse_params_name(name, set);
    }

    for (int t = 0; t < MPIR_CSEL_NUM_COLL_TYPES; t++) {
        const char *tname = MPIR_Coll_type_names[t];
        size_t n = strlen(tname);
        if (strncmp(name, tname, n) != 0 || name[n] != '-') {
            continue;
        }
        const char *hex = name + n + 1;
        size_t h = strspn(hex, "0123456789abcdefABCDEF");
        const char *rest = hex + h;
        if (h == 0 || (*rest != '\0' && *rest != '-')) {
            /* a free name */
            return true;
        }

        if (!parse_mask(hex, set)) {
            return false;
        }
        set->coll_type = t;
        return true;
    }

    return true;
}

/* a malformed restriction set name is an error, so that a typo cannot turn a set into a free
 * subtree that nothing reaches */
static bool is_tree_name_valid(const char *name)
{
    struct csel_set set;
    return parse_set_name(name, &set);
}

static void add_named_tree(const char *name, const MPII_Csel_json_s * obj)
{
    struct csel_set set;
    /* is_tree_name_valid has checked the name */
    parse_set_name(name, &set);
    struct csel_subtree item = { NULL, obj, set };
    utarray_push_back(csel_subtrees, &item, MPL_MEM_COLL);

    /* map the name to tree_idx */
    struct csel_subtree_hash_item *h;
    h = MPL_malloc(sizeof(*h), MPL_MEM_OTHER);
    MPL_strncpy(h->name, name, CSEL_MAX_NAME);
    h->tree_idx = utarray_len(csel_subtrees) - 1;
    HASH_ADD_STR(csel_subtree_hash, name, h, MPL_MEM_COLL);
}

static void replace_named_tree(int tree_idx, const MPII_Csel_json_s * obj)
{
    struct csel_subtree *p = (void *) utarray_eltptr(csel_subtrees, tree_idx);
    MPIR_Assert(p);
    p->json_obj = obj;
    free_tree(p->node);
    p->node = NULL;
}

static int parse_named_trees(void)
{
    int mpi_errno = MPI_SUCCESS;

    struct csel_subtree *p;
    for (p = (struct csel_subtree *) utarray_front(csel_subtrees); p;
         p = (struct csel_subtree *) utarray_next(csel_subtrees, p)) {
        if (!p->node && p->json_obj) {
            if (p->set.algo_id >= 0) {
                mpi_errno = parse_param_tree(p->json_obj, p->set.algo_id, &p->node);
            } else {
                mpi_errno = parse_json_tree(p->json_obj, &p->node);
            }
            p->json_obj = NULL;
            MPIR_ERR_CHECK(mpi_errno);
            MPIR_Assert(p->node);
        }
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    /* the JSON tree is freed after loading, so drop the remaining references */
    for (p = (struct csel_subtree *) utarray_front(csel_subtrees); p;
         p = (struct csel_subtree *) utarray_next(csel_subtrees, p)) {
        p->json_obj = NULL;
    }
    goto fn_exit;
}

/* compare functions for sorting subtrees in build_lookups() */

static int compare_trees(const void *a, const void *b)
{
    const struct csel_tree_entry *x = a, *y = b;
    int nx = MPL_popcount(x->variant_mask), ny = MPL_popcount(y->variant_mask);
    if (nx != ny) {
        return ny - nx;
    }
    nx = MPL_popcount(x->mask);
    ny = MPL_popcount(y->mask);
    if (nx != ny) {
        return ny - nx;
    }
    if (x->variant_mask != y->variant_mask) {
        return x->variant_mask > y->variant_mask ? -1 : 1;
    }
    if (x->mask != y->mask) {
        return x->mask > y->mask ? -1 : 1;
    }
    return 0;
}
