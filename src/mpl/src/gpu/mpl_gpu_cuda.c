/*
 *  Copyright (C) by Argonne National Laboratory.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mpl.h"
#include "mpl_str.h"
#include <dlfcn.h>
#include <assert.h>
#include <immintrin.h>

// We need to give the pre-processor a chance to replace a function, such as:
// cuMemFree => cuMemFree_v2
#define STRINGIFY(x) #x
#define CUDA_SYMBOL_STRING(x) STRINGIFY(x)

#define CUDA_ERR_CHECK(ret) if (unlikely((ret) != cudaSuccess)) goto fn_fail
#define CU_ERR_CHECK(ret) if (unlikely((ret) != CUDA_SUCCESS)) goto fn_fail

static int gpu_initialized = 0;
static int device_count = -1;
static int max_dev_id = -1;
static char **device_list = NULL;
#define MAX_GPU_STR_LEN 256
static char affinity_env[MAX_GPU_STR_LEN] = { 0 };

static int *local_to_global_map;        /* [device_count] */
static int *global_to_local_map;        /* [max_dev_id + 1]   */

static int gdr_init(void);
static void gdr_finalize(void);

int MPL_gpu_get_dev_count(int *dev_cnt, int *dev_id, int *subdevice_id)
{
    int ret = MPL_SUCCESS;
    if (!gpu_initialized) {
        ret = MPL_gpu_init(0);
    }

    *dev_cnt = device_count;
    *dev_id = max_dev_id;
    *subdevice_id = 0;
    return ret;
}

int MPL_gpu_get_dev_list(int *dev_count, char ***dev_list, bool is_subdev)
{
    int ret = MPL_SUCCESS;
    if (!gpu_initialized) {
        ret = MPL_gpu_init(0);
    }

    device_list = (char **) MPL_malloc(device_count * sizeof(char *), MPL_MEM_OTHER);
    assert(device_list != NULL);

    for (int i = 0; i < device_count; ++i) {
        int str_len = snprintf(NULL, 0, "%d", i);
        device_list[i] = (char *) MPL_malloc((str_len + 1) * sizeof(char *), MPL_MEM_OTHER);
        snprintf(device_list[i], str_len + 1, "%d", i);
    }

    *dev_count = device_count;
    *dev_list = device_list;
    return ret;
}

int MPL_gpu_dev_affinity_to_env(int dev_count, char **dev_list, char **env)
{
    int ret = MPL_SUCCESS;
    memset(affinity_env, 0, MAX_GPU_STR_LEN);
    if (dev_count == 0) {
        snprintf(affinity_env, 3, "-1");
    } else {
        int str_offset = 0;
        for (int i = 0; i < dev_count; ++i) {
            if (i) {
                MPL_strncpy(affinity_env + str_offset, ",", MAX_GPU_STR_LEN - str_offset);
                str_offset++;
            }
            MPL_strncpy(affinity_env + str_offset, dev_list[i], MAX_GPU_STR_LEN - str_offset);
            str_offset += strlen(dev_list[i]);
        }
    }
    *env = affinity_env;
    return ret;
}

int MPL_gpu_query_pointer_attr(const void *ptr, MPL_pointer_attr_t * attr)
{
    int mpl_err = MPL_SUCCESS;
    cudaError_t ret;
    ret = cudaPointerGetAttributes(&attr->device_attr, ptr);
    if (ret == cudaSuccess) {
        switch (attr->device_attr.type) {
            case cudaMemoryTypeUnregistered:
                attr->type = MPL_GPU_POINTER_UNREGISTERED_HOST;
                attr->device = attr->device_attr.device;
                break;
            case cudaMemoryTypeHost:
                attr->type = MPL_GPU_POINTER_REGISTERED_HOST;
                attr->device = attr->device_attr.device;
                break;
            case cudaMemoryTypeDevice:
                attr->type = MPL_GPU_POINTER_DEV;
                attr->device = attr->device_attr.device;
                break;
            case cudaMemoryTypeManaged:
                attr->type = MPL_GPU_POINTER_MANAGED;
                attr->device = attr->device_attr.device;
                break;
        }
    } else if (ret == cudaErrorInvalidValue) {
        attr->type = MPL_GPU_POINTER_UNREGISTERED_HOST;
        attr->device = -1;
    } else {
        goto fn_fail;
    }

  fn_exit:
    return mpl_err;
  fn_fail:
    mpl_err = MPL_ERR_GPU_INTERNAL;
    goto fn_exit;
}

