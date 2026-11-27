#include "dxt_drm.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace dxt {

DxtDevice::~DxtDevice() {
    close_device();
}

int DxtDevice::bridge_call(uint32_t group_id, uint32_t func_id,
                           const void* in_data, uint32_t in_size,
                           void* out_data, uint32_t out_size) const {
    if (fd_ < 0) return -EBADF;
    drm_pvr_srvkm_cmd cmd{};
    cmd.bridge_id = group_id & 0xFFu;
    cmd.bridge_func_id = func_id;
    cmd.in_data_ptr = reinterpret_cast<uint64_t>(in_data);
    cmd.out_data_ptr = reinterpret_cast<uint64_t>(out_data);
    cmd.in_data_size = in_size;
    cmd.out_data_size = out_size;

    int rc;
    do {
        rc = ioctl(fd_, DRM_IOCTL_PVR_SRVKM_CMD, &cmd);
    } while (rc < 0 && (errno == EINTR || errno == EAGAIN));
    return (rc < 0) ? -errno : 0;
}

bool DxtDevice::query_drm_version() {
    char name[64]{};
    char date[64]{};
    char desc[128]{};
    pvr_drm_version ver{};
    ver.name_len = sizeof(name) - 1;
    ver.name = name;
    ver.date_len = sizeof(date) - 1;
    ver.date = date;
    ver.desc_len = sizeof(desc) - 1;
    ver.desc = desc;

    int rc;
    do {
        rc = ioctl(fd_, PVR_DRM_IOCTL_VERSION, &ver);
    } while (rc < 0 && (errno == EINTR || errno == EAGAIN));
    if (rc < 0) return false;

    info_.drm_major = ver.version_major;
    info_.drm_minor = ver.version_minor;
    info_.drm_patch = ver.version_patchlevel;
    info_.drm_driver_name = std::string(name, strnlen(name, sizeof(name) - 1));
    info_.drm_driver_desc = std::string(desc, strnlen(desc, sizeof(desc) - 1));
    return true;
}

bool DxtDevice::bridge_connect() {
    PvrBridgeConnectIn in{};
    in.build_options = PVR_DDK_BUILD_OPTIONS;
    in.ddk_build = PVR_DDK_BUILD;
    in.ddk_version = PVR_DDK_VERSION;
    in.flags = PVR_CONNECT_FLAGS;

    PvrBridgeConnectOut out{};
    out.error = PVRSRV_ERR_BRIDGE;

    int rc = bridge_call(PVR_BRIDGE_SRVCORE, PVR_SRVCORE_CONNECT, &in, sizeof(in), &out, sizeof(out));
    if (rc != 0 || out.error != PVRSRV_OK) {
        return false;
    }

    info_.bvnc = out.bvnc;
    info_.bvnc_b = static_cast<uint16_t>((out.bvnc >> 48) & 0xFFFFu);
    info_.bvnc_v = static_cast<uint16_t>((out.bvnc >> 32) & 0xFFFFu);
    info_.bvnc_n = static_cast<uint16_t>((out.bvnc >> 16) & 0xFFFFu);
    info_.bvnc_c = static_cast<uint16_t>(out.bvnc & 0xFFFFu);
    info_.capability_flags = out.capability_flags;
    info_.kernel_arch = out.kernel_arch;
    connected_ = true;
    return true;
}

void DxtDevice::query_hw_metrics() {
    auto query_u32 = [&](uint32_t func_id, uint32_t* dst) {
        PvrBridgeU32Out out{};
        out.error = PVRSRV_ERR_BRIDGE;
        if (bridge_call(PVR_BRIDGE_SRVCORE, func_id, nullptr, 0, &out, sizeof(out)) == 0 &&
            out.error == PVRSRV_OK) {
            *dst = out.value;
        }
    };
    query_u32(PVR_SRVCORE_GET_DEV_CLOCK_SPEED, &info_.dev_clock_hz);
    query_u32(PVR_SRVCORE_GET_MAX_CLOCK_SPEED, &info_.max_clock_hz);
    query_u32(PVR_SRVCORE_GET_SLC_SIZE, &info_.slc_size_bytes);
    query_u32(PVR_SRVCORE_GET_USC_TIMER_FREQ, &info_.usc_timer_hz);
    query_u32(PVR_SRVCORE_GET_DEVICE_STATUS, &info_.device_status);
}

