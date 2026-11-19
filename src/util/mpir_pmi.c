/*
 * Copyright (C) by Argonne National Laboratory
 *     See COPYRIGHT in top-level directory
 */

#include <mpir_pmi.h>
#include <mpiimpl.h>
#include "uthash.h"     /* for hash function */

/*
=== BEGIN_MPI_T_CVAR_INFO_BLOCK ===

categories:
    - name        : PMI
      description : cvars that control behavior of the PMI interface

cvars:
    - name        : MPIR_CVAR_PMI_VERSION
      category    : PMI
      type        : enum
      default     : auto
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : |-
        Variable to select runtime PMI version.
        1        - PMI (default)
        2        - PMI2
        x        - PMIx
        auto     - Auto-detect PMI version

    - name        : MPIR_CVAR_PMI_DISABLE_GROUP
      category    : PMI
      type        : boolean
      default     : 0
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : |-
        Set this cvar to true if PMI_Barrier_group or PMIx_Fence over a group is not supported.

=== END_MPI_T_CVAR_INFO_BLOCK ===
*/

/* -- define INFO_TYPE for PMI1 and PMI2 -- */
#ifdef USE_PMI2_SLURM
/* configure will only define ENABLE_PMI2 */
#define INFO_TYPE PMI2U_Info
#define INFO_TYPE_KEY(kv) (kv).key
#define INFO_TYPE_VAL(kv) (kv).value

#else
/* PMI_keyval_t and PMI2_keyval_t are compatible */
typedef struct {
    const char *key;
    const char *val;
} INFO_TYPE;
#define INFO_TYPE_KEY(kv) (kv).key
#define INFO_TYPE_VAL(kv) (kv).val

#endif /* define INFO_TYPE */

static int mpi_to_pmi_keyvals(MPIR_Info * info_ptr, INFO_TYPE ** kv_ptr, int *nkeys_ptr);
static int get_info_kv_vectors(int count, MPIR_Info * info_ptrs[],
                               INFO_TYPE *** kv_vectors, int **kv_sizes);
static void free_pmi_keyvals(INFO_TYPE ** kv, int size, int *counts);
static int parse_coord_file(const char *file);

static int pmi_version = 1;
static int pmi_subversion = 1;

static int pmi_max_key_size;
static int pmi_max_val_size;

static char *pmi_kvs_name;
static char *pmi_hostname;

static char *hwloc_topology_xmlfile;

#include "mpir_pmi1.inc"
#include "mpir_pmi2.inc"
#include "mpir_pmix.inc"

#define SWITCH_PMI(call_pmi1, call_pmi2, call_pmix) \
    switch (MPIR_CVAR_PMI_VERSION) { \
        case MPIR_CVAR_PMI_VERSION_1: \
            call_pmi1; \
            break; \
        case MPIR_CVAR_PMI_VERSION_2: \
            call_pmi2; \
            break; \
        case MPIR_CVAR_PMI_VERSION_x: \
            call_pmix; \
            break; \
        default: \
            MPIR_Assert(0); \
            break; \
    }


/* Check the environment for a PMI-1/2 or PMIx process manager */
static int detect_pmi_env(int *have_pmi_out, int *have_pmix_out)
{
    int have_pmi, have_pmix, env_int;
    const char *env_str = NULL;

    /* Env var PMI_SIZE is used for both PMI-1 and PMI-2. If enabled, PMI-1
     * has precedence over PMI-2 in the auto-detection. */
    if ((have_pmi = MPL_env2int("PMI_SIZE", &env_int)) < 0) {
        return MPI_ERR_INTERN;
    }

    if (!have_pmi) {
        int have_pmi_port, have_pmi_id;
        /* If neither of the two are set, check for PMI_PORT and PMI_ID
         * to cover hydra's -pmi-port option. */
        have_pmi_port = MPL_env2str("PMI_PORT", &env_str);
        have_pmi_id = MPL_env2int("PMI_ID", &env_int);
        if (have_pmi_id < 0) {
            return MPI_ERR_INTERN;
        }
        have_pmi = (have_pmi_port > 0) && (have_pmi_id > 0);
    }

    /* Env var PMIX_NAMESPACE is checked for PMIx */
    have_pmix = MPL_env2str("PMIX_NAMESPACE", &env_str);

    *have_pmi_out = have_pmi;
    *have_pmix_out = have_pmix;
    return MPI_SUCCESS;
}

