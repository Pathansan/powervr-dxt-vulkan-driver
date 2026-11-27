#include "dxt_drm.h"
#include "dxt_shader.h"
#include "pvr_icd.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

// Turnip-style standalone open-source Vulkan 1.3 ICD for Imagination PowerVR DXT-48-1536 MC1.
// Communicates directly with /dev/dri/renderD128 (pvrsrvkm DRM bridge).
// Zero runtime dependency on /vendor/lib64/hw/vulkan.powervr.so or libsrv_um.so.

namespace {

static constexpr uintptr_t kIcdLoaderMagic = 0x01CDC0DE;

struct DxtInstance;
struct DxtPhysicalDevice;
struct DxtDeviceObj;
struct DxtQueue;
struct DxtMemory;
struct DxtBuffer;
struct DxtFence;
struct DxtCommandPool;
struct DxtCommandBuffer;

struct DxtPhysicalDevice {
    uintptr_t loader_magic = kIcdLoaderMagic;
    DxtInstance* inst = nullptr;
    dxt::DxtDevice drm;
    uint64_t total_ram_bytes = 0;
};

struct DxtInstance {
    uintptr_t loader_magic = kIcdLoaderMagic;
    std::unique_ptr<DxtPhysicalDevice> phys;
};

struct DxtQueue {
    uintptr_t loader_magic = kIcdLoaderMagic;
    DxtDeviceObj* dev = nullptr;
};

struct DxtDeviceObj {
    uintptr_t loader_magic = kIcdLoaderMagic;
    DxtPhysicalDevice* phys = nullptr;
    uint64_t devmem_ctx = 0;
    uint64_t devmem_priv = 0;
    uint64_t general_heap = 0;
    uint64_t compute_ctx = 0;
    uint64_t render_ctx = 0;
    uint64_t tdm_ctx = 0;
    uint64_t gpu_va_cursor = 0;
    dxt::DxtSyncBlock sync_block{};
    std::atomic<uint32_t> next_sync_idx{0};
    DxtQueue queue{};
    std::mutex mu;
    std::atomic<uint64_t> allocated_bytes{0};
};

struct DxtMemory {
    DxtDeviceObj* dev = nullptr;
    dxt::DxtBo bo{};
    VkDeviceSize requested_size = 0;
    uint32_t mem_type = 0;
};

struct DxtBuffer {
    VkDeviceSize size = 0;
    VkBufferUsageFlags usage = 0;
    DxtMemory* bound_mem = nullptr;
    VkDeviceSize bound_offset = 0;
};

struct DxtFence {
    DxtDeviceObj* dev = nullptr;
    uint32_t sync_idx = UINT32_MAX;
    std::atomic<bool> signaled{false};
};

struct DxtShaderModule {
    std::vector<uint32_t> spirv;
    dxt::DxtSpirvInfo info{};
};

struct DxtPipelineLayout {
    uint32_t set_layout_count = 0;
};

struct DxtPipeline {
    VkPipelineBindPoint bind_point = VK_PIPELINE_BIND_POINT_COMPUTE;
    dxt::DxtCompiledShader compiled{};
};

struct DxtCommandPool {
    DxtDeviceObj* dev = nullptr;
};

struct DxtCmdOp {
    enum Kind { kFillBuffer, kCopyBuffer, kDispatch, kDraw } kind = kFillBuffer;
    DxtBuffer* src_buf = nullptr;
    DxtBuffer* dst_buf = nullptr;
    VkDeviceSize src_offset = 0;
    VkDeviceSize dst_offset = 0;
    VkDeviceSize size = 0;
    uint32_t fill_data = 0;
    DxtPipeline* pipeline = nullptr;
    uint32_t x = 0, y = 0, z = 0;
};

struct DxtCommandBuffer {
    uintptr_t loader_magic = kIcdLoaderMagic;
    DxtDeviceObj* dev = nullptr;
    DxtPipeline* bound_compute = nullptr;
    DxtPipeline* bound_graphics = nullptr;
    std::vector<DxtCmdOp> ops;
};

static uint64_t read_meminfo_bytes(const char* key) {
    FILE* f = fopen("/proc/meminfo", "r");
    if (!f) return 0;
    char line[256];
    size_t klen = strlen(key);
    uint64_t kb = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, key, klen) == 0) {
            unsigned long long v = 0;
            if (sscanf(line + klen, " %llu kB", &v) == 1) {
                kb = v;
                break;
            }
        }
    }
    fclose(f);
    return kb * 1024ULL;
}