int MPL_gpu_attr_is_dev(MPL_pointer_attr_t * attr)
{
    return attr->type == MPL_GPU_POINTER_DEV;
}

int MPL_gpu_attr_is_host(MPL_pointer_attr_t * attr)
{
    return attr->type == MPL_GPU_POINTER_UNREGISTERED_HOST ||
        attr->type == MPL_GPU_POINTER_REGISTERED_HOST || attr->type == MPL_GPU_POINTER_MANAGED;
}

int MPL_gpu_query_is_same_dev(int dev1, int dev2)
{
    return dev1 == dev2;
}

int MPL_gpu_ipc_handle_create(const void *ptr, MPL_gpu_device_attr * ptr_attr,
                              MPL_gpu_ipc_mem_handle_t * ipc_handle)
{
    int mpl_err = MPL_SUCCESS;

    cudaError_t ret;
    ret = cudaIpcGetMemHandle(&ipc_handle->handle, (void *) ptr);
    CUDA_ERR_CHECK(ret);

    CUresult curet;
    curet =
        cuPointerGetAttribute(&ipc_handle->id, CU_POINTER_ATTRIBUTE_BUFFER_ID, (CUdeviceptr) ptr);
    CU_ERR_CHECK(curet);

  fn_exit:
    return mpl_err;
  fn_fail:
    mpl_err = MPL_ERR_GPU_INTERNAL;
    goto fn_exit;
}

int MPL_gpu_ipc_handle_destroy(MPL_gpu_ipc_mem_handle_t * mpl_ipc_handle)
{
    return MPL_SUCCESS;
}

int MPL_gpu_ipc_handle_map(MPL_gpu_ipc_mem_handle_t * ipc_handle, int dev_id,
                           MPL_gpu_map_t * map_out,
                           bool is_mmap /* unused */ , size_t len /* unused */)
{
    int mpl_err = MPL_SUCCESS;
    cudaError_t ret;
    int prev_devid;

    cudaGetDevice(&prev_devid);
    cudaSetDevice(dev_id);
    ret = cudaIpcOpenMemHandle(&map_out->mapped_addr, ipc_handle->handle,
                               cudaIpcMemLazyEnablePeerAccess);
    CUDA_ERR_CHECK(ret);

  fn_exit:
    cudaSetDevice(prev_devid);
    return mpl_err;
  fn_fail:
    mpl_err = MPL_ERR_GPU_INTERNAL;
    goto fn_exit;
}

int MPL_gpu_ipc_handle_unmap(MPL_gpu_map_t * map_ptr)
{
    int mpl_err = MPL_SUCCESS;
    cudaError_t ret;
    ret = cudaIpcCloseMemHandle(map_ptr->mapped_addr);
    CUDA_ERR_CHECK(ret);

  fn_exit:
    return mpl_err;
  fn_fail:
    mpl_err = MPL_ERR_GPU_INTERNAL;
    goto fn_exit;
}

MPL_gpu_buffer_id_t MPL_gpu_get_buffer_id(void *ptr)
{
    CUresult ret;
    MPL_gpu_buffer_id_t buffer_id;

    ret = cuPointerGetAttribute(&buffer_id, CU_POINTER_ATTRIBUTE_BUFFER_ID, (CUdeviceptr) ptr);
    assert(ret == CUDA_SUCCESS);

    return buffer_id;
}

bool MPL_gpu_ipc_handle_is_valid(MPL_gpu_ipc_mem_handle_t * handle, void *ptr)
{
    CUresult ret;
    MPL_gpu_buffer_id_t buffer_id;

    ret = cuPointerGetAttribute(&buffer_id, CU_POINTER_ATTRIBUTE_BUFFER_ID, (CUdeviceptr) ptr);
    assert(ret == CUDA_SUCCESS);

    return buffer_id == handle->id;
}

