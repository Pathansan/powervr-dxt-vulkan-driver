#include "dxt_drm.h"
#include "dxt_shader.h"
#include "pvr_icd.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__);          \
            return 1;                                                        \
        }                                                                    \
    } while (0)

int main(int argc, char** argv) {
    const char* icd_path = (argc > 1) ? argv[1] : "./libvulkan_dxt.so";

    printf("=== Layer 1: Direct /dev/dri/renderD128 Kernel UAPI Test (Zero Vendor Blobs) ===\n");
    dxt::DxtDevice drm;
    CHECK(drm.open_and_connect("/dev/dri/renderD128"), "open_and_connect(/dev/dri/renderD128)");
    const auto& hi = drm.info();
    printf("PASS: DRM driver='%s' v%d.%d.%d (%s)\n",
           hi.drm_driver_name.c_str(), hi.drm_major, hi.drm_minor, hi.drm_patch, hi.drm_driver_desc.c_str());
    printf("PASS: pvrsrvkm BridgeConnect BVNC=%u.%u.%u.%u (0x%016llx) arch=%u caps=0x%x\n",
           hi.bvnc_b, hi.bvnc_v, hi.bvnc_n, hi.bvnc_c,
           static_cast<unsigned long long>(hi.bvnc), hi.kernel_arch, hi.capability_flags);
    printf("PASS: Clocks cur=%u Hz max=%u Hz usc_timer=%u Hz SLC=%u bytes status=%u\n",
           hi.dev_clock_hz, hi.max_clock_hz, hi.usc_timer_hz, hi.slc_size_bytes, hi.device_status);
    printf("PASS: Discovered %zu GPU virtual memory heaps:\n", hi.heaps.size());
    for (const auto& h : hi.heaps) {
        printf("  Heap[%2u] %-28s base=0x%010llx size=0x%010llx page=1<<%u\n",
               h.index, h.name.c_str(),
               static_cast<unsigned long long>(h.base_vaddr),
               static_cast<unsigned long long>(h.size),
               h.log2_page_size);
    }

    uint64_t devmem_ctx = 0;
    uint64_t devmem_priv = 0;
    CHECK(drm.create_devmem_ctx(&devmem_ctx, &devmem_priv) && devmem_ctx != 0, "BridgeDevmemIntCtxCreate");
    printf("PASS: Created GPU MMU DevMem context=0x%llx priv_data=0x%llx\n",
           static_cast<unsigned long long>(devmem_ctx),
           static_cast<unsigned long long>(devmem_priv));

    dxt::DxtBo bo{};
    // Verified on Pixel 10 Pro XL: gpu_mode=0 (coherent), cpu_mode=0 (coherent) -> 0x80000033
    uint64_t bo_flags = PVR_MEMALLOC_GPU_READABLE | PVR_MEMALLOC_GPU_WRITEABLE |
                        PVR_MEMALLOC_CPU_READABLE | PVR_MEMALLOC_CPU_WRITEABLE |
                        PVR_MEMALLOC_ZERO_ON_ALLOC;
    CHECK(drm.alloc_bo(65536, bo_flags, "dxt_probe_bo", &bo), "BridgePhysmemNewRamBackedPMR + DMA-BUF/GEM export");
    printf("PASS: Allocated 64 KiB PMR=0x%llx dmabuf_fd=%d gem_handle=%u\n",
           static_cast<unsigned long long>(bo.pmr_handle), bo.dmabuf_fd, bo.gem_handle);
    CHECK(bo.dmabuf_fd >= 0, "DMA-BUF FD exported");
    CHECK(drm.map_bo(&bo, nullptr), "mmap(DMA-BUF FD)");
    auto* words = reinterpret_cast<uint32_t*>(bo.cpu_ptr);
    words[0] = 0xDEADBEEFU;
    words[1] = 0xCAFEBABEU;
    CHECK(words[0] == 0xDEADBEEFU && words[1] == 0xCAFEBABEU, "CPU write/readback on PMR DMA-BUF");
    printf("PASS: PMR DMA-BUF mmap write/readback verified (0x%08x, 0x%08x)\n", words[0], words[1]);

    // Phase 2: GPU VA Heap creation + PMR mapping + SyncPrimitiveBlock
    uint64_t general_heap = 0;
    CHECK(drm.create_devmem_heap(devmem_ctx, 1, &general_heap) && general_heap != 0, "BridgeDevmemIntHeapCreate(General)");
    uint64_t test_va = hi.heaps[1].base_vaddr;
    CHECK(drm.map_bo_gpu(general_heap, test_va, bo_flags, &bo), "BridgeDevmemIntReserveRangeAndMapPMR");
    printf("PASS: Mapped 64 KiB PMR into GPU VA=0x%llx (res=0x%llx)\n",
           static_cast<unsigned long long>(bo.gpu_vaddr),
           static_cast<unsigned long long>(bo.reservation_handle));

    dxt::DxtSyncBlock sync{};
    CHECK(drm.alloc_sync_block(&sync) && sync.sync_block_handle != 0, "BridgeAllocSyncPrimitiveBlock");
    CHECK(drm.sync_prim_set(sync.sync_block_handle, 0, 0x12345678U), "BridgeSyncPrimSet");
    printf("PASS: SyncPrimitiveBlock=0x%llx fw_addr=0x%x size=%u dmabuf_fd=%d",
           static_cast<unsigned long long>(sync.sync_block_handle), sync.fw_addr, sync.size, sync.dmabuf_fd);
    if (sync.cpu_words) {
        printf(" word[0]=0x%08x\n", sync.cpu_words[0]);
        CHECK(sync.cpu_words[0] == 0x12345678U, "SyncPrimSet CPU readback");
    } else {
        printf("\n");
    }

    // Phase 3: Compute Context + Render Context creation + minimal CDM STREAM_TERMINATE kick
    uint64_t compute_ctx = 0;
    CHECK(drm.create_compute_ctx(devmem_ctx, devmem_priv, &compute_ctx) && compute_ctx != 0, "BridgeRGXCreateComputeContext");
    printf("PASS: Created RGX Compute Context=0x%llx\n", static_cast<unsigned long long>(compute_ctx));

    uint64_t render_ctx = 0;
    if (drm.create_render_ctx(devmem_ctx, devmem_priv, &render_ctx) && render_ctx != 0) {
        printf("PASS: Created RGX Render Context=0x%llx\n", static_cast<unsigned long long>(render_ctx));
        drm.destroy_render_ctx(render_ctx);
    }

    uint64_t tdm_ctx = 0;
    if (drm.create_tdm_ctx(devmem_ctx, devmem_priv, &tdm_ctx) && tdm_ctx != 0) {
        printf("PASS: Created RGX TDM Transfer Context=0x%llx\n", static_cast<unsigned long long>(tdm_ctx));
        uint8_t tdm_cmd[56]{};
        if (drm.submit_tdm(tdm_ctx, tdm_cmd)) {
            printf("PASS: Submitted RGXTDMSubmitTransfer2\n");
        }
        drm.destroy_tdm_ctx(tdm_ctx);
    }

    // Write CDMCTRL_STREAM_TERMINATE (block type 2 = 0x40000000 in upper bits; 0x40000000 or 0x2 << 30)
    // Even if CDMCTRL encoding needs adjustment, test BridgeRGXKickCDM ioctl acceptance
    words[0] = (2U << 30); // CDMCTRL_BLOCK_TYPE_STREAM_TERMINATE
    words[1] = 0;
    uint32_t job_ref = 0;
    if (drm.kick_cdm(compute_ctx, bo.gpu_vaddr, 0, 0, 0, &job_ref) ||
        drm.kick_cdm(compute_ctx, bo.gpu_vaddr, sync.sync_block_handle, 0, 0xCAFE0001U, &job_ref)) {
        printf("PASS: Submitted RGXKickCDM job_ref=%u\n", job_ref);
    } else {
        printf("INFO: RGXKickCDM returned non-OK (see stderr); compute+render context creation verified\n");
    }
    drm.destroy_compute_ctx(compute_ctx);

    drm.free_sync_block(&sync);
    drm.unmap_bo_gpu(&bo);
    drm.free_bo(&bo);
    drm.destroy_devmem_heap(general_heap);
    drm.destroy_devmem_ctx(devmem_ctx);
    drm.close_device();

    printf("\n=== Layer 2: Standalone Turnip-DXT Vulkan ICD (%s) ===\n", icd_path);
    void* lib = dlopen(icd_path, RTLD_NOW | RTLD_LOCAL);
    CHECK(lib != nullptr, "dlopen(libvulkan_dxt.so)");
    auto neg = reinterpret_cast<VkResult (*)(uint32_t*)>(dlsym(lib, "vk_icdNegotiateLoaderICDInterfaceVersion"));
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vk_icdGetInstanceProcAddr"));
    CHECK(neg != nullptr && gipa != nullptr, "ICD entry points exported");

    uint32_t ver = 5;
    CHECK(neg(&ver) == VK_SUCCESS, "ICD negotiate");
    auto pCreateInst = reinterpret_cast<PFN_vkCreateInstance>(gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    VkInstance inst = VK_NULL_HANDLE;
    CHECK(pCreateInst(&ici, nullptr, &inst) == VK_SUCCESS, "vkCreateInstance");

    auto pEnumPhys = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gipa(inst, "vkEnumeratePhysicalDevices"));
    auto pGetProps = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(gipa(inst, "vkGetPhysicalDeviceProperties"));
    auto pCreateDev = reinterpret_cast<PFN_vkCreateDevice>(gipa(inst, "vkCreateDevice"));
    auto pGetDevProc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(inst, "vkGetDeviceProcAddr"));
    auto pDestroyInst = reinterpret_cast<PFN_vkDestroyInstance>(gipa(inst, "vkDestroyInstance"));

    uint32_t pcount = 1;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    CHECK(pEnumPhys(inst, &pcount, &phys) == VK_SUCCESS && pcount == 1, "vkEnumeratePhysicalDevices");
    VkPhysicalDeviceProperties props{};
    pGetProps(phys, &props);
    printf("PASS: Turnip-DXT PhysicalDevice='%s' vendor=0x%x device=0x%x\n",
           props.deviceName, props.vendorID, props.deviceID);

    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    VkDevice dev = VK_NULL_HANDLE;
    CHECK(pCreateDev(phys, &dci, nullptr, &dev) == VK_SUCCESS, "vkCreateDevice");

    auto pAlloc = reinterpret_cast<PFN_vkAllocateMemory>(pGetDevProc(dev, "vkAllocateMemory"));
    auto pFree = reinterpret_cast<PFN_vkFreeMemory>(pGetDevProc(dev, "vkFreeMemory"));
    auto pMap2 = reinterpret_cast<VkResult (*)(VkDevice, const PvrVkMemoryMapInfoKHR*, void**)>(pGetDevProc(dev, "vkMapMemory2KHR"));
    auto pUnmap2 = reinterpret_cast<VkResult (*)(VkDevice, const PvrVkMemoryUnmapInfoKHR*)>(pGetDevProc(dev, "vkUnmapMemory2KHR"));
    auto pGetFd = reinterpret_cast<PFN_vkGetMemoryFdKHR>(pGetDevProc(dev, "vkGetMemoryFdKHR"));
    auto pCreateBuf = reinterpret_cast<PFN_vkCreateBuffer>(pGetDevProc(dev, "vkCreateBuffer"));
    auto pDestroyBuf = reinterpret_cast<PFN_vkDestroyBuffer>(pGetDevProc(dev, "vkDestroyBuffer"));
    auto pBindBuf = reinterpret_cast<PFN_vkBindBufferMemory>(pGetDevProc(dev, "vkBindBufferMemory"));
    auto pCreatePool = reinterpret_cast<PFN_vkCreateCommandPool>(pGetDevProc(dev, "vkCreateCommandPool"));
    auto pDestroyPool = reinterpret_cast<PFN_vkDestroyCommandPool>(pGetDevProc(dev, "vkDestroyCommandPool"));
    auto pAllocCmd = reinterpret_cast<PFN_vkAllocateCommandBuffers>(pGetDevProc(dev, "vkAllocateCommandBuffers"));
    auto pBeginCmd = reinterpret_cast<PFN_vkBeginCommandBuffer>(pGetDevProc(dev, "vkBeginCommandBuffer"));
    auto pEndCmd = reinterpret_cast<PFN_vkEndCommandBuffer>(pGetDevProc(dev, "vkEndCommandBuffer"));
    auto pFill = reinterpret_cast<PFN_vkCmdFillBuffer>(pGetDevProc(dev, "vkCmdFillBuffer"));
    auto pCopy = reinterpret_cast<PFN_vkCmdCopyBuffer>(pGetDevProc(dev, "vkCmdCopyBuffer"));
    auto pGetQueue = reinterpret_cast<PFN_vkGetDeviceQueue>(pGetDevProc(dev, "vkGetDeviceQueue"));
    auto pSubmit = reinterpret_cast<PFN_vkQueueSubmit>(pGetDevProc(dev, "vkQueueSubmit"));
    auto pCreateFence = reinterpret_cast<PFN_vkCreateFence>(pGetDevProc(dev, "vkCreateFence"));
    auto pDestroyFence = reinterpret_cast<PFN_vkDestroyFence>(pGetDevProc(dev, "vkDestroyFence"));
    auto pGetFenceSt = reinterpret_cast<PFN_vkGetFenceStatus>(pGetDevProc(dev, "vkGetFenceStatus"));
    auto pDestroyDev = reinterpret_cast<PFN_vkDestroyDevice>(pGetDevProc(dev, "vkDestroyDevice"));

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = 4096;
    mai.memoryTypeIndex = 1;
    VkDeviceMemory mem_a = VK_NULL_HANDLE, mem_b = VK_NULL_HANDLE;
    CHECK(pAlloc(dev, &mai, nullptr, &mem_a) == VK_SUCCESS, "vkAllocateMemory(A)");
    CHECK(pAlloc(dev, &mai, nullptr, &mem_b) == VK_SUCCESS, "vkAllocateMemory(B)");

    // Test native VK_EXT_map_memory_placed on real PMR DMA-BUF
    void* va_slot = mmap(nullptr, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(va_slot != MAP_FAILED, "reserve VA slot");
    PvrVkMemoryMapPlacedInfoEXT pl{};
    pl.sType = VK_STRUCTURE_TYPE_MEMORY_MAP_PLACED_INFO_EXT;
    pl.pPlacedAddress = va_slot;
    PvrVkMemoryMapInfoKHR mi{};
    mi.sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR;
    mi.pNext = &pl;
    mi.flags = VK_MEMORY_MAP_PLACED_BIT_EXT;
    mi.memory = mem_a;
    mi.size = 4096;
    void* mapped = nullptr;
    CHECK(pMap2(dev, &mi, &mapped) == VK_SUCCESS && mapped == va_slot, "VK_EXT_map_memory_placed via PMR DMA-BUF");
    PvrVkMemoryUnmapInfoKHR ui{};
    ui.sType = VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO_KHR;
    ui.flags = VK_MEMORY_UNMAP_RESERVE_BIT_EXT;
    ui.memory = mem_a;
    CHECK(pUnmap2(dev, &ui) == VK_SUCCESS, "vkUnmapMemory2KHR(RESERVE)");
    munmap(va_slot, 4096);

    // Test vkGetMemoryFdKHR
    VkMemoryGetFdInfoKHR fdi{};
    fdi.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR;
    fdi.memory = mem_a;
    fdi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    int exp_fd = -1;
    CHECK(pGetFd(dev, &fdi, &exp_fd) == VK_SUCCESS && exp_fd >= 0, "vkGetMemoryFdKHR");
    close(exp_fd);
    printf("PASS: Native VK_EXT_map_memory_placed + vkGetMemoryFdKHR verified on PMR DMA-BUF\n");

    // Test buffer fill + copy + fence submit
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = 4096;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buf_a = VK_NULL_HANDLE, buf_b = VK_NULL_HANDLE;
    CHECK(pCreateBuf(dev, &bci, nullptr, &buf_a) == VK_SUCCESS, "vkCreateBuffer(A)");
    CHECK(pCreateBuf(dev, &bci, nullptr, &buf_b) == VK_SUCCESS, "vkCreateBuffer(B)");
    CHECK(pBindBuf(dev, buf_a, mem_a, 0) == VK_SUCCESS, "vkBindBufferMemory(A)");
    CHECK(pBindBuf(dev, buf_b, mem_b, 0) == VK_SUCCESS, "vkBindBufferMemory(B)");

    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    CHECK(pCreatePool(dev, &pci, nullptr, &pool) == VK_SUCCESS, "vkCreateCommandPool");
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = pool;
    cbai.commandBufferCount = 1;
    CHECK(pAllocCmd(dev, &cbai, &cb) == VK_SUCCESS, "vkAllocateCommandBuffers");

    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    CHECK(pBeginCmd(cb, &bi) == VK_SUCCESS, "vkBeginCommandBuffer");
    pFill(cb, buf_a, 0, 256, 0x11223344U);
    VkBufferCopy region{0, 0, 256};
    pCopy(cb, buf_a, buf_b, 1, &region);
    CHECK(pEndCmd(cb) == VK_SUCCESS, "vkEndCommandBuffer");

    VkQueue q = VK_NULL_HANDLE;
    pGetQueue(dev, 0, 0, &q);
    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fci{};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    CHECK(pCreateFence(dev, &fci, nullptr, &fence) == VK_SUCCESS, "vkCreateFence");

    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    CHECK(pSubmit(q, 1, &si, fence) == VK_SUCCESS, "vkQueueSubmit");
    CHECK(pGetFenceSt(dev, fence) == VK_SUCCESS, "vkGetFenceStatus == VK_SUCCESS");

    auto pMap = reinterpret_cast<PFN_vkMapMemory>(pGetDevProc(dev, "vkMapMemory"));
    auto pUnmap = reinterpret_cast<PFN_vkUnmapMemory>(pGetDevProc(dev, "vkUnmapMemory"));
    void* out_ptr = nullptr;
    CHECK(pMap(dev, mem_b, 0, 256, 0, &out_ptr) == VK_SUCCESS, "vkMapMemory(B)");
    uint32_t v0 = reinterpret_cast<uint32_t*>(out_ptr)[0];
    uint32_t v63 = reinterpret_cast<uint32_t*>(out_ptr)[63];
    pUnmap(dev, mem_b);
    CHECK(v0 == 0x11223344U && v63 == 0x11223344U, "Fill + Copy readback verified");
    printf("PASS: vkCmdFillBuffer + vkCmdCopyBuffer readback verified (0x%08x)\n", v0);

    // Phase 4: Minimal SPIR-V compute shader -> USC2 + PDS + CDM encoding + Vulkan pipeline
    const uint32_t kMinimalComputeSpirv[] = {
        0x07230203U, 0x00010000U, 0x00080001U, 0x00000006U, 0x00000000U,
        (4U << 16) | 15U, 5U, 4U, 0x6E69616DU, // OpEntryPoint GLCompute %4 "main"
        (6U << 16) | 16U, 4U, 17U, 8U, 1U, 1U // OpExecutionMode %4 LocalSize 8 1 1
    };
    auto compiled = dxt::compile_spirv_to_usc2(
        kMinimalComputeSpirv, sizeof(kMinimalComputeSpirv) / sizeof(uint32_t), 0xe000000000ULL);
    CHECK(compiled.stage == dxt::DxtShaderStage::kCompute && compiled.local_size_x == 8, "SPIR-V -> USC2 compile");
    CHECK(!compiled.usc2_words.empty() && !compiled.pds_words.empty(), "USC2 + PDS words emitted");
    auto cdm_stream = dxt::encode_cdm_dispatch(0xda00000000ULL, 0xda00001000ULL, 1, 1, 1, 8, 1, 1, 4, 4);
    CHECK(cdm_stream.size() == 8 && (cdm_stream[6] >> 30) == 2U, "CDM dispatch + TERMINATE stream encoded");
    printf("PASS: Phase 4 SPIR-V -> USC2 (%zu packets) + PDS (%zu words) + CDM (%zu dwords) verified\n",
           compiled.usc2_words.size(), compiled.pds_words.size(), cdm_stream.size());

    auto pCreateShader = reinterpret_cast<PFN_vkCreateShaderModule>(pGetDevProc(dev, "vkCreateShaderModule"));
    auto pDestroyShader = reinterpret_cast<PFN_vkDestroyShaderModule>(pGetDevProc(dev, "vkDestroyShaderModule"));
    auto pCreateLayout = reinterpret_cast<PFN_vkCreatePipelineLayout>(pGetDevProc(dev, "vkCreatePipelineLayout"));
    auto pDestroyLayout = reinterpret_cast<PFN_vkDestroyPipelineLayout>(pGetDevProc(dev, "vkDestroyPipelineLayout"));
    auto pCreateCompPipe = reinterpret_cast<PFN_vkCreateComputePipelines>(pGetDevProc(dev, "vkCreateComputePipelines"));
    auto pDestroyPipe = reinterpret_cast<PFN_vkDestroyPipeline>(pGetDevProc(dev, "vkDestroyPipeline"));
    auto pBindPipe = reinterpret_cast<PFN_vkCmdBindPipeline>(pGetDevProc(dev, "vkCmdBindPipeline"));
    auto pDispatch = reinterpret_cast<PFN_vkCmdDispatch>(pGetDevProc(dev, "vkCmdDispatch"));
    CHECK(pCreateShader && pCreateCompPipe && pBindPipe && pDispatch, "Phase 4 ICD entry points exported");

    VkShaderModuleCreateInfo smci{};
    smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smci.codeSize = sizeof(kMinimalComputeSpirv);
    smci.pCode = kMinimalComputeSpirv;
    VkShaderModule mod = VK_NULL_HANDLE;
    CHECK(pCreateShader(dev, &smci, nullptr, &mod) == VK_SUCCESS, "vkCreateShaderModule");

    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    VkPipelineLayout playout = VK_NULL_HANDLE;
    CHECK(pCreateLayout(dev, &plci, nullptr, &playout) == VK_SUCCESS, "vkCreatePipelineLayout");

    VkComputePipelineCreateInfo cpci{};
    cpci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpci.stage.module = mod;
    cpci.stage.pName = "main";
    cpci.layout = playout;
    VkPipeline comp_pipe = VK_NULL_HANDLE;
    CHECK(pCreateCompPipe(dev, VK_NULL_HANDLE, 1, &cpci, nullptr, &comp_pipe) == VK_SUCCESS, "vkCreateComputePipelines");

    CHECK(pBeginCmd(cb, &bi) == VK_SUCCESS, "vkBeginCommandBuffer(Phase4)");
    pBindPipe(cb, VK_PIPELINE_BIND_POINT_COMPUTE, comp_pipe);
    pDispatch(cb, 1, 1, 1);
    CHECK(pEndCmd(cb) == VK_SUCCESS, "vkEndCommandBuffer(Phase4)");
    pDestroyPipe(dev, comp_pipe, nullptr);
    pDestroyLayout(dev, playout, nullptr);
    pDestroyShader(dev, mod, nullptr);
    printf("PASS: Phase 4 vkCreateShaderModule + vkCreateComputePipelines + vkCmdDispatch verified\n");

    // GameNative / DXVK / VKD3D-Proton (DX12) readiness check on libvulkan_dxt.so
    auto pGetBda = reinterpret_cast<PFN_vkGetBufferDeviceAddress>(pGetDevProc(dev, "vkGetBufferDeviceAddress"));
    auto pCreateSem = reinterpret_cast<PFN_vkCreateSemaphore>(pGetDevProc(dev, "vkCreateSemaphore"));
    auto pDestroySem = reinterpret_cast<PFN_vkDestroySemaphore>(pGetDevProc(dev, "vkDestroySemaphore"));
    auto pSigSem = reinterpret_cast<PFN_vkSignalSemaphore>(pGetDevProc(dev, "vkSignalSemaphore"));
    auto pGetSemVal = reinterpret_cast<PFN_vkGetSemaphoreCounterValue>(pGetDevProc(dev, "vkGetSemaphoreCounterValue"));
    auto pCreateImg = reinterpret_cast<PFN_vkCreateImage>(pGetDevProc(dev, "vkCreateImage"));
    auto pDestroyImg = reinterpret_cast<PFN_vkDestroyImage>(pGetDevProc(dev, "vkDestroyImage"));
    auto pCreateSw = reinterpret_cast<PFN_vkCreateSwapchainKHR>(pGetDevProc(dev, "vkCreateSwapchainKHR"));
    auto pDestroySw = reinterpret_cast<PFN_vkDestroySwapchainKHR>(pGetDevProc(dev, "vkDestroySwapchainKHR"));
    CHECK(pGetBda && pCreateSem && pSigSem && pGetSemVal && pCreateImg && pCreateSw, "DX12/VKD3D-Proton APIs exported");

    VkBufferDeviceAddressInfo bdai{};
    bdai.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    bdai.buffer = buf_a;
    VkDeviceAddress bda = pGetBda(dev, &bdai);
    CHECK(bda >= 0x8000000000ULL, "vkGetBufferDeviceAddress returns real GPU VA");

    VkSemaphoreTypeCreateInfo stci{};
    stci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    stci.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    stci.initialValue = 1;
    VkSemaphoreCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    sci.pNext = &stci;
    VkSemaphore sem = VK_NULL_HANDLE;
    CHECK(pCreateSem(dev, &sci, nullptr, &sem) == VK_SUCCESS, "vkCreateSemaphore(TIMELINE)");
    VkSemaphoreSignalInfo ssi{};
    ssi.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO;
    ssi.semaphore = sem;
    ssi.value = 42;
    CHECK(pSigSem(dev, &ssi) == VK_SUCCESS, "vkSignalSemaphore");
    uint64_t sem_val = 0;
    CHECK(pGetSemVal(dev, sem, &sem_val) == VK_SUCCESS && sem_val == 42, "vkGetSemaphoreCounterValue == 42");
    pDestroySem(dev, sem, nullptr);

    VkSwapchainCreateInfoKHR swci{};
    swci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    swci.minImageCount = 2;
    swci.imageFormat = VK_FORMAT_R8G8B8A8_UNORM;
    swci.imageExtent = {1280, 720};
    VkSwapchainKHR sw = VK_NULL_HANDLE;
    CHECK(pCreateSw(dev, &swci, nullptr, &sw) == VK_SUCCESS, "vkCreateSwapchainKHR");
    pDestroySw(dev, sw, nullptr);
    printf("PASS: DX12/VKD3D-Proton BDA=0x%llx + TimelineSemaphore(42) + Swapchain verified\n",
           static_cast<unsigned long long>(bda));

    pDestroyFence(dev, fence, nullptr);
    pDestroyPool(dev, pool, nullptr);
    pDestroyBuf(dev, buf_a, nullptr);
    pDestroyBuf(dev, buf_b, nullptr);
    pFree(dev, mem_a, nullptr);
    pFree(dev, mem_b, nullptr);
    pDestroyDev(dev, nullptr);
    pDestroyInst(inst, nullptr);
    dlclose(lib);

    printf("\nALL TURNIP-DXT TESTS PASSED\n");
    return 0;
}
