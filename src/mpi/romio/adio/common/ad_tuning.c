/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/* Common performance tuning variables for collective I/O. Inside MPICH they
 * are CVARs (MPIR_CVAR_ROMIO_*, declared below, extern declarations in
 * mpir_ext.h); each also reads its legacy ROMIO_ environment variable.
 * ad_get_env_vars() copies them into the romio_* globals whenever a file's
 * hints are set up, so a change through MPI_T applies from the next open.
 * ROMIO may change its copies during an operation, never the CVARs.
 * Outside MPICH, ad_get_env_vars() reads the ROMIO_ environment variables.
 */

#include "ad_tuning.h"

/*
=== BEGIN_MPI_T_CVAR_INFO_BLOCK ===

categories :
   - name : ROMIO
     description : >-
        A category for ROMIO (MPI-IO) variables. ROMIO reads them when a
        file is opened or its hints are set, so a change through MPI_T
        applies from the next open.

cvars:
    - name        : MPIR_CVAR_ROMIO_WRITE_AGGMETHOD
      alt-env     : ROMIO_WRITE_AGGMETHOD
      category    : ROMIO
      type        : int
      default     : 0
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Replaces the two-phase collective write aggregation with a one-sided
        algorithm, significantly reducing communication and memory overhead.
        It supports all datasets and datatypes. The caveat is that holes in
        the data when writing to a pre-existing file are ignored unless
        read-modify-write is enabled (see MPIR_CVAR_ROMIO_ONESIDED_NO_RMW and
        MPIR_CVAR_ROMIO_ONESIDED_ALWAYS_RMW), so middleware such as PnetCDF
        that relies on read-modify-write (e.g. for fill values) may be
        affected.
        0 - Normal two-phase collective I/O.
        1 - A separate MPI_Put for each contiguous chunk of data.
        2 - One MPI_Put with a derived datatype built from all the contiguous chunks.

    - name        : MPIR_CVAR_ROMIO_READ_AGGMETHOD
      alt-env     : ROMIO_READ_AGGMETHOD
      category    : ROMIO
      type        : int
      default     : 0
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Replaces the two-phase collective read aggregation with a one-sided
        algorithm.
        0 - Normal two-phase collective I/O.
        1 - A separate MPI_Get for each contiguous chunk of data.
        2 - One MPI_Get with a derived datatype built from all the contiguous chunks.

    - name        : MPIR_CVAR_ROMIO_ONESIDED_NO_RMW
      alt-env     : ROMIO_ONESIDED_NO_RMW
      category    : ROMIO
      type        : boolean
      default     : false
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        For one-sided write aggregation (MPIR_CVAR_ROMIO_WRITE_AGGMETHOD 1 or
        2), skip the detection of holes in the data when writing to a
        pre-existing file, avoiding its communication overhead.

    - name        : MPIR_CVAR_ROMIO_ONESIDED_ALWAYS_RMW
      alt-env     : ROMIO_ONESIDED_ALWAYS_RMW
      category    : ROMIO
      type        : boolean
      default     : false
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        For one-sided write aggregation (MPIR_CVAR_ROMIO_WRITE_AGGMETHOD 1 or
        2), always pre-read the file range being written, filling any holes
        in the data. Implies MPIR_CVAR_ROMIO_ONESIDED_NO_RMW.

    - name        : MPIR_CVAR_ROMIO_ONESIDED_INFORM_RMW
      alt-env     : ROMIO_ONESIDED_INFORM_RMW
      category    : ROMIO
      type        : boolean
      default     : false
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        For one-sided write aggregation (MPIR_CVAR_ROMIO_WRITE_AGGMETHOD 1 or
        2), print a message when holes are found in the data, which requires
        a read-modify-write, so the user can set
        MPIR_CVAR_ROMIO_ONESIDED_NO_RMW on later runs to avoid the hole
        detection overhead.

    - name        : MPIR_CVAR_ROMIO_TUNEGATHER
      alt-env     : ROMIO_TUNEGATHER
      category    : ROMIO
      type        : boolean
      default     : true
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        How the starting and ending offsets are collected for aggregator
        collective I/O: one MPI_Allreduce(MPI_MAX) if true, two or three
        MPI_Allgather calls if false.

    - name        : MPIR_CVAR_ROMIO_PTHREADIO
      alt-env     : ROMIO_PTHREADIO
      category    : ROMIO
      type        : int
      default     : 0
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Enables a very simple form of asynchronous I/O in two-phase
        collective writes: pthreads do the writes of earlier rounds while the
        main thread does the data aggregation of the next - useful for large
        files where multiple rounds are required (more than cb_buffer_size of
        data per aggregator). 0 disables it. N > 0 keeps up to N writes in
        flight (at most 16), each from its own buffer, so an aggregator needs
        N + 1 collective buffers. 1 overlaps one write with the next round.
        The generic and Lustre drivers support N > 1; the other paths treat
        any N > 0 as 1. The generic and Lustre drivers also scatter the
        received data with threads, see MPIR_CVAR_ROMIO_PTHREADIO_SCATTER.
        The user must ensure there is hardware resource available for the
        threads to run.

    - name        : MPIR_CVAR_ROMIO_PTHREADIO_SCATTER
      alt-env     : ROMIO_PTHREADIO_SCATTER
      category    : ROMIO
      type        : int
      default     : 2
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        With MPIR_CVAR_ROMIO_PTHREADIO > 0, in two-phase collective writes of
        the generic and Lustre drivers, receive fragmented exchange data
        contiguously into a staging buffer and copy it into the collective
        buffer with this many threads (at most 16), instead of unpacking it
        in the aggregator's main thread. 0 disables it.

=== END_MPI_T_CVAR_INFO_BLOCK ===
*/

