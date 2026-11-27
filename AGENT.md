# AGENT.md — Engineering, Reverse-Engineering & AI Agent Continuation Guide

This file is the authoritative handoff document for any engineer or AI agent continuing work on **`Pathansan/powervr-dxt-vulkan-driver`** — covering both the production **Compat ICD (`libvulkan.powervr_compat.so`)** and the ground-up **Turnip-style Open-Source Driver (`libvulkan_dxt.so`)** targeting **Google Pixel 10 Pro XL (Tensor G5 / Imagination PowerVR DXT-48-1536 MC1)**.

---

## 1. Hardware & Kernel Profile (Verified on Device)
- **Device:** Google Pixel 10 Pro XL (`mustang`, Tensor G5 / Laguna)
- **OS / Kernel:** Android 17, Linux `6.12.81-android16-6-...` (`aarch64`)
- **GPU:** `PowerVR D-Series DXT-48-1536 MC1` (`vendorID: 0x1010`, `deviceID: 0x71061212`)
- **Exact BVNC:** **`71.2.2448.1212`** (`0x00470002099004bc`, Series DXT / USC2)
- **Kernel Driver:** `pvrsrvkm` bound to `/dev/dri/renderD128` (`crw-rw-rw-`, world read/write!)
- **Device Tree / IOMMU:** `/gpu0@34800000` (`google,lga-gpu`, `img,gpu`), ARM SMMUv3 @ `0x34c00000`
- **Devfreq OPPs (`34f00000.gpu0`):** 15 steps, `198 MHz` to `1,094 MHz`
- **OEM DDK Version:** `26.1` (`0x001a0001`), Build `0x006a5136` (`6967606`), `ui32BuildOptions = 0x80020010`
- **Root Status:** Unrooted (all deployments must work in user space via `/dev/dri/renderD128`, `/data/local/tmp/`, `.wcp`, or Adrenotools `.zip`).

---

## 2. Actions Performed & Commit History

### Phase A — Compat ICD (`libvulkan.powervr_compat.so`) Improvements (Commit `bf18a84`, Verified on Pixel 10 Pro XL)
1. **Fence-Tracked BCn Staging Buffer Pool (`src/icd_main.cpp`):**
   - Fixed the unbounded staging-buffer memory leak in `try_bcn_copy_upload()`.
   - Staging buffers are now tracked per `VkCommandBuffer`, moved to `in_flight_staging` with a pooled `VkFence` on `vkQueueSubmit(2)`, and recycled into a 32 MB best-fit `free_staging` pool via `vkGetFenceStatus` (plus `vkResetCommandBuffer` / `vkFreeCommandBuffers`).
2. **Image Format Property BCn Remapping (`src/icd_main.cpp`):**
   - Hooked `vkGetPhysicalDeviceImageFormatProperties` and `vkGetPhysicalDeviceImageFormatProperties2(KHR)` to remap `BC1`–`BC7` -> fallback format for DXVK 2.4.1 / VKD3D.
3. **On-Device Verification (`pvr_icd_test` on `58181FDCQ0035M`):**
   - `ALL TESTS PASSED` (ICD negotiate v5, 152 extensions, BC1 format & image format properties, `VK_EXT_memory_budget`, `VK_EXT_map_memory_placed` + `UNMAP_RESERVE`, BC1 `vkCmdCopyBufferToImage2` pixel readback `0xff00ff00`, TBDR `vkCmdBeginRendering` pixel readback `0xffff0000`).

### Phase B — Full OEM Reverse Engineering (Pixel 10 Pro XL Blobs)
Pulled and analyzed `/vendor/lib64/hw/vulkan.powervr.so` (3.2 MB), `/vendor/lib64/libsrv_um.so` (723 KB), `/vendor/lib64/libusc.so` (2.67 MB), `/vendor/lib64/libufwriter.so` (55.3 MB), and `/vendor/etc/powervr.ini` with Capstone ARM64 disassembly:
1. **Master Kernel Bridge IOCTL (`libsrv_um.so:0x03ba90`):**
   - `DRM_IOCTL_PVR_SRVKM_CMD = 0xC0206440` (`_IOWR('d', 0x40, struct drm_pvr_srvkm_cmd)` — 32 bytes).
   - Extracted all **144 bridge call sites across 18 groups** (SRVCORE=1, SYNC=2, MM=6, DMABUF=11, CACHE=13, RGXCMP=129, RGXTA3D=130, RGXKICKSYNC=136, RGXTQ2=137, etc.) and 6 sync ioctls (`0x6441`–`0x6447`).
