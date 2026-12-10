##
## Copyright (C) by Argonne National Laboratory
## SPDX-License-Identifier: Apache-2.0
##

include $(top_srcdir)/Makefile_single.mtest
include Makefile_mpitests.mk


## for all programs that are just built from the single corresponding source
## file, we don't need per-target _SOURCES rules, automake will infer them
## correctly
noinst_PROGRAMS = \
    rdwrord       \
    rdwrzero      \
    rd_end	  \
    rd_end_noncontig \
    getextent     \
    setinfo       \
    setviewcur    \
    setview_zero  \
    i_noncontig   \
    async         \
    async_any     \
    userioerr     \
    resized       \
    resized2      \
    bigtype       \
    hindexed_io   \
    simple_collective \
    external32_derived_dtype \
    tst_fileview \
    zero_count \
    large_count \
    large_dtype \
    striped_hints


noinst_PROGRAMS +=      \
    i_bigtype           \
    i_hindexed_io       \
    i_rdwrord           \
    i_setviewcur        \
    i_aggregation1      \
    i_aggregation2      \
    i_coll_test         \
    i_darray_read       \
    i_hindexed          \
    i_noncontig_coll    \
    i_noncontig_coll2   \
    i_types_with_zeros

clean-local:
	-rm -f testfile testfile.* test.txt
