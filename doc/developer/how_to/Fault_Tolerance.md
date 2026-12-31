# Fault Tolerance in MPICH

MPICH provides experimental support for applications that continue running after a process fails. It is based on the User Level Failure Mitigation (ULFM) proposal and is incomplete. It has not been fully tested, and the behavior may change in future releases.

## Current Status

The support depends on the device:

| | ch3 (nemesis, tcp) | ch4 |
|---|---|---|
| Communication with a failed process returns an error | yes | no |
| `MPIX_Comm_get_failed` | yes | yes |
| `MPIX_Comm_failure_ack`, `MPIX_Comm_failure_get_acked` | yes | no, aborts |
| `MPIX_Comm_revoke` | yes | no, aborts |
| `MPIX_Comm_shrink`, `MPIX_Comm_agree` | yes | no, aborts |

ch4 is the default device. To use the ch3 support, configure MPICH with `--with-device=ch3`, and set `MPIR_CVAR_ENABLE_FT=1` at runtime. Several of the fault tolerance tests in `test/mpi/ft` are known to fail even with ch3. They are not run by default; configure with `--enable-ft-tests` to enable them.

## Tolerance to Process Failures

The rest of this section describes the behavior with ch3.

### Error Handling

**ERROR RETURNS**: Communication failures in MPICH are not fatal errors. If the user sets the error handler to `MPI_ERRORS_RETURN`, MPICH will return an appropriate error code in the event of a communication failure. When a process detects a failure when communicating with another process, it will consider the other process as having failed and will no longer attempt to communicate with that process. The user can, however, continue making communication calls to other processes. Any outstanding send or receive operations to a failed process, or wildcard receives (i.e., with `MPI_ANY_SOURCE`) posted to communicators with a failed process, will be immediately completed with an appropriate error code.

### Collective Operations

**COLLECTIVES**: For collective operations performed on communicators with a failed process, the collective would return an error on some, but not necessarily all processes. A collective call returning `MPI_SUCCESS` on a given process means that the part of the collective performed by that process has been successful.

### Process Manager Integration

**PROCESS MANAGER**: If used with the Hydra process manager, Hydra will detect failed processes and notify the MPICH library. Users can query the list of failed processes using `MPIX_Comm_get_failed()`. This function returns a group consisting of the failed processes in the communicator.

Note that Hydra by default will abort the entire application when any process terminates before calling `MPI_Finalize`. In order to allow an application to continue running despite failed processes, you will need to pass the `-disable-auto-cleanup` option to mpiexec.

### Failure Notification

**FAILURE NOTIFICATION**: THIS IS AN UNSUPPORTED FEATURE AND WILL ALMOST CERTAINLY CHANGE IN THE FUTURE!

In the current release, Hydra notifies the MPICH library of failed processes by sending a SIGUSR1 signal. The application can catch this signal to be notified of failed processes. If the application replaces the library's signal handler with its own, the application must be sure to call the library's handler from its own handler. Note that you cannot call any MPI function from inside a signal handler.

## Checkpoint and Restart

MPICH no longer supports checkpointing. The Hydra options for it (`-ckpointlib`, `-ckpoint-prefix`, `-ckpoint-interval` and `-ckpoint-num`) were removed in 2020.

## Additional Resources

- [Fault tolerance design notes](../design/Fault_Tolerance.md)
- [Using the Hydra Process Manager](Using_the_Hydra_Process_Manager.md)

## Examples

### Basic Fault Tolerant Application

```c
#include <mpi.h>
#include <stdio.h>

int main(int argc, char** argv) {
    MPI_Init(&argc, &argv);

    // Set error handler to return errors instead of aborting
    MPI_Comm_set_errhandler(MPI_COMM_WORLD, MPI_ERRORS_RETURN);

    int rank, size;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);

    // Your fault-tolerant application logic here

    MPI_Finalize();
    return 0;
}
```

### Running with Fault Tolerance

```bash
# Run with auto-cleanup disabled to allow continuation after failures
MPIR_CVAR_ENABLE_FT=1 mpiexec -disable-auto-cleanup -n 4 ./fault_tolerant_app
```
