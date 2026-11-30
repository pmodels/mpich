/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MPIR_GPU_H_INCLUDED
#define MPIR_GPU_H_INCLUDED

#include "mpir_err.h"

/*
=== BEGIN_MPI_T_CVAR_INFO_BLOCK ===

categories:
    - name        : GPU
      description : GPU related cvars

cvars:
    - name        : MPIR_CVAR_ENABLE_GPU
      category    : GPU
      type        : int
      default     : 1
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Control MPICH GPU support. If set to 0, all GPU support is disabled
        and MPICH does not query buffer types, treating every buffer as plain
        host memory. Keep it enabled if the application passes any memory
        allocated by a GPU runtime to MPI, including host memory such as
        Level Zero host USM (zeMemAllocHost, sycl::malloc_host). With it set
        to 0, such buffers can fail in the intranode single-copy paths (CMA,
        XPMEM) and in the netmod, with errors, wrong data, crashes or hangs.

    - name        : MPIR_CVAR_GPU_HAS_WAIT_KERNEL
      category    : GPU
      type        : int
      default     : 0
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        If set to 1, avoid allocate allocating GPU registered host buffers
        for temporary buffers. When stream workq and GPU wait kernels are
        in use, access APIs for GPU registered memory may cause deadlock.

    - name        : MPIR_CVAR_ENABLE_GPU_REGISTER
      category    : GPU
      type        : boolean
      default     : true
      class       : none
      verbosity   : MPI_T_VERBOSITY_USER_BASIC
      scope       : MPI_T_SCOPE_ALL_EQ
      description : >-
        Control whether to actually register buffers with the GPU runtime in
        MPIR_gpu_register_host. This could lower the latency of certain GPU
        communication at the cost of some amount of GPU memory consumed by
        the MPI library. By default, registration is enabled.

=== END_MPI_T_CVAR_INFO_BLOCK ===
*/

extern int MPIR_CVAR_ENABLE_GPU;
extern int MPIR_CVAR_ENABLE_GPU_REGISTER;
extern MPL_TLS bool MPIR_disable_gpu_tls;       /* per-thread level locally disable gpu */

/* define a constant for host buffer attribute */
extern MPL_pointer_attr_t MPIR_static_host_attr;
#define MPIR_GPU_ATTR_HOST &MPIR_static_host_attr

#undef MPIR_ENABLE_GPU

#ifdef MPL_HAVE_GPU
#ifdef MPL_HAS_TLS
#define MPIR_ENABLE_GPU (MPIR_CVAR_ENABLE_GPU && !MPIR_disable_gpu_tls)
#else
#define MPIR_ENABLE_GPU MPIR_CVAR_ENABLE_GPU
#endif
#else
#define MPIR_ENABLE_GPU FALSE
#endif

MPL_STATIC_INLINE_PREFIX int MPIR_GPU_query_pointer_attr(const void *ptr, MPL_pointer_attr_t * attr)
{
    int mpi_errno = MPI_SUCCESS, mpl_err = MPL_SUCCESS;

    /* Skip query if GPU support is disabled by CVAR. Because we assume
     * no GPU buffer is used. If the user disables GPU at configure time
     * (e.g., --without-cuda), then MPL fallback will handle the query. */
    if (MPIR_ENABLE_GPU) {
        mpl_err = MPL_gpu_query_pointer_attr(ptr, attr);
        MPIR_ERR_CHKANDJUMP(mpl_err != MPL_SUCCESS, mpi_errno, MPI_ERR_OTHER, "**gpu_query_ptr");
    } else {
        attr->type = MPL_GPU_POINTER_UNREGISTERED_HOST;
        attr->device = MPL_GPU_DEVICE_INVALID;
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX bool MPIR_GPU_query_pointer_is_dev(const void *ptr)
{
    if (MPIR_ENABLE_GPU && ptr != NULL) {
        MPL_pointer_attr_t attr;
        MPIR_GPU_query_pointer_attr(ptr, &attr);
        return MPL_gpu_attr_is_dev(&attr);
    }

    return false;
}

MPL_STATIC_INLINE_PREFIX bool MPIR_GPU_query_pointer_is_host(const void *ptr)
{
    if (MPIR_ENABLE_GPU && ptr != NULL) {
        MPL_pointer_attr_t attr;
        MPIR_GPU_query_pointer_attr(ptr, &attr);
        return MPL_gpu_attr_is_host(&attr);
    }

    return true;
}

/* gpu registration or pinning has huge latency (~500us), thus the following
 * functions should be avoided at all critical paths. Use unregistered buffer
 * (MPL_malloc) instead. */

MPL_STATIC_INLINE_PREFIX int MPIR_gpu_register_host(const void *ptr, size_t size)
{
    if (MPIR_ENABLE_GPU && MPIR_CVAR_ENABLE_GPU_REGISTER) {
        return MPL_gpu_register_host(ptr, size);
    }
    return MPI_SUCCESS;
}

MPL_STATIC_INLINE_PREFIX int MPIR_gpu_unregister_host(const void *ptr)
{
    if (MPIR_ENABLE_GPU && MPIR_CVAR_ENABLE_GPU_REGISTER) {
        return MPL_gpu_unregister_host(ptr);
    }
    return MPI_SUCCESS;
}

MPL_STATIC_INLINE_PREFIX int MPIR_gpu_malloc_host(void **ptr, size_t size)
{
    if (MPIR_ENABLE_GPU) {
        return MPL_gpu_malloc_host(ptr, size);
    } else {
        *ptr = MPL_malloc(size, MPL_MEM_BUFFER);
        return MPI_SUCCESS;
    }
}

MPL_STATIC_INLINE_PREFIX int MPIR_gpu_free_host(void *ptr)
{
    if (MPIR_ENABLE_GPU) {
        return MPL_gpu_free_host(ptr);
    } else {
        MPL_free(ptr);
        return MPI_SUCCESS;
    }
}

#endif /* MPIR_GPU_H_INCLUDED */