static int check_MPIR_CVAR_PMI_VERSION(int have_pmi, int have_pmix)
{
    int mpi_errno = MPI_SUCCESS;

    if (MPIR_CVAR_PMI_VERSION == MPIR_CVAR_PMI_VERSION_auto) {
        /* Auto-detection of PMI version */
        if (have_pmi && have_pmix) {
            /* There is something wrong with the runtime environment.
             * Multiple PMI versions are detected. */
            MPIR_ERR_SET(mpi_errno, MPI_ERR_INTERN, "**pmi_version_auto_ambiguous");
        } else if (!have_pmi && !have_pmix) {
            /* No PMI version could be detected: Assume singleton case.
             * Use any available interface to ensure MPI rank, size etc. are
             * initialized for singleton in later steps. */
#ifdef ENABLE_PMI1
            MPIR_CVAR_PMI_VERSION = MPIR_CVAR_PMI_VERSION_1;
#elif defined(ENABLE_PMI2)
            MPIR_CVAR_PMI_VERSION = MPIR_CVAR_PMI_VERSION_2;
#elif defined(ENABLE_PMIX)
            MPIR_CVAR_PMI_VERSION = MPIR_CVAR_PMI_VERSION_x;
#else
            /* Never end up here, at least one of the three interfaces needs to be available. */
            return MPI_ERR_INTERN;
#endif
        } else if (have_pmi) {
#ifdef ENABLE_PMI1
            MPIR_CVAR_PMI_VERSION = MPIR_CVAR_PMI_VERSION_1;
#elif defined(ENABLE_PMI2)
            MPIR_CVAR_PMI_VERSION = MPIR_CVAR_PMI_VERSION_2;
#else
            /* Runtime environment uses PMI-1 or PMI-2 but none of the two
             * is enabled in the MPI lib. We cannot proceed. */
            MPIR_ERR_SET1(mpi_errno, MPI_ERR_INTERN, "**pmi_version_auto_not_supported",
                          "**pmi_version_auto_not_supported %s", "PMI-1 or PMI-2");
#endif

        } else if (have_pmix) {
#ifdef ENABLE_PMIX
            MPIR_CVAR_PMI_VERSION = MPIR_CVAR_PMI_VERSION_x;
#else
            /* Runtime environment uses PMIx but this is not enabled in the
             * MPI lib. We cannot proceed. */
            MPIR_ERR_SET1(mpi_errno, MPI_ERR_INTERN, "**pmi_version_auto_not_supported",
                          "**pmi_version_auto_not_supported %s", "PMIx");
#endif
        }
    } else {
        /* Adjust MPIR_CVAR_PMI_VERSION if the default is disabled */
#ifndef ENABLE_PMI1
        if (MPIR_CVAR_PMI_VERSION == MPIR_CVAR_PMI_VERSION_1) {
#if defined(ENABLE_PMI2)
            MPIR_CVAR_PMI_VERSION = MPIR_CVAR_PMI_VERSION_2;
#elif defined(ENABLE_PMIX)
            MPIR_CVAR_PMI_VERSION = MPIR_CVAR_PMI_VERSION_x;
#else
            return MPI_ERR_INTERN;
#endif
        }
#endif

        /* Error if user select PMI2 but it is disabled */
#ifndef ENABLE_PMI2
        if (MPIR_CVAR_PMI_VERSION == MPIR_CVAR_PMI_VERSION_2) {
            return MPI_ERR_INTERN;
        }
#endif

        /* Error if user select PMIx but it is disabled */
#ifndef ENABLE_PMIX
        if (MPIR_CVAR_PMI_VERSION == MPIR_CVAR_PMI_VERSION_x) {
            return MPI_ERR_INTERN;
        }
#endif
    }

    return mpi_errno;
}

/* When user call MPIR_pmi_finalize, we will postpone the actual PMI_Finalize
 * and set finalize_pending flag instead. The exit hook will call PMI_Finalize
 * when the finalize_pending flag is set. This is to prevent an abnormal exit
 * to show up as a normal exit.
 */
static int finalize_pending = 0;
static void MPIR_pmi_finalize_on_exit(void)
{
    if (finalize_pending > 0) {
        SWITCH_PMI(pmi1_exit(), pmi2_exit(), pmix_exit());
    }
}

/* The kvs name identifies the world in dynamic processes (e.g. MPI_Comm_connect),
 * so singletons need names that differ across processes and hosts. The PMI
 * client's singleton name may be a constant or only unique within a host. Keep
 * the "singinit-" prefix, which the PMI-1 client recognizes. */
static void set_singleton_kvs_name(void)
{
    char hostname[64];
    if (gethostname(hostname, sizeof(hostname)) != 0) {
        hostname[0] = '\0';
    }
    hostname[sizeof(hostname) - 1] = '\0';

    MPL_free(pmi_kvs_name);
    pmi_kvs_name = MPL_malloc(MPIR_NAMESPACE_MAX, MPL_MEM_OTHER);
    snprintf(pmi_kvs_name, MPIR_NAMESPACE_MAX, "singinit-%s-%d", hostname, (int) getpid());
}

