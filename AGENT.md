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

### Phase C — Standalone Turnip-Style Driver Foundation (`libvulkan_dxt.so`, Commit `8715cb9`, CI `#46023588489` Success)
Created a standalone open-source Vulkan 1.3 ICD with **zero vendor library dependencies**:
- `src/dxt/pvr_uapi.h`: Packed wire structs & ioctl definitions for `/dev/dri/renderD128`.
- `src/dxt/dxt_drm.h` / `src/dxt/dxt_drm.cpp`: Direct `open("/dev/dri/renderD128")`, `DRM_IOCTL_VERSION`, `BridgeConnect`, clock/SLC/heap enumeration, `BridgeDevmemIntCtxCreate`, `BridgePhysmemNewRamBackedPMR`, `BridgePhysmemExportDmaBuf`, `BridgePhysmemExportGemHandle`, and `mmap(MAP_SHARED | MAP_FIXED)`.
- `src/dxt/dxt_icd.cpp` + `src/dxt/dxt.map` + `manifests/powervr_dxt_icd.aarch64.json`: Standalone Khronos ICD (`libvulkan_dxt.so`).
- `tests/dxt_drm_test.cpp`: Dual-layer ARM64 verification binary (Layer 1 raw `renderD128` UAPI + Layer 2 `libvulkan_dxt.so`).

---

## 3. Immediate Next Steps for the Next AI Agent

### Step 1: Run `dxt_drm_test` Live on Pixel 10 Pro XL (When USB Reconnected)
The ARM64 binaries are already built in GitHub Actions release `latest` (`libvulkan_dxt.so`, `dxt_drm_test`). When the Pixel 10 Pro XL is connected via ADB:
```bash
adb push libvulkan_dxt.so /data/local/tmp/
adb push dxt_drm_test /data/local/tmp/
adb shell "chmod +x /data/local/tmp/dxt_drm_test && /data/local/tmp/dxt_drm_test /data/local/tmp/libvulkan_dxt.so"
```
- **What to verify:** Confirm `BridgeConnect` returns `BVNC=71.2.2448.1212`, inspect the printed GPU virtual memory heaps (`General`, `PDS`, `USC`, etc.), and confirm `BridgePhysmemNewRamBackedPMR` + `BridgePhysmemExportDmaBuf` + `mmap` succeed.
- **If `BridgeConnect` returns non-zero `eError`:** Check `BridgeAlignmentCheck` (G=1, F=10, 36 uint32s at `libsrv_um.so:0x06a364`) or `ui32Flags` (`0x20` vs `0x60`), and verify the exact struct padding of `PvrBridgeNewRamBackedPmrIn` against `libsrv_um.so:0x081660..0x0816bc`.

### Step 2: GPU Virtual Address Mapping (`DevMem`)
Implement in `src/dxt/dxt_drm.cpp`:
- `BridgeDevmemIntHeapCreate` (G=6, F=11, `in=16`, `out=12`)
- `BridgeDevmemIntReserveRangeAndMapPMR` (G=6, F=16, `in=40`, `out=12`)
- `BridgeDevmemIntUnreserveRange` (G=6, F=17, `in=8`, `out=4`)
Disassemble `libsrv_um.so` at `0x081994` and `0x081a28` to confirm exact field order before coding.

### Step 3: Hardware GPU Execution — TDM Transfer & CDM Compute
1. **TDM (Transfer Data Master — Hardware DMA Copy/Fill):**
   - Disassemble `BridgeRGXTDMCreateTransferContext` (G=137, F=0 @ `0x0844ec`, `in=44`, `out=12`) and `BridgeRGXTDMSubmitTransfer2` (G=137, F=4 @ `0x0846c8`, `in=112`, `out=8`).
   - Replace CPU `memcpy` in `dxt_vkQueueSubmit` with real hardware TDM kicks.
2. **CDM (Compute Data Master — Real USC2 Shader Execution):**
   - Disassemble `BridgeRGXCreateComputeContext` (G=129, F=0 @ `0x0829d4`, `in=56`, `out=12`) and `BridgeRGXKickCDM` (G=129, F=8 @ `0x082dc8`, `in=112`, `out=12`).
   - Emit a minimal PDS + USC2 compute shader (`END` / buffer write) to prove real GPU shader execution on `/dev/dri/renderD128`.

### Step 4: Graphics Pipeline & Mesa NIR Integration
- Disassemble `BridgeRGXCreateRenderContext` (G=130, F=13 @ `0x0842cc`), `BridgeRGXCreateHWRTDataSet` (G=130, F=11), and `BridgeRGXCreateFreeList` (G=130, F=12).
- Port Mesa's `spirv_to_nir` + `imagination/pvr` compiler infrastructure to Series DXT USC2 (`BVNC 71.2.2448.1212`) on top of `src/dxt/dxt_drm.cpp`.

---

## 4. Documentation Map
- [`README.md`](README.md) — Project overview & build/test quick start
- [`docs/DRM_KERNEL_UAPI.md`](docs/DRM_KERNEL_UAPI.md) — Raw ioctls, 144-function bridge table & wire structs
- [`docs/USC_SHADER_ISA.md`](docs/USC_SHADER_ISA.md) — `libufwriter` -> `libusc` (USC2) -> `Zeus` compiler pipeline & hardware quirks
- [`docs/TURNIP_DXT_ARCHITECTURE.md`](docs/TURNIP_DXT_ARCHITECTURE.md) — Standalone `libvulkan_dxt.so` architecture & roadmap
- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — `libvulkan.powervr_compat.so` architecture
- [`docs/CONFIGURATION.md`](docs/CONFIGURATION.md) — All 11 environment variables & logging guide
- [`docs/POWERVR_DXT_RE.md`](docs/POWERVR_DXT_RE.md) — Pixel 10 Pro XL vendor ELF & `vkjson` report
