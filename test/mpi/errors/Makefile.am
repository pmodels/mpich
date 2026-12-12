##
## Copyright (C) by Argonne National Laboratory
## SPDX-License-Identifier: Apache-2.0
##

include $(top_srcdir)/Makefile_single.mtest


# FIXME should "datatype" be included in this list?  It was not in the
# simplemake version for some reason and is also missing from the testlist
# file
static_subdirs = attr coll comm datatype group mpi_t pt2pt rma topo basic faults
SUBDIRS = $(static_subdirs) $(iodir) $(otherlangs) $(spawndir)