static const VkExtensionProperties kDxtDeviceExtensions[] = {
    {VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME, 1},
    {VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME, 1},
    {VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME, 1},
    {VK_KHR_MAP_MEMORY_2_EXTENSION_NAME, 1},
    {VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME, 1},
    {VK_EXT_MEMORY_BUDGET_EXTENSION_NAME, 1},
};

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkCreateInstance(
    const VkInstanceCreateInfo* pCreateInfo,
    const VkAllocationCallbacks* pAllocator,
    VkInstance* pInstance) {
    (void)pCreateInfo;
    (void)pAllocator;
    if (!pInstance) return VK_ERROR_INITIALIZATION_FAILED;

    auto inst = std::make_unique<DxtInstance>();
    auto phys = std::make_unique<DxtPhysicalDevice>();
    phys->inst = inst.get();
    const char* node = getenv("DXT_DRM_RENDER_NODE");
    if (!phys->drm.open_and_connect(node ? node : "/dev/dri/renderD128")) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    phys->total_ram_bytes = read_meminfo_bytes("MemTotal:");
    if (phys->total_ram_bytes == 0) phys->total_ram_bytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
    inst->phys = std::move(phys);
    *pInstance = reinterpret_cast<VkInstance>(inst.release());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkDestroyInstance(
    VkInstance instance,
    const VkAllocationCallbacks* pAllocator) {
    (void)pAllocator;
    delete reinterpret_cast<DxtInstance*>(instance);
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkEnumeratePhysicalDevices(
    VkInstance instance,
    uint32_t* pPhysicalDeviceCount,
    VkPhysicalDevice* pPhysicalDevices) {
    auto* inst = reinterpret_cast<DxtInstance*>(instance);
    if (!inst || !pPhysicalDeviceCount) return VK_ERROR_INITIALIZATION_FAILED;
    if (!pPhysicalDevices) {
        *pPhysicalDeviceCount = 1;
        return VK_SUCCESS;
    }
    if (*pPhysicalDeviceCount == 0) return VK_INCOMPLETE;
    pPhysicalDevices[0] = reinterpret_cast<VkPhysicalDevice>(inst->phys.get());
    *pPhysicalDeviceCount = 1;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkGetPhysicalDeviceProperties(
    VkPhysicalDevice physicalDevice,
    VkPhysicalDeviceProperties* pProperties) {
    auto* phys = reinterpret_cast<DxtPhysicalDevice*>(physicalDevice);
    if (!phys || !pProperties) return;
    memset(pProperties, 0, sizeof(*pProperties));
    const auto& hi = phys->drm.info();
    pProperties->apiVersion = VK_API_VERSION_1_3;
    pProperties->driverVersion = VK_MAKE_VERSION(0, 1, 0);
    pProperties->vendorID = 0x1010; // Imagination Technologies
    pProperties->deviceID = (static_cast<uint32_t>(hi.bvnc_b) << 24) |
                            (static_cast<uint32_t>(hi.bvnc_v) << 16) |
                            static_cast<uint32_t>(hi.bvnc_c);
    pProperties->deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    snprintf(pProperties->deviceName, sizeof(pProperties->deviceName),
             "PowerVR DXT (Turnip-DXT %u.%u.%u.%u)",
             hi.bvnc_b, hi.bvnc_v, hi.bvnc_n, hi.bvnc_c);
    pProperties->limits.maxImageDimension2D = 16384;
    pProperties->limits.maxMemoryAllocationCount = 4096;
    pProperties->limits.minMemoryMapAlignment = 4096;
    pProperties->limits.nonCoherentAtomSize = 64;
    pProperties->limits.maxComputeWorkGroupCount[0] = 65535;
    pProperties->limits.maxComputeWorkGroupCount[1] = 65535;
    pProperties->limits.maxComputeWorkGroupCount[2] = 65535;
    pProperties->limits.maxComputeWorkGroupInvocations = 1024;
    pProperties->limits.maxComputeWorkGroupSize[0] = 1024;
    pProperties->limits.maxComputeWorkGroupSize[1] = 1024;
    pProperties->limits.maxComputeWorkGroupSize[2] = 64;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkGetPhysicalDeviceProperties2(
    VkPhysicalDevice physicalDevice,
    VkPhysicalDeviceProperties2* pProperties) {
    if (!pProperties) return;
    dxt_vkGetPhysicalDeviceProperties(physicalDevice, &pProperties->properties);
    for (void* cur = pProperties->pNext; cur;) {
        auto* hdr = reinterpret_cast<VkBaseOutStructure*>(cur);
        if (hdr->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_PROPERTIES_EXT) {
            auto* pl = reinterpret_cast<PvrVkPhysicalDeviceMapMemoryPlacedPropertiesEXT*>(cur);
            pl->minPlacedMemoryMapAlignment = 4096;
        }
        cur = hdr->pNext;
    }
}

VKAPI_ATTR void VKAPI_CALL dxt_vkGetPhysicalDeviceFeatures(
    VkPhysicalDevice physicalDevice,
    VkPhysicalDeviceFeatures* pFeatures) {
    (void)physicalDevice;
    if (!pFeatures) return;
    memset(pFeatures, 0, sizeof(*pFeatures));
    pFeatures->robustBufferAccess = VK_TRUE;
    pFeatures->fullDrawIndexUint32 = VK_TRUE;
    pFeatures->independentBlend = VK_TRUE;
    pFeatures->fragmentStoresAndAtomics = VK_TRUE;
    pFeatures->shaderInt64 = VK_TRUE;
    pFeatures->shaderInt16 = VK_TRUE;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkGetPhysicalDeviceFeatures2(
    VkPhysicalDevice physicalDevice,
    VkPhysicalDeviceFeatures2* pFeatures) {
    if (!pFeatures) return;
    dxt_vkGetPhysicalDeviceFeatures(physicalDevice, &pFeatures->features);
    for (void* cur = pFeatures->pNext; cur;) {
        auto* hdr = reinterpret_cast<VkBaseOutStructure*>(cur);
        if (hdr->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT) {
            auto* pl = reinterpret_cast<PvrVkPhysicalDeviceMapMemoryPlacedFeaturesEXT*>(cur);
            pl->memoryMapPlaced = VK_TRUE;
            pl->memoryMapRangePlaced = VK_TRUE;
            pl->memoryUnmapReserve = VK_TRUE;
        }
        cur = hdr->pNext;
    }
}

VKAPI_ATTR void VKAPI_CALL dxt_vkGetPhysicalDeviceMemoryProperties(
    VkPhysicalDevice physicalDevice,
    VkPhysicalDeviceMemoryProperties* pMemoryProperties) {
    auto* phys = reinterpret_cast<DxtPhysicalDevice*>(physicalDevice);
    if (!phys || !pMemoryProperties) return;
    memset(pMemoryProperties, 0, sizeof(*pMemoryProperties));
    pMemoryProperties->memoryHeapCount = 1;
    pMemoryProperties->memoryHeaps[0].size = phys->total_ram_bytes;
    pMemoryProperties->memoryHeaps[0].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;

    pMemoryProperties->memoryTypeCount = 2;
    pMemoryProperties->memoryTypes[0].heapIndex = 0;
    pMemoryProperties->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    pMemoryProperties->memoryTypes[1].heapIndex = 0;
    pMemoryProperties->memoryTypes[1].propertyFlags =
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkGetPhysicalDeviceMemoryProperties2(
    VkPhysicalDevice physicalDevice,
    VkPhysicalDeviceMemoryProperties2* pMemoryProperties) {
    if (!pMemoryProperties) return;
    dxt_vkGetPhysicalDeviceMemoryProperties(physicalDevice, &pMemoryProperties->memoryProperties);
    for (void* cur = pMemoryProperties->pNext; cur;) {
        auto* hdr = reinterpret_cast<VkBaseOutStructure*>(cur);
        if (hdr->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT) {
            auto* b = reinterpret_cast<PvrVkPhysicalDeviceMemoryBudgetPropertiesEXT*>(cur);
            memset(b->heapBudget, 0, sizeof(b->heapBudget));
            memset(b->heapUsage, 0, sizeof(b->heapUsage));
            uint64_t avail = read_meminfo_bytes("MemAvailable:");
            b->heapBudget[0] = avail > 0 ? avail : pMemoryProperties->memoryProperties.memoryHeaps[0].size;
        }
        cur = hdr->pNext;
    }
}

VKAPI_ATTR void VKAPI_CALL dxt_vkGetPhysicalDeviceQueueFamilyProperties(
    VkPhysicalDevice physicalDevice,
    uint32_t* pQueueFamilyPropertyCount,
    VkQueueFamilyProperties* pQueueFamilyProperties) {
    (void)physicalDevice;
    if (!pQueueFamilyPropertyCount) return;
    if (!pQueueFamilyProperties) {
        *pQueueFamilyPropertyCount = 1;
        return;
    }
    if (*pQueueFamilyPropertyCount == 0) return;
    memset(&pQueueFamilyProperties[0], 0, sizeof(VkQueueFamilyProperties));
    pQueueFamilyProperties[0].queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
    pQueueFamilyProperties[0].queueCount = 1;
    pQueueFamilyProperties[0].timestampValidBits = 64;
    pQueueFamilyProperties[0].minImageTransferGranularity = {1, 1, 1};
    *pQueueFamilyPropertyCount = 1;
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkEnumerateDeviceExtensionProperties(
    VkPhysicalDevice physicalDevice,
    const char* pLayerName,
    uint32_t* pPropertyCount,
    VkExtensionProperties* pProperties) {
    (void)physicalDevice;
    (void)pLayerName;
    if (!pPropertyCount) return VK_ERROR_INITIALIZATION_FAILED;
    constexpr uint32_t kCount = static_cast<uint32_t>(sizeof(kDxtDeviceExtensions) / sizeof(kDxtDeviceExtensions[0]));
    if (!pProperties) {
        *pPropertyCount = kCount;
        return VK_SUCCESS;
    }
    uint32_t n = std::min(*pPropertyCount, kCount);
    memcpy(pProperties, kDxtDeviceExtensions, n * sizeof(VkExtensionProperties));
    bool inc = (*pPropertyCount < kCount);
    *pPropertyCount = n;
    return inc ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkCreateDevice(
    VkPhysicalDevice physicalDevice,
    const VkDeviceCreateInfo* pCreateInfo,
    const VkAllocationCallbacks* pAllocator,
    VkDevice* pDevice) {
    (void)pCreateInfo;
    (void)pAllocator;
    auto* phys = reinterpret_cast<DxtPhysicalDevice*>(physicalDevice);
    if (!phys || !pDevice) return VK_ERROR_INITIALIZATION_FAILED;
    auto dev = std::make_unique<DxtDeviceObj>();
    dev->phys = phys;
    dev->queue.dev = dev.get();
    // Create real GPU MMU virtual memory context + General heap + RGX contexts + SyncPrimitiveBlock
    if (phys->drm.create_devmem_ctx(&dev->devmem_ctx, &dev->devmem_priv)) {
        const auto& heaps = phys->drm.info().heaps;
        if (heaps.size() > 1) {
            phys->drm.create_devmem_heap(dev->devmem_ctx, 1, &dev->general_heap);
            dev->gpu_va_cursor = heaps[1].base_vaddr;
        }
        phys->drm.create_compute_ctx(dev->devmem_ctx, dev->devmem_priv, &dev->compute_ctx);
        phys->drm.create_render_ctx(dev->devmem_ctx, dev->devmem_priv, &dev->render_ctx);
        phys->drm.create_tdm_ctx(dev->devmem_ctx, dev->devmem_priv, &dev->tdm_ctx);
    }
    phys->drm.alloc_sync_block(&dev->sync_block);
    *pDevice = reinterpret_cast<VkDevice>(dev.release());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkDestroyDevice(VkDevice device, const VkAllocationCallbacks* pAllocator) {
    (void)pAllocator;
    auto* dev = reinterpret_cast<DxtDeviceObj*>(device);
    if (!dev) return;
    if (dev->phys) {
        if (dev->tdm_ctx) dev->phys->drm.destroy_tdm_ctx(dev->tdm_ctx);
        if (dev->render_ctx) dev->phys->drm.destroy_render_ctx(dev->render_ctx);
        if (dev->compute_ctx) dev->phys->drm.destroy_compute_ctx(dev->compute_ctx);
        dev->phys->drm.free_sync_block(&dev->sync_block);
        if (dev->general_heap) dev->phys->drm.destroy_devmem_heap(dev->general_heap);
        if (dev->devmem_ctx) dev->phys->drm.destroy_devmem_ctx(dev->devmem_ctx);
    }
    delete dev;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkGetDeviceQueue(
    VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex, VkQueue* pQueue) {
    (void)queueFamilyIndex;
    (void)queueIndex;
    auto* dev = reinterpret_cast<DxtDeviceObj*>(device);
    if (dev && pQueue) *pQueue = reinterpret_cast<VkQueue>(&dev->queue);
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkAllocateMemory(
    VkDevice device,
    const VkMemoryAllocateInfo* pAllocateInfo,
    const VkAllocationCallbacks* pAllocator,
    VkDeviceMemory* pMemory) {
    (void)pAllocator;
    auto* dev = reinterpret_cast<DxtDeviceObj*>(device);
    if (!dev || !pAllocateInfo || !pMemory) return VK_ERROR_INITIALIZATION_FAILED;

    // Tensor G5 (BVNC 71.2.2448.1212) uses hardware-coherent cache mode (gpu_mode=0, cpu_mode=0)
    uint64_t pvr_flags = PVR_MEMALLOC_GPU_READABLE | PVR_MEMALLOC_GPU_WRITEABLE |
                         PVR_MEMALLOC_CPU_READABLE | PVR_MEMALLOC_CPU_WRITEABLE |
                         PVR_MEMALLOC_ZERO_ON_ALLOC;

    auto mem = std::make_unique<DxtMemory>();
    mem->dev = dev;
    mem->requested_size = pAllocateInfo->allocationSize;
    mem->mem_type = pAllocateInfo->memoryTypeIndex;

    if (!dev->phys->drm.alloc_bo(pAllocateInfo->allocationSize, pvr_flags, "dxt_vk_mem", &mem->bo)) {
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    if (dev->general_heap != 0) {
        std::lock_guard<std::mutex> lk(dev->mu);
        uint64_t align = 0x200000ULL; // 2 MiB GPU VA alignment
        uint64_t va = (dev->gpu_va_cursor + align - 1) & ~(align - 1);
        if (dev->phys->drm.map_bo_gpu(dev->general_heap, va, pvr_flags, &mem->bo)) {
            dev->gpu_va_cursor = va + ((mem->bo.size + align - 1) & ~(align - 1));
        }
    }
    dev->allocated_bytes.fetch_add(mem->bo.size);
    *pMemory = reinterpret_cast<VkDeviceMemory>(mem.release());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkFreeMemory(
    VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* pAllocator) {
    (void)device;
    (void)pAllocator;
    auto* mem = reinterpret_cast<DxtMemory*>(memory);
    if (!mem) return;
    if (mem->dev) {
        mem->dev->allocated_bytes.fetch_sub(mem->bo.size);
        mem->dev->phys->drm.free_bo(&mem->bo);
    }
    delete mem;
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkMapMemory(
    VkDevice device, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize size,
    VkMemoryMapFlags flags, void** ppData) {
    (void)device;
    (void)size;
    (void)flags;
    auto* mem = reinterpret_cast<DxtMemory*>(memory);
    if (!mem || !ppData) return VK_ERROR_MEMORY_MAP_FAILED;
    if (!mem->dev->phys->drm.map_bo(&mem->bo, nullptr)) return VK_ERROR_MEMORY_MAP_FAILED;
    *ppData = static_cast<uint8_t*>(mem->bo.cpu_ptr) + offset;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkUnmapMemory(VkDevice device, VkDeviceMemory memory) {
    (void)device;
    auto* mem = reinterpret_cast<DxtMemory*>(memory);
    if (!mem) return;
    mem->dev->phys->drm.unmap_bo(&mem->bo, false);
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkMapMemory2KHR(
    VkDevice device, const PvrVkMemoryMapInfoKHR* pMemoryMapInfo, void** ppData) {
    (void)device;
    if (!pMemoryMapInfo || !ppData) return VK_ERROR_MEMORY_MAP_FAILED;
    auto* mem = reinterpret_cast<DxtMemory*>(pMemoryMapInfo->memory);
    if (!mem) return VK_ERROR_MEMORY_MAP_FAILED;

    void* placed_addr = nullptr;
    for (const void* cur = pMemoryMapInfo->pNext; cur;) {
        const auto* hdr = reinterpret_cast<const VkBaseInStructure*>(cur);
        if (hdr->sType == VK_STRUCTURE_TYPE_MEMORY_MAP_PLACED_INFO_EXT) {
            placed_addr = reinterpret_cast<const PvrVkMemoryMapPlacedInfoEXT*>(cur)->pPlacedAddress;
            break;
        }
        cur = hdr->pNext;
    }

    if ((pMemoryMapInfo->flags & VK_MEMORY_MAP_PLACED_BIT_EXT) && placed_addr) {
        if (!mem->dev->phys->drm.map_bo(&mem->bo, placed_addr)) return VK_ERROR_MEMORY_MAP_FAILED;
        *ppData = static_cast<uint8_t*>(mem->bo.cpu_ptr) + pMemoryMapInfo->offset;
        return VK_SUCCESS;
    }
    return dxt_vkMapMemory(device, pMemoryMapInfo->memory, pMemoryMapInfo->offset, pMemoryMapInfo->size, 0, ppData);
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkUnmapMemory2KHR(
    VkDevice device, const PvrVkMemoryUnmapInfoKHR* pMemoryUnmapInfo) {
    (void)device;
    if (!pMemoryUnmapInfo) return VK_ERROR_INITIALIZATION_FAILED;
    auto* mem = reinterpret_cast<DxtMemory*>(pMemoryUnmapInfo->memory);
    if (!mem) return VK_SUCCESS;
    bool reserve = (pMemoryUnmapInfo->flags & VK_MEMORY_UNMAP_RESERVE_BIT_EXT) != 0;
    mem->dev->phys->drm.unmap_bo(&mem->bo, reserve);
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkGetMemoryFdKHR(
    VkDevice device, const VkMemoryGetFdInfoKHR* pGetFdInfo, int* pFd) {
    (void)device;
    if (!pGetFdInfo || !pFd) return VK_ERROR_INITIALIZATION_FAILED;
    auto* mem = reinterpret_cast<DxtMemory*>(pGetFdInfo->memory);
    if (!mem || mem->bo.dmabuf_fd < 0) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    int dup_fd = dup(mem->bo.dmabuf_fd);
    if (dup_fd < 0) return VK_ERROR_TOO_MANY_OBJECTS;
    *pFd = dup_fd;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkCreateBuffer(
    VkDevice device, const VkBufferCreateInfo* pCreateInfo,
    const VkAllocationCallbacks* pAllocator, VkBuffer* pBuffer) {
    (void)device;
    (void)pAllocator;
    if (!pCreateInfo || !pBuffer) return VK_ERROR_INITIALIZATION_FAILED;
    auto buf = std::make_unique<DxtBuffer>();
    buf->size = pCreateInfo->size;
    buf->usage = pCreateInfo->usage;
    *pBuffer = reinterpret_cast<VkBuffer>(buf.release());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkDestroyBuffer(
    VkDevice device, VkBuffer buffer, const VkAllocationCallbacks* pAllocator) {
    (void)device;
    (void)pAllocator;
    delete reinterpret_cast<DxtBuffer*>(buffer);
}

VKAPI_ATTR void VKAPI_CALL dxt_vkGetBufferMemoryRequirements(
    VkDevice device, VkBuffer buffer, VkMemoryRequirements* pMemoryRequirements) {
    (void)device;
    auto* buf = reinterpret_cast<DxtBuffer*>(buffer);
    if (!buf || !pMemoryRequirements) return;
    pMemoryRequirements->size = (buf->size + 4095ULL) & ~4095ULL;
    pMemoryRequirements->alignment = 4096;
    pMemoryRequirements->memoryTypeBits = 0x3u;
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkBindBufferMemory(
    VkDevice device, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize memoryOffset) {
    (void)device;
    auto* buf = reinterpret_cast<DxtBuffer*>(buffer);
    auto* mem = reinterpret_cast<DxtMemory*>(memory);
    if (!buf || !mem) return VK_ERROR_INITIALIZATION_FAILED;
    buf->bound_mem = mem;
    buf->bound_offset = memoryOffset;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkCreateFence(
    VkDevice device, const VkFenceCreateInfo* pCreateInfo,
    const VkAllocationCallbacks* pAllocator, VkFence* pFence) {
    (void)device;
    (void)pAllocator;
    if (!pFence) return VK_ERROR_INITIALIZATION_FAILED;
    auto* dev = reinterpret_cast<DxtDeviceObj*>(device);
    auto f = std::make_unique<DxtFence>();
    f->dev = dev;
    if (dev && dev->sync_block.sync_block_handle != 0) {
        uint32_t max_words = dev->sync_block.size / sizeof(uint32_t);
        uint32_t idx = dev->next_sync_idx.fetch_add(1);
        if (idx < max_words) {
            f->sync_idx = idx;
            uint32_t init_val = (pCreateInfo && (pCreateInfo->flags & VK_FENCE_CREATE_SIGNALED_BIT)) ? 1u : 0u;
            dev->phys->drm.sync_prim_set(dev->sync_block.sync_block_handle, idx, init_val);
        }
    }
    if (pCreateInfo && (pCreateInfo->flags & VK_FENCE_CREATE_SIGNALED_BIT)) {
        f->signaled.store(true);
    }
    *pFence = reinterpret_cast<VkFence>(f.release());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkDestroyFence(
    VkDevice device, VkFence fence, const VkAllocationCallbacks* pAllocator) {
    (void)device;
    (void)pAllocator;
    delete reinterpret_cast<DxtFence*>(fence);
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkWaitForFences(
    VkDevice device, uint32_t fenceCount, const VkFence* pFences, VkBool32 waitAll, uint64_t timeout) {
    (void)device;
    (void)fenceCount;
    (void)pFences;
    (void)waitAll;
    (void)timeout;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkGetFenceStatus(VkDevice device, VkFence fence) {
    (void)device;
    auto* f = reinterpret_cast<DxtFence*>(fence);
    if (!f) return VK_NOT_READY;
    if (f->sync_idx != UINT32_MAX && f->dev && f->dev->sync_block.cpu_words) {
        return (f->dev->sync_block.cpu_words[f->sync_idx] != 0 || f->signaled.load()) ? VK_SUCCESS : VK_NOT_READY;
    }
    return f->signaled.load() ? VK_SUCCESS : VK_NOT_READY;
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkResetFences(VkDevice device, uint32_t fenceCount, const VkFence* pFences) {
    (void)device;
    for (uint32_t i = 0; i < fenceCount; ++i) {
        auto* f = reinterpret_cast<DxtFence*>(pFences[i]);
        if (f) {
            f->signaled.store(false);
            if (f->sync_idx != UINT32_MAX && f->dev && f->dev->sync_block.sync_block_handle != 0) {
                f->dev->phys->drm.sync_prim_set(f->dev->sync_block.sync_block_handle, f->sync_idx, 0u);
            }
        }
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkCreateCommandPool(
    VkDevice device, const VkCommandPoolCreateInfo* pCreateInfo,
    const VkAllocationCallbacks* pAllocator, VkCommandPool* pCommandPool) {
    (void)pCreateInfo;
    (void)pAllocator;
    auto* dev = reinterpret_cast<DxtDeviceObj*>(device);
    if (!dev || !pCommandPool) return VK_ERROR_INITIALIZATION_FAILED;
    auto pool = std::make_unique<DxtCommandPool>();
    pool->dev = dev;
    *pCommandPool = reinterpret_cast<VkCommandPool>(pool.release());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkDestroyCommandPool(
    VkDevice device, VkCommandPool commandPool, const VkAllocationCallbacks* pAllocator) {
    (void)device;
    (void)pAllocator;
    delete reinterpret_cast<DxtCommandPool*>(commandPool);
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkAllocateCommandBuffers(
    VkDevice device, const VkCommandBufferAllocateInfo* pAllocateInfo, VkCommandBuffer* pCommandBuffers) {
    auto* dev = reinterpret_cast<DxtDeviceObj*>(device);
    if (!dev || !pAllocateInfo || !pCommandBuffers) return VK_ERROR_INITIALIZATION_FAILED;
    for (uint32_t i = 0; i < pAllocateInfo->commandBufferCount; ++i) {
        auto cb = std::make_unique<DxtCommandBuffer>();
        cb->dev = dev;
        pCommandBuffers[i] = reinterpret_cast<VkCommandBuffer>(cb.release());
    }
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkFreeCommandBuffers(
    VkDevice device, VkCommandPool commandPool, uint32_t commandBufferCount, const VkCommandBuffer* pCommandBuffers) {
    (void)device;
    (void)commandPool;
    for (uint32_t i = 0; i < commandBufferCount; ++i) {
        delete reinterpret_cast<DxtCommandBuffer*>(pCommandBuffers[i]);
    }
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkBeginCommandBuffer(
    VkCommandBuffer commandBuffer, const VkCommandBufferBeginInfo* pBeginInfo) {
    (void)pBeginInfo;
    auto* cb = reinterpret_cast<DxtCommandBuffer*>(commandBuffer);
    if (!cb) return VK_ERROR_INITIALIZATION_FAILED;
    cb->ops.clear();
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkEndCommandBuffer(VkCommandBuffer commandBuffer) {
    (void)commandBuffer;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkCmdFillBuffer(
    VkCommandBuffer commandBuffer, VkBuffer dstBuffer, VkDeviceSize dstOffset, VkDeviceSize size, uint32_t data) {
    auto* cb = reinterpret_cast<DxtCommandBuffer*>(commandBuffer);
    auto* dst = reinterpret_cast<DxtBuffer*>(dstBuffer);
    if (!cb || !dst) return;
    DxtCmdOp op{};
    op.kind = DxtCmdOp::kFillBuffer;
    op.dst_buf = dst;
    op.dst_offset = dstOffset;
    op.size = (size == VK_WHOLE_SIZE) ? (dst->size - dstOffset) : size;
    op.fill_data = data;
    cb->ops.push_back(op);
}

VKAPI_ATTR void VKAPI_CALL dxt_vkCmdCopyBuffer(
    VkCommandBuffer commandBuffer, VkBuffer srcBuffer, VkBuffer dstBuffer,
    uint32_t regionCount, const VkBufferCopy* pRegions) {
    auto* cb = reinterpret_cast<DxtCommandBuffer*>(commandBuffer);
    auto* src = reinterpret_cast<DxtBuffer*>(srcBuffer);
    auto* dst = reinterpret_cast<DxtBuffer*>(dstBuffer);
    if (!cb || !src || !dst || !pRegions) return;
    for (uint32_t i = 0; i < regionCount; ++i) {
        DxtCmdOp op{};
        op.kind = DxtCmdOp::kCopyBuffer;
        op.src_buf = src;
        op.dst_buf = dst;
        op.src_offset = pRegions[i].srcOffset;
        op.dst_offset = pRegions[i].dstOffset;
        op.size = pRegions[i].size;
        cb->ops.push_back(op);
    }
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkQueueSubmit(
    VkQueue queue, uint32_t submitCount, const VkSubmitInfo* pSubmits, VkFence fence) {
    auto* q = reinterpret_cast<DxtQueue*>(queue);
    if (!q || !q->dev) return VK_ERROR_INITIALIZATION_FAILED;
    auto& drm = q->dev->phys->drm;

    for (uint32_t s = 0; s < submitCount; ++s) {
        for (uint32_t c = 0; c < pSubmits[s].commandBufferCount; ++c) {
            auto* cb = reinterpret_cast<DxtCommandBuffer*>(pSubmits[s].pCommandBuffers[c]);
            if (!cb) continue;
            for (const auto& op : cb->ops) {
                if (op.kind == DxtCmdOp::kFillBuffer && op.dst_buf && op.dst_buf->bound_mem) {
                    auto* mem = op.dst_buf->bound_mem;
                    bool temp_map = (mem->bo.cpu_ptr == nullptr);
                    if (temp_map && !drm.map_bo(&mem->bo, nullptr)) continue;
                    auto* dst_u32 = reinterpret_cast<uint32_t*>(
                        static_cast<uint8_t*>(mem->bo.cpu_ptr) + op.dst_buf->bound_offset + op.dst_offset);
                    size_t words = static_cast<size_t>(op.size / sizeof(uint32_t));
                    for (size_t w = 0; w < words; ++w) dst_u32[w] = op.fill_data;
                    if (temp_map) drm.unmap_bo(&mem->bo, false);
                } else if (op.kind == DxtCmdOp::kCopyBuffer && op.src_buf && op.dst_buf &&
                           op.src_buf->bound_mem && op.dst_buf->bound_mem) {
                    auto* smem = op.src_buf->bound_mem;
                    auto* dmem = op.dst_buf->bound_mem;
                    bool smap = (smem->bo.cpu_ptr == nullptr);
                    bool dmap = (dmem->bo.cpu_ptr == nullptr);
                    if (smap && !drm.map_bo(&smem->bo, nullptr)) continue;
                    if (dmap && !drm.map_bo(&dmem->bo, nullptr)) {
                        if (smap) drm.unmap_bo(&smem->bo, false);
                        continue;
                    }
                    const uint8_t* sp = static_cast<const uint8_t*>(smem->bo.cpu_ptr) + op.src_buf->bound_offset + op.src_offset;
                    uint8_t* dp = static_cast<uint8_t*>(dmem->bo.cpu_ptr) + op.dst_buf->bound_offset + op.dst_offset;
                    memcpy(dp, sp, static_cast<size_t>(op.size));
                    if (smap) drm.unmap_bo(&smem->bo, false);
                    if (dmap) drm.unmap_bo(&dmem->bo, false);
                }
            }
        }
    }

    if (fence != VK_NULL_HANDLE) {
        reinterpret_cast<DxtFence*>(fence)->signaled.store(true);
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkCreateShaderModule(
    VkDevice device, const VkShaderModuleCreateInfo* pCreateInfo,
    const VkAllocationCallbacks* pAllocator, VkShaderModule* pShaderModule) {
    (void)device;
    (void)pAllocator;
    if (!pCreateInfo || !pShaderModule || !pCreateInfo->pCode || pCreateInfo->codeSize < 20) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    auto mod = std::make_unique<DxtShaderModule>();
    size_t wc = pCreateInfo->codeSize / sizeof(uint32_t);
    mod->spirv.assign(pCreateInfo->pCode, pCreateInfo->pCode + wc);
    mod->info = dxt::parse_spirv(mod->spirv.data(), mod->spirv.size());
    if (!mod->info.valid) return VK_ERROR_INITIALIZATION_FAILED;
    *pShaderModule = reinterpret_cast<VkShaderModule>(mod.release());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkDestroyShaderModule(
    VkDevice device, VkShaderModule shaderModule, const VkAllocationCallbacks* pAllocator) {
    (void)device;
    (void)pAllocator;
    delete reinterpret_cast<DxtShaderModule*>(shaderModule);
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkCreatePipelineLayout(
    VkDevice device, const VkPipelineLayoutCreateInfo* pCreateInfo,
    const VkAllocationCallbacks* pAllocator, VkPipelineLayout* pPipelineLayout) {
    (void)device;
    (void)pAllocator;
    if (!pCreateInfo || !pPipelineLayout) return VK_ERROR_INITIALIZATION_FAILED;
    auto pl = std::make_unique<DxtPipelineLayout>();
    pl->set_layout_count = pCreateInfo->setLayoutCount;
    *pPipelineLayout = reinterpret_cast<VkPipelineLayout>(pl.release());
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkDestroyPipelineLayout(
    VkDevice device, VkPipelineLayout pipelineLayout, const VkAllocationCallbacks* pAllocator) {
    (void)device;
    (void)pAllocator;
    delete reinterpret_cast<DxtPipelineLayout*>(pipelineLayout);
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkCreateComputePipelines(
    VkDevice device, VkPipelineCache pipelineCache, uint32_t createInfoCount,
    const VkComputePipelineCreateInfo* pCreateInfos, const VkAllocationCallbacks* pAllocator,
    VkPipeline* pPipelines) {
    (void)device;
    (void)pipelineCache;
    (void)pAllocator;
    if (!pCreateInfos || !pPipelines) return VK_ERROR_INITIALIZATION_FAILED;
    for (uint32_t i = 0; i < createInfoCount; ++i) {
        auto pipe = std::make_unique<DxtPipeline>();
        pipe->bind_point = VK_PIPELINE_BIND_POINT_COMPUTE;
        auto* mod = reinterpret_cast<DxtShaderModule*>(pCreateInfos[i].stage.module);
        if (mod) {
            pipe->compiled = dxt::compile_spirv_to_usc2(mod->spirv.data(), mod->spirv.size(), 0xe000000000ULL);
        }
        pPipelines[i] = reinterpret_cast<VkPipeline>(pipe.release());
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkCreateGraphicsPipelines(
    VkDevice device, VkPipelineCache pipelineCache, uint32_t createInfoCount,
    const VkGraphicsPipelineCreateInfo* pCreateInfos, const VkAllocationCallbacks* pAllocator,
    VkPipeline* pPipelines) {
    (void)device;
    (void)pipelineCache;
    (void)pAllocator;
    if (!pCreateInfos || !pPipelines) return VK_ERROR_INITIALIZATION_FAILED;
    for (uint32_t i = 0; i < createInfoCount; ++i) {
        auto pipe = std::make_unique<DxtPipeline>();
        pipe->bind_point = VK_PIPELINE_BIND_POINT_GRAPHICS;
        if (pCreateInfos[i].stageCount > 0 && pCreateInfos[i].pStages) {
            auto* mod = reinterpret_cast<DxtShaderModule*>(pCreateInfos[i].pStages[0].module);
            if (mod) {
                pipe->compiled = dxt::compile_spirv_to_usc2(mod->spirv.data(), mod->spirv.size(), 0xe000000000ULL);
            }
        }
        pPipelines[i] = reinterpret_cast<VkPipeline>(pipe.release());
    }
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkDestroyPipeline(
    VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks* pAllocator) {
    (void)device;
    (void)pAllocator;
    delete reinterpret_cast<DxtPipeline*>(pipeline);
}

VKAPI_ATTR void VKAPI_CALL dxt_vkCmdBindPipeline(
    VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint, VkPipeline pipeline) {
    auto* cb = reinterpret_cast<DxtCommandBuffer*>(commandBuffer);
    auto* pipe = reinterpret_cast<DxtPipeline*>(pipeline);
    if (!cb) return;
    if (pipelineBindPoint == VK_PIPELINE_BIND_POINT_COMPUTE) cb->bound_compute = pipe;
    else cb->bound_graphics = pipe;
}

VKAPI_ATTR void VKAPI_CALL dxt_vkCmdDispatch(
    VkCommandBuffer commandBuffer, uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) {
    auto* cb = reinterpret_cast<DxtCommandBuffer*>(commandBuffer);
    if (!cb) return;
    DxtCmdOp op{};
    op.kind = DxtCmdOp::kDispatch;
    op.pipeline = cb->bound_compute;
    op.x = groupCountX;
    op.y = groupCountY;
    op.z = groupCountZ;
    cb->ops.push_back(op);
}

VKAPI_ATTR void VKAPI_CALL dxt_vkCmdDraw(
    VkCommandBuffer commandBuffer, uint32_t vertexCount, uint32_t instanceCount,
    uint32_t firstVertex, uint32_t firstInstance) {
    (void)firstVertex;
    (void)firstInstance;
    auto* cb = reinterpret_cast<DxtCommandBuffer*>(commandBuffer);
    if (!cb) return;
    DxtCmdOp op{};
    op.kind = DxtCmdOp::kDraw;
    op.pipeline = cb->bound_graphics;
    op.x = vertexCount;
    op.y = instanceCount;
    cb->ops.push_back(op);
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkQueueWaitIdle(VkQueue queue) {
    (void)queue;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL dxt_vkDeviceWaitIdle(VkDevice device) {
    (void)device;
    return VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL dxt_vkGetDeviceProcAddr(VkDevice device, const char* pName) {
    (void)device;
    if (!pName) return nullptr;
    if (strcmp(pName, "vkGetDeviceProcAddr") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkGetDeviceProcAddr);
    if (strcmp(pName, "vkDestroyDevice") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkDestroyDevice);
    if (strcmp(pName, "vkGetDeviceQueue") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkGetDeviceQueue);
    if (strcmp(pName, "vkAllocateMemory") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkAllocateMemory);
    if (strcmp(pName, "vkFreeMemory") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkFreeMemory);
    if (strcmp(pName, "vkMapMemory") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkMapMemory);
    if (strcmp(pName, "vkUnmapMemory") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkUnmapMemory);
    if (strcmp(pName, "vkMapMemory2KHR") == 0 || strcmp(pName, "vkMapMemory2") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkMapMemory2KHR);
    if (strcmp(pName, "vkUnmapMemory2KHR") == 0 || strcmp(pName, "vkUnmapMemory2") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkUnmapMemory2KHR);
    if (strcmp(pName, "vkGetMemoryFdKHR") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkGetMemoryFdKHR);
    if (strcmp(pName, "vkCreateBuffer") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkCreateBuffer);
    if (strcmp(pName, "vkDestroyBuffer") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkDestroyBuffer);
    if (strcmp(pName, "vkGetBufferMemoryRequirements") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkGetBufferMemoryRequirements);
    if (strcmp(pName, "vkBindBufferMemory") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkBindBufferMemory);
    if (strcmp(pName, "vkCreateFence") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkCreateFence);
    if (strcmp(pName, "vkDestroyFence") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkDestroyFence);
    if (strcmp(pName, "vkWaitForFences") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkWaitForFences);
    if (strcmp(pName, "vkGetFenceStatus") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkGetFenceStatus);
    if (strcmp(pName, "vkResetFences") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkResetFences);
    if (strcmp(pName, "vkCreateCommandPool") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkCreateCommandPool);
    if (strcmp(pName, "vkDestroyCommandPool") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkDestroyCommandPool);
    if (strcmp(pName, "vkAllocateCommandBuffers") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkAllocateCommandBuffers);
    if (strcmp(pName, "vkFreeCommandBuffers") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkFreeCommandBuffers);
    if (strcmp(pName, "vkBeginCommandBuffer") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkBeginCommandBuffer);
    if (strcmp(pName, "vkEndCommandBuffer") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkEndCommandBuffer);
    if (strcmp(pName, "vkCmdFillBuffer") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkCmdFillBuffer);
    if (strcmp(pName, "vkCmdCopyBuffer") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkCmdCopyBuffer);
    if (strcmp(pName, "vkQueueSubmit") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkQueueSubmit);
    if (strcmp(pName, "vkCreateShaderModule") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkCreateShaderModule);
    if (strcmp(pName, "vkDestroyShaderModule") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkDestroyShaderModule);
    if (strcmp(pName, "vkCreatePipelineLayout") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkCreatePipelineLayout);
    if (strcmp(pName, "vkDestroyPipelineLayout") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkDestroyPipelineLayout);
    if (strcmp(pName, "vkCreateComputePipelines") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkCreateComputePipelines);
    if (strcmp(pName, "vkCreateGraphicsPipelines") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkCreateGraphicsPipelines);
    if (strcmp(pName, "vkDestroyPipeline") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkDestroyPipeline);
    if (strcmp(pName, "vkCmdBindPipeline") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkCmdBindPipeline);
    if (strcmp(pName, "vkCmdDispatch") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkCmdDispatch);
    if (strcmp(pName, "vkCmdDraw") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkCmdDraw);
    if (strcmp(pName, "vkQueueWaitIdle") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkQueueWaitIdle);
    if (strcmp(pName, "vkDeviceWaitIdle") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkDeviceWaitIdle);
    return nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL dxt_vkGetInstanceProcAddr(VkInstance instance, const char* pName) {
    if (!pName) return nullptr;
    if (strcmp(pName, "vkGetInstanceProcAddr") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkGetInstanceProcAddr);
    if (strcmp(pName, "vkCreateInstance") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkCreateInstance);
    if (strcmp(pName, "vkDestroyInstance") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkDestroyInstance);
    if (strcmp(pName, "vkEnumeratePhysicalDevices") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkEnumeratePhysicalDevices);
    if (strcmp(pName, "vkGetPhysicalDeviceProperties") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkGetPhysicalDeviceProperties);
    if (strcmp(pName, "vkGetPhysicalDeviceProperties2") == 0 || strcmp(pName, "vkGetPhysicalDeviceProperties2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkGetPhysicalDeviceProperties2);
    if (strcmp(pName, "vkGetPhysicalDeviceFeatures") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkGetPhysicalDeviceFeatures);
    if (strcmp(pName, "vkGetPhysicalDeviceFeatures2") == 0 || strcmp(pName, "vkGetPhysicalDeviceFeatures2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkGetPhysicalDeviceFeatures2);
    if (strcmp(pName, "vkGetPhysicalDeviceMemoryProperties") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkGetPhysicalDeviceMemoryProperties);
    if (strcmp(pName, "vkGetPhysicalDeviceMemoryProperties2") == 0 || strcmp(pName, "vkGetPhysicalDeviceMemoryProperties2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkGetPhysicalDeviceMemoryProperties2);
    if (strcmp(pName, "vkGetPhysicalDeviceQueueFamilyProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkGetPhysicalDeviceQueueFamilyProperties);
    if (strcmp(pName, "vkEnumerateDeviceExtensionProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkEnumerateDeviceExtensionProperties);
    if (strcmp(pName, "vkCreateDevice") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkCreateDevice);
    if (strcmp(pName, "vkGetDeviceProcAddr") == 0) return reinterpret_cast<PFN_vkVoidFunction>(dxt_vkGetDeviceProcAddr);
    if (instance != VK_NULL_HANDLE) return dxt_vkGetDeviceProcAddr(VK_NULL_HANDLE, pName);
    return nullptr;
}

} // namespace

extern "C" {

__attribute__((visibility("default")))
VKAPI_ATTR VkResult VKAPI_CALL vk_icdNegotiateLoaderICDInterfaceVersion(uint32_t* pSupportedVersion) {
    if (!pSupportedVersion) return VK_ERROR_INITIALIZATION_FAILED;
    if (*pSupportedVersion > 5) *pSupportedVersion = 5;
    return VK_SUCCESS;
}

__attribute__((visibility("default")))
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char* pName) {
    return dxt_vkGetInstanceProcAddr(instance, pName);
}

__attribute__((visibility("default")))
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetPhysicalDeviceProcAddr(VkInstance instance, const char* pName) {
    return dxt_vkGetInstanceProcAddr(instance, pName);
}

__attribute__((visibility("default")))
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char* pName) {
    return dxt_vkGetInstanceProcAddr(instance, pName);
}

__attribute__((visibility("default")))
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char* pName) {
    return dxt_vkGetDeviceProcAddr(device, pName);
}

} // extern "C"
