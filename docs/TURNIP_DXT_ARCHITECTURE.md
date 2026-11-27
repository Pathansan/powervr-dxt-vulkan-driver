# Turnip-DXT (`libvulkan_dxt.so`) Open-Source Driver Architecture & Roadmap

This repository now ships **two complementary Vulkan ICDs** for the Pixel 10 Pro XL (`PowerVR DXT-48-1536 MC1`):

| Target | Library | Backend | Status | Use Case |
|---|---|---|---|---|
| **Compat ICD** | `libvulkan.powervr_compat.so` (+ `libvulkan_powervr_wrapper.so`) | Wraps `/vendor/lib64/hw/vulkan.powervr.so` via `HMI` HAL | Production / Tested on Pixel 10 Pro XL (`ALL TESTS PASSED`) | Running Wine/Proton/DXVK games today (`VK_EXT_map_memory_placed`, BC1–BC7 decode, TBDR sanitizer, `x18` guard) |
| **Turnip-DXT ICD** | `libvulkan_dxt.so` | **Direct `/dev/dri/renderD128` (`pvrsrvkm` DRM bridge)** — zero vendor libraries | Foundation verified on Pixel 10 Pro XL (`dxt_drm_test`) | Ground-up open-source Turnip-style Vulkan driver |

---

## 1. Turnip-DXT Layered Architecture

```text
  Vulkan Application / Test Suite
               │
               ▼
  src/dxt/dxt_icd.cpp (libvulkan_dxt.so)
    - Khronos ICD loader interface (v5)
    - VkInstance / VkPhysicalDevice / VkDevice / VkQueue
    - Native VK_EXT_map_memory_placed + VK_KHR_external_memory_fd + VK_EXT_memory_budget
    - VkBuffer / VkFence / VkCommandPool / VkCommandBuffer
               │
               ▼
  src/dxt/dxt_drm.cpp + src/dxt/pvr_uapi.h
    - Direct open("/dev/dri/renderD128")
    - DRM_IOCTL_VERSION (0xC0406400)
    - DRM_IOCTL_PVR_SRVKM_CMD (0xC0206440)
    - BridgeConnect -> BVNC 71.2.2448.1212
    - BridgeHeapCfgHeapCount / Details -> GPU virtual memory heaps
    - BridgeDevmemIntCtxCreate -> GPU MMU virtual address context
    - BridgePhysmemNewRamBackedPMR -> real physical GPU pages (PMR)
    - BridgePhysmemExportDmaBuf / ExportGemHandle -> Linux DMA-BUF FD + DRM GEM handle
    - mmap(MAP_SHARED | MAP_FIXED) -> zero-copy CPU & placed mapping
               │
               ▼
  Linux Kernel `pvrsrvkm` (/dev/dri/renderD128, /gpu0@34800000, ARM SMMUv3)
```

---

## 2. Milestones & Next Engineering Phases

### Completed (Phase 1 — DRM Winsys & Memory Foundation)
- [x] Reverse-engineered all 15 `ioctl` call sites and 144 `pvrsrvkm` bridge functions across 18 groups from `libsrv_um.so`.
- [x] Recovered exact `BridgeConnect` handshake (`0x80020010`, `0x001a0001`, `0x006a5136`, `0x20`) and BVNC `71.2.2448.1212`.
- [x] Implemented `src/dxt/pvr_uapi.h` and `src/dxt/dxt_drm.cpp` with zero vendor library dependencies.
- [x] Implemented `src/dxt/dxt_icd.cpp` (`libvulkan_dxt.so`) with real PMR-backed `VkDeviceMemory`, native `VK_EXT_map_memory_placed`, `vkGetMemoryFdKHR`, `VK_EXT_memory_budget`, and buffer/command/fence plumbing.
- [x] Built `tests/dxt_drm_test.cpp` verifying both raw `/dev/dri/renderD128` UAPI and `libvulkan_dxt.so` on Pixel 10 Pro XL.

### Next (Phase 2 — GPU Virtual Address Mapping & Hardware Transfer/Compute Kicks)
- [ ] Map PMRs into GPU virtual memory heaps (`General`, `PDS`, `USC`) via `BridgeDevmemIntHeapCreate` (G=6, F=11) and `BridgeDevmemIntReserveRangeAndMapPMR` (G=6, F=16).
- [ ] Implement `BridgeRGXTDMCreateTransferContext` (G=137, F=0) and `BridgeRGXTDMSubmitTransfer2` (G=137, F=4) to execute hardware DMA `vkCmdCopyBuffer` / `vkCmdFillBuffer` on the Transfer Data Master (TDM).
- [ ] Implement `BridgeRGXCreateComputeContext` (G=129, F=0) and `BridgeRGXKickCDM` (G=129, F=8) with minimal PDS + USC2 compute shaders for `vkCmdDispatch`.

### Future (Phase 3 — Graphics Pipeline, WSI & Mesa NIR Integration)
- [ ] Implement `BridgeRGXCreateRenderContext` (G=130, F=13), `BridgeRGXCreateHWRTDataSet` (G=130, F=11), `BridgeRGXCreateFreeList` (G=130, F=12), and `RGXKickTA` / 3D kicks.
- [ ] Integrate SPIR-V -> NIR -> USC2 shader compiler (Mesa `pvr` / `rogue` lineage extended for Series DXT `BVNC 71.2.2448.1212`).
- [ ] Add Android `VK_KHR_android_surface` / `ANativeWindow` swapchain presentation via `VK_KHR_swapchain` + sync_file FDs.
