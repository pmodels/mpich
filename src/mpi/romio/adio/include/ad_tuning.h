/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * \file ad_tuning.h
 * \brief Defines common performance tuning env var options
 */

/*---------------------------------------------------------------------
 * ad_tuning.h
 *
 * declares common global variables and functions for performance tuning
 *---------------------------------------------------------------------*/

#ifndef AD_TUNING_H_INCLUDED
#define AD_TUNING_H_INCLUDED

#include "adio.h"
#ifdef ROMIO_INSIDE_MPICH
#include "mpir_ext.h"
#endif


/*-----------------------------------------
 *  Global variables for the control of performance tuning.
 *-----------------------------------------*/

/* copies of the MPIR_CVAR_ROMIO_* tuning CVARs, set by ad_get_env_vars() */
extern int romio_write_aggmethod;
extern int romio_read_aggmethod;
extern int romio_onesided_no_rmw;
extern int romio_onesided_always_rmw;
extern int romio_onesided_inform_rmw;
extern int romio_tunegather;
extern int romio_pthreadio;
extern int romio_pthreadio_scatter;

/* set the tuning variables from the CVARs */
void ad_get_env_vars(void);

#endif /* AD_TUNING_H_INCLUDED */
