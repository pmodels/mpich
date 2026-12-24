##
## Copyright (C) by Argonne National Laboratory
## SPDX-License-Identifier: Apache-2.0
##

noinst_HEADERS += src/util/async_handoff/async_handoff_impl.h

mpi_core_sources += \
    src/util/async_handoff/mpir_async_handoff.c         \
    src/util/async_handoff/mpir_async_handoff_ops.c     \
    src/util/async_handoff/mpir_async_handoff_request.c
