/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef COLL_CSEL_H_INCLUDED
#define COLL_CSEL_H_INCLUDED

#include "csel_json.h"

/* MPIR_Csel_node_s is typedef'ed in mpir_coll.h */
struct MPIR_Csel_node {
    MPIR_Csel_node_type_e type;
    union {
        struct {
            int tree_idx;
        } call;
        struct {
            unsigned drop_mask; /* dispatch(drop_mask): the restrictions to leave out */
        } dispatch;
        struct {
            MPIR_Csel_coll_type_e coll_type;
        } collective;
        struct {
            bool negate;
            int thresh;
        } condition;
        MPII_Csel_container_s *container;
    } u;
    struct MPIR_Csel_node *success;
    struct MPIR_Csel_node *failure;
};

extern MPIR_Coll_algo_fn *MPIR_Coll_algo_table;
extern const int *const MPIR_Coll_cvar_table[];
extern const char **MPIR_Coll_type_names;
extern const char **MPIR_Coll_algo_names;
extern const char **MPIR_Csel_condition_names;
extern bool *MPIR_Csel_condition_has_thresh;
extern int *MPIR_Coll_algo_counters;

int MPIR_Csel_load_file(const char *json_file);
int MPIR_Csel_load_buf(const char *json_str);
int MPIR_Csel_free(void);
/* the algorithm for coll_sig, ready to run, from the comm's compiled selection; NULL: none */
MPII_Csel_container_s *MPIR_Csel_select(MPIR_Csel_coll_sig_s * coll_sig);
/* the same by walking the trees on every call, the reference for MPIR_Csel_select */
MPII_Csel_container_s *MPIR_Csel_search(MPIR_Csel_coll_sig_s * coll_sig);
void MPII_Csel_comm_free(MPIR_Comm * comm);
void MPIR_Csel_print_tree(MPIR_Csel_node_s * node, int level);
int MPIR_Coll_search_and_run(MPIR_Csel_coll_sig_s * coll_sig);
int MPIR_Coll_run_auto(MPIR_Csel_coll_sig_s * coll_sig);

/* Three types of subtrees:
 *   - A reserved-name subtree, <coll>-<intra|inter>-<mask in hex>[-xxx], is a restriction set of
 *     the collective <coll>-<intra|inter>: the dispatch selects it when the restrictions in mask
 *     hold, bit k being restriction k. A variant -xxx is a set tuned under the restriction
 *     xxx_coll.
 *   - A parameter tree, params-<algorithm>-<mask in hex>[-xxx], gives the parameters of the
 *     algorithm for the leaves that leave them out ({}). The mask and the variants select among
 *     the trees of an algorithm as they do among the sets of a collective.
 *   - A user-named subtree, any other name, is reachable only via call=. */
int MPII_Csel_num_trees(void);
bool MPII_Csel_tree_is_reserved(int tree_idx);
bool MPII_Csel_tree_is_coll_type(int tree_idx, int coll_type);
bool MPII_Csel_tree_is_local(int tree_idx);
/* the algorithm of a parameter tree, or -1 */
int MPII_Csel_tree_algo_id(int tree_idx);
unsigned MPII_Csel_tree_variant_mask(int tree_idx);
unsigned MPII_Csel_tree_mask(int tree_idx);

/* The restriction state of a search. It is built at the beginning of MPIR_Csel_search, which
 * starts with a dispatch, and selects the most specific restriction set that the state satisfies.
 * Each following dispatch(<mask>) relaxes the state, leaving out the restrictions in its mask, and
 * selects again.
 *   m: the restrictions that hold, less those left out so far;
 *   v: the _coll restrictions left out so far, which select the variants. */
struct csel_dispatch_state {
    bool have_m;
    unsigned m;
    unsigned v;
};

/* Dispatch selects a json tree most specifically matching coll_sig, with drop_mask applied to
 * relax some restrictions. If no trees match, return -1. A fully written json should define all
 * <coll>-<intra|inter>-0 sets, which will prevent this error return. */
int MPII_Csel_dispatch(MPIR_Csel_coll_sig_s * coll_sig, unsigned drop_mask,
                       struct csel_dispatch_state *state);

/* The parameter tree of an algorithm that a search reached in state: the most specific one, in the
 * same order as the restriction sets. The load has checked that there is a default one. */
int MPII_Csel_find_param_tree(int algo_id, const struct csel_dispatch_state *state);

/* the restrictions that a selection of coll_type can test: in the names of its sets and parameter
 * trees, and in the trees it reaches */
