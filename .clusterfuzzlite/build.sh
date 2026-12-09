#!/bin/bash -eu
#
# Copyright (C) by Argonne National Laboratory
# SPDX-License-Identifier: Apache-2.0
#
# Build the fuzz targets in test/fuzz. Runs in the ClusterFuzzLite (OSS-Fuzz)
# build image, which sets CC, CFLAGS, CXX, LIB_FUZZING_ENGINE, WORK and OUT.

# PMI and MPL only, built stand-alone and static
./autogen.sh -do=pmi
mkdir -p "$WORK/pmi"
cd "$WORK/pmi"
"$SRC/mpich/src/pmi/configure" --disable-shared
make -j"$(nproc)"

pmi_src=$SRC/mpich/src/pmi
fuzz_dir=$SRC/mpich/test/fuzz

# build_target <name> <libraries>: test/fuzz/fuzz_<name>.c, with the seed
# inputs in test/fuzz/corpus/<name>
build_target() {
    local name=$1
    shift
    $CC $CFLAGS -I include -I "$pmi_src/include" -I "$pmi_src/src" \
        -I mpl/include -I "$pmi_src/mpl/include" \
        -c "$fuzz_dir/fuzz_$name.c" -o "fuzz_$name.o"
    $CXX $CXXFLAGS $LIB_FUZZING_ENGINE "fuzz_$name.o" "$@" -lpthread -o "$OUT/fuzz_$name"
    zip -j "$OUT/fuzz_${name}_seed_corpus.zip" "$fuzz_dir/corpus/$name/"*
}

build_target pmi_wire .libs/libpmiutil.a mpl/.libs/libmpl.a
build_target mpl_argstr mpl/.libs/libmpl.a