int MPIR_pmi_init(void)
{
    int mpi_errno = MPI_SUCCESS;
    static bool pmi_connected = false;

    if (finalize_pending > 0) {
        finalize_pending--;
    }
    int have_pmi, have_pmix;
    mpi_errno = detect_pmi_env(&have_pmi, &have_pmix);
    MPIR_ERR_CHECK(mpi_errno);

    mpi_errno = check_MPIR_CVAR_PMI_VERSION(have_pmi, have_pmix);
    MPIR_ERR_CHECK(mpi_errno);

    /* See if the user wants to override our default values */
    MPL_env2int("PMI_VERSION", &pmi_version);
    MPL_env2int("PMI_SUBVERSION", &pmi_subversion);

    int has_parent, rank, size, appnum = -1;
    SWITCH_PMI(mpi_errno = pmi1_init(&has_parent, &rank, &size, &appnum),
               mpi_errno = pmi2_init(&has_parent, &rank, &size, &appnum),
               mpi_errno = pmix_init(&has_parent, &rank, &size, &appnum));
    MPIR_ERR_CHECK(mpi_errno);

    const char *hostname;
    if (MPL_env2str("PMI_HOSTNAME", &hostname)) {
        pmi_hostname = MPL_strdup(hostname);
    }

    bool is_singleton = !have_pmi && !have_pmix;
    unsigned world_id = 0;
    if (is_singleton) {
        set_singleton_kvs_name();
        world_id = getpid();
    } else if (pmi_kvs_name) {
        HASH_FNV(pmi_kvs_name, strlen(pmi_kvs_name), world_id);
    }

    if (!MPIR_CVAR_FINALIZE_ATEXIT && !pmi_connected) {
        /* Register finalization of PM connection in exit handler */
        mpi_errno = atexit(MPIR_pmi_finalize_on_exit);
        MPIR_ERR_CHKANDJUMP1(mpi_errno != 0, mpi_errno, MPI_ERR_OTHER,
                             "**atexit", "**atexit %d", mpi_errno);
    }
    pmi_connected = true;

    int world_idx = MPIR_add_world(pmi_kvs_name, size);
    MPIR_Assertp(world_idx == 0);

    MPIR_Process.has_parent = has_parent;
    MPIR_Process.rank = rank;
    MPIR_Process.size = size;
    MPIR_Process.appnum = appnum;
    MPIR_Process.world_id = world_id;

    MPIR_Process.node_map = (int *) MPL_malloc(size * sizeof(int), MPL_MEM_ADDRESS);

    mpi_errno = MPIR_build_nodemap(MPIR_Process.node_map, size, &MPIR_Process.num_nodes);
    MPIR_ERR_CHECK(mpi_errno);

    /* allocate and populate MPIR_Process.node_local_map and MPIR_Process.node_root_map */
    mpi_errno = MPIR_build_locality();

    /* if MPIR_pmi_barrier_group is not supported, set MPIR_CVAR_PMI_DISABLE_GROUP */
    if (MPIR_pmi_barrier_group(MPIR_PMI_GROUP_SELF, 0, NULL) != MPI_SUCCESS) {
        MPIR_CVAR_PMI_DISABLE_GROUP = 1;
    }

    if (strcmp(MPIR_CVAR_COORDINATES_FILE, "")) {
        mpi_errno = parse_coord_file(MPIR_CVAR_COORDINATES_FILE);
        MPIR_ERR_CHECK(mpi_errno);
    }

    /* rank 0 dumps coordinates for debugging */
    if (rank == 0) {
        if (MPIR_CVAR_COORDINATES_DUMP) {
            FILE *outfile = fopen("coords", "w");
            for (int i = 0; i < size; i++) {
                fprintf(outfile, "%d:", i);
                for (int j = 0; j < MPIR_Process.coords_dims; j++) {
                    fprintf(outfile, " %d", MPIR_Process.coords[i * MPIR_Process.coords_dims +
                                                                MPIR_Process.coords_dims - 1 - j]);
                }
                fprintf(outfile, "\n");
            }
            fclose(outfile);
        }
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static void free_hwloc_topology(void);

void MPIR_pmi_finalize(void)
{
    /* Finalize of PM interface happens in exit handler,
     * here: free allocated memory */
    MPL_free(pmi_kvs_name);
    pmi_kvs_name = NULL;
    MPL_free(pmi_hostname);
    pmi_hostname = NULL;

    MPL_free(MPIR_Process.node_map);
    MPL_free(MPIR_Process.node_root_map);
    MPL_free(MPIR_Process.node_local_map);

    MPL_free(hwloc_topology_xmlfile);
    hwloc_topology_xmlfile = NULL;
    MPL_free(MPIR_Process.coords);

#ifdef HAVE_HWLOC
    free_hwloc_topology();
#endif

    if (MPIR_CVAR_FINALIZE_ATEXIT) {
        SWITCH_PMI(pmi1_exit(), pmi2_exit(), pmix_exit());
    } else {
        /* delay PMI_Finalize to the exit hook */
        finalize_pending++;
    }
}

void MPIR_pmi_abort(int exit_code, const char *error_msg)
{
    SWITCH_PMI(pmi1_abort(exit_code, error_msg),
               pmi2_abort(exit_code, error_msg), pmix_abort(exit_code, error_msg));
}

/* getters for internal constants */
int MPIR_pmi_max_key_size(void)
{
    return pmi_max_key_size;
}

int MPIR_pmi_max_val_size(void)
{
    return pmi_max_val_size;
}

const char *MPIR_pmi_job_id(void)
{
    return (const char *) pmi_kvs_name;
}

const char *MPIR_pmi_hostname(void)
{
    return (const char *) pmi_hostname;
}

/* wrapper functions */
int MPIR_pmi_kvs_put(const char *key, const char *val)
{
    int mpi_errno = MPI_SUCCESS;

    SWITCH_PMI(mpi_errno = pmi1_put(key, val),
               mpi_errno = pmi2_put(key, val), mpi_errno = pmix_put(key, val));
    return mpi_errno;
}

/* NOTE: src is a hint, use src = -1 if not known */
int MPIR_pmi_kvs_get(int src, const char *key, char *val, int val_size)
{
    int mpi_errno = MPI_SUCCESS;

    SWITCH_PMI(mpi_errno = pmi1_get(src, key, val, val_size),
               mpi_errno = pmi2_get(src, key, val, val_size),
               mpi_errno = pmix_get(src, key, val, val_size));
    return mpi_errno;
}

int MPIR_pmi_kvs_parent_get(const char *key, char *val, int val_size)
{
    int mpi_errno = MPI_SUCCESS;

    /* Process needs to have a parent to use this function */
    if (!MPIR_Process.has_parent) {
        return MPI_ERR_INTERN;
    }

    SWITCH_PMI(mpi_errno = pmi1_get_parent(key, val, val_size),
               mpi_errno = pmi2_get_parent(key, val, val_size),
               mpi_errno = pmix_get_parent(key, val, val_size));
    return mpi_errno;
}

char *MPIR_pmi_get_jobattr(const char *key)
{
    char *valbuf = NULL;

#ifdef PMI_FROM_3RD_PARTY
    /* assume 3rd party pmi (e.g. Cray, Slurm, OpenPMIx) does not support special keys */
    /* exception: PMIX_ANL_MAP is a standard PMIx attribute, and pmix_get_jobattr
     * fetches it with PMIX_OPTIONAL so a server that lacks it cannot block us */
    if (MPIR_CVAR_PMI_VERSION != MPIR_CVAR_PMI_VERSION_x || strcmp(key, "PMI_process_mapping") != 0) {
        goto fn_exit;
    }
#endif

    valbuf = MPL_malloc(pmi_max_val_size, MPL_MEM_OTHER);
    if (!valbuf) {
        goto fn_exit;
    }

    bool found = false;
    SWITCH_PMI(found = pmi1_get_jobattr(key, valbuf),
               found = pmi2_get_jobattr(key, valbuf), found = pmix_get_jobattr(key, valbuf));

    if (!found) {
        MPL_free(valbuf);
        valbuf = NULL;
    }

  fn_exit:
    return valbuf;
}

int MPIR_pmi_build_nodemap(int *nodemap, int sz)
{
    int mpi_errno = MPI_SUCCESS;
    char *process_mapping = MPIR_pmi_get_jobattr("PMI_process_mapping");
    if (process_mapping) {
        int mpl_err = MPL_rankmap_str_to_array(process_mapping, sz, nodemap);
        MPIR_ERR_CHKINTERNAL(mpl_err, mpi_errno,
                             "unable to populate node ids from PMI_process_mapping");
        MPL_free(process_mapping);
    } else if (MPIR_CVAR_PMI_VERSION == MPIR_CVAR_PMI_VERSION_x) {
        mpi_errno = pmix_build_nodemap(nodemap, sz);
    } else {
        /* build nodemap based on allgather hostnames */
        mpi_errno = MPIR_pmi_build_nodemap_fallback(sz, MPIR_Process.rank, nodemap);
    };
  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* ---- utils functions ---- */

int MPIR_pmi_barrier(void)
{
    int mpi_errno = MPI_SUCCESS;
    SWITCH_PMI(mpi_errno = pmi1_barrier(), mpi_errno = pmi2_barrier(), mpi_errno = pmix_barrier());
    return mpi_errno;
}

int MPIR_pmi_barrier_only(void)
{
    int mpi_errno = MPI_SUCCESS;
    SWITCH_PMI(mpi_errno = pmi1_barrier(), mpi_errno = pmi2_barrier(), mpi_errno =
               pmix_barrier_only());
    return mpi_errno;
}

int MPIR_pmi_barrier_local(void)
{
    int mpi_errno = MPI_SUCCESS;
    SWITCH_PMI(mpi_errno = pmi1_barrier_local(),
               mpi_errno = pmi2_barrier_local(), mpi_errno = pmix_barrier_local());
    return mpi_errno;
}

/* Barrier over a group of processes. If stringtag is not NULL, it should work from multiple threads. */
int MPIR_pmi_barrier_group(int *group, int count, const char *stringtag)
{
    int mpi_errno = MPI_SUCCESS;
    SWITCH_PMI(mpi_errno = pmi1_barrier_group(group, count, stringtag),
               mpi_errno = pmi2_barrier_group(group, count, stringtag),
               mpi_errno = pmix_barrier_group(group, count, stringtag));
    return mpi_errno;
}

/* is_local is a hint that we optimize for node local access when we can */
static int optimized_put(const char *key, const char *val, int is_local)
{
    int mpi_errno = MPI_SUCCESS;
    SWITCH_PMI(mpi_errno = pmi1_optimized_put(key, val, is_local),
               mpi_errno = pmi2_optimized_put(key, val, is_local),
               mpi_errno = pmix_optimized_put(key, val, is_local));
    return mpi_errno;
}

static int optimized_get(int src, const char *key, char *val, int valsize, int is_local)
{
    int mpi_errno = MPI_SUCCESS;
    SWITCH_PMI(mpi_errno = pmi1_optimized_get(src, key, val, valsize, is_local),
               mpi_errno = pmi2_optimized_get(src, key, val, valsize, is_local),
               mpi_errno = pmix_optimized_get(src, key, val, valsize, is_local));
    return mpi_errno;
}

/* higher-level binary put/get:
 * 1. binary encoding/decoding
 * 2. chops long values into multiple segments
 * 3. uses optimized_put/get for the case of node-level access
 */
static int put_ex_segs(const char *key, const void *buf, int bufsize, int is_local)
{
    int mpi_errno = MPI_SUCCESS;
    char *val = MPL_malloc(pmi_max_val_size, MPL_MEM_OTHER);
    /* reserve some spaces for '\0' and maybe newlines
     * (depends on pmi implementations, and may not be sufficient) */
    int segsize = (pmi_max_val_size - 2) / 2;
    if (bufsize < segsize) {
        int len;
        int rc = MPL_hex_encode(buf, bufsize, val, pmi_max_val_size, &len);
        MPIR_Assertp(rc == MPL_SUCCESS);
        mpi_errno = optimized_put(key, val, is_local);
        MPIR_ERR_CHECK(mpi_errno);
    } else {
        int num_segs = bufsize / segsize;
        if (bufsize % segsize > 0) {
            num_segs++;
        }
        snprintf(val, pmi_max_val_size, "segments=%d", num_segs);
        mpi_errno = MPIR_pmi_kvs_put(key, val);
        MPIR_ERR_CHECK(mpi_errno);
        for (int i = 0; i < num_segs; i++) {
            char seg_key[50];
            snprintf(seg_key, sizeof(seg_key), "%s-seg-%d/%d", key, i + 1, num_segs);
            int n = segsize;
            if (i == num_segs - 1) {
                n = bufsize - segsize * (num_segs - 1);
            }
            int len;
            int rc = MPL_hex_encode((char *) buf + i * segsize, n, val, pmi_max_val_size, &len);
            MPIR_Assertp(rc == MPL_SUCCESS);
            mpi_errno = optimized_put(seg_key, val, is_local);
            MPIR_ERR_CHECK(mpi_errno);
        }
    }

  fn_exit:
    MPL_free(val);
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static int get_ex_segs(int src, const char *key, void *buf, int *p_size, int is_local)
{
    int mpi_errno = MPI_SUCCESS;

    int bufsize = *p_size;
    char *val = MPL_malloc(pmi_max_val_size, MPL_MEM_OTHER);
    int segsize = (pmi_max_val_size - 1) / 2;

    int got_size;
    int rc;
    int len_out;

    mpi_errno = optimized_get(src, key, val, pmi_max_val_size, is_local);
    MPIR_ERR_CHECK(mpi_errno);
    if (strncmp(val, "segments=", 9) == 0) {
        int num_segs = atoi(val + 9);
        got_size = 0;
        for (int i = 0; i < num_segs; i++) {
            char seg_key[50];
            snprintf(seg_key, sizeof(seg_key), "%s-seg-%d/%d", key, i + 1, num_segs);
            mpi_errno = optimized_get(src, seg_key, val, pmi_max_val_size, is_local);
            MPIR_ERR_CHECK(mpi_errno);
            rc = MPL_hex_decode(val, (char *) buf + i * segsize, bufsize - i * segsize, &len_out);
            MPIR_Assertp(rc == MPL_SUCCESS);
            got_size += len_out;
        }
    } else {
        rc = MPL_hex_decode(val, (char *) buf, bufsize, &len_out);
        got_size = len_out;
    }
    MPIR_Assert(got_size <= bufsize);
    if (got_size < bufsize) {
        /* fill the remaining buffer 0 */
        memset((char *) buf + got_size, 0, bufsize - got_size);
    }

    *p_size = got_size;

  fn_exit:
    MPL_free(val);
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static int put_ex(const char *key, const void *buf, int bufsize, int is_local)
{
    int mpi_errno = MPI_SUCCESS;
    SWITCH_PMI(mpi_errno = put_ex_segs(key, buf, bufsize, is_local),
               mpi_errno = put_ex_segs(key, buf, bufsize, is_local),
               mpi_errno = pmix_put_binary(key, buf, bufsize, is_local));
    return mpi_errno;
}

static int get_ex(int src, const char *key, void *buf, int *p_size, int is_local)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Assert(p_size);
    MPIR_Assert(*p_size > 0);
    SWITCH_PMI(mpi_errno = get_ex_segs(src, key, buf, p_size, is_local),
               mpi_errno = get_ex_segs(src, key, buf, p_size, is_local),
               mpi_errno = pmix_get_binary(src, key, buf, p_size, is_local));
    return mpi_errno;
}

static int optional_bcast_barrier(MPIR_PMI_DOMAIN domain)
{
    /* unless bcast is skipped altogether */
    if (domain == MPIR_PMI_DOMAIN_ALL && MPIR_Process.size == 1) {
        return MPI_SUCCESS;
    } else if (domain == MPIR_PMI_DOMAIN_NODE_ROOTS && MPIR_Process.num_nodes == 1) {
        return MPI_SUCCESS;
    } else if (domain == MPIR_PMI_DOMAIN_LOCAL && MPIR_Process.size == MPIR_Process.num_nodes) {
        return MPI_SUCCESS;
    }

    int mpi_errno = MPI_SUCCESS;
    SWITCH_PMI(mpi_errno = pmi1_optional_bcast_barrier(domain),
               mpi_errno = pmi2_optional_bcast_barrier(domain),
               mpi_errno = pmix_optional_bcast_barrier(domain));
    return mpi_errno;
}

int MPIR_pmi_bcast(void *buf, int bufsize, MPIR_PMI_DOMAIN domain)
{
    int mpi_errno = MPI_SUCCESS;

    int rank = MPIR_Process.rank;
    int local_node_id = MPIR_Process.node_map[rank];
    int node_root = MPIR_Process.node_root_map[local_node_id];
    int is_node_root = (node_root == rank);

    int in_domain, is_root, is_local, bcast_size;
    if (domain == MPIR_PMI_DOMAIN_NODE_ROOTS && !is_node_root) {
        in_domain = 0;
    } else {
        in_domain = 1;
    }
    if (rank == 0 || (domain == MPIR_PMI_DOMAIN_LOCAL && is_node_root)) {
        is_root = 1;
    } else {
        is_root = 0;
    }
    is_local = (domain == MPIR_PMI_DOMAIN_LOCAL);

    bcast_size = MPIR_Process.size;
    if (domain == MPIR_PMI_DOMAIN_NODE_ROOTS) {
        bcast_size = MPIR_Process.num_nodes;
    } else if (domain == MPIR_PMI_DOMAIN_LOCAL) {
        bcast_size = MPIR_Process.local_size;
    }
    if (bcast_size == 1) {
        in_domain = 0;
    }

    char key[50];
    int root;
    static int bcast_seq = 0;

    if (!in_domain) {
        /* PMI_Barrier may require all process to participate */
        mpi_errno = optional_bcast_barrier(domain);
        MPIR_ERR_CHECK(mpi_errno);
    } else {
        MPIR_Assert(buf);
        MPIR_Assert(bufsize > 0);

        bcast_seq++;

        root = 0;
        if (domain == MPIR_PMI_DOMAIN_LOCAL) {
            root = node_root;
        }
        /* add root to the key since potentially we may have multiple root(s)
         * on a single node due to odd-even-cliques */
        snprintf(key, sizeof(key), "-bcast-%d-%d", bcast_seq, root);

        if (is_root) {
            mpi_errno = put_ex(key, buf, bufsize, is_local);
            MPIR_ERR_CHECK(mpi_errno);
        }

        mpi_errno = optional_bcast_barrier(domain);
        MPIR_ERR_CHECK(mpi_errno);

        if (!is_root) {
            int got_size = bufsize;
            mpi_errno = get_ex(root, key, buf, &got_size, is_local);
            MPIR_ERR_CHECK(mpi_errno);
        }
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIR_pmi_allgather(const void *sendbuf, int sendsize, void *recvbuf, int recvsize,
                       MPIR_PMI_DOMAIN domain)
{
    int mpi_errno = MPI_SUCCESS;

    MPIR_Assert(domain != MPIR_PMI_DOMAIN_LOCAL);

    int local_node_id = MPIR_Process.node_map[MPIR_Process.rank];
    int is_node_root = (MPIR_Process.node_root_map[local_node_id] == MPIR_Process.rank);
    int in_domain = 1;
    if (domain == MPIR_PMI_DOMAIN_NODE_ROOTS && !is_node_root) {
        in_domain = 0;
    }

    static int allgather_seq = 0;
    allgather_seq++;

    char key[50];
    snprintf(key, sizeof(key), "-allgather-%d-%d", allgather_seq, MPIR_Process.rank);

    if (in_domain) {
        mpi_errno = put_ex(key, sendbuf, sendsize, 0);
        MPIR_ERR_CHECK(mpi_errno);
    }

    mpi_errno = MPIR_pmi_barrier();
    MPIR_ERR_CHECK(mpi_errno);

    if (in_domain) {
        int domain_size = MPIR_Process.size;
        if (domain == MPIR_PMI_DOMAIN_NODE_ROOTS) {
            domain_size = MPIR_Process.num_nodes;
        }
        for (int i = 0; i < domain_size; i++) {
            int rank = i;
            if (domain == MPIR_PMI_DOMAIN_NODE_ROOTS) {
                rank = MPIR_Process.node_root_map[i];
            }
            snprintf(key, sizeof(key), "-allgather-%d-%d", allgather_seq, rank);
            int got_size = recvsize;
            mpi_errno = get_ex(rank, key, (unsigned char *) recvbuf + i * recvsize, &got_size, 0);
            MPIR_ERR_CHECK(mpi_errno);
        }
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* This version assumes shm_buf is shared across local procs. Each process
 * participate in the gather part by distributing the task over local procs.
 *
 * NOTE: the behavior is different with MPIR_pmi_allgather when domain is
 * MPIR_PMI_DOMAIN_NODE_ROOTS. With MPIR_pmi_allgather, only the root_nodes participate.
 */
int MPIR_pmi_allgather_shm(const void *sendbuf, int sendsize, void *shm_buf, int recvsize,
                           MPIR_PMI_DOMAIN domain)
{
    int mpi_errno = MPI_SUCCESS;

    MPIR_Assert(domain != MPIR_PMI_DOMAIN_LOCAL);

    int rank = MPIR_Process.rank;
    int size = MPIR_Process.size;
    int local_size = MPIR_Process.local_size;
    int local_rank = MPIR_Process.local_rank;
    int local_node_id = MPIR_Process.node_map[rank];
    int node_root = MPIR_Process.node_root_map[local_node_id];
    int is_node_root = (node_root == MPIR_Process.rank);

    static int allgather_shm_seq = 0;
    allgather_shm_seq++;

    char key[50];
    snprintf(key, sizeof(key), "-allgather-shm-%d-%d", allgather_shm_seq, rank);

    /* in roots-only, non-roots would skip the put */
    if (domain != MPIR_PMI_DOMAIN_NODE_ROOTS || is_node_root) {
        mpi_errno = put_ex(key, (unsigned char *) sendbuf, sendsize, 0);
        MPIR_ERR_CHECK(mpi_errno);
    }

    mpi_errno = MPIR_pmi_barrier();
    MPIR_ERR_CHECK(mpi_errno);

    /* Each rank need get val from "size" ranks, divide the task evenly over local ranks */
    if (domain == MPIR_PMI_DOMAIN_NODE_ROOTS) {
        size = MPIR_Process.num_nodes;
    }
    int per_local_rank = size / local_size;
    if (per_local_rank * local_size < size) {
        per_local_rank++;
    }
    int start = local_rank * per_local_rank;
    int end = start + per_local_rank;
    if (end > size) {
        end = size;
    }
    for (int i = start; i < end; i++) {
        int src = i;
        if (domain == MPIR_PMI_DOMAIN_NODE_ROOTS) {
            src = MPIR_Process.node_root_map[i];
        }
        snprintf(key, sizeof(key), "-allgather-shm-%d-%d", allgather_shm_seq, src);
        int got_size = recvsize;
        mpi_errno = get_ex(src, key, (unsigned char *) shm_buf + i * recvsize, &got_size, 0);
        MPIR_ERR_CHECK(mpi_errno);
        MPIR_Assert(got_size <= recvsize);
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* NOTE: since groups may overlap, we need two barriers to control the access epoch.
 *       However, our usage is to exchange business cards, which are constants between
 *       epochs. Thus, we provide a shortcut: one name is given and it is not NULL, we
 *       omit the last barrier.
 */
int MPIR_pmi_allgather_group(const char *name, const void *sendbuf, int sendsize, void *recvbuf,
                             int recvsize, int *group, int count, const char *stringtag)
{
    int mpi_errno = MPI_SUCCESS;

    MPIR_Assert(!MPIR_CVAR_PMI_DISABLE_GROUP);
    MPIR_Assert(count > 0);

    /* check the support of MPIR_pmi_barrier_group */
    mpi_errno = MPIR_pmi_barrier_group(MPIR_PMI_GROUP_SELF, 0, NULL);
    MPIR_ERR_CHECK(mpi_errno);


    int is_local = 0;
    char key[50];
    if (name) {
        snprintf(key, sizeof(key), "-%s-%d", name, MPIR_Process.rank);
    } else {
        snprintf(key, sizeof(key), "-allgather-group-%d", MPIR_Process.rank);
    }

    mpi_errno = put_ex(key, sendbuf, sendsize, is_local);
    MPIR_ERR_CHECK(mpi_errno);

    /* FIXME: set stringtag to thread id */
    mpi_errno = MPIR_pmi_barrier_group(group, count, stringtag);
    MPIR_ERR_CHECK(mpi_errno);

    for (int i = 0; i < count; i++) {
        if (name) {
            snprintf(key, sizeof(key), "-%s-%d", name, group[i]);
        } else {
            snprintf(key, sizeof(key), "-allgather-group-%d", group[i]);
        }
        int got_size = recvsize;
        mpi_errno = get_ex(group[i], key, (unsigned char *) recvbuf + i * recvsize, &got_size,
                           is_local);
        MPIR_ERR_CHECK(mpi_errno);
    }

    if (!name) {
        mpi_errno = put_ex(key, sendbuf, sendsize, is_local);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIR_pmi_get_universe_size(int *universe_size)
{
    int mpi_errno = MPI_SUCCESS;
    SWITCH_PMI(mpi_errno = pmi1_get_universe_size(universe_size),
               mpi_errno = pmi2_get_universe_size(universe_size),
               mpi_errno = pmix_get_universe_size(universe_size));
    return mpi_errno;
}

/* NOTE: MPIR_pmi_spawn_multiple is to be called by a single root spawning process */
int MPIR_pmi_spawn_multiple(int count, char *commands[], char **argvs[],
                            const int maxprocs[], MPIR_Info * info_ptrs[],
                            int num_preput_keyval, struct MPIR_PMI_KEYVAL *preput_keyvals,
                            int *pmi_errcodes)
{
    int mpi_errno = MPI_SUCCESS;
#ifdef NO_PMI_SPAWN_MULTIPLE
    /* legacy bgq system does not have PMI_Spawn_multiple */
    MPIR_ERR_SETANDJUMP1(mpi_errno, MPI_ERR_OTHER,
                         "**pmi_spawn_multiple", "**pmi_spawn_multiple %d", 0);
#elif defined(USE_PMI2_SLURM)
    mpi_errno = pmi2_spawn_slurm(count, commands, argvs, maxprocs, info_ptrs,
                                 num_preput_keyval, preput_keyvals, pmi_errcodes);
#else
    SWITCH_PMI(mpi_errno = pmi1_spawn(count, commands, argvs, maxprocs, info_ptrs,
                                      num_preput_keyval, preput_keyvals, pmi_errcodes),
               mpi_errno = pmi2_spawn(count, commands, argvs, maxprocs, info_ptrs,
                                      num_preput_keyval, preput_keyvals, pmi_errcodes),
               mpi_errno = pmix_spawn(count, commands, argvs, maxprocs, info_ptrs,
                                      num_preput_keyval, preput_keyvals, pmi_errcodes));
#endif
    return mpi_errno;
}

int MPIR_pmi_publish(const char name[], const char port[])
{
    int mpi_errno = MPI_SUCCESS;
    SWITCH_PMI(mpi_errno = pmi1_publish(name, port),
               mpi_errno = pmi2_publish(name, port), mpi_errno = pmix_publish(name, port));
    return mpi_errno;
}

int MPIR_pmi_lookup(const char name[], char port[], int port_len)
{
    int mpi_errno = MPI_SUCCESS;
    SWITCH_PMI(mpi_errno = pmi1_lookup(name, port, port_len),
               mpi_errno = pmi2_lookup(name, port, port_len),
               mpi_errno = pmix_lookup(name, port, port_len));
    return mpi_errno;
}

int MPIR_pmi_unpublish(const char name[])
{
    int mpi_errno = MPI_SUCCESS;
    SWITCH_PMI(mpi_errno = pmi1_unpublish(name),
               mpi_errno = pmi2_unpublish(name), mpi_errno = pmix_unpublish(name));
    return mpi_errno;
}

/* ---- hwloc functions ---- */
#ifdef HAVE_HWLOC

#include "hwloc.h"

enum {
    GOT_HWLOC_TOPOLOGY_NONE,
    GOT_HWLOC_TOPOLOGY_FALLBACK,
    GOT_HWLOC_TOPOLOGY_PMIX,
};
static int got_hwloc_topology = GOT_HWLOC_TOPOLOGY_NONE;
static hwloc_topology_t hwloc_topology;
#ifdef HAVE_PMIX_LOAD_TOPOLOGY
static pmix_topology_t ptopo;
#endif

static int fallback_load_hwloc_topology(void)
{
    int mpi_errno = MPI_SUCCESS;

    hwloc_topology_init(&hwloc_topology);
    char *xmlfile = MPIR_pmi_get_jobattr("PMI_hwloc_xmlfile");
    if (xmlfile != NULL) {
        int rc;
        rc = hwloc_topology_set_xml(hwloc_topology, xmlfile);
        if (rc == 0) {
            /* To have hwloc still actually call OS-specific hooks, the
             * HWLOC_TOPOLOGY_FLAG_IS_THISSYSTEM has to be set to assert that the loaded
             * file is really the underlying system. */
            hwloc_topology_set_flags(hwloc_topology, HWLOC_TOPOLOGY_FLAG_IS_THISSYSTEM);
        }
        MPL_free(xmlfile);
    }

    hwloc_topology_set_io_types_filter(hwloc_topology, HWLOC_TYPE_FILTER_KEEP_ALL);
    if (hwloc_topology_load(hwloc_topology) == 0) {
        got_hwloc_topology = GOT_HWLOC_TOPOLOGY_FALLBACK;
    } else {
        mpi_errno = MPI_ERR_INTERN;
    }

    return mpi_errno;
}

static void free_hwloc_topology(void)
{
    if (got_hwloc_topology == GOT_HWLOC_TOPOLOGY_FALLBACK) {
        hwloc_topology_destroy(hwloc_topology);
    }
    /* A topology from PMIx_Load_topology() belongs to the PMIx library,
     * which frees it when the client finalizes (OpenPMIx 5.0.10 and 6.1.0
     * and later do; earlier versions leak it).  Destroying it here is a
     * double free with the newer versions, so just drop our reference. */
    got_hwloc_topology = GOT_HWLOC_TOPOLOGY_NONE;
}

int MPIR_pmi_load_hwloc_topology(MPIR_pmi_topology_t * topo)
{
    int mpi_errno = MPI_SUCCESS;

    if (got_hwloc_topology != GOT_HWLOC_TOPOLOGY_NONE) {
        goto fn_got;
    }
#ifdef HAVE_PMIX_LOAD_TOPOLOGY
    if (MPIR_CVAR_PMI_VERSION == MPIR_CVAR_PMI_VERSION_x) {
        PMIX_TOPOLOGY_CONSTRUCT(&ptopo);
        pmix_status_t rc = PMIx_Load_topology(&ptopo);
        /* example of ptopo.source: hwloc:2.9.0 */
        if (rc == PMIX_SUCCESS && strncmp(ptopo.source, "hwloc", 5) == 0) {
            hwloc_topology = ptopo.topology;
            got_hwloc_topology = GOT_HWLOC_TOPOLOGY_PMIX;
            goto fn_got;
        } else {
            /* FIXME: Do we want to fail here or fallback? */
            MPIR_ERR_CHKANDJUMP1(rc != PMIX_SUCCESS, mpi_errno, MPI_ERR_INTERN,
                                 "**pmix_load_topo", "**pmix_load_topo %d", rc);
            MPIR_ERR_CHKANDJUMP1(strncmp(ptopo.source, "hwloc", 5) != 0, mpi_errno, MPI_ERR_INTERN,
                                 "**pmix_unknown_topo", "**pmix_unknown_topo %s", ptopo.source);
        }
    }
#endif

    mpi_errno = fallback_load_hwloc_topology();
    MPIR_ERR_CHECK(mpi_errno);

  fn_got:
    topo->source = "hwloc";
    topo->topology = (void *) hwloc_topology;

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

#endif /* HAVE_HWLOC */

/* ---- static functions ---- */

/* static functions used in MPIR_pmi_spawn_multiple */

static int mpi_to_pmi_keyvals(MPIR_Info * info_ptr, INFO_TYPE ** kv_ptr, int *nkeys_ptr)
{
    char key[MPI_MAX_INFO_KEY];
    INFO_TYPE *kv = 0;
    int nkeys = 0, vallen, flag, mpi_errno = MPI_SUCCESS;

    MPIR_FUNC_ENTER;

    if (!info_ptr || info_ptr->handle == MPI_INFO_NULL)
        goto fn_exit;

    MPIR_Info_get_nkeys_impl(info_ptr, &nkeys);

    if (nkeys == 0)
        goto fn_exit;

    kv = (INFO_TYPE *) MPL_malloc(nkeys * sizeof(INFO_TYPE), MPL_MEM_BUFFER);

    for (int i = 0; i < nkeys; i++) {
        mpi_errno = MPIR_Info_get_nthkey_impl(info_ptr, i, key);
        MPIR_ERR_CHECK(mpi_errno);
        MPIR_Info_get_valuelen_impl(info_ptr, key, &vallen, &flag);

        char *s_val;
        s_val = (char *) MPL_malloc(vallen + 1, MPL_MEM_BUFFER);
        MPIR_Info_get_impl(info_ptr, key, vallen + 1, s_val, &flag);

        INFO_TYPE_KEY(kv[i]) = MPL_strdup(key);
        INFO_TYPE_VAL(kv[i]) = s_val;
    }

  fn_exit:
    *kv_ptr = kv;
    *nkeys_ptr = nkeys;
    MPIR_FUNC_EXIT;
    return mpi_errno;

  fn_fail:
    goto fn_exit;
}

static int get_info_kv_vectors(int count, MPIR_Info * info_ptrs[],
                               INFO_TYPE *** kv_vectors, int **kv_sizes)
{
    int mpi_errno = MPI_SUCCESS;

    (*kv_sizes) = (int *) MPL_malloc(count * sizeof(int), MPL_MEM_BUFFER);
    MPIR_ERR_CHKANDJUMP(!(*kv_sizes), mpi_errno, MPI_ERR_OTHER, "**nomem");

    (*kv_vectors) = (INFO_TYPE **) MPL_malloc(count * sizeof(INFO_TYPE *), MPL_MEM_BUFFER);
    MPIR_ERR_CHKANDJUMP(!(*kv_vectors), mpi_errno, MPI_ERR_OTHER, "**nomem");

    if (!info_ptrs) {
        for (int i = 0; i < count; i++) {
            (*kv_vectors)[i] = 0;
            (*kv_sizes)[i] = 0;
        }
    } else {
        for (int i = 0; i < count; i++) {
            mpi_errno = mpi_to_pmi_keyvals(info_ptrs[i], &(*kv_vectors)[i], &(*kv_sizes)[i]);
            MPIR_ERR_CHECK(mpi_errno);
        }
    }
  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static void free_pmi_keyvals(INFO_TYPE ** kv, int size, int *counts)
{
    if (kv) {
        for (int i = 0; i < size; i++) {
            for (int j = 0; j < counts[i]; j++) {
                /* cast the "const" away */
                MPL_free((char *) INFO_TYPE_KEY(kv[i][j]));
                MPL_free((char *) INFO_TYPE_VAL(kv[i][j]));
            }
            MPL_free(kv[i]);
        }
        MPL_free(kv);
        MPL_free(counts);
    }
}

/* This function parse the coord file specified in MPIR_CVAR_COORDINATES_FILE.
 * An example coord file would be:
 * # rank: group id, switch id, port number (this line will be skipped)
 * 0: 1 7 -1
 * 1: 1 10 -1
 * ....
 */
static int parse_coord_file(const char *filename)
{
    int mpi_errno = MPI_SUCCESS;
    int i, j, rank;
    FILE *coords_file;
    int fields_scanned;

    coords_file = fopen(filename, "r");
    MPIR_ERR_CHKANDJUMP1(NULL == coords_file, mpi_errno, MPI_ERR_FILE,
                         "**filenoexist", "**filenoexist %s", filename);

    /* Skip the first line */
    fields_scanned = fscanf(coords_file, "%*[^\n]\n");
    MPIR_Process.coords_dims = 0;
    fields_scanned = fscanf(coords_file, "%d:", &rank);
    MPIR_ERR_CHKANDSTMT2(1 != fields_scanned, mpi_errno, MPI_ERR_FILE, goto fn_fail_read,
                         "**read_file", "**read_file %s %s", filename, strerror(errno));
    while (!feof(coords_file)) {
        int temp = 0;
        if (fscanf(coords_file, "%d", &temp) == 1)
            ++MPIR_Process.coords_dims;
        else
            break;
        if (fgetc(coords_file) == '\n')
            break;
    }

    MPIR_Assert(MPIR_Process.coords_dims == 3);
    rewind(coords_file);
    /* Skip the first line */
    fields_scanned = fscanf(coords_file, "%*[^\n]\n");

    if (MPIR_Process.coords == NULL) {
        MPIR_Process.coords =
            MPL_malloc(MPIR_Process.coords_dims * sizeof(int) * MPIR_Process.size, MPL_MEM_COLL);
    }
    memset(MPIR_Process.coords, -1, MPIR_Process.coords_dims * sizeof(int) * MPIR_Process.size);

    for (i = 0; i < MPIR_Process.size; ++i) {
        fields_scanned = fscanf(coords_file, "%d:", &rank);
        MPIR_ERR_CHKANDSTMT2(1 != fields_scanned, mpi_errno, MPI_ERR_FILE, goto fn_fail_read,
                             "**read_file", "**read_file %s %s", filename, strerror(errno));
        if (rank >= MPIR_Process.size) {
            if (MPIR_Process.rank == 0)
                fprintf(stderr, "Warning: rank=%d is outside commsize=%d\n",
                        rank, MPIR_Process.size);
            continue;
        }
        for (j = 0; j < MPIR_Process.coords_dims; ++j) {
            /* MPIR_Process.coords stores the coords in this order: port number, switch_id, group_id */
            fields_scanned =
                fscanf(coords_file, "%d",
                       &MPIR_Process.coords[rank * MPIR_Process.coords_dims +
                                            MPIR_Process.coords_dims - 1 - j]);
            MPIR_ERR_CHKANDSTMT2(1 != fields_scanned, mpi_errno, MPI_ERR_FILE, goto fn_fail_read,
                                 "**read_file", "**read_file %s %s", filename, strerror(errno));
        }
    }
    fclose(coords_file);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
  fn_fail_read:
    fclose(coords_file);
    goto fn_fail;
}

int MPIR_pmi_pset_event_init(void)
{
    int mpi_errno = MPI_SUCCESS;
    SWITCH_PMI(break, break, mpi_errno = pmix_register_event_handlers());
    return mpi_errno;
}

int MPIR_pmi_pset_event_finalize(void)
{
    int mpi_errno = MPI_SUCCESS;
    SWITCH_PMI(break, break, mpi_errno = pmix_deregister_event_handlers());
    return mpi_errno;
}
