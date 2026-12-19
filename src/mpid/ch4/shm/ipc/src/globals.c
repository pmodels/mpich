/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "ipc_types.h"

/*
=== BEGIN_MPI_T_CVAR_INFO_BLOCK ===
cvars:
    - name        : MPIR_CVAR_CH4_IPC_MAP_REPEAT_ADDR
      category    : CH4
      type        : boolean
      default     : true
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Enable to track how often a buffer is being sent repeatedly. This will
        be used in determine whether to use IPC algorithm to deliver the message.
        The choice will depend on the IPC driver. In the case of high-latency
        buffers such as GPU device buffer, we will enable IPC if EITHER the
        message size is above a threshold or the message buffer is being repeated.
        On the other hand, if the address mapping overhead is relatively high,
        such as the case for XPMEM, we will enable IPC when BOTH conditions --
        message size and repeat count -- are met.

=== END_MPI_T_CVAR_INFO_BLOCK ===
*/

#ifdef MPL_USE_DBG_LOGGING
MPL_dbg_class MPIDI_IPCI_DBG_GENERAL;
#endif

bool MPIDI_IPCI_is_ready = false;

/* Count how often the buffer at addr is sent. buffer_id identifies the allocation (0 for
 * host memory): a new allocation at an address that was freed starts over, since the
 * address alone would make it look like a repeat. */
int MPIDI_IPCI_is_repeat_addr(const void *addr, uint64_t buffer_id)
{
    if (!MPIR_CVAR_CH4_IPC_MAP_REPEAT_ADDR) {
        return 0;
    }
#define MAX_REPEAT_ADDRS 50     /* a bit arbitrary - TODO: make it tunable */
    static const void *repeat_addr[MAX_REPEAT_ADDRS] = { 0 };
    static uint64_t repeat_addr_id[MAX_REPEAT_ADDRS];
    static int repeat_addr_count[MAX_REPEAT_ADDRS];
    static int addr_idx = 0;

    for (int i = 0; i < MAX_REPEAT_ADDRS; i++) {
        if (addr == repeat_addr[i]) {
            if (repeat_addr_id[i] != buffer_id) {
                repeat_addr_id[i] = buffer_id;
                repeat_addr_count[i] = 0;
                return 0;
            }
            repeat_addr_count[i]++;
            return repeat_addr_count[i];
        }
    }

    repeat_addr[addr_idx] = addr;
    repeat_addr_id[addr_idx] = buffer_id;
    repeat_addr_count[addr_idx] = 0;
    addr_idx = (addr_idx + 1) % MAX_REPEAT_ADDRS;
    return 0;
}
