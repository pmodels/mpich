/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MPL_CYCLE_H_INCLUDED
#define MPL_CYCLE_H_INCLUDED

#include <stdint.h>
#include <time.h>

/* A cheap monotonic counter for timing intervals in hot paths. It is independent of the timer that
 * configure selects for MPL_wtime. The read is not serializing, so it is not for timing a few
 * instructions. */
static inline uint64_t MPL_cycle_read(void)
{
#if defined(__x86_64__)
    uint32_t lo, hi;
    __asm__ __volatile__("rdtsc":"=a"(lo), "=d"(hi));
    return ((uint64_t) hi << 32) | lo;
#elif defined(__aarch64__)
    uint64_t v;
    __asm__ __volatile__("mrs %0, cntvct_el0":"=r"(v));
    return v;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000000000 + ts.tv_nsec;
#endif
}

/* Calibrates the counter, in about 200 us. Repeated calls do nothing. Not thread-safe. */
void MPL_cycle_init(void);

/* Valid after MPL_cycle_init */
double MPL_cycles_per_ns(void);

#endif /* MPL_CYCLE_H_INCLUDED */
