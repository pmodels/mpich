# ROMIO Collective I/O

This page describes how ROMIO implements collective file access
(`MPI_File_write_all`, `MPI_File_read_at_all`, ...). ROMIO combines three
optimizations. The code and the older documentation often use their names
interchangeably, because all three matter so much to collective performance,
but they are distinct:

- *Aggregation*: a subset of the processes, the *aggregators*, do the file
  system I/O on behalf of all processes in the collective. The other
  processes only exchange data with them.
- *Two-phase I/O*: the processes first exchange information about the whole
  collective request, then carry out a workload that the storage system
  handles better than the original requests.
- *Collective buffering*: a more sophisticated form of data sieving that
  relies on the properties of collective I/O. Each aggregator gathers all the
  noncontiguous pieces of its file domain in one buffer and accesses the file
  in large contiguous blocks. For writes, the collective guarantees that no
  other process writes the same region at the same time, so unlike
  independent data sieving, the aggregator takes no file lock.

The generic algorithm is the extended two-phase method of
[Thakur and Choudhary](https://doi.org/10.1155/1996/547186) (see
[References](#references)). Lustre and GPFS replace parts of it.

Paths below are relative to `src/mpi/romio/` unless they start with `src/`
or `doc/`. The user-facing description of the hints is in the ROMIO User's
Guide (`doc/users-guide.tex`).

## Why aggregate

In a typical collective access each process reads or writes many small,
noncontiguous pieces, and the pieces of different processes interleave in the
file. Issued independently, that becomes many small file system requests,
often contending for the same blocks or locks. Two-phase I/O turns the access
into:

1. a communication phase, which moves the data between the processes that own
   it in memory and the aggregators that own the file region it falls in; and
2. an I/O phase, in which each aggregator accesses one large contiguous
   region of the file.

For a write the order is communicate, then write. For a read it is read, then
communicate.

Depending on the system, collective I/O can pay off even when every process
makes large contiguous requests. On Blue Gene writing to GPFS, for example,
the collective network was very fast and the file system strongly favored
block-aligned accesses, so exchanging the data to get block-aligned file
domains beat writing each process's request directly.

## Terms

| Term | Meaning | In the code |
|---|---|---|
| aggregator | A process that does file system I/O during collective I/O | `fd->hints->ranklist[]`, `fd->is_agg` |
| `cb_nodes` | Number of aggregators | `fd->hints->cb_nodes` |
| access range | `[min start offset, max end offset]` over all processes in this call | `min_st_offset`, `st_offsets[]`, `end_offsets[]` |
| file domain (FD) | The part of the access range that one aggregator owns for this call | `fd_start[i]`, `fd_end[i]`, `fd_size` |
| `my_req` | This process's pieces, grouped by the aggregator whose FD holds them | `ADIOI_Access my_req[nprocs]` |
| `others_req` | The pieces of all processes that fall in this aggregator's FD | `ADIOI_Access others_req[nprocs]` |
| collective buffer | The aggregator's staging buffer, `cb_buffer_size` bytes, allocated at open | `fd->io_buf` |
| round | One pass of exchange plus one contiguous access of at most `cb_buffer_size` bytes | `ntimes`, `max_ntimes` |

`ADIOI_Access` (`adio/include/adioi.h`) holds parallel `offsets[]` and
`lens[]` arrays (file offsets and lengths), a `count`, and `mem_ptrs[]`, the
addresses in the collective buffer where each piece goes during a round.

## Call path

```
MPI_File_write_all / _at_all / _all_begin      mpi-io/write_all.c ...
  MPIOI_File_write_all                         mpi-io/io_impl.c
    (external32 conversion or GPU-to-host copy of the user buffer)
    ADIO_WriteStridedColl                      macro, adio/include/adioi.h
      fd->fns->ADIOI_xxx_WriteStridedColl      per file system driver
        ADIOI_GEN_WriteStridedColl             adio/common/ad_write_coll.c
        ADIOI_LUSTRE_WriteStridedColl          adio/ad_lustre/ad_lustre_wrcoll.c
        ADIOI_GPFS_WriteStridedColl            adio/ad_gpfs/ad_gpfs_wrcoll.c
```

Reads follow the same shape through `ADIO_ReadStridedColl`. The split
collectives (`_all_begin`/`_all_end`) run the blocking routine in `_begin`.

Each driver's function table (`adio/ad_*/ad_*.c`) picks its collective
routines:

| Driver | Collective write | Collective read |
|---|---|---|
| ufs, nfs, xfs, pvfs2, panfs, ime, quobytefs, daos | generic | generic |
| lustre | `ADIOI_LUSTRE_WriteStridedColl` | generic |
| gpfs | `ADIOI_GPFS_WriteStridedColl` | `ADIOI_GPFS_ReadStridedColl` |
| testfs | stub | stub |

The nonblocking collectives (`MPI_File_iwrite_all`, ...) use the generic
algorithm on every driver that provides them, Lustre and GPFS included (see
[Nonblocking collective I/O](#nonblocking-collective-io)).

## Choosing the aggregators (at open)

Aggregators are fixed when the file is opened, in `ADIO_Open`
(`adio/common/ad_open.c`):

1. `ADIO_SetInfo` (`adio/common/ad_hints.c`) sets the defaults and applies
   the user's hints. `cb_nodes` defaults to the size of the communicator and
   `cb_config_list` to `"*:1"`.
2. `build_cb_config_list` gathers every process's processor name
   (`ADIOI_cb_gather_name_array`, cached on the communicator as an attribute).
   Rank 0 parses `cb_config_list` (`ADIOI_cb_config_list_parse`,
   `adio/common/cb_config_list.c`) into `ranklist[]`, the ranks of the
   aggregators, stopping at `cb_nodes` entries. `ADIOI_cb_bcast_rank_map`
   broadcasts the list and the final `cb_nodes`.
3. `is_aggregator` sets `fd->is_agg`.
4. `fd->io_buf` is allocated with `cb_buffer_size` bytes on every process.

With the defaults, `"*:1"` takes one process per distinct processor name,
the lowest rank on each host, so there is one aggregator per node. `"*:*"`
makes every process an aggregator. The grammar
(`hostname:max_procs,...`, with `*` as a wildcard) is in the User's Guide.

The order of `ranklist[]` matters: file domain `i` goes to `ranklist[i]`.

### Deferred open

If the user sets `romio_no_indep_rw=true` and does not disable collective
buffering, `ADIO_SetInfo` sets `fd->hints->deferred_open`. Then only the
aggregators open the file in `ADIOI_GEN_OpenColl`
(`adio/common/ad_opencoll.c`). The others receive the block size and
striping hints through an `MPI_Bcast` from `ranklist[0]`, and open the file
later only if they do independent I/O anyway (`ADIOI_TEST_DEFERRED`).
`ADIO_Open` turns deferred open off for drivers without the
`ADIO_TWO_PHASE` feature and for drivers with `ADIO_SCALABLE_OPEN`.
Background: [Deferred open](https://wordpress.cels.anl.gov/romio/2003/08/05/deferred-open/)
on the ROMIO blog.

## Generic collective write

`ADIOI_GEN_WriteStridedColl` (`adio/common/ad_write_coll.c`) runs these
steps. The step functions are shared with the read path and live in
`adio/common/ad_aggregate.c`, except `ADIOI_Calc_my_off_len`, which is in
`adio/common/ad_read_coll.c`.

### 1. Flatten the request

`ADIOI_Calc_my_off_len` combines the file view and the request into a sorted
list of contiguous pieces in the file (`offset_list[]`, `len_list[]`,
`contig_access_count`) plus this process's first and last byte
(`start_offset`, `end_offset`).

### 2. Decide whether to use collective I/O

This step decides whether the call goes through the collective machinery
(steps 3 to 7) or each process issues independent I/O. It does not choose the
aggregators; they were fixed at open.

Two `MPI_Allgather` calls collect everyone's `start_offset` and `end_offset`.
The accesses count as *interleaved* if some process starts before the
previous rank ends. The hint `romio_cb_write` decides:

| `romio_cb_write` | Behavior |
|---|---|
| `automatic` | Collective I/O only if the accesses are interleaved |
| `enable` | Always collective I/O |
| `disable` | Never collective I/O |

Each driver sets its own default. `ADIO_SetInfo` starts from `automatic`,
the common case, and a driver's own `SetInfo` may change it: the GPFS driver,
which also covers Blue Gene, sets `enable`.

Without collective I/O each process falls back to `ADIO_WriteContig` or
`ADIO_WriteStrided` (independent I/O, possibly with data sieving). When
`romio_cb_write` is `disable`, the offsets are not computed and nothing is
exchanged. Reads use `romio_cb_read` the same way.

### 3. Partition the access range into file domains

`ADIOI_Calc_file_domains` splits `[min_st_offset, max_end_offset]` into
`cb_nodes` contiguous file domains of
`fd_size = ceil(range / cb_nodes)` bytes:

- `fd_size` is raised to `romio_min_fdomain_size` if that hint is larger.
  File systems typically perform worse with smaller accesses, so the hint
  sets a floor on how finely the access range is carved up.
- If `striping_unit` is set (by the user or by the driver at open), each
  domain boundary moves to the nearest multiple of `striping_unit`, so no two
  aggregators share a stripe or lock unit.
- Domains past `max_end_offset` are empty (`fd_start = fd_end = -1`), so the
  last aggregators may get less data, or none.

The domains depend only on the access range of this call, not on the file
size, so they change from call to call.

`ADIOI_Calc_aggregator` maps a file offset to the aggregator that owns it:
`(off - min_st_offset) / fd_size` without striping alignment, or a linear
search of `fd_end[]` with it, then `ranklist[]` for the rank. It also clips a
piece's length at the end of the domain.

### 4. Each process: where do my pieces go? (`ADIOI_Calc_my_req`)

Each piece in `offset_list[]` is split at domain boundaries and assigned to
its aggregator, giving `my_req[agg]` and `count_my_req_per_proc[agg]`. If the
user buffer is contiguous, `buf_idx[agg]` records where the data for that
aggregator starts in the user buffer, so it can be sent from there without
packing.

### 5. Each aggregator: what lands in my domain? (`ADIOI_Calc_others_req`)

An `MPI_Alltoall` of `count_my_req_per_proc` tells each aggregator how many
pieces it gets from each process. Then point-to-point messages carry each
`my_req[agg]` offset/length list to its aggregator, where it becomes
`others_req[src]`. After this step every aggregator knows every piece in its
domain, but no data has moved yet.

### 6. Exchange and write in rounds (`ADIOI_Exch_and_write`)

The aggregator's actual range `[st_loc, end_loc]` (the span of
`others_req`, which may be smaller than its domain) is processed in rounds
of at most `cb_buffer_size` bytes, so the extra memory stays bounded no
matter how much data the call moves:

```
ntimes     = ceil((end_loc - st_loc + 1) / cb_buffer_size)   # 0 on non-aggregators
max_ntimes = MPI_Allreduce(ntimes, MAX)

for m in 0 .. ntimes-1:
    window = [off, off + size)                  # next cb_buffer_size bytes
    for each source process i:
        select others_req[i] pieces inside the window,
        point mem_ptrs[] at their place in io_buf,
        remember a piece that crosses the window end (partial_recv[i])
    ADIOI_W_Exchange_data:
        MPI_Alltoall(recv_size) -> send_size        # each sender learns its amount
        build one hindexed recv type per source over io_buf
        merge the pieces (ADIOI_Heap_merge); if they leave a hole in the window,
            ADIO_ReadContig the window first (read-modify-write)
        post receives, then sends:
            contiguous user buffer: send straight from buf + buf_idx[agg]
            otherwise: pack per aggregator (ADIOI_Fill_send_buffer)
        wait
    if anything arrived: ADIO_WriteContig(io_buf, size, off)

for m in ntimes .. max_ntimes-1:                # processes with fewer rounds
    ADIOI_W_Exchange_data with nothing to receive, still sending
```

Every process takes part in all `max_ntimes` rounds, because each round
starts with an `MPI_Alltoall`. A process that is not an aggregator has
`ntimes = 0` and only sends.

A hole is any gap in the window that no process writes: in the middle, or at
the start or end of the window. Writing the whole window would then overwrite
file data with garbage, so the aggregator reads the window first. Hole
detection is per round and per aggregator; a dense access pattern avoids the
read entirely.

This read-modify-write is the most common reason collective writes perform
poorly. The extra reads show up immediately in a Darshan summary, but are
otherwise hard for MPI-IO callers to spot.

In atomic mode (`MPI_File_set_atomicity`) the receives are blocking
`MPI_Recv` calls made after the sends are posted.

### 7. Agree on errors

The call ends with an `MPI_Allreduce(MAX)` of the error code, or an
`MPI_Bcast` from the only aggregator when `cb_nodes == 1`. This makes every
process return an error if any aggregator failed. It also synchronizes: an
independent write that follows cannot overtake the read-modify-write of this
call.

### Example

Four processes write a 2-D array of 4 x 4 blocks distributed by columns, with
`cb_nodes = 2` (ranks 0 and 2). Each process owns one column, so every row of
the file interleaves all four processes:

```
file:   | r0 r1 r2 r3 | r0 r1 r2 r3 | r0 r1 r2 r3 | r0 r1 r2 r3 |
        |<------ FD of rank 0 ----->|<------ FD of rank 2 ----->|
```

Each process sends two blocks to rank 0 and two to rank 2. Each aggregator
then writes its half of the file with one contiguous write (or one per
`cb_buffer_size` bytes), instead of 16 small writes spread over four
processes.

## Generic collective read

`ADIOI_GEN_ReadStridedColl` (`adio/common/ad_read_coll.c`) has the same
steps 1 to 5. `ADIOI_Read_and_exch` mirrors the write loop with these
differences:

- In each round the aggregator first reads the window with
  `ADIO_ReadContig`, then sends. It skips the read if no request falls in the
  window.
- Read requests from different processes may overlap. When a piece is cut by
  the window end and the next piece of the same process starts before it, the
  tail of the window (`for_next_iter` bytes) is kept and moved to the front of
  `io_buf` for the next round, so the next round starts with it. `io_buf` is
  reallocated to `for_next_iter + cb_buffer_size` for this.
- `ADIOI_R_Exchange_data` sends from `io_buf` with one hindexed type per
  destination. A process receives straight into its user buffer if the buffer
  is contiguous, and otherwise into a temporary buffer that
  `ADIOI_Fill_user_buffer` unpacks.
- A short read (end of file) shrinks the round. The status reports the bytes
  actually received.

## Lustre: stripe-aligned aggregation for writes

`ADIOI_LUSTRE_WriteStridedColl` (`adio/ad_lustre/ad_lustre_wrcoll.c`, helpers
in `ad_lustre_aggregate.c`) keeps the two-phase structure but changes the
partitioning to match Lustre's striping. Lustre grants locks per server
(OST), so the goal is for each aggregator to send its requests to as few
servers as possible, ideally one. An aggregator's workload then looks highly
noncontiguous, but since all of it lands on one server, it performs well.

- **Decision.** It uses collective I/O if the accesses interleave, or if the
  average request size is at most `romio_lustre_coll_threshold`
  (`ADIOI_LUSTRE_Docollect`; 0, the default, means always).
- **Number of aggregators.** `ADIOI_LUSTRE_Get_striping_info` reduces
  `cb_nodes` to `avail_cb_nodes`, which is either a multiple of the stripe
  count (at most `romio_lustre_co_ratio` aggregators per OST) or a divisor of
  it. Each OST is then always written by the same few aggregators, which
  avoids extent-lock conflicts.
- **File domains are stripe-cyclic.** `ADIOI_LUSTRE_Calc_aggregator` assigns
  stripe `k` to aggregator `k % avail_cb_nodes`. An aggregator's domain is a
  set of whole stripes, not one contiguous range.
- **Rounds are stripes.** Each round covers `avail_cb_nodes * stripe_size`
  bytes of the file, and each aggregator handles at most one stripe of it, so
  the write buffer is `stripe_size` bytes, not `cb_buffer_size`.
- **Holes.** With `romio_lustre_ds_in_coll=disable` an aggregator does not
  read-modify-write a stripe with holes. Instead it writes each contiguous
  block it received separately.
- **Errors.** An I/O error is recorded and the aggregator keeps taking part
  in the exchange rounds until the loop ends, so that the other processes do
  not hang.
- **Lock ahead.** `romio_lustre_cb_lock_ahead_write` and `_read` request
  Lustre extent locks ahead of the aggregator's writes and reads.

Lustre collective reads use the generic code. They still get stripe-aligned
domains, because the Lustre driver sets the `striping_unit` hint at open.

## GPFS and the alternative aggregation methods

`ADIOI_GPFS_WriteStridedColl` and `ADIOI_GPFS_ReadStridedColl`
(`adio/ad_gpfs/`) follow the generic structure with these additions,
controlled by environment variables read in `ad_gpfs_tuning.c`:

- `GPFSMPIO_TUNEBLOCKING` (default 1): `ADIOI_GPFS_Calc_file_domains`
  (`ad_gpfs_aggrs.c`) aligns the file domains to the GPFS block size, so no
  two aggregators share a block.
- `GPFSMPIO_COMM` (default 0): the per-round data exchange uses
  `MPI_Alltoallv`. With 1 it uses `MPI_Isend`/`MPI_Irecv` as the generic code
  does.
- `GPFSMPIO_P2PCONTIG=1`: if the user buffer is contiguous and the processes
  access consecutive, gap-free ranges in rank order, a simpler exchange in
  `adio/common/p2p_aggregation.c` replaces two-phase.

Both GPFS and Lustre can also use **one-sided aggregation**
(`adio/common/onesided_aggregation.c`), selected by the CVARs
`MPIR_CVAR_ROMIO_WRITE_AGGMETHOD` and `MPIR_CVAR_ROMIO_READ_AGGMETHOD`
(legacy names `ROMIO_WRITE_AGGMETHOD` and `ROMIO_READ_AGGMETHOD`):

| Value | Method |
|---|---|
| 0 (default) | Two-phase, as above |
| 1 | One-sided, one `MPI_Put`/`MPI_Get` per contiguous piece |
| 2 | One-sided, one `MPI_Put`/`MPI_Get` per aggregator with a derived datatype |

With one-sided aggregation, `fd->io_buf` is exposed as an RMA window
(`fd->io_buf_window`). Each process computes the file domains itself and
puts its data straight into the aggregators' buffers, so the `others_req`
exchange and the per-round `MPI_Alltoall` are skipped. Holes in a write are
found by counting: each process also adds the number of bytes it put to a
counter on the aggregator (`fd->io_buf_put_amounts_window`). By default an
aggregator whose buffer did not fill up skips that write and reports a hole,
and if any aggregator found one, the whole call is run again with
read-modify-write. `MPIR_CVAR_ROMIO_ONESIDED_ALWAYS_RMW` pre-reads every
window from the start, `MPIR_CVAR_ROMIO_ONESIDED_NO_RMW` skips the detection
(holes are then overwritten, so this is only safe for dense writes or new
files), and `MPIR_CVAR_ROMIO_ONESIDED_INFORM_RMW` prints a message when a
rerun happens.
`MPIR_CVAR_ROMIO_TUNEGATHER` replaces the two `MPI_Allgather` calls of the
offsets with one `MPI_Allreduce`. The CVARs are declared in
`adio/common/ad_tuning.c` and documented in `doc/developer/cvar.md`.

## Other variants

### Nonblocking collective I/O

`ADIOI_GEN_IwriteStridedColl` (`adio/common/ad_iwrite_coll.c`) and
`ADIOI_GEN_IreadStridedColl` (`ad_iread_coll.c`) run the same algorithm as a
state machine. Each blocking collective becomes its nonblocking counterpart
(`MPI_Ialltoall`, `MPI_Iallreduce`), and each wait becomes a state
(`ADIOI_IWC_STATE_*`, `ADIOI_IRC_STATE_*` in `adio/include/adioi.h`). An
extended generalized request (`MPIX_Grequest_class`) carries the state, and
its poll function advances it. `ad_iwrite_coll.pdf` and `ad_iread_coll.pdf`
next to the sources draw the state machines.

### Persistent file realms

With `romio_cb_pfr=enable`, `ADIOI_GEN_WriteStridedColl` and
`ADIOI_GEN_ReadStridedColl` hand off to `ADIOI_IOStridedColl`
(`adio/common/ad_io_coll.c`). It assigns file *realms* instead of per-call
file domains (`ADIOI_Calc_file_realms`, `ad_aggregate_new.c`), and the realms
are kept across calls, so the same aggregator always handles the same part
of the file. The realm type comes from `romio_cb_fr_type`: 0 (aggregate
access region), -1 (file size), or a positive realm size in bytes.
`romio_cb_fr_alignment`, `romio_cb_ds_threshold` and `romio_cb_alltoall`
tune it. The data exchange uses derived datatypes built in
`ad_coll_build_req_new.c` and `ad_coll_exch_new.c`. This path is off by
default.

Background: two Northwestern University students implemented this
optimization for ROMIO. Per-call file domains change from one access to the
next, which can invalidate caches on some file systems. Realms are instead
established once, at the first collective access of the file in the code, and
then kept. See <https://www.eecs.northwestern.edu/~wkliao/Sandia/>.

### Threaded I/O

With `MPIR_CVAR_ROMIO_PTHREADIO` (legacy `ROMIO_PTHREADIO`), the generic and
Lustre write loops split the collective buffer in two halves. A helper thread
(`adio/common/ad_threaded_io.c`) writes one half while the next round is
exchanged into the other, so each round moves at most `cb_buffer_size / 2`
bytes.

## Hints that steer aggregation

| Hint | Default | Effect |
|---|---|---|
| `cb_buffer_size` | 16 MiB | Size of `fd->io_buf`, and so of a round |
| `cb_nodes` | communicator size, then capped by `cb_config_list` | Maximum number of aggregators |
| `cb_config_list` | `*:1` | Which processes may be aggregators |
| `romio_cb_write`, `romio_cb_read` | `automatic`, per driver (GPFS: `enable`) | Collective I/O always, never, or only for interleaved accesses |
| `romio_no_indep_rw` | `false` | Promise of no independent I/O; enables deferred open |
| `romio_min_fdomain_size` | 0 | Lower bound on `fd_size` |
| `striping_unit` | 0, or set by the driver | File-domain boundary alignment |
| `romio_cb_pfr`, `romio_cb_fr_type`, `romio_cb_fr_alignment`, `romio_cb_ds_threshold`, `romio_cb_alltoall` | `disable`, ... | Persistent file realms |
| `romio_lustre_co_ratio`, `romio_lustre_coll_threshold`, `romio_lustre_ds_in_coll`, `romio_lustre_cb_lock_ahead_*` | 1, 0, `enable`, off | Lustre write aggregation |

The defaults are set in `ADIO_SetInfo` (`adio/common/ad_hints.c`) and
`adio/include/adioi.h` (`ADIOI_CB_BUFFER_SIZE_DFLT`,
`ADIOI_CB_CONFIG_LIST_DFLT`). Drivers can change them in their own `SetInfo`.
`MPI_File_get_info` shows the values in effect, including the final
`cb_nodes` and, in `romio_aggregator_list`, the aggregator ranks.

## Source map

| File | Contents |
|---|---|
| `mpi-io/io_impl.c` | MPI-level entry points (`MPIOI_File_write_all`, ...) |
| `adio/common/ad_open.c` | `ADIO_Open`: aggregator list, `io_buf`, deferred open |
| `adio/common/cb_config_list.c` | `cb_config_list` parser, processor-name gathering, rank-map broadcast |
| `adio/common/ad_hints.c` | Hint defaults and parsing |
| `adio/common/ad_aggregate.c` | `Calc_aggregator`, `Calc_file_domains`, `Calc_my_req`, `Calc_others_req` (and nonblocking `Icalc_others_req`) |
| `adio/common/ad_write_coll.c` | Generic collective write |
| `adio/common/ad_read_coll.c` | Generic collective read, `ADIOI_Calc_my_off_len` |
| `adio/common/utils.c` | `ADIOI_Heap_merge` and other helpers |
| `adio/common/ad_iwrite_coll.c`, `ad_iread_coll.c` | Nonblocking collective write and read |
| `adio/common/ad_io_coll.c`, `ad_aggregate_new.c`, `ad_coll_build_req_new.c`, `ad_coll_exch_new.c` | Persistent file realms |
| `adio/common/onesided_aggregation.c`, `p2p_aggregation.c` | One-sided and P2P-contiguous aggregation |
| `adio/common/ad_tuning.c` | `MPIR_CVAR_ROMIO_*` tuning CVARs |
| `adio/ad_lustre/ad_lustre_wrcoll.c`, `ad_lustre_aggregate.c` | Lustre collective write |
| `adio/ad_gpfs/ad_gpfs_wrcoll.c`, `ad_gpfs_rdcoll.c`, `ad_gpfs_aggrs.c`, `ad_gpfs_tuning.c` | GPFS collective I/O |

## References

- R. Thakur and A. Choudhary, ["An Extended Two-Phase Method for Accessing
  Sections of Out-of-Core Arrays"](https://doi.org/10.1155/1996/547186),
  Scientific Programming 5(4):301-317, 1996. The algorithm the generic code
  implements.
- J. M. del Rosario, R. Bordawekar and A. Choudhary, ["Improved Parallel I/O
  via a Two-Phase Run-time Access
  Strategy"](https://doi.org/10.1145/165660.165667), ACM SIGARCH Computer
  Architecture News 21(5):31-38, 1993. The original two-phase method that the
  extended method builds on.
- R. Thakur, W. Gropp and E. Lusk, ["Data Sieving and Collective I/O in
  ROMIO"](https://doi.org/10.1109/FMPC.1999.750599), Frontiers '99,
  pp. 182-189. Data sieving and two-phase I/O in ROMIO.
- W. Liao and A. Choudhary, ["Dynamically Adapting File Domain Partitioning
  Methods for Collective I/O Based on Underlying Parallel File System Locking
  Protocols"](https://doi.org/10.1109/SC.2008.5222722), SC '08. File-domain
  alignment to lock boundaries.
- `doc/users-guide.tex` and `doc/source-guide.tex` in ROMIO. Hints, and the
  original notes on aggregators and deferred open.
