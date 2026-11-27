# PowerVR DXT Vulkan Compatibility Driver

A compiled C++17 Vulkan ICD, wrapper ICD, and reverse-engineering repository targeting **Google Pixel 10 Pro XL** (**Google Tensor G5 / Imagination PowerVR D-Series DXT-48-1536 MC1**) for running Windows Vulkan/DirectX applications (DXVK, VKD3D-Proton, Wine/Proton ARM64EC, Winlator, GameNative) on unrooted Android devices.

---

## Documentation Index

| Document | Contents |
|---|---|
| [`docs/DRM_KERNEL_UAPI.md`](docs/DRM_KERNEL_UAPI.md) | Complete reverse-engineered `/dev/dri/renderD128` (`pvrsrvkm`) ioctl table (`0xC0206440` + sync ioctls), all 144 bridge calls across 18 groups, and verified `BridgeConnect` / PMR / DevMem wire structs |
| [`docs/USC_SHADER_ISA.md`](docs/USC_SHADER_ISA.md) | 3-stage OEM shader pipeline (`libufwriter.so` BIL -> `libusc.so` USC2 -> `vulkan.powervr.so` Zeus/PDS), BVNC `71.2.2448.1212` feature bitmasks, and `/vendor/etc/powervr.ini` hardware quirks |
| [`docs/TURNIP_DXT_ARCHITECTURE.md`](docs/TURNIP_DXT_ARCHITECTURE.md) | Architecture & roadmap of `libvulkan_dxt.so` — our standalone Turnip-style open-source Vulkan ICD talking directly to `/dev/dri/renderD128` with zero vendor blobs |
| [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) | Technical deep-dive of `libvulkan.powervr_compat.so` (HAL `HMI` bridge, `x18` guard, `VK_EXT_map_memory_placed`, BC1–BC7 staging pool, TBDR sanitizer) |
| [`docs/CONFIGURATION.md`](docs/CONFIGURATION.md) | Reference for all 11 environment variables, Wine/DXVK/GameNative profiles, and `PVR_ICD` diagnostic logging |
| [`docs/POWERVR_DXT_RE.md`](docs/POWERVR_DXT_RE.md) | Pixel 10 Pro XL `/vendor/lib64` ELF analysis, `/gpu0@34800000` sysfs/devfreq clock table (198–1094 MHz), and `vkjson` hardware topology |
| [`AGENT.md`](AGENT.md) | Complete AI Agent handoff log, actions performed, verification status, and exact next steps for continuing Turnip-DXT development |

---

## Key Capabilities

1. **Compiled Android Vulkan HAL -> Khronos ICD Bridge (`libvulkan.powervr_compat.so`)**
   - Exports standard Khronos ICD entry points (`vk_icdNegotiateLoaderICDInterfaceVersion`, `vk_icdGetInstanceProcAddr`, `vk_icdGetPhysicalDeviceProcAddr`) as well as Android HAL `HMI` (`hwvulkan_module_t`).
   - Loads `/vendor/lib64/hw/vulkan.powervr.so` via `HMI -> open("vk0")`.
2. **Standalone Wrapper ICD (`libvulkan_powervr_wrapper.so`)**
   - Drop-in `VK_ICD_FILENAMES=powervr_wrapper_icd.aarch64.json` wrapper for Wine/Winlator/FEX/Box64 that enables BCn texture emulation and TBDR dynamic-rendering sanitization by default.
3. **User-Space `VK_EXT_map_memory_placed` Emulation**
   - Advertises `VK_EXT_map_memory_placed` (`minPlacedMemoryMapAlignment = 4096`) for Wine/Proton WoW64.
   - Attaches `VkExportMemoryAllocateInfo` (`OPAQUE_FD_BIT` with `DMA_BUF_BIT_EXT` fallback) on host-visible `vkAllocateMemory` calls, caches exported FDs via `vkGetMemoryFdKHR`, and services `vkMapMemory2KHR(VK_MEMORY_MAP_PLACED_BIT_EXT)` via `mmap(..., MAP_SHARED | MAP_FIXED)`.
   - Handles `vkUnmapMemory2KHR(VK_MEMORY_UNMAP_RESERVE_BIT_EXT)` by re-reserving the virtual range with `PROT_NONE` anonymous `mmap`.
4. **`VK_EXT_memory_budget` Emulation**
   - Reads live `MemAvailable` from `/proc/meminfo` and tracks per-heap Vulkan allocations to populate `VkPhysicalDeviceMemoryBudgetPropertiesEXT`.
5. **BC1–BC7 Texture Decompression (`src/pvr_bcn.cpp`)**
   - PowerVR DXT-48-1536 MC1 lacks native hardware BCn decompression. When `PVR_ICD_EMULATE_BCN=1` or `PVR_ICD_SPOOF_BC=1`, the driver:
     - Remaps `vkGetPhysicalDeviceFormatProperties(2)`, `vkGetPhysicalDeviceImageFormatProperties(2)`, `vkCreateImage`, and `vkCreateImageView` from BC1–BC7 to `RGBA8` / `R8` / `RG8` / `RGBA16F`.
     - Decompresses BC1, BC2, BC3, BC4, BC5, BC6H, and BC7 blocks on CPU during `vkCmdCopyBufferToImage` and `vkCmdCopyBufferToImage2`.
     - Uses a **fence-tracked reusable staging buffer pool** (`free_staging` capped at 32 MB, reclaimed on `vkQueueSubmit`, `vkResetCommandBuffer`, `vkFreeCommandBuffers`, and `vkDeviceWaitIdle`) to avoid per-upload allocations and memory leaks.