int MPL_gpu_malloc_host(void **ptr, size_t size)
{
    int mpl_err = MPL_SUCCESS;
    cudaError_t ret;
    ret = cudaMallocHost(ptr, size);
    CUDA_ERR_CHECK(ret);

  fn_exit:
    return mpl_err;
  fn_fail:
    mpl_err = MPL_ERR_GPU_INTERNAL;
    goto fn_exit;
}

int MPL_gpu_free_host(void *ptr)
{
    int mpl_err = MPL_SUCCESS;
    cudaError_t ret;
    ret = cudaFreeHost(ptr);
    CUDA_ERR_CHECK(ret);

  fn_exit:
    return mpl_err;
  fn_fail:
    mpl_err = MPL_ERR_GPU_INTERNAL;
    goto fn_exit;
}

int MPL_gpu_register_host(const void *ptr, size_t size)
{
    int mpl_err = MPL_SUCCESS;
    cudaError_t ret;
    ret = cudaHostRegister((void *) ptr, size, cudaHostRegisterDefault);
    CUDA_ERR_CHECK(ret);

  fn_exit:
    return mpl_err;
  fn_fail:
    mpl_err = MPL_ERR_GPU_INTERNAL;
    goto fn_exit;
}

int MPL_gpu_unregister_host(const void *ptr)
{
    int mpl_err = MPL_SUCCESS;
    cudaError_t ret;
    ret = cudaHostUnregister((void *) ptr);
    CUDA_ERR_CHECK(ret);

  fn_exit:
    return mpl_err;
  fn_fail:
    mpl_err = MPL_ERR_GPU_INTERNAL;
    goto fn_exit;
}

int MPL_gpu_malloc(void **ptr, size_t size, MPL_gpu_device_handle_t h_device)
{
    int mpl_err = MPL_SUCCESS;
    int prev_devid;
    cudaError_t ret;
    cudaGetDevice(&prev_devid);
    cudaSetDevice(h_device);
    ret = cudaMalloc(ptr, size);
    CUDA_ERR_CHECK(ret);

  fn_exit:
    cudaSetDevice(prev_devid);
    return mpl_err;
  fn_fail:
    mpl_err = MPL_ERR_GPU_INTERNAL;
    goto fn_exit;
}

int MPL_gpu_free(void *ptr)
{
    int mpl_err = MPL_SUCCESS;
    cudaError_t ret;
    ret = cudaFree(ptr);
    CUDA_ERR_CHECK(ret);

  fn_exit:
    return mpl_err;
  fn_fail:
    mpl_err = MPL_ERR_GPU_INTERNAL;
    goto fn_exit;
}

int MPL_gpu_init(int debug_summary)
{
    int mpl_err = MPL_SUCCESS;
    if (gpu_initialized) {
        goto fn_exit;
    }

    cudaError_t ret;
    ret = cudaGetDeviceCount(&device_count);
    if (ret == cudaErrorNoDevice) {
        /* call cudaGetLastError() to consume the error */
        ret = cudaGetLastError();
        assert(ret == cudaErrorNoDevice);
        device_count = 0;
    } else {
        CUDA_ERR_CHECK(ret);
    }

    if (device_count <= 0) {
        gpu_initialized = 1;
        goto fn_exit;
    }

    MPL_gpu_info.debug_summary = debug_summary;
    MPL_gpu_info.enable_ipc = true;
    MPL_gpu_info.ipc_handle_type = MPL_GPU_IPC_HANDLE_SHAREABLE;

    char *visible_devices;
    visible_devices = getenv("CUDA_VISIBLE_DEVICES");
    if (visible_devices) {
        local_to_global_map = MPL_malloc(device_count * sizeof(int), MPL_MEM_OTHER);

        char *devices = MPL_strdup(visible_devices);
        char *free_ptr = devices;
        for (int i = 0; i < device_count; i++) {
            char *tmp = strtok(devices, ",");
            assert(tmp);
            local_to_global_map[i] = atoi(tmp);
            if (max_dev_id < local_to_global_map[i]) {
                max_dev_id = local_to_global_map[i];
            }
            devices = NULL;
        }
        MPL_free(free_ptr);

        global_to_local_map = MPL_malloc((max_dev_id + 1) * sizeof(int), MPL_MEM_OTHER);
        for (int i = 0; i < max_dev_id + 1; i++) {
            global_to_local_map[i] = -1;
        }
        for (int i = 0; i < device_count; i++) {
            global_to_local_map[local_to_global_map[i]] = i;
        }
    } else {
        local_to_global_map = MPL_malloc(device_count * sizeof(int), MPL_MEM_OTHER);
        global_to_local_map = MPL_malloc(device_count * sizeof(int), MPL_MEM_OTHER);
        for (int i = 0; i < device_count; i++) {
            local_to_global_map[i] = i;
            global_to_local_map[i] = i;
        }
        max_dev_id = device_count - 1;
    }

    gpu_initialized = 1;

    if (MPL_gpu_info.use_gdrcopy) {
        gdr_init();     /* leaves enable_gdrcopy false if GDRCopy is not available */
    }

    if (MPL_gpu_info.debug_summary) {
        printf("==== GPU Init (CUDA) ====\n");
        printf("device_count: %d\n", device_count);
        if (visible_devices) {
            printf("CUDA_VISIBLE_DEVICES: %s\n", visible_devices);
        }
        printf("GDRCopy: %s\n", MPL_gpu_info.enable_gdrcopy ? "enabled" :
               MPL_gpu_info.use_gdrcopy ? "not available" : "not requested");
        printf("=========================\n");
    }

  fn_exit:
    return mpl_err;
  fn_fail:
    mpl_err = MPL_ERR_GPU_INTERNAL;
    goto fn_exit;
}

