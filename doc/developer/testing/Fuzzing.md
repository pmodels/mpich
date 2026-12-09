# Fuzzing

The fuzz targets in `test/fuzz/` feed generated input to the code that parses
data from outside a process, and use the sanitizers to catch memory errors and
undefined behavior. They are [libFuzzer](https://llvm.org/docs/LibFuzzer.html)
targets: each defines `LLVMFuzzerTestOneInput()`.

| Target | Code | Seed inputs |
|---|---|---|
| `fuzz_pmi_wire.c` | PMI wire protocol parser, `src/pmi/src/pmi_wire.c`, as used by hydra | `test/fuzz/corpus/pmi_wire/` |
| `fuzz_mpl_argstr.c` | MPL argument strings (business cards, port names), `src/mpl/src/str/mpl_argstr.c`, and `MPL_hex_decode` | `test/fuzz/corpus/mpl_argstr/` |

## In CI

[ClusterFuzzLite](https://google.github.io/clusterfuzzlite/) runs the targets
from the `cflite` GitHub workflow (`.github/workflows/cflite.yml`), with the
address and the undefined behavior sanitizers:

- A pull request that changes the fuzzed code (`src/pmi`, `src/mpl`,
  `test/fuzz`) is fuzzed for 5 minutes.
- A nightly batch run on `main` fuzzes for 30 minutes and keeps the corpus that
  the pull request runs start from.

A crash fails the job. The job log has the stack trace and the input that
reproduces it.

`.clusterfuzzlite/build.sh` builds the targets: it builds PMI and MPL
stand-alone (`./autogen.sh -do=pmi`), then links each target with the
libraries it needs.

## Locally

With clang, from the top source directory:

```sh
./autogen.sh -do=pmi
top=$PWD
mkdir -p /tmp/pmi-fuzz && cd /tmp/pmi-fuzz
CC=clang CFLAGS="-g -O1 -fsanitize=address,undefined,fuzzer-no-link" \
    $top/src/pmi/configure --disable-shared
make -j
src=$top/src/pmi
clang -g -O1 -fsanitize=address,undefined,fuzzer \
    -I include -I $src/include -I $src/src -I mpl/include -I $src/mpl/include \
    $top/test/fuzz/fuzz_pmi_wire.c .libs/libpmiutil.a mpl/.libs/libmpl.a \
    -lpthread -o fuzz_pmi_wire
mkdir -p corpus && cp $top/test/fuzz/corpus/pmi_wire/* corpus/
./fuzz_pmi_wire corpus
```

The other targets build the same way; `fuzz_mpl_argstr` needs only
`mpl/.libs/libmpl.a`. Run `./fuzz_<name> <file>` to replay one input, such as
a reproducer downloaded from a CI run.

## Adding a target

1. Add `test/fuzz/fuzz_<name>.c` with `LLVMFuzzerTestOneInput()`. Allocate
   the input at its exact size, so the sanitizers catch reads past it.
2. Add a few valid inputs in `test/fuzz/corpus/<name>/`.
3. Add a `build_target <name> <libraries>` line to
   `.clusterfuzzlite/build.sh`, and add its source paths to the `paths` of
   the `cflite` workflow.
