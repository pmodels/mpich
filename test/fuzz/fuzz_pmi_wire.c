/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* libFuzzer target for the PMI wire protocol parser (src/pmi/src/pmi_wire.c).
 *
 * Each input is the raw bytes received from a PMI connection. It goes through
 * the same steps as in the hydra proxy and mpiexec: find a full command, parse
 * it, look up the values, and serialize it again.
 */

#include "pmi_config.h"
#include "mpl.h"
#include "pmi_util.h"
#include "pmi_common.h"
#include "pmi_wire.h"
#include "pmi_msg.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* hydra decides the protocol version from the first 6 bytes */
#define MIN_SIZE 6

int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size);

/* keep the compiler from dropping the reads */
static volatile size_t sink;

/* the counterpart of do_spawn in hydra/mpiexec/pmiserv_spawn.c */
static void get_spawn(struct PMIU_cmd *pmi)
{
    int count, total_args, total_info, num_preput;
    if (PMIU_msg_get_query_spawn_sizes(pmi, &count, &total_args, &total_info, &num_preput)) {
        return;
    }

    const char **cmds = malloc(count * sizeof(char *));
    int *maxprocs = malloc(count * sizeof(int));
    int *argcs = malloc(count * sizeof(int));
    const char **argvs = malloc(total_args * sizeof(char *));
    int *info_counts = malloc(count * sizeof(int));
    struct PMIU_token *info_keyvals = malloc(total_info * sizeof(struct PMIU_token));
    struct PMIU_token *preput_keyvals = malloc(num_preput * sizeof(struct PMIU_token));

    if (PMIU_msg_get_query_spawn(pmi, cmds, maxprocs, argcs, argvs, info_counts, info_keyvals,
                                 preput_keyvals) == PMIU_SUCCESS) {
        /* use every entry */
        size_t len = 0;
        int i_argv = 0, i_info = 0;
        for (int i = 0; i < num_preput; i++) {
            len += strlen(preput_keyvals[i].key) + strlen(preput_keyvals[i].val);
        }
        for (int i = 0; i < count; i++) {
            len += strlen(cmds[i]) + maxprocs[i];
            for (int j = 0; j < argcs[i]; j++) {
                len += strlen(argvs[i_argv++]);
            }
            for (int j = 0; j < info_counts[i]; j++) {
                len += strlen(info_keyvals[i_info].key) + strlen(info_keyvals[i_info].val);
                i_info++;
            }
        }
        sink = len;
    }

    free(cmds);
    free(maxprocs);
    free(argcs);
    free(argvs);
    free(info_counts);
    free(info_keyvals);
    free(preput_keyvals);
}

static void parse_cmd(char *buf, int buflen, int version)
{
    const char *name = PMIU_wire_get_cmd(buf, buflen, version);
    if (name == NULL) {
        return;
    }

    struct PMIU_cmd pmi;
    if (PMIU_cmd_parse(buf, buflen, version, &pmi) == PMIU_SUCCESS) {
        PMIU_cmd_find_keyval(&pmi, "key");
        PMIU_cmd_find_keyval_segment(&pmi, "execname", 0);

        if (pmi.cmd_id == PMIU_CMD_SPAWN) {
            /* has NULL tokens as segment dividers, which are not serialized */
            get_spawn(&pmi);
        } else {
            char *out;
            int outlen;
            PMIU_cmd_free(PMIU_cmd_dup(&pmi));
            PMIU_cmd_output(&pmi, &out, &outlen);
        }
    }
    PMIU_cmd_free_buf(&pmi);
}

int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size)
{
    if (size < MIN_SIZE) {
        return 0;
    }

    /* allocate the exact size, so that the sanitizer catches any overrun */
    char *buf = malloc(size + 1);
    if (buf == NULL) {
        return 0;
    }
    memcpy(buf, data, size);
    buf[size] = '\0';

    /* a buffer may contain several commands */
    char *p = buf;
    int len = size;
    while (len >= MIN_SIZE) {
        int got_full_cmd, cmdlen, version, cmd_id;
        int rc = PMIU_check_full_cmd(p, len, &got_full_cmd, &cmdlen, &version, &cmd_id);
        if (rc || !got_full_cmd) {
            break;
        }
        parse_cmd(p, cmdlen, version);
        p += cmdlen;
        len -= cmdlen;
    }

    free(buf);
    return 0;
}