int MPL_gpu_finalize(void)
{
    if (device_count <= 0) {
        goto fn_exit;
    }

    gdr_finalize();
    MPL_free(local_to_global_map);
    MPL_free(global_to_local_map);

    /* Reset initialization state */
    gpu_initialized = 0;

  fn_exit:
    return MPL_SUCCESS;
}

int MPL_gpu_global_to_local_dev_id(int global_dev_id)
{
    if (global_dev_id > max_dev_id) {
        return -1;
    }

    return global_to_local_map[global_dev_id];
}

int MPL_gpu_local_to_global_dev_id(int local_dev_id)
{
    assert(local_dev_id < device_count);
    return local_to_global_map[local_dev_id];
}

int MPL_gpu_get_dev_id_from_attr(MPL_pointer_attr_t * attr)
{
    return attr->device;
}

int MPL_gpu_get_root_device(int dev_id)
{
    return dev_id;
}

int MPL_gpu_get_current_dev_bdf(int *domain, int *bus, int *dev, int *func)
{
    int mpl_err = MPL_SUCCESS;
    cudaError_t ret;

    if (!gpu_initialized) {
        MPL_gpu_init(0);
    }

    if (device_count <= 0) {
        goto fn_fail;
    }

    int cur_dev = 0;
    CUcontext cur_ctx = NULL;
    if (cuCtxGetCurrent(&cur_ctx) == CUDA_SUCCESS && cur_ctx != NULL) {
        CUdevice cudev;
        if (cuCtxGetDevice(&cudev) == CUDA_SUCCESS) {
            cur_dev = (int) cudev;
        }
    }

    char bus_id[MAX_GPU_STR_LEN];
    ret = cudaDeviceGetPCIBusId(bus_id, sizeof(bus_id), cur_dev);
    CUDA_ERR_CHECK(ret);

    /* Format is "domain:bus:device.function" in hex, e.g. "0000:3B:00.0". */
    int d, b, dv, f;
    if (sscanf(bus_id, "%x:%x:%x.%x", &d, &b, &dv, &f) != 4) {
        goto fn_fail;
    }

    if (domain)
        *domain = d;
    if (bus)
        *bus = b;
    if (dev)
        *dev = dv;
    if (func)
        *func = f;

  fn_exit:
    return mpl_err;
  fn_fail:
    mpl_err = MPL_ERR_GPU_INTERNAL;
    goto fn_exit;
}