unsigned MPII_Csel_tested_restrictions(int coll_type);

int MPII_Csel_name_to_idx(const char *name);
const char *MPII_Csel_tree_name(int tree_idx);
MPIR_Csel_node_s *MPII_Csel_get_tree_by_idx(int tree_idx);
int MPII_Csel_validate(void);

/* generated routines by gen_coll.py from coll_algorithms.txt */
int MPII_Csel_parse_container_params(const MPII_Csel_json_s * obj, MPII_Csel_container_s * cnt);
MPIR_Csel_node_s *MPII_Csel_run_condition(MPIR_Csel_node_s * node, MPIR_Csel_coll_sig_s * coll_sig);

MPL_STATIC_INLINE_PREFIX int MPIR_Csel_comm_size(MPIR_Csel_coll_sig_s * coll_sig)
{
    /* FIXME: update when we have intercomm algorithms that need select on comm_size */
    MPIR_Assert(coll_sig->comm_ptr->comm_kind == MPIR_COMM_KIND__INTRACOMM);
    return coll_sig->comm_ptr->local_size;
}

/* the number of nodes the comm spans */
MPL_STATIC_INLINE_PREFIX int MPIR_Csel_num_nodes(MPIR_Csel_coll_sig_s * coll_sig)
{
    MPIR_Comm *comm = coll_sig->comm_ptr;
    MPIR_Assert(comm->comm_kind == MPIR_COMM_KIND__INTRACOMM);
    MPIR_Assert(comm->attr & MPIR_COMM_ATTR__HIERARCHY);
    return comm->num_external;
}

/* ranks per node, averaged over the nodes (rounded down): the same on every rank, also when
 * nodes have different numbers of ranks */
MPL_STATIC_INLINE_PREFIX int MPIR_Csel_ppn(MPIR_Csel_coll_sig_s * coll_sig)
{
    MPIR_Comm *comm = coll_sig->comm_ptr;
    MPIR_Assert(comm->comm_kind == MPIR_COMM_KIND__INTRACOMM);
    MPIR_Assert(comm->attr & MPIR_COMM_ATTR__HIERARCHY);
    return comm->local_size / comm->num_external;
}

#define COLL_TYPE_ALL_CASE(NAME) \
    case MPIR_CSEL_COLL_TYPE__INTRA_  ## NAME: \
    case MPIR_CSEL_COLL_TYPE__INTER_  ## NAME: \
    case MPIR_CSEL_COLL_TYPE__INTRA_I ## NAME: \
    case MPIR_CSEL_COLL_TYPE__INTER_I ## NAME

#define COLL_TYPE_INTRA_CASE(NAME) \
    case MPIR_CSEL_COLL_TYPE__INTRA_  ## NAME: \
    case MPIR_CSEL_COLL_TYPE__INTRA_I ## NAME

/* the mean of a recvcounts array times elem_size, rounded up, so it is at least 1 when any count
 * is nonzero */
MPL_STATIC_INLINE_PREFIX MPI_Aint MPIR_Csel_mean_count(const MPI_Aint * counts, int n,
                                                       MPI_Aint elem_size)
{
    MPI_Aint sum = 0;
    for (int i = 0; i < n; i++) {
        sum += counts[i];
    }
    return (sum * elem_size + n - 1) / n;
}

/* The message size in bytes. Only applicable to coll_types that every rank can have the same
 * size. Asserts for barrier, gatherv, scatterv, alltoallv, alltoallw, the neighborhood
 * collectives, and the intercommunicator allgatherv and reduce_scatter (the two groups hold
 * different recvcounts). */
