#pragma once

#include "pvr_uapi.h"

#include <stdint.h>
#include <string>
#include <vector>

namespace dxt {

struct DxtHeapInfo {
    uint32_t index = 0;
    std::string name;
    uint64_t base_vaddr = 0;
    uint64_t size = 0;
    uint64_t reserved_size = 0;
    uint32_t log2_page_size = 12;
};

struct DxtHardwareInfo {
    std::string drm_driver_name;
    std::string drm_driver_desc;
    int drm_major = 0;
    int drm_minor = 0;
    int drm_patch = 0;

    uint64_t bvnc = 0;
    uint16_t bvnc_b = 0;
    uint16_t bvnc_v = 0;
    uint16_t bvnc_n = 0;
    uint16_t bvnc_c = 0;
    uint32_t capability_flags = 0;
    uint8_t kernel_arch = 0;

    uint32_t dev_clock_hz = 0;
    uint32_t max_clock_hz = 0;
    uint32_t slc_size_bytes = 0;
    uint32_t usc_timer_hz = 0;
    uint32_t device_status = 0;

    std::vector<DxtHeapInfo> heaps;
};

struct DxtBo {
    uint64_t pmr_handle = 0;
    uint64_t size = 0;
    int dmabuf_fd = -1;
    uint32_t gem_handle = 0;
    void* cpu_ptr = nullptr;
    bool placed = false;
};

// Direct Linux DRM (/dev/dri/renderD128) + pvrsrvkm bridge client.
// Zero dependency on vulkan.powervr.so or libsrv_um.so.
class DxtDevice {
public:
    DxtDevice() = default;
    ~DxtDevice();

    DxtDevice(const DxtDevice&) = delete;
    DxtDevice& operator=(const DxtDevice&) = delete;

    bool open_and_connect(const char* render_node = "/dev/dri/renderD128");
    void close_device();

    bool is_connected() const { return fd_ >= 0 && connected_; }
    int fd() const { return fd_; }
    const DxtHardwareInfo& info() const { return info_; }

    int bridge_call(uint32_t group_id, uint32_t func_id,
                    const void* in_data, uint32_t in_size,
                    void* out_data, uint32_t out_size) const;

    bool create_devmem_ctx(uint64_t* out_ctx);
    void destroy_devmem_ctx(uint64_t ctx);

    bool alloc_bo(uint64_t size, uint64_t flags, const char* label, DxtBo* out_bo);
    bool map_bo(DxtBo* bo, void* fixed_addr = nullptr);
    void unmap_bo(DxtBo* bo, bool reserve_va = false);
    void free_bo(DxtBo* bo);

private:
    bool query_drm_version();
    bool bridge_connect();
    void query_hw_metrics();
    void query_heaps();

    int fd_ = -1;
    bool connected_ = false;
    DxtHardwareInfo info_{};
};

} // namespace dxt