int MPL_gpu_get_buffer_bounds(const void *ptr, void **pbase, uintptr_t * len)
{
    int mpl_err = MPL_SUCCESS;
    CUresult curet;

    /* get the device where the pointer is located */
    int device;
    struct cudaPointerAttributes attr;
    cudaPointerGetAttributes(&attr, ptr);
    device = attr.device;

    /* set the device to query the address range, otherwise the driver
     * might return CUDA_ERROR_NOT_FOUND */
    int device_save;
    cudaGetDevice(&device_save);
    cudaSetDevice(device);

    curet = cuMemGetAddressRange((CUdeviceptr *) pbase, (size_t *) len, (CUdeviceptr) ptr);
    CU_ERR_CHECK(curet);

    /* set device back to saved value */
    cudaSetDevice(device_save);

  fn_exit:
    return mpl_err;
  fn_fail:
    mpl_err = MPL_ERR_GPU_INTERNAL;
    goto fn_exit;
}

int MPL_gpu_free_hook_register(void (*free_hook) (void *dptr))
{
    /* free hooks not used */
    return MPL_SUCCESS;
}

/* ---- GDRCopy: CPU copies to and from device memory for small messages ----
 *
 * GDRCopy (https://github.com/NVIDIA/gdrcopy) maps device memory to the host through
 * the gdrdrv driver, so a small copy is a few CPU loads or stores instead of a
 * cudaMemcpyAsync plus an event. libgdrapi is loaded with dlopen, so MPL builds and
 * runs without it. A mapping is for memory owned by this process. Pinning is slow,
 * so mapped ranges are kept in a small LRU cache, checked by buffer id on every use
 * so that a range freed and allocated again is not used through a stale mapping. */

typedef struct gdr *gdr_t;
typedef struct {
    unsigned long h;
} gdr_mh_t;

#define GDR_PAGE_SIZE (1UL << 16)
#define GDR_CACHE_SIZE 64
/* ranges up to this size are pinned whole, larger ones in windows of this size */
#define GDR_MAP_MAX (32UL << 20)

static struct {
    void *dl;
    gdr_t g;
     gdr_t(*open) (void);
    int (*close) (gdr_t g);
    int (*pin_buffer) (gdr_t g, unsigned long addr, size_t size, uint64_t p2p_token,
                       uint32_t va_space, gdr_mh_t * handle);
    int (*unpin_buffer) (gdr_t g, gdr_mh_t handle);
    int (*map) (gdr_t g, gdr_mh_t handle, void **va, size_t size);
    int (*unmap) (gdr_t g, gdr_mh_t handle, void *va, size_t size);
    int (*copy_to_mapping) (gdr_mh_t handle, void *map_d_ptr, const void *h_ptr, size_t size);
    int (*copy_from_mapping) (gdr_mh_t handle, void *h_ptr, const void *map_d_ptr, size_t size);
} gdr;

struct gdr_entry {
    uintptr_t alloc_lo;         /* the part of the allocation this entry covers */
    uintptr_t alloc_hi;
    MPL_gpu_buffer_id_t buffer_id;      /* of the allocation */
    uintptr_t base;             /* pinned range, GDR_PAGE_SIZE aligned */
    size_t len;
    gdr_mh_t mh;
    char *map;                  /* host address of base */
    uint64_t last_use;          /* 0: slot is free */
};

static struct gdr_entry gdr_cache[GDR_CACHE_SIZE];
static bool gdr_has_avx2;
static uint64_t gdr_clock;
static MPL_thread_mutex_t gdr_mutex;

static int gdr_init(void)
{
    gdr.dl = dlopen("libgdrapi.so.2", RTLD_NOW | RTLD_LOCAL);
    if (!gdr.dl) {
        gdr.dl = dlopen("libgdrapi.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (!gdr.dl) {
        goto fn_fail;
    }
#define GDR_SYM(f, name) do { \
        *(void **) &gdr.f = dlsym(gdr.dl, name); \
        if (!gdr.f) goto fn_fail; \
    } while (0)
    GDR_SYM(open, "gdr_open");
    GDR_SYM(close, "gdr_close");
    GDR_SYM(pin_buffer, "gdr_pin_buffer");
    GDR_SYM(unpin_buffer, "gdr_unpin_buffer");
    GDR_SYM(map, "gdr_map");
    GDR_SYM(unmap, "gdr_unmap");
    GDR_SYM(copy_to_mapping, "gdr_copy_to_mapping");
    GDR_SYM(copy_from_mapping, "gdr_copy_from_mapping");
#undef GDR_SYM
    gdr.g = gdr.open(); /* fails without /dev/gdrdrv */
    if (!gdr.g) {
        goto fn_fail;
    }
    int err;
    MPL_thread_mutex_create(&gdr_mutex, &err);
    if (err) {
        gdr.close(gdr.g);
        goto fn_fail;
    }
    gdr_has_avx2 = __builtin_cpu_supports("avx2");
    MPL_gpu_info.enable_gdrcopy = true;
    return MPL_SUCCESS;
  fn_fail:
    if (gdr.dl) {
        dlclose(gdr.dl);
    }
    memset(&gdr, 0, sizeof(gdr));
    MPL_gpu_info.enable_gdrcopy = false;
    return MPL_ERR_GPU_INTERNAL;
}

