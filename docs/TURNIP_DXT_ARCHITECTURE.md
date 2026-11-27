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

### Completed (Phase 1 & Phase 2 — DRM Winsys, Coherent PMR, GPU VA Mapping & Sync Primitives)
- [x] Reverse-engineered all 15 `ioctl` call sites and 144 `pvrsrvkm` bridge functions across 18 groups from `libsrv_um.so`.
- [x] Recovered exact `BridgeConnect` handshake (`0x80020010`, `0x001a0001`, `0x006a5136`, `0x20`) and BVNC `71.2.2448.1212`.
- [x] Implemented `src/dxt/pvr_uapi.h` and `src/dxt/dxt_drm.cpp` with zero vendor library dependencies, verified on Pixel 10 Pro XL (`gpu_mode=0, cpu_mode=0`, coherent PMR flags `0x80000033`).
- [x] Implemented GPU VA heap creation (`BridgeDevmemIntHeapCreate`), PMR mapping (`BridgeDevmemIntReserveRangeAndMapPMR` -> `GPU VA=0x8000000000`), and `SyncPrimitiveBlock` (`BridgeAllocSyncPrimitiveBlock` / `BridgeSyncPrimSet`) backing `VkFence`.

### Completed (Phase 3 & Phase 4 Foundation — RGX Contexts, Hardware CDM Kick, SPIR-V -> USC2/PDS & Pipeline APIs)
- [x] Implemented and live-verified `BridgeRGXCreateComputeContext` (`0x8`), `BridgeRGXCreateRenderContext` (`0x9`), `BridgeRGXTDMCreateTransferContext` (`0x9`), and **`BridgeRGXKickCDM`** hardware compute kick (`src/dxt/dxt_drm.cpp`).
- [x] Implemented `src/dxt/dxt_shader.h` / `src/dxt/dxt_shader.cpp` (SPIR-V parser, USC2 packet emitter, PDS `DOUTD`/`DOUTU`/`HALT` encoder, CDM dispatch stream encoder) and wired `vkCreateShaderModule`, `vkCreateComputePipelines`, `vkCreateGraphicsPipelines`, `vkCmdBindPipeline`, `vkCmdDispatch`, and `vkCmdDraw` in `src/dxt/dxt_icd.cpp`.
- [x] Verified `ALL TURNIP-DXT TESTS PASSED` on Pixel 10 Pro XL (`58181FDCQ0035M`).

### Next (TDM Command Stream, TA/3D Kicks, Full USC2 Backend & WSI)
- [ ] Populate `RGXFWIF_CMD_TDM` (56 B) for `BridgeRGXTDMSubmitTransfer2` and wire `BridgeRGXKickTA3D2` (`G=130, F=10`).
- [ ] Expand `src/dxt/dxt_shader.cpp` (or integrate Mesa `spirv_to_nir` + `imagination/pvr` USC2 backend) for full ALU/SSBO/texture lowering.
- [ ] Add Android `VK_KHR_android_surface` / `ANativeWindow` swapchain presentation via `VK_KHR_swapchain` + sync_file FDs.
