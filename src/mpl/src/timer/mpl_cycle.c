/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpl.h"

#define CALIBRATE_NS 200000

static double cycles_per_ns = 0.0;
static int is_initialized = 0;

void MPL_cycle_init(void)
{
    struct timespec ts0, ts1;
    uint64_t c0, c1;
    double ns;

    if (is_initialized)
        return;

    clock_gettime(CLOCK_MONOTONIC, &ts0);
    c0 = MPL_cycle_read();
    do {
        clock_gettime(CLOCK_MONOTONIC, &ts1);
        ns = (ts1.tv_sec - ts0.tv_sec) * 1e9 + (ts1.tv_nsec - ts0.tv_nsec);
    } while (ns < CALIBRATE_NS);
    c1 = MPL_cycle_read();

    cycles_per_ns = (double) (c1 - c0) / ns;
    is_initialized = 1;
}

double MPL_cycles_per_ns(void)
{
    return cycles_per_ns;
}