static void gdr_entry_free(struct gdr_entry *e)
{
    gdr.unmap(gdr.g, e->mh, e->map, e->len);
    gdr.unpin_buffer(gdr.g, e->mh);
    e->last_use = 0;
}

static void gdr_finalize(void)
{
    if (!MPL_gpu_info.enable_gdrcopy) {
        return;
    }
    for (int i = 0; i < GDR_CACHE_SIZE; i++) {
        if (gdr_cache[i].last_use) {
            gdr_entry_free(&gdr_cache[i]);
        }
    }
    gdr.close(gdr.g);
    dlclose(gdr.dl);
    memset(&gdr, 0, sizeof(gdr));
    int err;
    MPL_thread_mutex_destroy(&gdr_mutex, &err);
    MPL_gpu_info.enable_gdrcopy = false;
}

/* The mapping that covers [ptr, ptr + size) of device memory owned by this process,
 * creating it if needed. Call with gdr_mutex held. Returns NULL if it can't be mapped.
 * Entries are per allocation, matched by buffer id: small allocations can share a GPU
 * page, and an entry whose allocation was freed is never matched again, so it just
 * ages out of the LRU. */
static struct gdr_entry *gdr_get_mapping(const void *ptr, size_t size)
{
    uintptr_t p = (uintptr_t) ptr;
    MPL_gpu_buffer_id_t id = MPL_gpu_get_buffer_id((void *) ptr);
    struct gdr_entry *victim = NULL;

    for (int i = 0; i < GDR_CACHE_SIZE; i++) {
        struct gdr_entry *e = &gdr_cache[i];
        if (e->last_use == 0) {
            if (!victim || victim->last_use) {
                victim = e;
            }
            continue;
        }
        if (e->buffer_id == id && p >= e->alloc_lo && p + size <= e->alloc_hi) {
            e->last_use = ++gdr_clock;
            return e;
        }
        if (!victim || (victim->last_use && e->last_use < victim->last_use)) {
            victim = e;
        }
    }

    void *alloc_base;
    uintptr_t alloc_len;
    if (MPL_gpu_get_buffer_bounds(ptr, &alloc_base, &alloc_len) != MPL_SUCCESS) {
        return NULL;
    }
    uintptr_t lo = (uintptr_t) alloc_base, hi = lo + alloc_len;
    if (alloc_len > GDR_MAP_MAX) {
        /* cover a window around the copy, inside the allocation */
        lo = MPL_MAX(lo, p & ~(GDR_MAP_MAX - 1));
        hi = MPL_MIN(hi, MPL_MAX(lo + GDR_MAP_MAX, p + size));
    }
    uintptr_t pin_lo = lo & ~(GDR_PAGE_SIZE - 1);
    uintptr_t pin_hi = (hi + GDR_PAGE_SIZE - 1) & ~(GDR_PAGE_SIZE - 1);

    if (victim->last_use) {
        gdr_entry_free(victim);
    }
    gdr_mh_t mh;
    if (gdr.pin_buffer(gdr.g, pin_lo, pin_hi - pin_lo, 0, 0, &mh) != 0) {
        return NULL;
    }
    void *map;
    if (gdr.map(gdr.g, mh, &map, pin_hi - pin_lo) != 0) {
        gdr.unpin_buffer(gdr.g, mh);
        return NULL;
    }
    victim->alloc_lo = lo;
    victim->alloc_hi = hi;
    victim->buffer_id = id;
    victim->base = pin_lo;
    victim->len = pin_hi - pin_lo;
    victim->mh = mh;
    victim->map = map;
    victim->last_use = ++gdr_clock;
    return victim;
}