int romio_write_aggmethod;
int romio_read_aggmethod;
int romio_onesided_no_rmw;
int romio_onesided_always_rmw;
int romio_onesided_inform_rmw;
int romio_tunegather;
int romio_pthreadio;
int romio_pthreadio_scatter;

#ifndef ROMIO_INSIDE_MPICH
static int get_env_int(const char *name, int dflt)
{
    char *x = getenv(name);
    return x ? atoi(x) : dflt;
}
#endif

void ad_get_env_vars(void)
{
#ifdef ROMIO_INSIDE_MPICH
    romio_write_aggmethod = MPIR_CVAR_ROMIO_WRITE_AGGMETHOD;
    romio_read_aggmethod = MPIR_CVAR_ROMIO_READ_AGGMETHOD;
    romio_onesided_no_rmw = MPIR_CVAR_ROMIO_ONESIDED_NO_RMW;
    romio_onesided_always_rmw = MPIR_CVAR_ROMIO_ONESIDED_ALWAYS_RMW;
    romio_onesided_inform_rmw = MPIR_CVAR_ROMIO_ONESIDED_INFORM_RMW;
    romio_tunegather = MPIR_CVAR_ROMIO_TUNEGATHER;
    romio_pthreadio = MPIR_CVAR_ROMIO_PTHREADIO;
    romio_pthreadio_scatter = MPIR_CVAR_ROMIO_PTHREADIO_SCATTER;
#else
    romio_write_aggmethod = get_env_int("ROMIO_WRITE_AGGMETHOD", 0);
    romio_read_aggmethod = get_env_int("ROMIO_READ_AGGMETHOD", 0);
    romio_onesided_no_rmw = get_env_int("ROMIO_ONESIDED_NO_RMW", 0);
    romio_onesided_always_rmw = get_env_int("ROMIO_ONESIDED_ALWAYS_RMW", 0);
    romio_onesided_inform_rmw = get_env_int("ROMIO_ONESIDED_INFORM_RMW", 0);
    romio_tunegather = get_env_int("ROMIO_TUNEGATHER", 1);
    romio_pthreadio = get_env_int("ROMIO_PTHREADIO", 0);
    romio_pthreadio_scatter = get_env_int("ROMIO_PTHREADIO_SCATTER", 2);
#endif
    if (romio_pthreadio < 0)
        romio_pthreadio = 0;
    if (romio_pthreadio_scatter < 0)
        romio_pthreadio_scatter = 0;
    if (romio_onesided_always_rmw)
        romio_onesided_no_rmw = 1;
}
