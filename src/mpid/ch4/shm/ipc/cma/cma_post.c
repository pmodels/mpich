/*
 * Copyright (C) by Argonne National Laboratory
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpidimpl.h"
#include "ipc_types.h"

static int get_iovs(void *buf, MPI_Aint count, MPI_Datatype datatype, MPI_Aint data_sz,
                    struct iovec **iovs_out, MPI_Aint * len_out);
static int copy_iovs(pid_t pid, MPI_Aint src_data_sz,
                     struct iovec *src_iovs, MPI_Aint src_iov_len,
                     struct iovec *dst_iovs, MPI_Aint dst_iov_len);

/* Receive in a contiguous buffer and unpack if the average block of the receive datatype has at most
 * this many bytes. For larger blocks, the extra copy costs more than the iovecs. */
#define CMA_PACK_MAX_DENSITY 64

/* Whether the receive datatype has small blocks on average */
static bool is_recv_fragmented(MPIR_Request * rreq, MPI_Aint src_data_sz)
{
    MPI_Datatype datatype = MPIDIG_REQUEST(rreq, datatype);
    MPI_Aint data_sz, density;

    /* copy_iovs reports the error if the message is truncated */
    MPIR_Datatype_get_size_macro(datatype, data_sz);
    data_sz *= MPIDIG_REQUEST(rreq, count);
    if (data_sz == 0 || src_data_sz > data_sz) {
        return false;
    }

    MPIR_Datatype_get_density(datatype, density);
    return density <= CMA_PACK_MAX_DENSITY;
}

int MPIDI_CMA_copy_data(MPIDI_IPC_hdr * ipc_hdr, MPIR_Request * rreq, MPI_Aint src_data_sz,
                        bool need_pack)
{
    int mpi_errno = MPI_SUCCESS;
    MPIR_CHKLMEM_DECL();

    /* local iovs */
    void *pack_buf = NULL;
    struct iovec static_dst_iov;
    struct iovec *dst_iovs;
    MPI_Aint dst_iov_len;
    if (!need_pack) {
        need_pack = is_recv_fragmented(rreq, src_data_sz);
    }
    if (need_pack) {
        MPIR_CHKLMEM_MALLOC(pack_buf, src_data_sz);
        dst_iovs = &static_dst_iov;
        dst_iov_len = 1;
        dst_iovs[0].iov_base = pack_buf;
        dst_iovs[0].iov_len = src_data_sz;
    } else {
        mpi_errno = get_iovs(MPIDIG_REQUEST(rreq, buffer), MPIDIG_REQUEST(rreq, count),
                             MPIDIG_REQUEST(rreq, datatype), -1, &dst_iovs, &dst_iov_len);
        MPIR_ERR_CHECK(mpi_errno);
        MPIR_CHKLMEM_REGISTER(dst_iovs);
    }

    /* remote iovs */
    struct iovec static_src_iov;
    struct iovec *src_iovs;
    MPI_Aint src_iov_len;

    if (ipc_hdr->is_contig) {
        src_iovs = &static_src_iov;
        src_iov_len = 1;

        src_iovs[0].iov_base = (void *) ipc_hdr->ipc_handle.cma.vaddr;
        src_iovs[0].iov_len = src_data_sz;
    } else {
        void *flattened_type = ipc_hdr + 1;
        MPIR_Datatype *dt;
        mpi_errno = MPIR_Typerep_unflatten(&dt, flattened_type);
        MPIR_ERR_CHECK(mpi_errno);

        mpi_errno = get_iovs((void *) ipc_hdr->ipc_handle.cma.vaddr, ipc_hdr->count, dt->handle,
                             src_data_sz, &src_iovs, &src_iov_len);
        MPIR_ERR_CHECK(mpi_errno);
        MPIR_CHKLMEM_REGISTER(src_iovs);

        MPIR_Datatype_free(dt);
    }

    /* process_vm_readv */
    pid_t src_pid = ipc_hdr->ipc_handle.cma.pid;
    mpi_errno = copy_iovs(src_pid, src_data_sz, src_iovs, src_iov_len, dst_iovs, dst_iov_len);
    MPIR_ERR_CHECK(mpi_errno);

    if (need_pack) {
        MPI_Aint actual_unpack_bytes;
        mpi_errno = MPIR_Typerep_unpack(pack_buf, src_data_sz,
                                        MPIDIG_REQUEST(rreq, buffer), MPIDIG_REQUEST(rreq, count),
                                        MPIDIG_REQUEST(rreq, datatype), 0,
                                        &actual_unpack_bytes, MPIR_TYPEREP_FLAG_NONE);
        MPIR_ERR_CHECK(mpi_errno);
        if (actual_unpack_bytes < src_data_sz) {
            MPIR_ERR_SETANDJUMP(mpi_errno, MPI_ERR_TYPE, "**dtypemismatch");
        }
        MPIR_Assert(actual_unpack_bytes == src_data_sz);
    }

  fn_exit:
    MPIR_CHKLMEM_FREEALL();
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}

