/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* libFuzzer target for the MPL argument strings (src/mpl/src/str/mpl_argstr.c).
 *
 * Business cards and port names are argument strings ("key#value$...") that
 * come from other processes, or from the user in MPI_Comm_connect. The first
 * input byte picks the size of the output buffer, as the callers pass a fixed
 * size; the rest is the argument string. It is looked up with the keys that
 * MPICH uses, and split into its tokens.
 */

#include "mpl.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size);

static const char *keys[] = { "tag", "connentry", "description", "port", "ifname" };

#define NUM_KEYS (sizeof(keys) / sizeof(keys[0]))

/* keep the compiler from dropping the reads */
static volatile size_t sink;

static void get_args(const char *str, int maxlen)
{
    /* exact size, so that the sanitizer catches any overrun */
    char *val = malloc(maxlen);
    if (val == NULL) {
        return;
    }

    for (size_t i = 0; i < NUM_KEYS; i++) {
        if (MPL_str_get_string_arg(str, keys[i], val, maxlen) == MPL_SUCCESS) {
            sink = strlen(val);
        }

        int len;
        if (MPL_str_get_binary_arg(str, keys[i], val, maxlen, &len) == MPL_SUCCESS) {
            /* use every decoded byte */
            size_t sum = 0;
            for (int j = 0; j < len; j++) {
                sum += (unsigned char) val[j];
            }
            sink = sum;
        }

        int n;
        if (MPL_str_get_int_arg(str, keys[i], &n) == MPL_SUCCESS) {
            sink = n;
        }
    }

    free(val);
}

static void get_strings(char *str, int maxlen)
{
    char *val = malloc(maxlen);
    if (val == NULL) {
        return;
    }

    /* stop when a call fails or does not move on to the next token */
    char *p = str;
    while (p != NULL) {
        char *prev = p;
        if (MPL_str_get_string(&p, val, maxlen) != 0 || p == prev) {
            break;
        }
        sink = strlen(val);
    }

    free(val);
}

/* encoding binary data and decoding it must give the same data back (empty
 * data is not encoded by any caller, and has no value token) */
static void binary_round_trip(const char *data, int len)
{
    if (len == 0) {
        return;
    }

    /* at most 2 characters per byte, plus the key and the separators */
    int bufsize = 2 * len + 100;
    char *buf = malloc(bufsize);
    char *out = malloc(len + 1);
    if (buf == NULL || out == NULL) {
        goto fn_exit;
    }

    char *p = buf;
    int maxlen = bufsize;
    if (MPL_str_add_binary_arg(&p, &maxlen, "connentry", data, len) != MPL_SUCCESS) {
        abort();
    }

    int out_len;
    if (MPL_str_get_binary_arg(buf, "connentry", out, len + 1, &out_len) != MPL_SUCCESS ||
        out_len != len || memcmp(out, data, len) != 0) {
        abort();
    }

  fn_exit:
    free(buf);
    free(out);
}

int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size)
{
    if (size < 1) {
        return 0;
    }
    int maxlen = data[0] + 1;

    /* the argument string, allocated at its exact size */
    size_t len = size - 1;
    char *str = malloc(len + 1);
    if (str == NULL) {
        return 0;
    }
    memcpy(str, data + 1, len);
    str[len] = '\0';

    get_args(str, maxlen);
    get_strings(str, maxlen);
    binary_round_trip((const char *) data + 1, len);

    free(str);
    return 0;
}