MPL_STATIC_INLINE_PREFIX MPI_Aint MPIR_Csel_msg_size(MPIR_Csel_coll_sig_s * coll_sig)
{
    MPI_Datatype datatype = MPI_DATATYPE_NULL;
    MPI_Aint count = 0, type_size;
    int comm_size = coll_sig->comm_ptr->local_size;

    switch (coll_sig->coll_type) {
          COLL_TYPE_ALL_CASE(ALLREDUCE):
            datatype = coll_sig->u.allreduce.datatype;
            count = coll_sig->u.allreduce.count;
            break;
          COLL_TYPE_ALL_CASE(BCAST):
            datatype = coll_sig->u.bcast.datatype;
            count = coll_sig->u.bcast.count;
            break;
          COLL_TYPE_ALL_CASE(REDUCE):
            datatype = coll_sig->u.reduce.datatype;
            count = coll_sig->u.reduce.count;
            break;
          COLL_TYPE_ALL_CASE(ALLTOALL):
            datatype = coll_sig->u.alltoall.recvtype;
            count = coll_sig->u.alltoall.recvcount;
            break;
          COLL_TYPE_ALL_CASE(ALLGATHER):
            /* the receive side is valid also with MPI_IN_PLACE */
            datatype = coll_sig->u.allgather.recvtype;
            count = coll_sig->u.allgather.recvcount;
            break;
          COLL_TYPE_INTRA_CASE(ALLGATHERV):
            /* the mean of the bytes, not of the elements: the ranks may use datatypes of
             * different sizes, and the rounded value must be the same on all of them */
            MPIR_Datatype_get_size_macro(coll_sig->u.allgatherv.recvtype, type_size);
            datatype = MPIR_BYTE_INTERNAL;
            count = MPIR_Csel_mean_count(coll_sig->u.allgatherv.recvcounts, comm_size, type_size);
            break;
          COLL_TYPE_ALL_CASE(GATHER):
            /* the receive side is valid only at the root, the send side elsewhere and at an
             * intercommunicator's root (MPI_ROOT), except at a root using MPI_IN_PLACE */
            if (coll_sig->u.gather.root == MPI_ROOT ||
                (coll_sig->comm_ptr->comm_kind == MPIR_COMM_KIND__INTRACOMM &&
                 coll_sig->u.gather.root == coll_sig->comm_ptr->rank)) {
                datatype = coll_sig->u.gather.recvtype;
                count = coll_sig->u.gather.recvcount;
            } else {
                datatype = coll_sig->u.gather.sendtype;
                count = coll_sig->u.gather.sendcount;
            }
            break;
          COLL_TYPE_ALL_CASE(SCATTER):
            if (coll_sig->u.scatter.root == MPI_ROOT ||
                (coll_sig->comm_ptr->comm_kind == MPIR_COMM_KIND__INTRACOMM &&
                 coll_sig->u.scatter.root == coll_sig->comm_ptr->rank)) {
                datatype = coll_sig->u.scatter.sendtype;
                count = coll_sig->u.scatter.sendcount;
            } else {
                datatype = coll_sig->u.scatter.recvtype;
                count = coll_sig->u.scatter.recvcount;
            }
            break;
          COLL_TYPE_INTRA_CASE(REDUCE_SCATTER):
            datatype = coll_sig->u.reduce_scatter.datatype;
            count = MPIR_Csel_mean_count(coll_sig->u.reduce_scatter.recvcounts, comm_size, 1);
            break;
          COLL_TYPE_ALL_CASE(REDUCE_SCATTER_BLOCK):
            datatype = coll_sig->u.reduce_scatter_block.datatype;
            count = coll_sig->u.reduce_scatter_block.recvcount;
            break;
          COLL_TYPE_ALL_CASE(SCAN):
            datatype = coll_sig->u.scan.datatype;
            count = coll_sig->u.scan.count;
            break;
          COLL_TYPE_ALL_CASE(EXSCAN):
            datatype = coll_sig->u.exscan.datatype;
            count = coll_sig->u.exscan.count;
            break;
        default:
            MPIR_Assert(0);
            return 0;
    }

    MPIR_Datatype_get_size_macro(datatype, type_size);
    return type_size * count;
}

/* The restriction checkers: bool (*func)(coll_sig, is_comm_const). Each returns the value and sets
 * *is_comm_const to whether the value is fixed for the comm, i.e. the same on every later call of
 * coll_sig->coll_type on coll_sig->comm_ptr. Whether it is fixed may depend on the comm and the
 * coll_type only, not on the call's arguments. A value may become fixed later, when it changes
 * for the last time. */
MPL_STATIC_INLINE_PREFIX bool MPIR_Csel_comm_size_is_pof2(MPIR_Csel_coll_sig_s * coll_sig,
                                                          bool * is_comm_const)
{
    *is_comm_const = true;
    return MPL_is_pof2(coll_sig->comm_ptr->local_size);
}

MPL_STATIC_INLINE_PREFIX bool MPIR_Csel_block_regular(MPIR_Csel_coll_sig_s * coll_sig,
                                                      bool * is_comm_const)
{
    *is_comm_const = false;
    const MPI_Aint *counts = NULL;
    switch (coll_sig->coll_type) {
          COLL_TYPE_ALL_CASE(REDUCE_SCATTER):
            counts = coll_sig->u.reduce_scatter.recvcounts;
            break;
        default:
            MPIR_Assert(0);
            return false;
    }

    for (int i = 1; i < coll_sig->comm_ptr->local_size; i++) {
        if (counts[i] != counts[0]) {
            return false;
        }
    }
    return true;
}

