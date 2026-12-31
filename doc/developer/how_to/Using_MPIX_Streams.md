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
  make progress on all the streams that the requests belong to.
- `MPIX_Stream_progress(stream)` makes progress on that stream.
- No other MPI call makes progress on the stream. In particular, waiting for a
  request on one stream does not advance the operations on another one.

Both sides need progress. A message may not be delivered until the sender also
makes progress on its stream, in particular for large messages. Waiting only on
the receiving side is not enough.

For example, this can hang if both processes run it:

```c
/* sends on stream 0, receives on stream 1 */
MPIX_Stream_isend(sbuf, n, MPI_DOUBLE, peer, 0, comm, 0, 1, &sreq);
MPIX_Stream_irecv(rbuf, n, MPI_DOUBLE, peer, 0, comm, 0, 1, &rreq);
MPI_Wait(&rreq, MPI_STATUS_IGNORE);     /* no progress on stream 0 */
MPI_Wait(&sreq, MPI_STATUS_IGNORE);
```

Each process waits for the other one to advance its send. With regular
communicators, `MPI_Wait` also makes progress on the send. To fix it, do one of
the following:

- complete the requests together with `MPI_Waitall`;
- include the pending send requests in the `MPI_Waitany` or `MPI_Testany` calls;
- call `MPIX_Stream_progress` for the other streams while waiting.
