/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* Copies of various sizes and alignments with the copy engine */

#include "mpl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef MPL_ENABLE_COPYENG_THREADS

int main(void)
{
    /* automake's exit code for a skipped test */
    return 77;
}

#else

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            exit(1); \
        } \
    } while (0)

#define MAX_SIZE (5 * 1024 * 1024)
#define GUARD 128

static char *src, *dst;

static void check_copy(size_t size, size_t src_offset, size_t dst_offset, bool use_signal)
{
    char *d = dst + GUARD + dst_offset;
    const char *s = src + src_offset;
    memset(d - GUARD, 0x55, size + 2 * GUARD);

    MPL_copyeng_req_t *req = MPL_malloc(sizeof(*req), MPL_MEM_OTHER);
    if (use_signal) {
        MPL_atomic_int_t flag;
        MPL_atomic_relaxed_store_int(&flag, 0);
        CHECK(MPL_copyeng_icopy_signal(d, s, size, &flag, 42, req) == MPL_SUCCESS);
        int val;
        while ((val = MPL_atomic_acquire_load_int(&flag)) == 0) {
            MPL_sched_yield();
        }
        CHECK(val == 42);
        CHECK(MPL_copyeng_test(req));
    } else {
        CHECK(MPL_copyeng_icopy(d, s, size, req) == MPL_SUCCESS);
        while (!MPL_copyeng_test(req)) {
            MPL_sched_yield();
        }
    }
    MPL_free(req);

    CHECK(memcmp(d, s, size) == 0);
    for (int i = 0; i < GUARD; i++) {
        CHECK(d[-1 - i] == 0x55);
        CHECK(d[size + i] == 0x55);
    }
}

static void check_concurrent(void)
{
    enum { NUM = 16 };
    size_t size = MAX_SIZE / NUM;
    MPL_copyeng_req_t reqs[NUM];
    memset(dst, 0, MAX_SIZE);
    for (int i = 0; i < NUM; i++) {
        CHECK(MPL_copyeng_icopy(dst + i * size, src + i * size, size, &reqs[i]) == MPL_SUCCESS);
    }
    for (int i = 0; i < NUM; i++) {
        while (!MPL_copyeng_test(&reqs[i])) {
            MPL_sched_yield();
        }
    }
    CHECK(memcmp(dst, src, size * NUM) == 0);
}

int main(void)
{
    MPL_check_arch_features();

    src = MPL_malloc(MAX_SIZE + 256, MPL_MEM_OTHER);
    dst = MPL_malloc(MAX_SIZE + 256 + 2 * GUARD, MPL_MEM_OTHER);
    for (size_t i = 0; i < MAX_SIZE + 256; i++) {
        src[i] = (char) (i * 2654435761u >> 13);
    }

    MPL_copyeng_req_t req;
    MPL_copyeng_config_t engine_config = {.backend = MPL_COPYENG_AUTO };
    CHECK(MPL_copyeng_icopy(dst, src, 1, &req) != MPL_SUCCESS);
    CHECK(MPL_copyeng_init(&engine_config) != MPL_SUCCESS);

    size_t sizes[] = { 0, 1, 63, 64, 65, 4096, 100000, 256 * 1024 - 1, 256 * 1024, 256 * 1024 + 1,
        1024 * 1024 - 1, 1024 * 1024, 3 * 1024 * 1024 + 17, MAX_SIZE
    };
    size_t offsets[] = { 0, 1, 31, 63, 64, 100 };
    size_t chunk_sizes[] = { 0, 1, 4096, 100000 };

    for (int num_helpers = 1; num_helpers <= 5; num_helpers += 2) {
        MPL_ht_config_t config = {.num_helpers = num_helpers,.linger_us = 50 };
        CHECK(MPL_ht_init(&config) == MPL_SUCCESS);
        for (int c = 0; c < 4; c++) {
            engine_config.chunk_size = chunk_sizes[c];
            engine_config.max_helpers = c;
            CHECK(MPL_copyeng_init(&engine_config) == MPL_SUCCESS);
            CHECK(MPL_copyeng_get_backend() == MPL_COPYENG_THREADS);
            for (int i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
                for (int j = 0; j < 6; j++) {
                    check_copy(sizes[i], offsets[j], offsets[(i + j) % 6], (i + j) % 2);
                }
            }
            check_concurrent();
            MPL_copyeng_finalize();
            CHECK(MPL_copyeng_icopy(dst, src, 1, &req) != MPL_SUCCESS);
        }
        CHECK(MPL_ht_finalize() == MPL_SUCCESS);
    }

    MPL_free(src);
    MPL_free(dst);
    return 0;
}

#endif /* MPL_ENABLE_COPYENG_THREADS */