static int get_iovs(void *buf, MPI_Aint count, MPI_Datatype datatype, MPI_Aint data_sz,
                    struct iovec **iovs_out, MPI_Aint * len_out)
{
    int mpi_errno = MPI_SUCCESS;

    struct iovec *iovs = NULL;
    MPI_Aint len, actual;

    mpi_errno = MPIR_Typerep_iov_len(count, datatype, data_sz, &len, &actual);
    MPIR_ERR_CHECK(mpi_errno);

    iovs = MPL_malloc(len * sizeof(struct iovec), MPL_MEM_OTHER);
    MPIR_Assert(iovs);

    mpi_errno = MPIR_Typerep_to_iov_offset(buf, count, datatype, 0, iovs, len, &actual);
    MPIR_ERR_CHECK(mpi_errno);

    *iovs_out = iovs;
    *len_out = len;

  fn_exit:
    return mpi_errno;
  fn_fail:
    if (iovs) {
        MPL_free(iovs);
    }
    goto fn_exit;
}

/* Potentially src_iov_len or dst_iov_len is bigger than IOV_MAX,
 * thus, we can just call a single process_vm_readv */
static int copy_iovs(pid_t src_pid, MPI_Aint src_data_sz,
                     struct iovec *src_iovs, MPI_Aint src_iov_len,
                     struct iovec *dst_iovs, MPI_Aint dst_iov_len)
{
    int mpi_errno = MPI_SUCCESS;

