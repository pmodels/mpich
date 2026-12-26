##
## Copyright (C) by Argonne National Laboratory
## SPDX-License-Identifier: Apache-2.0
##

if BUILD_CH4_SHM_POSIX_EAGER_FLEXLANE

noinst_HEADERS += src/mpid/ch4/shm/posix/eager/flexlane/flexlane_pre.h \
                  src/mpid/ch4/shm/posix/eager/flexlane/flexlane_impl.h \
                  src/mpid/ch4/shm/posix/eager/flexlane/flexlane_types.h \
                  src/mpid/ch4/shm/posix/eager/flexlane/flexlane_send.h \
                  src/mpid/ch4/shm/posix/eager/flexlane/flexlane_recv.h \
                  src/mpid/ch4/shm/posix/eager/flexlane/posix_eager_inline.h

mpi_core_sources += src/mpid/ch4/shm/posix/eager/flexlane/func_table.c \
                    src/mpid/ch4/shm/posix/eager/flexlane/flexlane_init.c

endif