void DxtDevice::query_heaps() {
    PvrBridgeHeapCountIn cin{};
    cin.heap_config_index = 0;
    PvrBridgeU32Out cout{};
    cout.error = PVRSRV_ERR_BRIDGE;
    if (bridge_call(PVR_BRIDGE_MM, PVR_MM_HEAP_CFG_HEAP_COUNT, &cin, sizeof(cin), &cout, sizeof(cout)) != 0 ||
        cout.error != PVRSRV_OK) {
        return;
    }

    uint32_t count = cout.value;
    if (count > 64) count = 64;
    info_.heaps.clear();
    for (uint32_t i = 0; i < count; ++i) {
        char name_buf[64]{};
        PvrBridgeHeapDetailsIn din{};
        din.heap_name_ptr = reinterpret_cast<uint64_t>(name_buf);
        din.heap_config_index = 0;
        din.heap_index = i;
        din.heap_name_buf_sz = sizeof(name_buf);

        PvrBridgeHeapDetailsOut dout{};
        dout.heap_name_ptr = din.heap_name_ptr;
        dout.error = PVRSRV_ERR_BRIDGE;

        if (bridge_call(PVR_BRIDGE_MM, PVR_MM_HEAP_CFG_HEAP_DETAILS, &din, sizeof(din), &dout, sizeof(dout)) == 0 &&
            dout.error == PVRSRV_OK) {
            DxtHeapInfo hi{};
            hi.index = i;
            hi.name = std::string(name_buf, strnlen(name_buf, sizeof(name_buf) - 1));
            hi.base_vaddr = dout.base_vaddr;
            hi.size = dout.size;
            hi.reserved_size = dout.reserved_size;
            hi.log2_page_size = dout.log2_page_size;
            info_.heaps.push_back(hi);
        }
    }
}