    MPI_Aint i_src = 0, i_dst = 0;
    MPI_Aint cur_offset = 0;
    bool got_err_truncate = false;

/* Apparently process_vm_readv can't handle iov segment larger than 0x7ffff000 */
/* FIXME: confirm and find reference */
#define MAX_IOV_SEG_SIZE 0x7ffff000
    while (i_src < src_iov_len && i_dst < dst_iov_len) {
        MPI_Aint n_src, n_dst;
        MPI_Aint exp_data_sz;
        /* in case we result in partial iov */
        MPI_Aint remain_src_len, remain_dst_len;

        remain_src_len = 0;
        remain_dst_len = 0;

        n_src = src_iov_len - i_src;
        n_dst = dst_iov_len - i_dst;
        exp_data_sz = src_data_sz - cur_offset;

        if (n_src <= IOV_MAX && n_dst <= IOV_MAX && exp_data_sz <= MAX_IOV_SEG_SIZE) {
            MPI_Aint cnt_dst = 0;
            for (int i = 0; i < n_dst; i++) {
                cnt_dst += dst_iovs[i_dst + i].iov_len;
            }

            if (cnt_dst < exp_data_sz) {
                /* overflow */
                exp_data_sz = cnt_dst;
                MPI_Aint cnt_src = 0;
                for (int i = 0; i < n_src; i++) {
                    cnt_src += src_iovs[i_src + i].iov_len;
                    if (cnt_src >= exp_data_sz) {
                        MPI_Aint remain_len = cnt_src - exp_data_sz;
                        src_iovs[i_src + i].iov_len -= remain_len;
                        n_src = i + 1;
                        break;
                    }
                }
                /* signal MPI_ERR_TRUNCATE */
                got_err_truncate = true;
            } else if (cnt_dst > exp_data_sz) {
                cnt_dst = 0;
                for (int i = 0; i < n_dst; i++) {
                    cnt_dst += dst_iovs[i_dst + i].iov_len;
                    if (cnt_dst >= exp_data_sz) {
                        MPI_Aint remain_len = cnt_dst - exp_data_sz;
                        dst_iovs[i_dst + i].iov_len -= remain_len;
                        n_dst = i + 1;
                    }
                }
            }
        } else {
            if (n_src > IOV_MAX) {
                n_src = IOV_MAX;
            }
            if (n_dst > IOV_MAX) {
                n_dst = IOV_MAX;
            }

            MPI_Aint cnt_src = 0;
            for (int i = 0; i < n_src; i++) {
                cnt_src += src_iovs[i_src + i].iov_len;
            }
            MPI_Aint cnt_dst = 0;
            for (int i = 0; i < n_dst; i++) {
                cnt_dst += dst_iovs[i_dst + i].iov_len;
            }
            exp_data_sz = MPL_MIN(MAX_IOV_SEG_SIZE, MPL_MIN(cnt_src, cnt_dst));

            if (cnt_src > exp_data_sz) {
                cnt_src = 0;
                for (int i = 0; i < n_src; i++) {
                    cnt_src += src_iovs[i_src + i].iov_len;
                    if (cnt_src >= exp_data_sz) {
                        MPI_Aint remain_len = cnt_src - exp_data_sz;
                        src_iovs[i_src + i].iov_len -= remain_len;
                        n_src = i + 1;
                        remain_src_len = remain_len;
                        break;
                    }
                }
            }
            if (cnt_dst > exp_data_sz) {
                cnt_dst = 0;
                for (int i = 0; i < n_dst; i++) {
                    cnt_dst += dst_iovs[i_dst + i].iov_len;
                    if (cnt_dst >= exp_data_sz) {
                        MPI_Aint remain_len = cnt_dst - exp_data_sz;
                        dst_iovs[i_dst + i].iov_len -= remain_len;
                        n_dst = i + 1;
                        remain_dst_len = remain_len;
                        break;
                    }
                }
            }
        }

        MPI_Aint cnt;
        cnt = process_vm_readv(src_pid, dst_iovs + i_dst, n_dst, src_iovs + i_src, n_src, 0);
        MPIR_ERR_CHKANDJUMP1(cnt == -1, mpi_errno, MPI_ERR_OTHER, "**cmaread",
                             "**cmaread %d", errno);
        MPIR_ERR_CHKANDJUMP2(cnt != exp_data_sz, mpi_errno, MPI_ERR_OTHER, "**cmadata",
                             "**cmadata %d %d", (int) cnt, (int) exp_data_sz);

        cur_offset += cnt;
        i_src += n_src;
        i_dst += n_dst;

        if (remain_src_len > 0) {
            i_src--;
            /* adjust the remaining iov */
            src_iovs[i_src].iov_base = (char *) src_iovs[i_src].iov_base + src_iovs[i_src].iov_len;
            src_iovs[i_src].iov_len = remain_src_len;
        }
        if (remain_dst_len > 0) {
            i_dst--;
            /* adjust the remaining iov */
            dst_iovs[i_dst].iov_base = (char *) dst_iovs[i_dst].iov_base + dst_iovs[i_dst].iov_len;
            dst_iovs[i_dst].iov_len = remain_dst_len;
        }
        if (got_err_truncate) {
            /* This signals truncation error */
            /* FIXME: set specific error "**truncate %d %d %d %d" */
            MPIR_ERR_SETANDJUMP(mpi_errno, MPI_ERR_TRUNCATE, "**truncate");
        }
    }

  fn_exit:
    return mpi_errno;
  fn_fail:
    goto fn_exit;
}