MPL_STATIC_INLINE_PREFIX bool MPIR_Csel_displs_ordered(MPIR_Csel_coll_sig_s * coll_sig,
                                                       bool * is_comm_const)
{
    const MPI_Aint *counts = NULL;
    const MPI_Aint *displs = NULL;
    switch (coll_sig->coll_type) {
          COLL_TYPE_ALL_CASE(ALLGATHERV):
            counts = coll_sig->u.allgatherv.recvcounts;
            displs = coll_sig->u.allgatherv.displs;
            break;
        default:
            *is_comm_const = true;
            return false;
    }

    *is_comm_const = false;
    MPI_Aint pos = 0;
    for (int i = 0; i < coll_sig->comm_ptr->local_size; i++) {
        if (pos != displs[i])
            return false;
        pos += counts[i];
    }
    return true;
}

/* The collectives where every rank passes MPI_IN_PLACE when one does, so the value is the same
 * on every rank of the call. Not defined for the rooted ones (gather, gatherv, scatter, scatterv,
 * reduce): there MPI_IN_PLACE is given at the root only, so the value would differ between ranks
 * and a selection on it could pick different algorithms on different ranks. */
MPL_STATIC_INLINE_PREFIX bool MPIR_Csel_sendbuf_inplace(MPIR_Csel_coll_sig_s * coll_sig,
                                                        bool * is_comm_const)
{
    *is_comm_const = false;
    switch (coll_sig->coll_type) {
          COLL_TYPE_ALL_CASE(ALLGATHER):
            return (coll_sig->u.allgather.sendbuf == MPI_IN_PLACE);
          COLL_TYPE_ALL_CASE(ALLGATHERV):
            return (coll_sig->u.allgatherv.sendbuf == MPI_IN_PLACE);
          COLL_TYPE_ALL_CASE(ALLTOALL):
            return (coll_sig->u.alltoall.sendbuf == MPI_IN_PLACE);
          COLL_TYPE_ALL_CASE(ALLTOALLV):
            return (coll_sig->u.alltoallv.sendbuf == MPI_IN_PLACE);
          COLL_TYPE_ALL_CASE(ALLTOALLW):
            return (coll_sig->u.alltoallw.sendbuf == MPI_IN_PLACE);
          COLL_TYPE_ALL_CASE(ALLREDUCE):
            return (coll_sig->u.allreduce.sendbuf == MPI_IN_PLACE);
          COLL_TYPE_ALL_CASE(REDUCE_SCATTER):
            return (coll_sig->u.reduce_scatter.sendbuf == MPI_IN_PLACE);
          COLL_TYPE_ALL_CASE(REDUCE_SCATTER_BLOCK):
            return (coll_sig->u.reduce_scatter_block.sendbuf == MPI_IN_PLACE);
          COLL_TYPE_ALL_CASE(SCAN):
            return (coll_sig->u.scan.sendbuf == MPI_IN_PLACE);
          COLL_TYPE_ALL_CASE(EXSCAN):
            return (coll_sig->u.exscan.sendbuf == MPI_IN_PLACE);
        default:
            fprintf(stderr, "is_sendbuf_inplace not defined for coll_type %d\n",
                    coll_sig->coll_type);
            MPIR_Assert(0);
            return false;
    }
}

MPL_STATIC_INLINE_PREFIX bool MPIR_Csel_op_is_builtin(MPIR_Csel_coll_sig_s * coll_sig,
                                                      bool * is_comm_const)
{
    *is_comm_const = false;
    switch (coll_sig->coll_type) {
          COLL_TYPE_ALL_CASE(ALLREDUCE):
            return HANDLE_IS_BUILTIN(coll_sig->u.allreduce.op);
          COLL_TYPE_ALL_CASE(REDUCE):
            return HANDLE_IS_BUILTIN(coll_sig->u.reduce.op);
          COLL_TYPE_ALL_CASE(REDUCE_SCATTER):
            return HANDLE_IS_BUILTIN(coll_sig->u.reduce_scatter.op);
          COLL_TYPE_ALL_CASE(REDUCE_SCATTER_BLOCK):
            return HANDLE_IS_BUILTIN(coll_sig->u.reduce_scatter_block.op);
          COLL_TYPE_ALL_CASE(SCAN):
            return HANDLE_IS_BUILTIN(coll_sig->u.scan.op);
          COLL_TYPE_ALL_CASE(EXSCAN):
            return HANDLE_IS_BUILTIN(coll_sig->u.exscan.op);
        default:
            fprintf(stderr, "is_op_builtin not defined for coll_type %d\n", coll_sig->coll_type);
            MPIR_Assert(0);
            return false;
    }
}

