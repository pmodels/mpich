# Process-Management Interface (PMI)

PMI is an interface between MPI processes and process manager. The purpose of
this interface is to provide parallel processes a standard way to communicate
with the process manager in order to figure out the parallel job environment
including how to establish communications with each other.

## PMI versions

There are currently three varieties of PMI interfaces. PMI1, or just PMI, is
the de-facto interface supported by most process managers and MPI
implementations. It is still the current default interface for MPICH and
hydra. PMI2 is an experimental interface with a few enhancements including
multi-threading support and separate API for job attributes. PMIx is a new
effort to extend and push PMI beyond its original purpose of bootstrapping
parallel processes.

There is no official standard documents on PMI1 and PMI2. The best references
are the respective header files, [pmi.h](../../../src/pmi/include/pmi.h) and
[pmi2.h](../../../src/pmi/include/pmi2.h).

The Flux team maintains an excellent RFC for PMI1 (that also covers wire protocol):
[Simple Process Manager Interface v1](https://flux-framework.readthedocs.io/projects/flux-rfc/en/latest/spec_13.html).

PMIx is covered by the official [PMIx Standard](https://pmix.github.io/standard).

MPICH can be configured to use any of the PMI interfaces. By default it will
use PMI1, which is our most feature complete and stable implementation.
See [below](#configure-pmi-in-mpich) for how to select one.

## Configure PMI in MPICH

Most users do not need any of these options. By default, MPICH builds its own
libpmi, which supports both PMI1 and PMI2, and the `hydra` process manager.

| Option | Selects |
|---|---|
| `--with-pmi1=[path]`, `--with-pmi2=[path]`, `--with-pmix=[path]` | an external `libpmi.so`, `libpmi2.so` or `libpmix.so` |
| `--with-pmi=pmi1\|pmi2\|pmix` | the PMI interface |
| `--with-pmilib=mpich\|install` | how to build MPICH's own libpmi |
| `--with-pm=hydra\|gforker\|remshell\|no` | the process managers to build |

### External PMI library

With `--with-pmi1`, `--with-pmi2` or `--with-pmix`, configure expects the
header (`pmi.h`, `pmi2.h` or `pmix.h`) in `path/include` and the library in
`path/lib`. If they are in different places, use for example
`--with-pmi2-include=[path]` and `--with-pmi2-lib=[path]`.
`--with-pmi=[path]` is accepted as another way to write `--with-pmi1=[path]`.

An external library turns off both MPICH's own libpmi and `hydra`, because
hydra is typically not compatible with an external pmi library, even with the
same PMI interface. Use `--with-pmilib` or `--with-pm=hydra` to build them
anyway.

### PMI interface

`--with-pmi` names an interface, not an implementation. Without it, MPICH
enables every interface that the PMI library provides, and selects one at
runtime. Set `MPIR_CVAR_PMI_VERSION` to `1`, `2` or `x` to override the
automatic selection. With an explicit `--with-pmi=pmi2`, for example, MPICH's
own libpmi is used with PMI2 only.

### MPICH's own libpmi

`--with-pmilib=mpich` embeds libpmi in libmpi, which is the default.
`--with-pmilib=install` builds and installs it as a separate `libpmi.so`.

### Slurm

`mpiexec` from hydra works inside a Slurm allocation without any special
option. To launch with `srun` instead, build with Slurm's PMI library. Slurm
installs its headers in `path/include/slurm/`, so it has its own option:

```
./configure --with-pmi=slurm --with-slurm=[path]
```

This uses Slurm's PMI1 library and does not build a process manager. To use
Slurm's PMI2 library, configure with

```
./configure --with-pmilib=slurm --with-pmi=pmi2 --with-pm=no --with-slurm=[path]
```

The value `slurm` for `--with-pmilib` exists only for this case and is not
listed by `configure --help`.

In development, we are adding basic PMIx support in MPICH's libpmi. Future
versions MPICH may support PMIx without depending on libpmix.

## PMI usages in MPICH

All PMI usages in MPICH are wrapped in `src/util/mpir_pmi.c`. MPICH is PMI
version agnostic beyond `mpir_pmi`.

## PMI-1 extensions

1. Job attributes via reserved `PMI` key space.

   PMI-1 does not have separate API for job attributes. Job attributes are
   supported using the `PMI_Get` API with preset keynames. Consequently, all
   keynames with `PMI_` prefix are reserved as read-only job attributes.
   `PMI_Put` of a key with `PMI_` prefix will return failure.

   Currently supported job attribute keys are:
   
   * `PMI_process_mapping`

     This is a list of rank-to-node mapping.
     TODO: describe format

   * `PMI_hwloc_xmlfile`

     Process launcher may expose this variable so processes can avoid probing
     hardware independently.

   * `PMI_dead_processes`

     A list processes that have exited or are dead.
