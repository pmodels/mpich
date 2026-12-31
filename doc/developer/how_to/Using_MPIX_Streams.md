# Using MPIX Streams

An MPIX stream represents a serial execution context, typically a thread. It is
an MPICH extension. Communication on a stream uses its own network resources (a
VCI) and skips the locks that MPICH otherwise needs for thread safety. This page
describes the rules for using general streams for point-to-point
communication. It does not cover GPU streams and the enqueue functions.

## Setup

1. Reserve the streams at launch. Each general stream needs its own VCI, so set
   `MPIR_CVAR_CH4_RESERVE_VCIS` to at least the number of streams that exist at
   the same time in a process. The default is 0, and `MPIX_Stream_create` fails
   with "No streams available" when there are none left.
2. Create the streams with `MPIX_Stream_create`.
3. Create a communicator. This is collective over the parent communicator.
   - `MPIX_Stream_comm_create` attaches one stream per process. Use the
     communicator with the usual functions, such as `MPI_Isend`.
   - `MPIX_Stream_comm_create_multiplex` attaches several streams per process.
     Use `MPIX_Stream_send`, `MPIX_Stream_isend`, `MPIX_Stream_recv` and
     `MPIX_Stream_irecv`, which take the index of the source stream and of the
     destination stream.
4. Free the communicator before its streams. `MPIX_Stream_free` returns an error
   for a stream that is still attached to a communicator.

Streams need the ch4 device with per-VCI locking, which is the default.

## MPIX_STREAM_NULL in a stream communicator

A process can attach `MPIX_STREAM_NULL` instead of a stream. Its operations then
use VCI 0 with the usual locks, so the rules below for a single thread do not
apply to them.

It is always VCI 0, even when `MPIR_CVAR_CH4_NUM_VCIS` is larger than 1. Regular
communicators spread their traffic over these implicit VCIs by hashing, but
stream communicators turn this off (`vcis_enabled` is false in the
communicator). A receive with `MPI_ANY_SOURCE` does not know whether the sender
uses a stream, so both sides can only agree on a fixed VCI. Communicators
created from a stream communicator, for example with `MPI_Comm_split`, inherit
the setting. Use a regular communicator for traffic that should use the implicit
VCIs.

## Only one thread at a time may use a stream

MPICH does not lock a stream, so the application must make sure that two threads
never use the same stream at the same time. This includes completing or testing
the requests of the stream, and calling `MPIX_Stream_progress`. A progress
thread started on the stream with `MPIX_Start_progress_thread` counts as well.
Different threads can use different streams concurrently. This still requires
`MPI_THREAD_MULTIPLE`.

There is no limit of one operation at a time. A thread can start any number of
nonblocking sends and receives on a stream before completing the earlier ones,
to the same or to different processes and streams.

## Progress

This is the main difference from regular communicators, and the usual reason for
a program that hangs with streams but works without them.

- `MPI_Wait` and `MPI_Test` make progress on the stream of the request. The
  functions that take several requests, such as `MPI_Waitall` and `MPI_Waitany`,
  make progress on the streams of the requests that are not complete yet.
- `MPIX_Stream_progress(stream)` makes progress on that stream.
- No other MPI call makes progress on the stream. In particular, waiting for a
  request on one stream does not advance the operations on another one.

Both sides need progress. This includes sends that are already complete: a small
send can complete before the message leaves the process, for example because the
connection is not set up yet, and it then needs progress on its stream to be
delivered.

For example, this can hang if both processes run it:

```c
/* sends on stream 0, receives on stream 1 */
MPIX_Stream_isend(sbuf, n, MPI_DOUBLE, peer, 0, comm, 0, 1, &reqs[0]);
MPIX_Stream_irecv(rbuf, n, MPI_DOUBLE, peer, 0, comm, 0, 1, &reqs[1]);
MPI_Waitall(2, reqs, MPI_STATUSES_IGNORE);
```

If the send completes immediately, `MPI_Waitall` only makes progress on stream 1.
Each process then waits for a message that the other one has not delivered. With
regular communicators, `MPI_Waitall` makes progress on the send as well.

To avoid this, make progress on all the streams with recent sends while waiting:

```c
int done = 0;
while (!done) {
    MPIX_Stream_progress(streams[0]);
    MPI_Testall(2, reqs, &done, MPI_STATUSES_IGNORE);
}
```

`MPIX_Stream_progress(MPIX_STREAM_NULL)` makes progress on the operations that do
not use a stream.
