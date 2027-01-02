/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MPIDIG_DWIN_H_INCLUDED
#define MPIDIG_DWIN_H_INCLUDED

/* Dynamic windows with lazily sent MRs (mpidig_dwin.c) */

/* An attached region at the target. A transport grants an origin native access, or decides that
 * it has to stay on AM, in dwin_region_grant. The transport sets per_origin[origin_rank] either
 * way, to one MPL_malloc'ed block that ch4 frees. */
struct MPIDIG_dwin_region {
    MPIR_Win *win;
    void *base;
    MPI_Aint size;
    uint32_t seq;               /* unique in the window, increases with every attach */
    int access_count;           /* AM puts and gets, counted up to the CVAR threshold */
    void **per_origin;          /* NULL until the first grant */
    void *nm_state;             /* owned by the netmod, set to NULL by its dwin_region_free */
    void *shm_state;            /* the same for shared memory */
};

int MPIDIG_dwin_init(MPIR_Win * win);
void MPIDIG_dwin_free(MPIR_Win * win);
int MPIDIG_dwin_attach(MPIR_Win * win, void *base, MPI_Aint size);
int MPIDIG_dwin_detach(MPIR_Win * win, const void *base);
int MPIDIG_dwin_check_access(MPIR_Win * win, int origin_rank, const void *check_addr);

/* ---- origin cache, used by the transports ---- */

/* The regions that targets granted to this origin. Call all of these with the window's am_vci
 * lock held. */
struct MPIDIG_dwin_cache;

/* The first member of a transport's cache entry */
struct MPIDIG_dwin_cache_entry {
    uintptr_t base;
    uintptr_t size;
    uint32_t seq;
};

int MPIDIG_dwin_cache_create(MPIR_Win * win, void (*free_fn) (void *),
                             struct MPIDIG_dwin_cache **cache);
void MPIDIG_dwin_cache_destroy(struct MPIDIG_dwin_cache *cache);
/* Takes over the entry, also if it fails */
int MPIDIG_dwin_cache_insert(struct MPIDIG_dwin_cache *cache, int target_rank,
                             struct MPIDIG_dwin_cache_entry *entry);
int MPIDIG_dwin_cache_drop(struct MPIDIG_dwin_cache *cache, int target_rank, uintptr_t base,
                           uint32_t seq);
/* Returns the entry that covers [addr, addr + len) at target_rank, or NULL. Use it before
 * releasing the lock. */
const void *MPIDIG_dwin_cache_search(struct MPIDIG_dwin_cache *cache, int target_rank,
                                     uintptr_t addr, uintptr_t len);

#endif /* MPIDIG_DWIN_H_INCLUDED */