MPL_STATIC_INLINE_PREFIX bool MPIR_Csel_op_is_commutative(MPIR_Csel_coll_sig_s * coll_sig,
                                                          bool * is_comm_const)
{
    *is_comm_const = false;
    switch (coll_sig->coll_type) {
          COLL_TYPE_ALL_CASE(ALLREDUCE):
            return MPIR_Op_is_commutative(coll_sig->u.allreduce.op);
          COLL_TYPE_ALL_CASE(REDUCE):
            return MPIR_Op_is_commutative(coll_sig->u.reduce.op);
          COLL_TYPE_ALL_CASE(REDUCE_SCATTER):
            return MPIR_Op_is_commutative(coll_sig->u.reduce_scatter.op);
          COLL_TYPE_ALL_CASE(REDUCE_SCATTER_BLOCK):
            return MPIR_Op_is_commutative(coll_sig->u.reduce_scatter_block.op);
          COLL_TYPE_ALL_CASE(SCAN):
            return MPIR_Op_is_commutative(coll_sig->u.scan.op);
          COLL_TYPE_ALL_CASE(EXSCAN):
            return MPIR_Op_is_commutative(coll_sig->u.exscan.op);
        default:
            fprintf(stderr, "is_commutative not defined for coll_type %d\n", coll_sig->coll_type);
            MPIR_Assert(0);
            return false;
    }
}

MPL_STATIC_INLINE_PREFIX bool MPIR_Csel_is_hierarchical(MPIR_Csel_coll_sig_s * coll_sig,
                                                        bool * is_comm_const)
{
    *is_comm_const = true;
    return MPIR_Comm_is_parent_comm(coll_sig->comm_ptr);
}

MPL_STATIC_INLINE_PREFIX bool MPIR_Csel_is_node_consecutive(MPIR_Csel_coll_sig_s * coll_sig,
                                                            bool * is_comm_const)
{
    *is_comm_const = true;
    return MPII_Comm_is_node_consecutive(coll_sig->comm_ptr);
}

MPL_STATIC_INLINE_PREFIX bool MPIR_Csel_is_node_canonical(MPIR_Csel_coll_sig_s * coll_sig,
                                                          bool * is_comm_const)
{
    *is_comm_const = true;
    return MPII_Comm_is_node_canonical(coll_sig->comm_ptr);
}

/* a buffer this rank uses is device memory */
MPL_STATIC_INLINE_PREFIX bool MPIR_Csel_is_gpu_local(MPIR_Csel_coll_sig_s * coll_sig,
                                                     bool * is_comm_const)
{
    *is_comm_const = false;
    return coll_sig->flags & MPIR_COLL_SIG_FLAG__GPU_LOCAL;
}

/* every buffer this rank uses is device memory, and the user asserts all ranks do the same */
MPL_STATIC_INLINE_PREFIX bool MPIR_Csel_is_gpu_coll(MPIR_Csel_coll_sig_s * coll_sig,
                                                    bool * is_comm_const)
{
    *is_comm_const = false;
    return coll_sig->flags & MPIR_COLL_SIG_FLAG__GPU_COLL;
}

/* the CCL the ccl algorithm would use is built in and supports the op and datatype */
MPL_STATIC_INLINE_PREFIX bool MPIR_Csel_ccl_supported(MPIR_Csel_coll_sig_s * coll_sig,
                                                      bool * is_comm_const)
{
    *is_comm_const = false;
#ifdef ENABLE_CCLCOMM
    switch (coll_sig->coll_type) {
          COLL_TYPE_ALL_CASE(ALLREDUCE):
            return MPIR_CCL_allreduce_is_supported(coll_sig->u.allreduce.datatype,
                                                   coll_sig->u.allreduce.op);
        default:
            fprintf(stderr, "ccl_supported not defined for coll_type %d\n", coll_sig->coll_type);
            MPIR_Assert(0);
            return false;
    }
#else
    return false;
#endif
}

#include "coll_autogen.h"

#endif /* COLL_CSEL_H_INCLUDED */