2. **Exact `BridgeConnect` Handshake (`libsrv_um.so:0x03b494..0x03b4bc`):**
   - `build_options=0x80020010`, `ddk_version=0x001a0001`, `ddk_build=0x006a5136`, `flags=0x20`.
3. **Exact BVNC Table (`libsrv_um.so:0x01ad98`, entry 14):**
   - `71.2.2448.1212` with feature words `f0=0xddffe7aab7bffdbf`, `f1=0x3fa7fcfd7bfffbfb`, `f2=0xffffd9ae7c7fd6d7`.
4. **3-Stage Shader Pipeline (`libufwriter.so` -> `libusc.so` -> `vulkan.powervr.so`):**
   - Documented all 31 `libufwriter.so` (`BIL*` SPIR-V frontend), 26 `libusc.so` (`PVRUniFlex*` USC2 backend), and `Zeus` PDS/USC exports + `/vendor/etc/powervr.ini` hardware workarounds.

### Phase C — Standalone Turnip-Style Driver (`libvulkan_dxt.so`, Verified Live on Pixel 10 Pro XL `58181FDCQ0035M`)
Created and live-verified a standalone open-source Vulkan 1.3 ICD with **zero vendor library dependencies**:
- **Phase 1 (DRM Winsys & Coherent PMR Memory — Verified Live):**
  - `src/dxt/pvr_uapi.h`, `src/dxt/dxt_drm.h`, `src/dxt/dxt_drm.cpp`: Direct `open("/dev/dri/renderD128")`, `DRM_IOCTL_VERSION`, `BridgeConnect` (`BVNC 71.2.2448.1212`), clock/SLC/16-heap enumeration, `BridgeDevmemIntCtxCreate` (`devmem_ctx=0x1`, `priv_data=0x2`), `BridgePhysmemNewRamBackedPMR` (using Tensor G5's hardware-coherent cache mode `gpu_mode=0, cpu_mode=0`, `flags=0x80000033`), `BridgePhysmemExportDmaBuf`, `BridgePhysmemExportGemHandle`, and `mmap(MAP_SHARED | MAP_FIXED)`.
- **Phase 2 (GPU Virtual Address Mapping & Hardware Sync Primitives — Verified Live):**
  - Wired `BridgeDevmemIntHeapCreate` (`G=6, F=11`), `BridgeDevmemIntReserveRangeAndMapPMR` (`G=6, F=16`, `PVR_MEMALLOC_DEVMEM_MAP_MASK = 0x0c17bf33`), `BridgeDevmemIntUnreserveRange` (`G=6, F=17`), and `BridgeDevmemIntHeapDestroy` (`G=6, F=12`). Verified live mapping of 64 KiB PMR into `General` heap at `GPU VA=0x8000000000` (`res=0x5`).
  - Wired `BridgeAllocSyncPrimitiveBlock` (`G=2, F=0`, `fw_addr=0x40ff2000`, `size=4096`), `BridgeFreeSyncPrimitiveBlock`, and `BridgeSyncPrimSet` (`G=2, F=2`) to back `VkFence` in `src/dxt/dxt_icd.cpp`.
- **Phase 3 (RGX Compute, Render & TDM Contexts + Hardware Kick — Verified Live):**
  - Wired `BridgeRGXCreateComputeContext` (`G=129, F=0`, `compute_ctx=0x8`), `BridgeRGXCreateRenderContext` (`G=130, F=13`, `render_ctx=0x9`, `static_cmd_size=0x78`), `BridgeRGXTDMCreateTransferContext` (`G=137, F=0`, `tdm_ctx=0x9`), `BridgeRGXTDMSubmitTransfer2` (`G=137, F=4`), and `BridgeRGXKickCDM` (`G=129, F=8`, with `update_timeline = -1`).
  - **Live Hardware Kick Verified:** `BridgeRGXKickCDM` succeeded on Pixel 10 Pro XL (`Submitted RGXKickCDM job_ref=4294967295`)!
  - Note: `BridgeRGXTDMSubmitTransfer2` currently returns `0x3` (`PVRSRV_ERROR_INVALID_PARAMS`) with a zeroed 56-byte `tdm_cmd`; needs real `RGXFWIF_CMD_TDM` control stream base + flags.
- **Phase 4 (SPIR-V -> USC2/PDS Shader Compiler & Pipeline APIs — Verified Live):**
  - `src/dxt/dxt_shader.h` / `src/dxt/dxt_shader.cpp`: SPIR-V binary parser (`OpEntryPoint`, `OpExecutionMode LocalSize`, `OpDecorate Binding/DescriptorSet`), USC2 packet emitter, PDS (`DOUTD`/`DOUTU`/`HALT`) encoder, and CDM (`CDMCTRL_KERNEL0` + `CDMCTRL_STREAM_TERMINATE`) stream generator.
  - Wired `vkCreateShaderModule`, `vkDestroyShaderModule`, `vkCreatePipelineLayout`, `vkDestroyPipelineLayout`, `vkCreateComputePipelines`, `vkCreateGraphicsPipelines`, `vkDestroyPipeline`, `vkCmdBindPipeline`, `vkCmdDispatch`, and `vkCmdDraw` into `src/dxt/dxt_icd.cpp`.
- `tests/dxt_drm_test.cpp`: Dual-layer ARM64 verification binary — `ALL TURNIP-DXT TESTS PASSED` on Pixel 10 Pro XL (`58181FDCQ0035M`).

---

## 3. Immediate Next Steps for the Next AI Agent

### Step 1: Populate Real `RGXFWIF_CMD_TDM` & `RGXKickTA3D2` Hardware Kick Submission
1. Populate `RGXFWIF_CMD_TDM` (56 bytes) with `TDM_CTRL_STREAM_BASE` + `TDMCTRL_STREAM_TERMINATE` so `BridgeRGXTDMSubmitTransfer2` (`G=137, F=4`, `in=112`) executes hardware DMA buffer copies/fills.
2. Wire `BridgeRGXCreateHWRTDataSet` (`G=130, F=11`), `BridgeRGXCreateFreeList` (`G=130, F=12`), and `BridgeRGXKickTA3D2` (`G=130, F=10`, `in=256`).

### Step 2: Expand SPIR-V -> USC2 Compiler & Android WSI
- Expand `src/dxt/dxt_shader.cpp` (or integrate Mesa `spirv_to_nir` + `imagination/pvr` USC2 backend) to lower full ALU/SSBO/texture SPIR-V ops into DXT-48-1536 USC2 instructions and upload them to `USC Code` (`Heap[4]`) + `PDS Code and Data` (`Heap[3]`).
- Add `VK_KHR_android_surface` / `ANativeWindow` swapchain presentation via `VK_KHR_swapchain` + `PVR_SYNC_*` export fences.

---

## 4. Documentation Map
- [`README.md`](README.md) — Project overview & build/test quick start
- [`docs/DRM_KERNEL_UAPI.md`](docs/DRM_KERNEL_UAPI.md) — Raw ioctls, 144-function bridge table & wire structs
- [`docs/USC_SHADER_ISA.md`](docs/USC_SHADER_ISA.md) — `libufwriter` -> `libusc` (USC2) -> `Zeus` compiler pipeline & hardware quirks
- [`docs/TURNIP_DXT_ARCHITECTURE.md`](docs/TURNIP_DXT_ARCHITECTURE.md) — Standalone `libvulkan_dxt.so` architecture & roadmap
- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — `libvulkan.powervr_compat.so` architecture
- [`docs/CONFIGURATION.md`](docs/CONFIGURATION.md) — All 11 environment variables & logging guide
- [`docs/POWERVR_DXT_RE.md`](docs/POWERVR_DXT_RE.md) — Pixel 10 Pro XL vendor ELF & `vkjson` report
