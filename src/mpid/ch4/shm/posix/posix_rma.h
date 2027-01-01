/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef POSIX_RMA_H_INCLUDED
#define POSIX_RMA_H_INCLUDED

#include "ch4_impl.h"
#include "posix_impl.h"

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_compute_accumulate(void *origin_addr,
                                                            MPI_Aint origin_count,
                                                            MPI_Datatype origin_datatype,
                                                            void *target_addr,
                                                            MPI_Aint target_count,
                                                            MPI_Datatype target_datatype, MPI_Op op,
                                                            int mapped_device)
{
    int mpi_errno = MPI_SUCCESS;
    MPI_Datatype basic_type = MPI_DATATYPE_NULL;
    MPI_Aint predefined_dtp_size = 0, predefined_dtp_count = 0;
    MPI_Aint total_len = 0;
    MPI_Aint origin_dtp_size = 0;
    MPIR_Datatype *origin_dtp_ptr = NULL;
    bool is_packed;
    void *packed_buf = NULL;
    MPIR_FUNC_ENTER;

    /* Handle contig origin datatype */
    if (MPIR_DATATYPE_IS_PREDEFINED(origin_datatype)) {
        is_packed = false;
        mpi_errno = MPIR_Typerep_op(origin_addr, origin_count, origin_datatype,
                                    target_addr, target_count, target_datatype,
                                    op, is_packed, mapped_device);
        goto fn_exit;
    }

    /* Handle derived origin datatype */
    /* Get total length of origin data */
    MPIR_Datatype_get_size_macro(origin_datatype, origin_dtp_size);
    total_len = origin_dtp_size * origin_count;

    /* Standard (page 425 in 3.1 report) requires predefined datatype or
     * a derived datatype where all basic components are of the same predefined datatype.
     * Thus, basic_type should be correctly set. */
    MPIR_Datatype_get_ptr(origin_datatype, origin_dtp_ptr);
    MPIR_Assert(origin_dtp_ptr != NULL && origin_dtp_ptr->basic_type != MPI_DATATYPE_NULL);

    basic_type = origin_dtp_ptr->basic_type;
    MPIR_Datatype_get_size_macro(basic_type, predefined_dtp_size);
    MPIR_Assert(predefined_dtp_size > 0);
    predefined_dtp_count = total_len / predefined_dtp_size;

#if defined(HAVE_ERROR_CHECKING)
    MPI_Aint predefined_dtp_extent ATTRIBUTE((unused)) = 0;
    MPIR_Datatype_get_extent_macro(basic_type, predefined_dtp_extent);
    MPIR_Assert(predefined_dtp_count > 0 && predefined_dtp_size > 0 && predefined_dtp_extent > 0);
#endif

    /* Pack origin data into a contig buffer */
    packed_buf = MPL_malloc(total_len, MPL_MEM_BUFFER);
    MPIR_ERR_CHKANDJUMP(packed_buf == NULL, mpi_errno, MPI_ERR_NO_MEM, "**nomem");

    MPI_Aint actual_pack_bytes;
    mpi_errno = MPIR_Typerep_pack(origin_addr, origin_count, origin_datatype, 0, packed_buf,
                                  total_len, &actual_pack_bytes, MPIR_TYPEREP_FLAG_NONE);
    MPIR_ERR_CHECK(mpi_errno);
    MPIR_Assert(actual_pack_bytes == total_len);

    is_packed = true;
    mpi_errno = MPIR_Typerep_op((void *) packed_buf, (int) predefined_dtp_count, basic_type,
                                target_addr, target_count, target_datatype,
                                op, is_packed, mapped_device);

  fn_exit:
    MPL_free(packed_buf);
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

#ifdef MPIDI_CH4_SHM_ENABLE_GPU
/* The largest copy from src to dst that takes the CPU fast copy: the threshold of the copy
 * direction (D2D, D2H or H2D), capped by MPIR_CVAR_GPU_FAST_COPY_MAX_SIZE. */
MPL_STATIC_INLINE_PREFIX MPI_Aint MPIDI_POSIX_rma_fast_copy_max(MPL_pointer_attr_t * src_attr,
                                                                MPL_pointer_attr_t * dst_attr)
{
    int threshold;
    if (MPL_gpu_attr_is_dev(src_attr)) {
        threshold = MPL_gpu_attr_is_dev(dst_attr) ? MPIR_CVAR_GPU_FAST_COPY_MAX_SIZE_D2D :
            MPIR_CVAR_GPU_FAST_COPY_MAX_SIZE_D2H;
    } else {
        threshold = MPIR_CVAR_GPU_FAST_COPY_MAX_SIZE_H2D;
    }
    return MPL_MIN(threshold, MPIR_CVAR_GPU_FAST_COPY_MAX_SIZE);
}

/* For a copy from a to b small enough for the CPU fast copy, replace each device pointer with its
 * cached host mmap (MPIDI_GPU_ipc_local_mmap). Only if every device side gets one: with one side
 * mapped and the other a plain device pointer, MPIR_Localcopy_gpu would still take
 * MPL_gpu_fast_memcpy, which maps and unmaps that side's whole allocation on every call. Otherwise
 * the pointers and attrs are left as they are and the copy goes through the GPU engine. */
MPL_STATIC_INLINE_PREFIX void MPIDI_POSIX_rma_fast_mmap(void **a, MPL_pointer_attr_t * a_attr,
                                                        void **b, MPL_pointer_attr_t * b_attr,
                                                        MPI_Aint copy_sz)
{
    if ((!MPL_gpu_attr_is_dev(a_attr) && !MPL_gpu_attr_is_dev(b_attr)) ||
        copy_sz > MPIDI_POSIX_rma_fast_copy_max(a_attr, b_attr)) {
        return;
    }
    void *a2 = *a, *b2 = *b;
    MPL_pointer_attr_t a2_attr = *a_attr, b2_attr = *b_attr;
    if (MPL_gpu_attr_is_dev(&a2_attr))
        MPIDI_GPU_ipc_local_mmap(a2, &a2_attr, copy_sz, &a2);
    if (MPL_gpu_attr_is_dev(&b2_attr))
        MPIDI_GPU_ipc_local_mmap(b2, &b2_attr, copy_sz, &b2);
    if (MPL_gpu_attr_is_dev(&a2_attr) || MPL_gpu_attr_is_dev(&b2_attr)) {
        return; /* a device side has no cached mmap */
    }
    *a = a2;
    *a_attr = a2_attr;
    *b = b2;
    *b_attr = b2_attr;
}
#endif

MPL_STATIC_INLINE_PREFIX MPL_gpu_engine_type_t MPIDI_RMA_choose_engine(int is_dev1, int dev1,
                                                                       int is_dev2, int dev2)
{
    if (MPIR_CVAR_CH4_IPC_GPU_RMA_ENGINE_TYPE == MPIR_CVAR_CH4_IPC_GPU_RMA_ENGINE_TYPE_auto) {
        /* Use the high-bandwidth copy engine when either 1) one of the buffers is a host buffer, or
         * 2) the copy is to the same device. Otherwise use the low-latency copy engine. */
        if (!is_dev1 || !is_dev2) {
            return MPL_GPU_ENGINE_TYPE_COPY_HIGH_BANDWIDTH;
        }

        if (MPL_gpu_query_is_same_dev(dev1, dev2)) {
            return MPL_GPU_ENGINE_TYPE_COPY_HIGH_BANDWIDTH;
        }

        return MPL_GPU_ENGINE_TYPE_COPY_LOW_LATENCY;
    } else if (MPIR_CVAR_CH4_IPC_GPU_RMA_ENGINE_TYPE ==
               MPIR_CVAR_CH4_IPC_GPU_RMA_ENGINE_TYPE_compute) {
        return MPL_GPU_ENGINE_TYPE_COMPUTE;
    } else if (MPIR_CVAR_CH4_IPC_GPU_RMA_ENGINE_TYPE ==
               MPIR_CVAR_CH4_IPC_GPU_RMA_ENGINE_TYPE_copy_high_bandwidth) {
        return MPL_GPU_ENGINE_TYPE_COPY_HIGH_BANDWIDTH;
    } else if (MPIR_CVAR_CH4_IPC_GPU_RMA_ENGINE_TYPE ==
               MPIR_CVAR_CH4_IPC_GPU_RMA_ENGINE_TYPE_copy_low_latency) {
        return MPL_GPU_ENGINE_TYPE_COPY_LOW_LATENCY;
    } else {
        return MPL_GPU_ENGINE_TYPE_LAST;
    }
}

/* Copies src to dst for a put or get. src_base and dst_base are in the allocations of the buffers,
 * which src and dst may not be, depending on the datatype. src_dev_id and dst_dev_id are the global
 * ids of the devices, or -1 to look them up; they are ignored for host buffers. A nonblocking copy
 * is completed by the next synchronization of the window. */
MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_rma_copy(const void *src, MPI_Aint src_count,
                                                  MPI_Datatype src_datatype,
                                                  const void *src_base, int src_dev_id,
                                                  void *dst, MPI_Aint dst_count,
                                                  MPI_Datatype dst_datatype,
                                                  const void *dst_base, int dst_dev_id,
                                                  bool nonblocking, MPIR_Win * win)
{
    int mpi_errno = MPI_SUCCESS;

#ifdef MPIDI_CH4_SHM_ENABLE_GPU
    if (MPIR_CVAR_CH4_IPC_GPU_RMA_ENGINE_TYPE != MPIR_CVAR_CH4_IPC_GPU_RMA_ENGINE_TYPE_yaksa) {
        MPL_pointer_attr_t src_attr, dst_attr;
        MPIR_GPU_query_pointer_attr(src_base, &src_attr);
        MPIR_GPU_query_pointer_attr(dst_base, &dst_attr);
        if (src_dev_id < 0 && MPL_gpu_attr_is_dev(&src_attr))
            src_dev_id = MPL_gpu_local_to_global_dev_id(MPL_gpu_get_dev_id_from_attr(&src_attr));
        if (dst_dev_id < 0 && MPL_gpu_attr_is_dev(&dst_attr))
            dst_dev_id = MPL_gpu_local_to_global_dev_id(MPL_gpu_get_dev_id_from_attr(&dst_attr));

        MPL_gpu_engine_type_t engine_type;
        engine_type = MPIDI_RMA_choose_engine(MPL_gpu_attr_is_dev(&src_attr), src_dev_id,
                                              MPL_gpu_attr_is_dev(&dst_attr), dst_dev_id);

        /* try to use cached local mmap for fast_memcpy */
        MPI_Aint src_data_sz, dst_data_sz;
        MPIDI_Datatype_check_size(src_datatype, src_count, src_data_sz);
        MPIDI_Datatype_check_size(dst_datatype, dst_count, dst_data_sz);
        MPI_Aint copy_sz = MPL_MIN(src_data_sz, dst_data_sz);
        void *src_addr = (void *) src;
        MPIDI_POSIX_rma_fast_mmap(&src_addr, &src_attr, &dst, &dst_attr, copy_sz);

        if (nonblocking) {
            MPIR_gpu_req yreq;
            mpi_errno = MPIR_Ilocalcopy_gpu(src_addr, src_count, src_datatype, 0, &src_attr,
                                            dst, dst_count, dst_datatype, 0, &dst_attr,
                                            engine_type, 1, &yreq);
            if (yreq.type != MPIR_NULL_REQUEST)
                MPIDI_POSIX_rma_outstanding_req_enqueu(yreq, &win->dev.shm.posix);
        } else {
            mpi_errno = MPIR_Localcopy_gpu(src_addr, src_count, src_datatype, 0, &src_attr,
                                           dst, dst_count, dst_datatype, 0, &dst_attr,
                                           engine_type, 1);
        }
        return mpi_errno;
    }
#endif
    if (nonblocking) {
        MPIR_gpu_req yreq;
        yreq.type = MPIR_TYPEREP_REQUEST;
        mpi_errno = MPIR_Ilocalcopy(src, src_count, src_datatype,
                                    dst, dst_count, dst_datatype, &yreq.u.y_req);
        MPIDI_POSIX_rma_outstanding_req_enqueu(yreq, &win->dev.shm.posix);
    } else {
        mpi_errno = MPIR_Localcopy(src, src_count, src_datatype, dst, dst_count, dst_datatype);
    }

    return mpi_errno;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_do_put(const void *origin_addr,
                                                MPI_Aint origin_count,
                                                MPI_Datatype origin_datatype,
                                                int target_rank,
                                                MPI_Aint target_disp,
                                                MPI_Aint target_count, MPI_Datatype target_datatype,
                                                MPIR_Win * win, MPIDI_winattr_t winattr)
{
    int mpi_errno = MPI_SUCCESS;
    size_t origin_data_sz = 0, target_data_sz = 0;
    int disp_unit = 0;
    void *base = NULL;
    int target_dev_id = -1;
    MPIR_FUNC_ENTER;

    MPIDIG_RMA_OP_CHECK_SYNC(target_rank, win);

    MPIDI_Datatype_check_origin_target_size(origin_datatype, target_datatype,
                                            origin_count, target_count,
                                            origin_data_sz, target_data_sz);
    if (origin_data_sz == 0 || target_data_sz == 0)
        goto fn_exit;

    if (target_rank == MPIDIU_win_comm_rank(win, winattr)) {
        base = win->base;
        disp_unit = win->disp_unit;
    } else {
        MPIDIG_win_shared_info_t *shared_table = MPIDIG_WIN(win, shared_table);
        int local_target_rank = MPIDIU_win_rank_to_intra_rank(win, target_rank, winattr);
        disp_unit = shared_table[local_target_rank].disp_unit;
        base = shared_table[local_target_rank].shm_base_addr;
#ifdef MPIDI_CH4_SHM_ENABLE_GPU
        target_dev_id = shared_table[local_target_rank].global_dev_id;
#endif
    }

    void *target_addr = (char *) base + disp_unit * target_disp;

    /* By default issuing blocking copy for lower per-op latency. If MR-preferred is set, switch to
     * nonblocking version which may slightly increase per-op+flush overhead. */
    mpi_errno = MPIDI_POSIX_rma_copy(origin_addr, origin_count, origin_datatype,
                                     origin_addr, -1,
                                     target_addr, target_count, target_datatype,
                                     base, target_dev_id,
                                     winattr & MPIDI_WINATTR_MR_PREFERRED, win);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_do_get(void *origin_addr,
                                                MPI_Aint origin_count,
                                                MPI_Datatype origin_datatype,
                                                int target_rank,
                                                MPI_Aint target_disp,
                                                MPI_Aint target_count, MPI_Datatype target_datatype,
                                                MPIR_Win * win, MPIDI_winattr_t winattr)
{
    int mpi_errno = MPI_SUCCESS;
    size_t origin_data_sz = 0, target_data_sz = 0;
    int disp_unit = 0;
    void *base = NULL;
    int target_dev_id = -1;
    MPIR_FUNC_ENTER;

    MPIDIG_RMA_OP_CHECK_SYNC(target_rank, win);

    MPIDI_Datatype_check_origin_target_size(origin_datatype, target_datatype,
                                            origin_count, target_count,
                                            origin_data_sz, target_data_sz);
    if (origin_data_sz == 0 || target_data_sz == 0)
        goto fn_exit;

    if (target_rank == MPIDIU_win_comm_rank(win, winattr)) {
        base = win->base;
        disp_unit = win->disp_unit;
    } else {
        MPIDIG_win_shared_info_t *shared_table = MPIDIG_WIN(win, shared_table);
        int local_target_rank = MPIDIU_win_rank_to_intra_rank(win, target_rank, winattr);
        disp_unit = shared_table[local_target_rank].disp_unit;
        base = shared_table[local_target_rank].shm_base_addr;
#ifdef MPIDI_CH4_SHM_ENABLE_GPU
        target_dev_id = shared_table[local_target_rank].global_dev_id;
#endif
    }

    void *target_addr = (char *) base + disp_unit * target_disp;

    /* By default issuing blocking copy for lower per-op latency. If MR-preferred is set, switch to
     * nonblocking version which may slightly increase per-op+flush overhead. */
    mpi_errno = MPIDI_POSIX_rma_copy(target_addr, target_count, target_datatype,
                                     base, target_dev_id,
                                     origin_addr, origin_count, origin_datatype,
                                     origin_addr, -1, winattr & MPIDI_WINATTR_MR_PREFERRED, win);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_do_get_accumulate(const void *origin_addr,
                                                           MPI_Aint origin_count,
                                                           MPI_Datatype origin_datatype,
                                                           void *result_addr,
                                                           MPI_Aint result_count,
                                                           MPI_Datatype result_datatype,
                                                           int target_rank,
                                                           MPI_Aint target_disp,
                                                           MPI_Aint target_count,
                                                           MPI_Datatype target_datatype, MPI_Op op,
                                                           MPIR_Win * win, MPIDI_winattr_t winattr)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_POSIX_win_t *posix_win = &win->dev.shm.posix;
    size_t origin_data_sz = 0, target_data_sz = 0, result_data_sz = 0;
    int disp_unit = 0;
    void *base = NULL;
    int mapped_device = -1;
    MPIR_FUNC_ENTER;

    MPIDIG_RMA_OP_CHECK_SYNC(target_rank, win);

    MPIDI_Datatype_check_size(origin_datatype, origin_count, origin_data_sz);
    MPIDI_Datatype_check_size(target_datatype, target_count, target_data_sz);
    MPIDI_Datatype_check_size(result_datatype, result_count, result_data_sz);
    if (target_data_sz == 0 || (origin_data_sz == 0 && result_data_sz == 0))
        goto fn_exit;

    if (target_rank == MPIDIU_win_comm_rank(win, winattr)) {
        base = win->base;
        disp_unit = win->disp_unit;
    } else {
        MPIDIG_win_shared_info_t *shared_table = MPIDIG_WIN(win, shared_table);
        int local_target_rank = MPIDIU_win_rank_to_intra_rank(win, target_rank, winattr);
        disp_unit = shared_table[local_target_rank].disp_unit;
        base = shared_table[local_target_rank].shm_base_addr;
        mapped_device = shared_table[local_target_rank].ipc_mapped_device;
    }

#if MPICH_THREAD_GRANULARITY == MPICH_THREAD_GRANULARITY__VCI
    int vci = MPIDI_WIN(win, am_vci);
#endif
    if (winattr & MPIDI_WINATTR_SHM_ALLOCATED) {
        MPIDI_POSIX_RMA_MUTEX_LOCK(posix_win->shm_mutex_ptr);
    } else {
        MPID_THREAD_VCI_ENTER(vci);
    }

    mpi_errno = MPIR_Localcopy((char *) base + disp_unit * target_disp, target_count,
                               target_datatype, result_addr, result_count, result_datatype);

    if (mpi_errno == MPI_SUCCESS && op != MPI_NO_OP) {
        mpi_errno = MPIDI_POSIX_compute_accumulate((void *) origin_addr, origin_count,
                                                   origin_datatype,
                                                   (char *) base + disp_unit * target_disp,
                                                   target_count, target_datatype, op,
                                                   mapped_device);
    }

    if (winattr & MPIDI_WINATTR_SHM_ALLOCATED) {
        MPIDI_POSIX_RMA_MUTEX_UNLOCK(posix_win->shm_mutex_ptr);
    } else {
        MPID_THREAD_VCI_EXIT(vci);
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_do_accumulate(const void *origin_addr,
                                                       MPI_Aint origin_count,
                                                       MPI_Datatype origin_datatype,
                                                       int target_rank,
                                                       MPI_Aint target_disp,
                                                       MPI_Aint target_count,
                                                       MPI_Datatype target_datatype, MPI_Op op,
                                                       MPIR_Win * win, MPIDI_winattr_t winattr)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_POSIX_win_t *posix_win = &win->dev.shm.posix;
    size_t origin_data_sz = 0, target_data_sz = 0;
    int disp_unit = 0;
    void *base = NULL;
    int mapped_device = -1;
    MPIR_FUNC_ENTER;

    MPIDIG_RMA_OP_CHECK_SYNC(target_rank, win);

    MPIDI_Datatype_check_size(origin_datatype, origin_count, origin_data_sz);
    MPIDI_Datatype_check_size(target_datatype, target_count, target_data_sz);
    if (origin_data_sz == 0 || target_data_sz == 0)
        goto fn_exit;

    if (target_rank == MPIDIU_win_comm_rank(win, winattr)) {
        base = win->base;
        disp_unit = win->disp_unit;
    } else {
        MPIDIG_win_shared_info_t *shared_table = MPIDIG_WIN(win, shared_table);
        int local_target_rank = MPIDIU_win_rank_to_intra_rank(win, target_rank, winattr);
        disp_unit = shared_table[local_target_rank].disp_unit;
        base = shared_table[local_target_rank].shm_base_addr;
        mapped_device = shared_table[local_target_rank].ipc_mapped_device;
    }

#if MPICH_THREAD_GRANULARITY == MPICH_THREAD_GRANULARITY__VCI
    int vci = MPIDI_WIN(win, am_vci);
#endif
    if (winattr & MPIDI_WINATTR_SHM_ALLOCATED) {
        MPIDI_POSIX_RMA_MUTEX_LOCK(posix_win->shm_mutex_ptr);
    } else {
        MPID_THREAD_VCI_ENTER(vci);
    }

    mpi_errno = MPIDI_POSIX_compute_accumulate((void *) origin_addr, origin_count, origin_datatype,
                                               MPIR_get_contig_ptr(base, disp_unit * target_disp),
                                               target_count, target_datatype, op, mapped_device);
    if (winattr & MPIDI_WINATTR_SHM_ALLOCATED) {
        MPIDI_POSIX_RMA_MUTEX_UNLOCK(posix_win->shm_mutex_ptr);
    } else {
        MPID_THREAD_VCI_EXIT(vci);
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* On a dynamic window, returns the mapped region that the target buffer is in, or NULL if the op
 * has to use AM. Progress may change the cache, so call this inside the VCI critical section that
 * does the copy. */
MPL_STATIC_INLINE_PREFIX const struct MPIDI_POSIX_dwin_mapping
*MPIDI_POSIX_dwin_search(MPIR_Win * win, int target_rank, MPI_Aint target_disp,
                         MPI_Aint target_count, MPI_Datatype target_datatype)
{
    MPI_Aint size, lb, ub;

    MPIDI_Datatype_check_size(target_datatype, target_count, size);
    if (size == 0)
        return NULL;

    if (MPIR_DATATYPE_IS_PREDEFINED(target_datatype)) {
        lb = 0;
        ub = size;
    } else {
        MPIR_Datatype *dt_ptr;
        MPIR_Datatype_get_ptr(target_datatype, dt_ptr);
        MPI_Aint last = (target_count - 1) * dt_ptr->extent;
        lb = dt_ptr->true_lb + MPL_MIN(last, 0);
        ub = dt_ptr->true_ub + MPL_MAX(last, 0);
    }

    /* base is MPI_BOTTOM and disp_unit is 1 */
    uintptr_t addr = (uintptr_t) MPI_BOTTOM + target_disp;
    return MPIDIG_dwin_cache_search(win->dev.shm.posix.dwin_cache, target_rank, addr + lb, ub - lb);
}

/* Returns where the target buffer at target_disp is mapped in this process */
MPL_STATIC_INLINE_PREFIX void *MPIDI_POSIX_dwin_target_addr(const struct MPIDI_POSIX_dwin_mapping
                                                            *mapping, MPI_Aint target_disp)
{
    uintptr_t addr = (uintptr_t) MPI_BOTTOM + target_disp;
    return MPIR_get_contig_ptr(mapping->addr, (MPI_Aint) (addr - mapping->entry.base));
}

/* Sets *done to false if the op has to use AM */
MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_dwin_put(const void *origin_addr, MPI_Aint origin_count,
                                                  MPI_Datatype origin_datatype, int target_rank,
                                                  MPI_Aint target_disp, MPI_Aint target_count,
                                                  MPI_Datatype target_datatype, MPIR_Win * win,
                                                  bool * done)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    *done = false;
    MPID_THREAD_VCI_ENTER(MPIDI_WIN(win, am_vci));
    const struct MPIDI_POSIX_dwin_mapping *mapping;
    mapping = MPIDI_POSIX_dwin_search(win, target_rank, target_disp, target_count, target_datatype);
    if (mapping) {
        void *target_addr = MPIDI_POSIX_dwin_target_addr(mapping, target_disp);
        *done = true;
        MPIDIG_RMA_OP_CHECK_SYNC(target_rank, win);
        mpi_errno = MPIDI_POSIX_rma_copy(origin_addr, origin_count, origin_datatype,
                                         origin_addr, -1,
                                         target_addr, target_count, target_datatype,
                                         mapping->addr, mapping->global_dev_id, false, win);
    }

  fn_exit:
    MPID_THREAD_VCI_EXIT(MPIDI_WIN(win, am_vci));
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

/* Sets *done to false if the op has to use AM */
MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_dwin_get(void *origin_addr, MPI_Aint origin_count,
                                                  MPI_Datatype origin_datatype, int target_rank,
                                                  MPI_Aint target_disp, MPI_Aint target_count,
                                                  MPI_Datatype target_datatype, MPIR_Win * win,
                                                  bool * done)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    *done = false;
    MPID_THREAD_VCI_ENTER(MPIDI_WIN(win, am_vci));
    const struct MPIDI_POSIX_dwin_mapping *mapping;
    mapping = MPIDI_POSIX_dwin_search(win, target_rank, target_disp, target_count, target_datatype);
    if (mapping) {
        void *target_addr = MPIDI_POSIX_dwin_target_addr(mapping, target_disp);
        *done = true;
        MPIDIG_RMA_OP_CHECK_SYNC(target_rank, win);
        mpi_errno = MPIDI_POSIX_rma_copy(target_addr, target_count, target_datatype,
                                         mapping->addr, mapping->global_dev_id,
                                         origin_addr, origin_count, origin_datatype,
                                         origin_addr, -1, false, win);
    }

  fn_exit:
    MPID_THREAD_VCI_EXIT(MPIDI_WIN(win, am_vci));
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_mpi_put(const void *origin_addr,
                                                 MPI_Aint origin_count,
                                                 MPI_Datatype origin_datatype,
                                                 int target_rank,
                                                 MPI_Aint target_disp,
                                                 MPI_Aint target_count,
                                                 MPI_Datatype target_datatype, MPIR_Win * win,
                                                 MPIDI_winattr_t winattr)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    /* CH4 schedules operation only based on process locality.
     * Thus the target might not be in shared memory of the window.*/
    if (!(winattr & MPIDI_WINATTR_SHM_ALLOCATED) &&
        target_rank != MPIDIU_win_comm_rank(win, winattr)) {
        bool done = false;
        if (win->dev.shm.posix.dwin_cache) {
            mpi_errno = MPIDI_POSIX_dwin_put(origin_addr, origin_count, origin_datatype,
                                             target_rank, target_disp, target_count,
                                             target_datatype, win, &done);
        }
        if (!done) {
            mpi_errno = MPIDIG_mpi_put(origin_addr, origin_count, origin_datatype,
                                       target_rank, target_disp, target_count, target_datatype,
                                       win);
        }
    } else {
#if MPICH_THREAD_GRANULARITY == MPICH_THREAD_GRANULARITY__VCI
        int vci = MPIDI_WIN(win, am_vci);
#endif
        MPID_THREAD_VCI_ENTER(vci);
        mpi_errno = MPIDI_POSIX_do_put(origin_addr, origin_count, origin_datatype, target_rank,
                                       target_disp, target_count, target_datatype, win, winattr);
        MPID_THREAD_VCI_EXIT(vci);
    }

    MPIR_FUNC_EXIT;
    return mpi_errno;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_mpi_get(void *origin_addr,
                                                 MPI_Aint origin_count,
                                                 MPI_Datatype origin_datatype,
                                                 int target_rank,
                                                 MPI_Aint target_disp,
                                                 MPI_Aint target_count,
                                                 MPI_Datatype target_datatype, MPIR_Win * win,
                                                 MPIDI_winattr_t winattr)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    /* CH4 schedules operation only based on process locality.
     * Thus the target might not be in shared memory of the window.*/
    if (!(winattr & MPIDI_WINATTR_SHM_ALLOCATED) &&
        target_rank != MPIDIU_win_comm_rank(win, winattr)) {
        bool done = false;
        if (win->dev.shm.posix.dwin_cache) {
            mpi_errno = MPIDI_POSIX_dwin_get(origin_addr, origin_count, origin_datatype,
                                             target_rank, target_disp, target_count,
                                             target_datatype, win, &done);
        }
        if (!done) {
            mpi_errno = MPIDIG_mpi_get(origin_addr, origin_count, origin_datatype,
                                       target_rank, target_disp, target_count, target_datatype,
                                       win);
        }
    } else {
#if MPICH_THREAD_GRANULARITY == MPICH_THREAD_GRANULARITY__VCI
        int vci = MPIDI_WIN(win, am_vci);
#endif
        MPID_THREAD_VCI_ENTER(vci);
        mpi_errno = MPIDI_POSIX_do_get(origin_addr, origin_count, origin_datatype, target_rank,
                                       target_disp, target_count, target_datatype, win, winattr);
        MPID_THREAD_VCI_EXIT(vci);
    }

    MPIR_FUNC_EXIT;
    return mpi_errno;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_mpi_rput(const void *origin_addr,
                                                  MPI_Aint origin_count,
                                                  MPI_Datatype origin_datatype,
                                                  int target_rank,
                                                  MPI_Aint target_disp,
                                                  MPI_Aint target_count,
                                                  MPI_Datatype target_datatype,
                                                  MPIR_Win * win, MPIDI_winattr_t winattr,
                                                  MPIR_Request ** request)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    /* CH4 schedules operation only based on process locality.
     * Thus the target might not be in shared memory of the window.*/
    if (!(winattr & MPIDI_WINATTR_SHM_ALLOCATED) &&
        target_rank != MPIDIU_win_comm_rank(win, winattr)) {
        bool done = false;
        if (win->dev.shm.posix.dwin_cache) {
            mpi_errno = MPIDI_POSIX_dwin_put(origin_addr, origin_count, origin_datatype,
                                             target_rank, target_disp, target_count,
                                             target_datatype, win, &done);
        }
        if (done) {
            if (mpi_errno == MPI_SUCCESS)
                *request = MPIR_Request_create_complete(MPIR_REQUEST_KIND__RMA);
        } else {
            mpi_errno = MPIDIG_mpi_rput(origin_addr, origin_count, origin_datatype,
                                        target_rank, target_disp, target_count,
                                        target_datatype, win, request);
        }
        goto fn_exit;
    }

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    mpi_errno = MPIDI_POSIX_do_put(origin_addr, origin_count, origin_datatype,
                                   target_rank, target_disp, target_count, target_datatype, win,
                                   winattr);
    if (mpi_errno == MPI_SUCCESS) {
        *request = MPIR_Request_create_complete(MPIR_REQUEST_KIND__RMA);
    }
    MPID_THREAD_VCI_EXIT(vci);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_mpi_compare_and_swap(const void *origin_addr,
                                                              const void *compare_addr,
                                                              void *result_addr,
                                                              MPI_Datatype datatype,
                                                              int target_rank, MPI_Aint target_disp,
                                                              MPIR_Win * win,
                                                              MPIDI_winattr_t winattr)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_POSIX_win_t *posix_win = &win->dev.shm.posix;
    size_t data_sz = 0;
    int disp_unit = 0;
    void *base = NULL, *target_addr = NULL;
    MPI_Aint dtype_sz = 0;
    MPIR_FUNC_ENTER;

    /* CH4 schedules operation only based on process locality.
     * Thus the target might not be in shared memory of the window.*/
    if (!(winattr & MPIDI_WINATTR_SHM_ALLOCATED) &&
        target_rank != MPIDIU_win_comm_rank(win, winattr)) {
        mpi_errno = MPIDIG_mpi_compare_and_swap(origin_addr, compare_addr, result_addr,
                                                datatype, target_rank, target_disp, win);
        goto fn_exit;
    }

    MPIDIG_RMA_OP_CHECK_SYNC(target_rank, win);

    MPIDI_Datatype_check_size(datatype, 1, data_sz);
    if (data_sz == 0)
        goto fn_exit;

    if (target_rank == MPIDIU_win_comm_rank(win, winattr)) {
        base = win->base;
        disp_unit = win->disp_unit;
    } else {
        MPIDIG_win_shared_info_t *shared_table = MPIDIG_WIN(win, shared_table);
        int local_target_rank = MPIDIU_win_rank_to_intra_rank(win, target_rank, winattr);
        disp_unit = shared_table[local_target_rank].disp_unit;
        base = shared_table[local_target_rank].shm_base_addr;
    }

    target_addr = (char *) base + disp_unit * target_disp;
    MPIR_Datatype_get_size_macro(datatype, dtype_sz);

#if MPICH_THREAD_GRANULARITY == MPICH_THREAD_GRANULARITY__VCI
    int vci = MPIDI_WIN(win, am_vci);
#endif
    if (winattr & MPIDI_WINATTR_SHM_ALLOCATED) {
        MPIDI_POSIX_RMA_MUTEX_LOCK(posix_win->shm_mutex_ptr);
    } else {
        MPID_THREAD_VCI_ENTER(vci);
    }

    MPIR_Typerep_copy(result_addr, target_addr, dtype_sz, MPIR_TYPEREP_FLAG_NONE);
    if (MPIR_Compare_equal(compare_addr, target_addr, datatype)) {
        MPIR_Typerep_copy(target_addr, origin_addr, dtype_sz, MPIR_TYPEREP_FLAG_NONE);
    }

    if (winattr & MPIDI_WINATTR_SHM_ALLOCATED) {
        MPIDI_POSIX_RMA_MUTEX_UNLOCK(posix_win->shm_mutex_ptr);
    } else {
        MPID_THREAD_VCI_EXIT(vci);
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_mpi_raccumulate(const void *origin_addr,
                                                         MPI_Aint origin_count,
                                                         MPI_Datatype origin_datatype,
                                                         int target_rank,
                                                         MPI_Aint target_disp,
                                                         MPI_Aint target_count,
                                                         MPI_Datatype target_datatype,
                                                         MPI_Op op, MPIR_Win * win,
                                                         MPIDI_winattr_t winattr,
                                                         MPIR_Request ** request)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    /* CH4 schedules operation only based on process locality.
     * Thus the target might not be in shared memory of the window.*/
    if (!(winattr & MPIDI_WINATTR_SHM_ALLOCATED) &&
        target_rank != MPIDIU_win_comm_rank(win, winattr)) {
        mpi_errno = MPIDIG_mpi_raccumulate(origin_addr, origin_count, origin_datatype,
                                           target_rank, target_disp, target_count,
                                           target_datatype, op, win, request);
        goto fn_exit;
    }

    mpi_errno = MPIDI_POSIX_do_accumulate(origin_addr, origin_count, origin_datatype,
                                          target_rank, target_disp, target_count,
                                          target_datatype, op, win, winattr);
    MPIR_ERR_CHECK(mpi_errno);

    *request = MPIR_Request_create_complete(MPIR_REQUEST_KIND__RMA);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_mpi_rget_accumulate(const void *origin_addr,
                                                             MPI_Aint origin_count,
                                                             MPI_Datatype origin_datatype,
                                                             void *result_addr,
                                                             MPI_Aint result_count,
                                                             MPI_Datatype result_datatype,
                                                             int target_rank,
                                                             MPI_Aint target_disp,
                                                             MPI_Aint target_count,
                                                             MPI_Datatype target_datatype,
                                                             MPI_Op op, MPIR_Win * win,
                                                             MPIDI_winattr_t winattr,
                                                             MPIR_Request ** request)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    /* CH4 schedules operation only based on process locality.
     * Thus the target might not be in shared memory of the window.*/
    if (!(winattr & MPIDI_WINATTR_SHM_ALLOCATED) &&
        target_rank != MPIDIU_win_comm_rank(win, winattr)) {
        mpi_errno = MPIDIG_mpi_rget_accumulate(origin_addr, origin_count, origin_datatype,
                                               result_addr, result_count, result_datatype,
                                               target_rank, target_disp, target_count,
                                               target_datatype, op, win, request);
        goto fn_exit;
    }

    mpi_errno = MPIDI_POSIX_do_get_accumulate(origin_addr, origin_count, origin_datatype,
                                              result_addr, result_count, result_datatype,
                                              target_rank, target_disp, target_count,
                                              target_datatype, op, win, winattr);
    MPIR_ERR_CHECK(mpi_errno);

    *request = MPIR_Request_create_complete(MPIR_REQUEST_KIND__RMA);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_mpi_fetch_and_op(const void *origin_addr,
                                                          void *result_addr,
                                                          MPI_Datatype datatype,
                                                          int target_rank,
                                                          MPI_Aint target_disp, MPI_Op op,
                                                          MPIR_Win * win, MPIDI_winattr_t winattr)
{
    int mpi_errno = MPI_SUCCESS;
    MPIDI_POSIX_win_t *posix_win = &win->dev.shm.posix;
    size_t data_sz = 0;
    int disp_unit = 0;
    void *base = NULL, *target_addr = NULL;
    MPI_Aint dtype_sz = 0;
    MPIR_FUNC_ENTER;

    /* CH4 schedules operation only based on process locality.
     * Thus the target might not be in shared memory of the window.*/
    if (!(winattr & MPIDI_WINATTR_SHM_ALLOCATED) &&
        target_rank != MPIDIU_win_comm_rank(win, winattr)) {
        mpi_errno = MPIDIG_mpi_fetch_and_op(origin_addr, result_addr, datatype,
                                            target_rank, target_disp, op, win);
        goto fn_exit;
    }

    MPIDIG_RMA_OP_CHECK_SYNC(target_rank, win);

    MPIDI_Datatype_check_size(datatype, 1, data_sz);
    if (data_sz == 0)
        goto fn_exit;

    if (target_rank == MPIDIU_win_comm_rank(win, winattr)) {
        base = win->base;
        disp_unit = win->disp_unit;
    } else {
        MPIDIG_win_shared_info_t *shared_table = MPIDIG_WIN(win, shared_table);
        int local_target_rank = MPIDIU_win_rank_to_intra_rank(win, target_rank, winattr);
        disp_unit = shared_table[local_target_rank].disp_unit;
        base = shared_table[local_target_rank].shm_base_addr;
    }

    target_addr = (char *) base + disp_unit * target_disp;
    MPIR_Datatype_get_size_macro(datatype, dtype_sz);

#if MPICH_THREAD_GRANULARITY == MPICH_THREAD_GRANULARITY__VCI
    int vci = MPIDI_WIN(win, am_vci);
#endif
    if (winattr & MPIDI_WINATTR_SHM_ALLOCATED) {
        MPIDI_POSIX_RMA_MUTEX_LOCK(posix_win->shm_mutex_ptr);
    } else {
        MPID_THREAD_VCI_ENTER(vci);
    }

    MPIR_Typerep_copy(result_addr, target_addr, dtype_sz, MPIR_TYPEREP_FLAG_NONE);

    if (op != MPI_NO_OP) {
        /* We need to make sure op is valid here.
         * 0xf is the mask for op index in MPIR_Op_table,
         * and op should start from 1. */
        MPIR_Assert(((op) & 0xf) > 0);
        MPIR_op_function *uop = MPIR_OP_HDL_TO_FN(op);
        MPI_Aint one = 1;

        (*uop) ((void *) origin_addr, target_addr, &one, &datatype);
    }

    if (winattr & MPIDI_WINATTR_SHM_ALLOCATED) {
        MPIDI_POSIX_RMA_MUTEX_UNLOCK(posix_win->shm_mutex_ptr);
    } else {
        MPID_THREAD_VCI_EXIT(vci);
    }

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_mpi_rget(void *origin_addr,
                                                  MPI_Aint origin_count,
                                                  MPI_Datatype origin_datatype,
                                                  int target_rank,
                                                  MPI_Aint target_disp,
                                                  MPI_Aint target_count,
                                                  MPI_Datatype target_datatype,
                                                  MPIR_Win * win, MPIDI_winattr_t winattr,
                                                  MPIR_Request ** request)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    /* CH4 schedules operation only based on process locality.
     * Thus the target might not be in shared memory of the window.*/
    if (!(winattr & MPIDI_WINATTR_SHM_ALLOCATED) &&
        target_rank != MPIDIU_win_comm_rank(win, winattr)) {
        bool done = false;
        if (win->dev.shm.posix.dwin_cache) {
            mpi_errno = MPIDI_POSIX_dwin_get(origin_addr, origin_count, origin_datatype,
                                             target_rank, target_disp, target_count,
                                             target_datatype, win, &done);
        }
        if (done) {
            if (mpi_errno == MPI_SUCCESS)
                *request = MPIR_Request_create_complete(MPIR_REQUEST_KIND__RMA);
        } else {
            mpi_errno = MPIDIG_mpi_rget(origin_addr, origin_count, origin_datatype,
                                        target_rank, target_disp, target_count,
                                        target_datatype, win, request);
        }
        goto fn_exit;
    }

    int vci = MPIDI_WIN(win, am_vci);
    MPID_THREAD_VCI_ENTER(vci);
    mpi_errno = MPIDI_POSIX_do_get(origin_addr, origin_count, origin_datatype,
                                   target_rank, target_disp, target_count, target_datatype, win,
                                   winattr);
    if (mpi_errno == MPI_SUCCESS) {
        *request = MPIR_Request_create_complete(MPIR_REQUEST_KIND__RMA);
    }
    MPID_THREAD_VCI_EXIT(vci);

  fn_exit:
    MPIR_FUNC_EXIT;
    return mpi_errno;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_mpi_get_accumulate(const void *origin_addr,
                                                            MPI_Aint origin_count,
                                                            MPI_Datatype origin_datatype,
                                                            void *result_addr,
                                                            MPI_Aint result_count,
                                                            MPI_Datatype result_datatype,
                                                            int target_rank,
                                                            MPI_Aint target_disp,
                                                            MPI_Aint target_count,
                                                            MPI_Datatype target_datatype, MPI_Op op,
                                                            MPIR_Win * win, MPIDI_winattr_t winattr)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    /* CH4 schedules operation only based on process locality.
     * Thus the target might not be in shared memory of the window.*/
    if (!(winattr & MPIDI_WINATTR_SHM_ALLOCATED) &&
        target_rank != MPIDIU_win_comm_rank(win, winattr)) {
        mpi_errno = MPIDIG_mpi_get_accumulate(origin_addr, origin_count, origin_datatype,
                                              result_addr, result_count, result_datatype,
                                              target_rank, target_disp, target_count,
                                              target_datatype, op, win);
    } else {
        mpi_errno = MPIDI_POSIX_do_get_accumulate(origin_addr, origin_count, origin_datatype,
                                                  result_addr, result_count, result_datatype,
                                                  target_rank, target_disp, target_count,
                                                  target_datatype, op, win, winattr);
    }

    MPIR_FUNC_EXIT;
    return mpi_errno;
}

MPL_STATIC_INLINE_PREFIX int MPIDI_POSIX_mpi_accumulate(const void *origin_addr,
                                                        MPI_Aint origin_count,
                                                        MPI_Datatype origin_datatype,
                                                        int target_rank,
                                                        MPI_Aint target_disp,
                                                        MPI_Aint target_count,
                                                        MPI_Datatype target_datatype, MPI_Op op,
                                                        MPIR_Win * win, MPIDI_winattr_t winattr)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_FUNC_ENTER;

    /* CH4 schedules operation only based on process locality.
     * Thus the target might not be in shared memory of the window.*/
    if (!(winattr & MPIDI_WINATTR_SHM_ALLOCATED) &&
        target_rank != MPIDIU_win_comm_rank(win, winattr)) {
        mpi_errno = MPIDIG_mpi_accumulate(origin_addr, origin_count, origin_datatype,
                                          target_rank, target_disp, target_count,
                                          target_datatype, op, win);
    } else {
        mpi_errno = MPIDI_POSIX_do_accumulate(origin_addr, origin_count, origin_datatype,
                                              target_rank, target_disp, target_count,
                                              target_datatype, op, win, winattr);
    }

    MPIR_FUNC_EXIT;
    return mpi_errno;
}

#endif /* POSIX_RMA_H_INCLUDED */
