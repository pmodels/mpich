/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpiimpl.h"
#include "namepub.h"

#include <fcntl.h>

#ifdef HAVE_ERRNO_H
#include <errno.h>      /* needed for read/write error codes */
#endif

#ifdef HAVE_WINDOWS_H
#define SOCKET_EINTR        WSAEINTR
#else
#ifdef HAVE_SYS_SOCKET_H
#include <sys/socket.h>
#endif
#define SOCKET_EINTR        EINTR
#endif

/*
=== BEGIN_MPI_T_CVAR_INFO_BLOCK ===

cvars:
    - name        : MPIR_CVAR_COMM_CONNECT_TIMEOUT
      category    : COMMUNICATOR
      alt-env     : MPIR_CVAR_CH3_COMM_CONNECT_TIMEOUT, MPIR_CVAR_CH4_COMM_CONNECT_TIMEOUT
      type        : int
      default     : 180
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_GROUP_EQ
      description : >-
        The default time out period in seconds for a connection attempt to the
        server communicator where the named port exists but no pending accept.
        User can change the value for a specified connection through its info
        argument.

=== END_MPI_T_CVAR_INFO_BLOCK ===
*/

int MPIR_Comm_get_parent_impl(MPI_Comm * parent)
{
    *parent = (MPIR_Process.comm_parent == NULL) ? MPI_COMM_NULL :
        (MPIR_Process.comm_parent)->handle;

    return MPI_SUCCESS;
}