6. **PowerVR TBDR Dynamic Rendering Sanitizer (`src/pvr_tbdr.cpp`)**
   - Strips `VK_NULL_HANDLE` depth/stencil attachments, normalizes `layerCount == 0 -> 1`, and marks null color attachments `DONT_CARE` in `vkCmdBeginRendering` (working around missing `VK_EXT_dynamic_rendering_unused_attachments`).
7. **ARM64EC `x18` TEB Guard (`src/x18_guard.h`)**
   - Saves and restores `x18` around every call into vendor AAPCS64 libraries so Wine/Proton ARM64EC Thread Environment Block pointers are never clobbered.
8. **Conservative Extension Filtering**
   - Filters out broken/problematic vendor extensions by default (`VK_EXT_graphics_pipeline_library`, `VK_EXT_descriptor_buffer`, `VK_EXT_host_image_copy`) while keeping DXVK 2.4.1 essentials (`robustness2`, `copy_commands2`, `maintenance5/6`, `extended_dynamic_state3`) enabled with opt-out env flags.

---

## Repository Layout

```text
powervr-dxt-vulkan-driver/
├── CMakeLists.txt                       # Builds compat ICD, wrapper ICD, and pvr_icd_test
├── include/pvr_icd.h                    # Android HAL (HMI) & VK_EXT_map_memory_placed structs
├── manifests/
│   ├── powervr_wrapper_icd.aarch64.json # Khronos ICD JSON for libvulkan_powervr_wrapper.so
│   └── VkLayer_powervr_compat.json      # Optional explicit layer manifest
├── src/
│   ├── icd_main.cpp                     # Core ICD, memory/extension/BCn/TBDR hooks & staging pool
│   ├── pvr_wrapper.cpp                  # Standalone wrapper ICD entrypoint
│   ├── pvr_bcn.cpp / pvr_bcn.h          # BC1–BC7 CPU block decoders & format mapping
│   ├── pvr_tbdr.cpp / pvr_tbdr.h        # vkCmdBeginRendering TBDR attachment sanitizer
│   ├── pnext_utils.h                    # Zero-copy / arena pNext chain filter
│   ├── x18_guard.h                      # ARM64EC x18 save/restore RAII guard
│   ├── log.cpp / log.h                  # Logcat (PVR_ICD) + file logger
│   ├── icd.map / wrapper.map            # Symbol visibility version scripts
├── tests/
│   └── pvr_icd_test.cpp                 # On-device ARM64 verification harness
├── tools/
│   ├── package_wcp.py                   # Packages .wcp and Adrenotools .zip
│   └── re_analyze.py                    # ELF/symbol/string analyzer for vendor blobs
└── docs/
    ├── ARCHITECTURE.md                  # Detailed technical architecture
    ├── CONFIGURATION.md                 # Environment variables & tuning guide
    └── POWERVR_DXT_RE.md                # Pixel 10 Pro XL GPU reverse-engineering report
```

---

## Building & Testing

### Automated Builds (GitHub Actions)
Every push to `main` runs [`.github/workflows/build.yml`](.github/workflows/build.yml) with Android NDK `r27c` (`arm64-v8a`, `android-29`) and publishes:
- `powervr-dxt-compat-adrenotools.zip` (for GameNative / Adrenotools Driver Manager)
- `powervr-dxt-compat-driver.wcp` (for Winlator / GameNative ContentsManager)
- `libvulkan.powervr_compat.so`, `libvulkan_powervr_wrapper.so`, `pvr_icd_test`, and manifests

### Local Build (Android NDK)
```bash
cmake -B build -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-29 \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build

python3 tools/package_wcp.py \
  --so build/libvulkan.powervr_compat.so \
  --out dist/powervr-dxt-compat-driver.wcp \
  --adrenotools-zip dist/powervr-dxt-compat-adrenotools.zip
```

### On-Device Verification (`pvr_icd_test`)
```bash
adb push build/libvulkan.powervr_compat.so /data/local/tmp/
adb push build/pvr_icd_test /data/local/tmp/
adb shell "chmod +x /data/local/tmp/pvr_icd_test && /data/local/tmp/pvr_icd_test /data/local/tmp/libvulkan.powervr_compat.so"
```
`pvr_icd_test` verifies:
- `HMI` and `vk_icd*` exports
- `vkCreateInstance` and `vkEnumeratePhysicalDevices`
- `VK_EXT_map_memory_placed` and `VK_EXT_memory_budget` advertisement & `VK_EXT_graphics_pipeline_library` filtering
- `BC1_RGBA_UNORM` format & image format property emulation
- `vkCreateDevice`, `VK_EXT_map_memory_placed` (`vkMapMemory2KHR` / `vkUnmapMemory2KHR`), BC1 `vkCmdCopyBufferToImage2` decode, and `vkCmdBeginRendering` TBDR pixel readback.