/* Read from a write-combining mapping of device memory with streaming loads (AVX2
 * VMOVNTDQA), about 10x faster than gdr_copy_from_mapping on AMD Milan. The loads are
 * 32-byte aligned; the bytes around [src, src + n) that they also read are inside the
 * pinned GPU pages. */
__attribute__ ((target("avx2")))
static void gdr_read_avx2(void *dest, const void *src, size_t n)
{
    char *d = (char *) dest;
    uintptr_t a = (uintptr_t) src & ~(uintptr_t) 31;
    size_t head = (uintptr_t) src - a;
    char buf[32];

    while (n > 0) {
        __m256i v = _mm256_stream_load_si256((__m256i *) a);
        size_t take = MPL_MIN(32 - head, n);
        if (take == 32) {
            _mm256_storeu_si256((__m256i *) d, v);
        } else {
            _mm256_storeu_si256((__m256i *) buf, v);
            memcpy(d, buf + head, take);
        }
        d += take;
        n -= take;
        a += 32;
        head = 0;
    }
}

/* Copy between host memory and device memory of this process with GDRCopy. Device
 * to device is not supported (it needs a host bounce buffer). */
int MPL_gpu_fast_memcpy(void *src, MPL_pointer_attr_t * src_attr, void *dest,
                        MPL_pointer_attr_t * dest_attr, size_t size)
{
    int mpl_err = MPL_SUCCESS;
    bool src_dev = src_attr && src_attr->type == MPL_GPU_POINTER_DEV;
    bool dest_dev = dest_attr && dest_attr->type == MPL_GPU_POINTER_DEV;

    if (!MPL_gpu_info.enable_gdrcopy || src_dev == dest_dev) {
        return MPL_ERR_GPU_INTERNAL;
    }
    if (size == 0) {
        return MPL_SUCCESS;
    }

    /* A CPU access is not ordered with GPU work. E.g. cudaMemcpy from pageable host memory
     * may return before its DMA to the device has finished, and a read through the
     * mapping would then see old data. Synchronize the legacy default stream first. */
    if (MPL_gpu_info.gdrcopy_sync >= (src_dev ? 1 : 2)) {
        cudaStreamSynchronize(cudaStreamLegacy);
    }

    int err;
    MPL_thread_mutex_lock(&gdr_mutex, &err, MPL_THREAD_PRIO_HIGH);
    void *dev = src_dev ? src : dest;
    struct gdr_entry *e = gdr_get_mapping(dev, size);
    if (!e) {
        mpl_err = MPL_ERR_GPU_INTERNAL;
    } else {
        char *m = e->map + ((uintptr_t) dev - e->base);
        if (src_dev) {
            if (gdr_has_avx2) {
                gdr_read_avx2(dest, m, size);
            } else {
                gdr.copy_from_mapping(e->mh, dest, m, size);
            }
        } else {
            gdr.copy_to_mapping(e->mh, m, src, size);
        }
    }
    MPL_thread_mutex_unlock(&gdr_mutex, &err);
    return mpl_err;
}

int MPL_gpu_imemcpy(void *dest_ptr, void *src_ptr, size_t size, int dev,
                    MPL_gpu_copy_direction_t dir, MPL_gpu_engine_type_t engine_type,
                    MPL_gpu_request * req, bool commit)
{
    return MPL_ERR_GPU_INTERNAL;
}

int MPL_gpu_test(MPL_gpu_request * req, int *completed)
{
    return MPL_ERR_GPU_INTERNAL;
}

int MPL_gpu_launch_hostfn(cudaStream_t stream, MPL_gpu_hostfn fn, void *data)
{
    cudaError_t result;
    result = cudaLaunchHostFunc(stream, fn, data);
    return result;
}

bool MPL_gpu_stream_is_valid(MPL_gpu_stream_t stream)
{
    cudaError_t result;
    /* CUDA may blindly dereference the stream as pointer, which may segfault
     * if the wrong value is passed in. This is still better than segfault later
     * upon using the stream. */
    result = cudaStreamQuery(stream);
    return (result != cudaErrorInvalidResourceHandle);
}