bool DxtDevice::open_and_connect(const char* render_node) {
    close_device();
    fd_ = open(render_node ? render_node : "/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
    if (fd_ < 0) return false;

    if (!query_drm_version()) {
        close_device();
        return false;
    }
    if (!bridge_connect()) {
        close_device();
        return false;
    }
    query_hw_metrics();
    query_heaps();
    return true;
}

void DxtDevice::close_device() {
    if (fd_ >= 0) {
        if (connected_) {
            PvrBridgeErrorOut out{PVRSRV_ERR_BRIDGE};
            bridge_call(PVR_BRIDGE_SRVCORE, PVR_SRVCORE_DISCONNECT, nullptr, 0, &out, sizeof(out));
            connected_ = false;
        }
        close(fd_);
        fd_ = -1;
    }
}

bool DxtDevice::create_devmem_ctx(uint64_t* out_ctx) {
    if (!is_connected() || !out_ctx) return false;
    PvrBridgeDevmemCtxCreateIn in{};
    in.kernel_memory_ctx = 0;
    PvrBridgeDevmemCtxCreateOut out{};
    out.error = PVRSRV_ERR_BRIDGE;
    if (bridge_call(PVR_BRIDGE_MM, PVR_MM_DEVMEM_INT_CTX_CREATE, &in, sizeof(in), &out, sizeof(out)) != 0 ||
        out.error != PVRSRV_OK) {
        return false;
    }
    *out_ctx = out.devmem_server_ctx;
    return true;
}

void DxtDevice::destroy_devmem_ctx(uint64_t ctx) {
    if (!is_connected() || ctx == 0) return;
    PvrBridgeHandleIn in{ctx};
    PvrBridgeErrorOut out{PVRSRV_ERR_BRIDGE};
    bridge_call(PVR_BRIDGE_MM, PVR_MM_DEVMEM_INT_CTX_DESTROY, &in, sizeof(in), &out, sizeof(out));
}

bool DxtDevice::alloc_bo(uint64_t size, uint64_t flags, const char* label, DxtBo* out_bo) {
    if (!is_connected() || !out_bo || size == 0) return false;
    uint64_t aligned_size = (size + 4095ULL) & ~4095ULL;
    const char* ann = (label && label[0]) ? label : "dxt_bo";
    uint32_t mapping_idx = 0;

    PvrBridgeNewRamBackedPmrIn in{};
    in.flags = flags;
    in.size = aligned_size;
    in.mapping_table_ptr = reinterpret_cast<uint64_t>(&mapping_idx);
    in.annotation_ptr = reinterpret_cast<uint64_t>(ann);
    in.annotation_len = static_cast<uint32_t>(strlen(ann) + 1);
    in.log2_page_size = 12; // 4 KiB pages
    in.phys_chunks = 1;
    in.virt_chunks = 1;
    in.pdump_flags = 0;
    in.pid = static_cast<uint32_t>(getpid());

    PvrBridgeNewRamBackedPmrOut out{};
    out.error = PVRSRV_ERR_BRIDGE;

    int rc = bridge_call(PVR_BRIDGE_MM, PVR_MM_PHYSMEM_NEW_RAM_BACKED_PMR, &in, sizeof(in), &out, sizeof(out));
    if (rc != 0 || out.error != PVRSRV_OK || out.pmr_handle == 0) {
        fprintf(stderr, "[dxt_drm] BridgePhysmemNewRamBackedPMR failed: rc=%d errno=%d out.error=0x%x pmr=0x%llx\n",
                rc, errno, out.error, static_cast<unsigned long long>(out.pmr_handle));
        return false;
    }

    DxtBo bo{};
    bo.pmr_handle = out.pmr_handle;
    bo.size = aligned_size;

    // Export Linux DMA-BUF FD for zero-copy CPU mmap & VK_KHR_external_memory_fd / VK_EXT_map_memory_placed
    PvrBridgeHandleIn exp_in{bo.pmr_handle};
    PvrBridgeExportDmaBufOut exp_out{PVRSRV_ERR_BRIDGE, -1};
    if (bridge_call(PVR_BRIDGE_DMABUF, PVR_DMABUF_EXPORT, &exp_in, sizeof(exp_in), &exp_out, sizeof(exp_out)) == 0 &&
        exp_out.error == PVRSRV_OK && exp_out.fd >= 0) {
        bo.dmabuf_fd = exp_out.fd;
    }

    // Export DRM GEM handle
    PvrBridgeExportGemOut gem_out{PVRSRV_ERR_BRIDGE, 0};
    if (bridge_call(PVR_BRIDGE_DMABUF, PVR_DMABUF_EXPORT_GEM, &exp_in, sizeof(exp_in), &gem_out, sizeof(gem_out)) == 0 &&
        gem_out.error == PVRSRV_OK) {
        bo.gem_handle = gem_out.gem_handle;
    }

    *out_bo = bo;
    return true;
}

bool DxtDevice::map_bo(DxtBo* bo, void* fixed_addr) {
    if (!bo || bo->dmabuf_fd < 0 || bo->size == 0) return false;
    if (bo->cpu_ptr && !fixed_addr) return true;
    int mmap_flags = MAP_SHARED | (fixed_addr ? MAP_FIXED : 0);
    void* ptr = mmap(fixed_addr, static_cast<size_t>(bo->size), PROT_READ | PROT_WRITE, mmap_flags, bo->dmabuf_fd, 0);
    if (ptr == MAP_FAILED) return false;
    bo->cpu_ptr = ptr;
    bo->placed = (fixed_addr != nullptr);
    return true;
}

void DxtDevice::unmap_bo(DxtBo* bo, bool reserve_va) {
    if (!bo || !bo->cpu_ptr) return;
    if (reserve_va) {
        mmap(bo->cpu_ptr, static_cast<size_t>(bo->size), PROT_NONE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    } else {
        munmap(bo->cpu_ptr, static_cast<size_t>(bo->size));
    }
    bo->cpu_ptr = nullptr;
    bo->placed = false;
}

void DxtDevice::free_bo(DxtBo* bo) {
    if (!bo) return;
    if (bo->cpu_ptr) {
        unmap_bo(bo, false);
    }
    if (bo->dmabuf_fd >= 0) {
        close(bo->dmabuf_fd);
        bo->dmabuf_fd = -1;
    }
    if (bo->gem_handle != 0 && fd_ >= 0) {
        pvr_drm_gem_close gc{bo->gem_handle, 0};
        ioctl(fd_, PVR_DRM_IOCTL_GEM_CLOSE, &gc);
        bo->gem_handle = 0;
    }
    if (bo->pmr_handle != 0 && is_connected()) {
        PvrBridgeHandleIn in{bo->pmr_handle};
        PvrBridgeErrorOut out{PVRSRV_ERR_BRIDGE};
        bridge_call(PVR_BRIDGE_MM, PVR_MM_PMR_UNREF_PMR, &in, sizeof(in), &out, sizeof(out));
        bo->pmr_handle = 0;
    }
    bo->size = 0;
}

} // namespace dxt