static int MPIR_fd_send(int fd, void *buffer, int length)
{
    int mpi_errno = MPI_SUCCESS;
    int result, num_bytes;

    MPIR_FUNC_ENTER;

    /* setting socket to nonblocking */
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);

    while (length) {
        /* The expectation is that the length of a join message will fit
         * in an int.  For Unixes that define send as returning ssize_t,
         * we can safely cast this to an int. */
        num_bytes = (int) send(fd, buffer, length, 0);
        /* --BEGIN ERROR HANDLING-- */
        if (num_bytes == -1) {
#ifdef HAVE_WINDOWS_H
            result = WSAGetLastError();
#else
            result = errno;
#endif
            if (result == SOCKET_EINTR || result == EAGAIN || result == EWOULDBLOCK) {
                continue;
            } else {
                MPIR_ERR_SET1(mpi_errno, MPI_ERR_INTERN, "**join_send", "**join_send %d", result);
                goto fn_fail;
            }
        }
        /* --END ERROR HANDLING-- */
        else {
            length -= num_bytes;
            buffer = (char *) buffer + num_bytes;
        }
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static int MPIR_fd_recv(int fd, void *buffer, int length)
{
    int mpi_errno = MPI_SUCCESS;
    int result, num_bytes;

    MPIR_FUNC_ENTER;

    /* setting socket to nonblocking */
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);

    while (length) {
        /* See discussion on send above for the cast to int. */
        num_bytes = (int) recv(fd, buffer, length, 0);
        /* --BEGIN ERROR HANDLING-- */
        if (num_bytes == -1) {
#ifdef HAVE_WINDOWS_H
            result = WSAGetLastError();
#else
            result = errno;
#endif
            if (result == SOCKET_EINTR || result == EAGAIN || result == EWOULDBLOCK) {
                /* poll global progress. This is necessary in case the sender is stuck in a barrier
                 * which is waiting for an injected send from this process */
                mpi_errno = MPID_Progress_test(NULL);
                MPIR_ERR_CHECK(mpi_errno);
                continue;
            } else {
                MPIR_ERR_SET1(mpi_errno, MPI_ERR_INTERN, "**join_recv", "**join_recv %d", result);
                goto fn_fail;
            }
        }
        /* --END ERROR HANDLING-- */
        else {
            length -= num_bytes;
            buffer = (char *) buffer + num_bytes;
        }
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

#if MPI_MAX_PORT_NAME < 1024
#define PORT_SIZE 1024
#else
#define PORT_SIZE MPI_MAX_PORT_NAME
#endif

int MPIR_Comm_join_impl(int fd, MPIR_Comm ** p_intercomm_ptr)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_Comm *intercomm_ptr;
    char *local_port, *remote_port;
    MPIR_CHKLMEM_DECL();

    MPIR_FUNC_ENTER;

    MPIR_CHKLMEM_MALLOC(local_port, PORT_SIZE);
    MPIR_CHKLMEM_MALLOC(remote_port, PORT_SIZE);

    MPL_VG_MEM_INIT(local_port, PORT_SIZE * sizeof(char));

    mpi_errno = MPID_Open_port(NULL, local_port, PORT_SIZE);
    MPIR_ERR_CHKANDJUMP((mpi_errno != MPI_SUCCESS), mpi_errno, MPI_ERR_OTHER, "**openportfailed");

    mpi_errno = MPIR_fd_send(fd, local_port, PORT_SIZE);
    MPIR_ERR_CHECK(mpi_errno);

    mpi_errno = MPIR_fd_recv(fd, remote_port, PORT_SIZE);
    MPIR_ERR_CHECK(mpi_errno);

    MPIR_ERR_CHKANDJUMP2((strcmp(local_port, remote_port) == 0), mpi_errno, MPI_ERR_INTERN,
                         "**join_portname", "**join_portname %s %s", local_port, remote_port);

    if (strcmp(local_port, remote_port) < 0) {
        MPIR_Comm *comm_self_ptr;
        MPIR_Comm_get_ptr(MPI_COMM_SELF, comm_self_ptr);
        mpi_errno = MPIR_Comm_accept_impl(local_port, NULL, 0, comm_self_ptr, &intercomm_ptr);
        MPIR_ERR_CHECK(mpi_errno);
    } else {
        MPIR_Comm *comm_self_ptr;
        MPIR_Comm_get_ptr(MPI_COMM_SELF, comm_self_ptr);
        mpi_errno = MPIR_Comm_connect_impl(remote_port, NULL, 0, comm_self_ptr, &intercomm_ptr);
        MPIR_ERR_CHECK(mpi_errno);
    }

    mpi_errno = MPIR_Close_port_impl(local_port);
    MPIR_ERR_CHECK(mpi_errno);

    *p_intercomm_ptr = intercomm_ptr;

  fn_exit:
    MPIR_CHKLMEM_FREEALL();
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIR_Comm_spawn_impl(const char *command, char *argv[], int maxprocs, MPIR_Info * info_ptr,
                         int root, MPIR_Comm * comm_ptr, MPIR_Comm ** p_intercomm_ptr,
                         int array_of_errcodes[])
{
    return MPIR_Comm_spawn_multiple_impl(1, (char **) &command, &argv, &maxprocs, &info_ptr, root,
                                         comm_ptr, p_intercomm_ptr, array_of_errcodes);
}

/* All commands of a spawn belong to one job, so one info with the hint makes it non-MPI */
static bool is_non_mpi_spawn(int count, MPIR_Info * info_ptrs[]);
/* Launch programs that never call MPI_Init: there is no one to connect to, thus no intercomm.
 * The arguments, except errcodes, are only significant at root. */
static int spawn_non_mpi(int count, char *commands[], char **argvs[], const int maxprocs[],
                         MPIR_Info * info_ptrs[], int root, MPIR_Comm * comm_ptr, int errcodes[]);

int MPIR_Comm_spawn_multiple_impl(int count, char *array_of_commands[], char **array_of_argv[],
                                  const int array_of_maxprocs[], MPIR_Info * array_of_info_ptrs[],
                                  int root, MPIR_Comm * comm_ptr, MPIR_Comm ** p_intercomm_ptr,
                                  int array_of_errcodes[])
{
    int mpi_errno = MPI_SUCCESS;

    /* the infos are only significant at root */
    int non_mpi = 0;
    if (comm_ptr->rank == root) {
        non_mpi = is_non_mpi_spawn(count, array_of_info_ptrs);
    }
    mpi_errno = MPIR_Bcast_fallback(&non_mpi, 1, MPIR_INT_INTERNAL, root, comm_ptr,
                                    MPIR_COLL_ATTR_SYNC);
    MPIR_ERR_CHECK(mpi_errno);

    if (non_mpi) {
        *p_intercomm_ptr = NULL;
        mpi_errno = spawn_non_mpi(count, array_of_commands, array_of_argv, array_of_maxprocs,
                                  array_of_info_ptrs, root, comm_ptr, array_of_errcodes);
        goto fn_exit;
    }

    mpi_errno = MPID_Comm_spawn_multiple(count, array_of_commands,
                                         array_of_argv,
                                         array_of_maxprocs,
                                         array_of_info_ptrs, root,
                                         comm_ptr, p_intercomm_ptr, array_of_errcodes);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static bool is_non_mpi_spawn(int count, MPIR_Info * info_ptrs[])
{
    for (int i = 0; i < count; i++) {
        const char *val = info_ptrs[i] ? MPIR_Info_lookup(info_ptrs[i], "mpich_non_mpi") : NULL;
        if (val && (strcmp(val, "true") == 0 || strcmp(val, "1") == 0)) {
            return true;
        }
    }
    return false;
}

static int spawn_non_mpi(int count, char *commands[], char **argvs[], const int maxprocs[],
                         MPIR_Info * info_ptrs[], int root, MPIR_Comm * comm_ptr, int errcodes[])
{
    int mpi_errno = MPI_SUCCESS;
    int *pmi_errcodes = NULL;
    int bcast_ints[2] = { 0, MPI_SUCCESS };     /* number of processes, error at root */

    if (comm_ptr->rank == root) {
        for (int i = 0; i < count; i++) {
            bcast_ints[0] += maxprocs[i];
        }
        pmi_errcodes = MPL_calloc(bcast_ints[0], sizeof(int), MPL_MEM_OTHER);
        MPIR_Assertp(pmi_errcodes || bcast_ints[0] == 0);

        MPID_THREAD_CS_ENTER(VCI, MPIR_THREAD_VCI_PMI_MUTEX);
        bcast_ints[1] = MPIR_pmi_spawn_multiple(count, commands, argvs, maxprocs, info_ptrs,
                                                NULL, pmi_errcodes);
        MPID_THREAD_CS_EXIT(VCI, MPIR_THREAD_VCI_PMI_MUTEX);
    }

    mpi_errno = MPIR_Bcast_fallback(bcast_ints, 2, MPIR_INT_INTERNAL, root, comm_ptr,
                                    MPIR_COLL_ATTR_SYNC);
    MPIR_ERR_CHECK(mpi_errno);
    if (bcast_ints[1]) {
        if (comm_ptr->rank == root) {
            mpi_errno = bcast_ints[1];
        } else {
            MPIR_ERR_SET(mpi_errno, MPI_ERR_OTHER, "**spawn");
        }
        goto fn_fail;
    }

    if (errcodes != MPI_ERRCODES_IGNORE) {
        if (comm_ptr->rank == root) {
            memcpy(errcodes, pmi_errcodes, bcast_ints[0] * sizeof(int));
        }
        mpi_errno = MPIR_Bcast_fallback(errcodes, bcast_ints[0], MPIR_INT_INTERNAL, root, comm_ptr,
                                        MPIR_COLL_ATTR_SYNC);
        MPIR_ERR_CHECK(mpi_errno);
    }

  fn_exit:
    MPL_free(pmi_errcodes);
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static int get_port_name_size(MPIR_Info * info_ptr)
{
    if (info_ptr) {
        const char *val = MPIR_Info_lookup(info_ptr, "port_name_size");
        if (val) {
            return atoi(val);
        }
    }
    return MPI_MAX_PORT_NAME;
}

int MPIR_Open_port_impl(MPIR_Info * info_ptr, char *port_name)
{
    return MPID_Open_port(info_ptr, port_name, get_port_name_size(info_ptr));
}

int MPIR_Close_port_impl(const char *port_name)
{
    return MPID_Close_port(port_name);
}

int MPIR_Comm_accept_impl(const char *port_name, MPIR_Info * info_ptr, int root,
                          MPIR_Comm * comm_ptr, MPIR_Comm ** newcomm_ptr)
{
    return MPID_Comm_accept(port_name, info_ptr, root, comm_ptr, newcomm_ptr);
}

int MPIR_Comm_connect_impl(const char *port_name, MPIR_Info * info_ptr, int root,
                           MPIR_Comm * comm_ptr, MPIR_Comm ** newcomm_ptr)
{
    return MPID_Comm_connect(port_name, info_ptr, root, comm_ptr, newcomm_ptr);
}

int MPIR_Comm_disconnect_impl(MPIR_Comm * comm_ptr)
{
    int mpi_errno = MPI_SUCCESS;
    /*
     * Since outstanding I/O bumps the reference count on the communicator,
     * we wait until we hold the last reference count to
     * ensure that all communication has completed.  The reference count
     * is 1 when the communicator is created, and it is incremented
     * only for pending communication operations (and decremented when
     * those complete).
     */
    /* FIXME-MT should we be checking this? */
    if (MPIR_Object_get_ref(comm_ptr) > 1) {
        MPIR_Comm_free_inactive_requests(comm_ptr);

        MPID_Progress_state progress_state;
        MPID_Progress_start(&progress_state);
        while (MPIR_Object_get_ref(comm_ptr) > 1) {
            mpi_errno = MPID_Progress_wait(&progress_state);
            /* --BEGIN ERROR HANDLING-- */
            if (mpi_errno != MPI_SUCCESS) {
                MPID_Progress_end(&progress_state);
                goto fn_fail;
            }
            /* --END ERROR HANDLING-- */
        }
        MPID_Progress_end(&progress_state);
    }

    mpi_errno = MPID_Comm_disconnect(comm_ptr);

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* global for NAMEPUB_SERVICE */
MPID_NS_Handle MPIR_Namepub = 0;

int MPIR_Lookup_name_impl(const char *service_name, MPIR_Info * info_ptr, char *port_name)
{
    int mpi_errno = MPI_SUCCESS;
#ifdef HAVE_NAMEPUB_SERVICE
    /* no room for even an empty string */
    MPIR_ERR_CHKANDJUMP1(get_port_name_size(info_ptr) <= 0, mpi_errno, MPI_ERR_NAME,
                         "**namepubtrunc", "**namepubtrunc %s", service_name);

    if (!MPIR_Namepub) {
        mpi_errno = MPID_NS_Create(info_ptr, &MPIR_Namepub);
        /* FIXME: change **fail to something more meaningful */
        MPIR_ERR_CHKANDJUMP((mpi_errno != MPI_SUCCESS), mpi_errno, MPI_ERR_OTHER, "**fail");
        MPIR_Add_finalize((int (*)(void *)) MPID_NS_Free, &MPIR_Namepub, 9);
    }

    mpi_errno = MPID_NS_Lookup(MPIR_Namepub, info_ptr, (const char *) service_name, port_name);
    /* FIXME: change **fail to something more meaningful */
    /* Note: Jump on *any* error, not just errors other than MPI_ERR_NAME.
     * The usual MPI rules on errors apply - the error handler on the
     * communicator (file etc.) is invoked; MPI_COMM_WORLD is used
     * if there is no obvious communicator. A previous version of
     * this routine erroneously did not invoke the error handler
     * when the error was of class MPI_ERR_NAME. */
    MPIR_ERR_CHKANDJUMP(mpi_errno != MPI_SUCCESS, mpi_errno, MPI_ERR_OTHER, "**fail");
#else
    /* No name publishing service available */
    MPIR_ERR_SETANDJUMP(mpi_errno, MPI_ERR_OTHER, "**nonamepub");
#endif

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIR_Publish_name_impl(const char *service_name, MPIR_Info * info_ptr, const char *port_name)
{
    int mpi_errno = MPI_SUCCESS;

#ifdef HAVE_NAMEPUB_SERVICE
    {
        if (!MPIR_Namepub) {
            mpi_errno = MPID_NS_Create(info_ptr, &MPIR_Namepub);
            if (mpi_errno != MPI_SUCCESS)
                goto fn_fail;
            MPIR_Add_finalize((int (*)(void *)) MPID_NS_Free, &MPIR_Namepub, 9);
        }

        mpi_errno = MPID_NS_Publish(MPIR_Namepub, info_ptr,
                                    (const char *) service_name, (const char *) port_name);
        if (mpi_errno != MPI_SUCCESS)
            goto fn_fail;

    }
#else
    {
        /* No name publishing service available */
        MPIR_ERR_SETANDJUMP(mpi_errno, MPI_ERR_OTHER, "**nonamepub");
    }
#endif

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

int MPIR_Unpublish_name_impl(const char *service_name, MPIR_Info * info_ptr, const char *port_name)
{
    int mpi_errno = MPI_SUCCESS;

#ifdef HAVE_NAMEPUB_SERVICE
    {
        /* The standard leaves explicitly undefined what happens if the code
         * attempts to unpublish a name that is not published.  In this case,
         * MPI_Unpublish_name could be called before a name service structure
         * is allocated. */
        if (!MPIR_Namepub) {
            mpi_errno = MPID_NS_Create(info_ptr, &MPIR_Namepub);
            if (mpi_errno != MPI_SUCCESS)
                goto fn_fail;
            MPIR_Add_finalize((int (*)(void *)) MPID_NS_Free, &MPIR_Namepub, 9);
        }

        mpi_errno = MPID_NS_Unpublish(MPIR_Namepub, info_ptr, (const char *) service_name);
        if (mpi_errno != MPI_SUCCESS)
            goto fn_fail;

    }
#else
    {
        /* No name publishing service available */
        MPIR_ERR_SETANDJUMP(mpi_errno, MPI_ERR_OTHER, "**nonamepub");
    }
#endif

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}
