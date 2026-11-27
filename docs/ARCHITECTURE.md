# Driver Architecture

This document explains the internal design of `libvulkan.powervr_compat.so` (`src/icd_main.cpp`) and `libvulkan_powervr_wrapper.so` (`src/pvr_wrapper.cpp`).

---

## 1. Loading & Dispatch Topology

```text
Wine / DXVK / VKD3D / Android Vulkan App
   │
   ├── (Option A: Direct ICD / GameNative Adrenotools)
   │     └── libvulkan.powervr_compat.so
   │
   └── (Option B: VK_ICD_FILENAMES=powervr_wrapper_icd.aarch64.json)
         └── libvulkan_powervr_wrapper.so  (sets PVR_ICD_EMULATE_BCN=1, PVR_ICD_SPOOF_BC=1)
               └── libvulkan.powervr_compat.so
                     └── /vendor/lib64/hw/vulkan.powervr.so (via HMI -> hwvulkan_module_t::open("vk0"))
```

### Dual Entry Points (`src/icd.map`)
`libvulkan.powervr_compat.so` exports both:
- **Khronos ICD symbols:** `vk_icdNegotiateLoaderICDInterfaceVersion` (caps at v5), `vk_icdGetInstanceProcAddr`, `vk_icdGetPhysicalDeviceProcAddr`, `vkGetInstanceProcAddr`, `vkGetDeviceProcAddr`.
- **Android Vulkan HAL symbol:** `HMI` (`pvr_hw_module_t`, `HARDWARE_MODULE_TAG`, `HWVULKAN_DEVICE_0`).

When `BackendLoader::ensure_loaded()` runs, it `dlopen`s `/vendor/lib64/hw/vulkan.powervr.so`, checks `hmi != &HMI` to prevent self-recursion, and calls `hmi->methods->open(hmi, "vk0", &dev)` to obtain `CreateInstance`, `EnumerateInstanceExtensionProperties`, and `GetInstanceProcAddr`.

---

## 2. ARM64EC `x18` TEB Register Guard (`src/x18_guard.h`)

On Windows ARM64 / ARM64EC (used by Wine/Proton WoW64), register `x18` holds the **Thread Environment Block (TEB)** pointer. Standard Android AAPCS64 binaries (including `vulkan.powervr.so`, `libsrv_um.so`, and `libusc.so`) treat `x18` as a platform-reserved scratch register and may overwrite it.

Every vendor driver call in `icd_main.cpp`, `pvr_wrapper.cpp`, and `pvr_tbdr.cpp` is wrapped in `PvrX18Guard`:
- **Entry:** `mov <saved>, x18`
- **Exit:** `mov x18, <saved>`

---

## 3. `VK_EXT_map_memory_placed` Emulation (`src/icd_main.cpp`)

Wine/Proton WoW64 requires `VK_EXT_map_memory_placed` to map Vulkan `VkDeviceMemory` at predetermined virtual addresses (`pPlacedAddress`) inside the 32-bit/WoW64 address space. PowerVR DXT does not support `VK_EXT_map_memory_placed` or `VK_EXT_external_memory_host`, but **does** support `VK_KHR_external_memory_fd` and `VK_EXT_external_memory_dma_buf`.

### Emulation Flow
1. **Advertisement:**
   - `vkEnumerateDeviceExtensionProperties` injects `VK_EXT_map_memory_placed` (spec v1).
   - `vkGetPhysicalDeviceFeatures2` sets `memoryMapPlaced = VK_TRUE`, `memoryMapRangePlaced = VK_TRUE`, `memoryUnmapReserve = VK_TRUE`.
   - `vkGetPhysicalDeviceProperties2` sets `minPlacedMemoryMapAlignment = 4096`.
2. **Device Creation (`vkCreateDevice`):**
   - Strips `VK_EXT_map_memory_placed` and `VK_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT` from `VkDeviceCreateInfo`.
   - Automatically enables `VK_KHR_external_memory_fd` and `VK_EXT_external_memory_dma_buf`.
3. **Allocation (`vkAllocateMemory`):**
   - Filters `VK_STRUCTURE_TYPE_MEMORY_MAP_PLACED_INFO_EXT` and `1000178000` from `pNext` using `PvrPNextArena`.
   - On `HOST_VISIBLE` memory types, chains `VkExportMemoryAllocateInfo(VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT)`.
   - If `OPAQUE_FD_BIT` fails, retries with `VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT`, then falls back to non-exported allocation.
   - On success, exports and caches `exported_fd` via `vkGetMemoryFdKHR`.
4. **Placed Mapping (`vkMapMemory2KHR` / `vkUnmapMemory2KHR`):**
   - When `VK_MEMORY_MAP_PLACED_BIT_EXT` and `pPlacedAddress` are present and `exported_fd >= 0`, maps the FD directly at `pPlacedAddress` with `mmap(pPlacedAddress, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, offset)`.
   - Falls back to native `vkMapMemory` if no exportable FD exists.
   - On `vkUnmapMemory2KHR`: if `VK_MEMORY_UNMAP_RESERVE_BIT_EXT` is set, replaces the mapping with `mmap(..., PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0)`; otherwise calls `munmap`.

---

## 4. `VK_EXT_memory_budget` Emulation

`vkGetPhysicalDeviceMemoryProperties2` intercepts `VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT`:
- Reads `MemAvailable` from `/proc/meminfo` for Heap 0 (`min(MemAvailable, heapSize)`).
- Tracks live `g_heap_usage[heap_index]` across `vkAllocateMemory` and `vkFreeMemory`.

---

## 5. BC1–BC7 Software Decompression & Staging Pool (`src/pvr_bcn.cpp`)

PowerVR DXT-48-1536 MC1 lacks hardware BCn block decompression. When `PVR_ICD_EMULATE_BCN=1` or `PVR_ICD_SPOOF_BC=1`:

### Format Mapping Table
| Source BCn Format | Fallback Vulkan Format | Bytes / Block | Dst Bytes / Pixel |
|---|---|---|---|
| `BC1_RGB_UNORM`, `BC1_RGBA_UNORM`, `BC2_UNORM`, `BC3_UNORM`, `BC7_UNORM` | `VK_FORMAT_R8G8B8A8_UNORM` | 8 (BC1), 16 (BC2/3/7) | 4 |
| `BC1_RGB_SRGB`, `BC1_RGBA_SRGB`, `BC2_SRGB`, `BC3_SRGB`, `BC7_SRGB` | `VK_FORMAT_R8G8B8A8_SRGB` | 8 (BC1), 16 (BC2/3/7) | 4 |
| `BC4_UNORM` / `BC4_SNORM` | `VK_FORMAT_R8_UNORM` / `VK_FORMAT_R8_SNORM` | 8 | 1 |
| `BC5_UNORM` / `BC5_SNORM` | `VK_FORMAT_R8G8_UNORM` / `VK_FORMAT_R8G8_SNORM` | 16 | 2 |
| `BC6H_UFLOAT` / `BC6H_SFLOAT` | `VK_FORMAT_R16G16B16A16_SFLOAT` | 16 | 8 |

### Hooks & Staging Lifecycle
1. `vkGetPhysicalDeviceFormatProperties(2)` and `vkGetPhysicalDeviceImageFormatProperties(2)` query the vendor driver using the mapped fallback format (plus `VK_IMAGE_USAGE_TRANSFER_DST_BIT`).
2. `vkCreateImage` / `vkCreateImageView` rewrite BCn formats to their fallback format and track `g_bcn_images[image]`.
3. `vkCmdCopyBufferToImage` and `vkCmdCopyBufferToImage2`:
   - Look up `srcBuffer`'s bound `VkDeviceMemory` (using cached `placed_addr` directly if available, else `vkMapMemory`).
   - Acquire a host-visible `TRANSFER_SRC` staging buffer from `free_staging` (best-fit up to `2x` size) or allocate a new one.
   - Decode each `VkBufferImageCopy` region (supporting `bufferRowLength`, `bufferImageHeight`, and 3D `depth` slices) into the staging buffer and issue `CmdCopyBufferToImage` with `dst_regions`.
   - Attach the staging buffer to `cmd_staging[commandBuffer]`.
4. **Fence-Tracked Reclamation:**
   - On `vkQueueSubmit` / `vkQueueSubmit2`, `cmd_staging` for submitted command buffers is moved to `in_flight_staging` with a recycled `VkFence` from `free_fences`.
   - Subsequent submits poll `vkGetFenceStatus` and recycle completed staging buffers back into `free_staging` (capped at `32 MB`; excess buffers are destroyed).
   - `vkResetCommandBuffer`, `vkFreeCommandBuffers`, `vkDeviceWaitIdle`, and `vkDestroyDevice` also reclaim/destroy any remaining buffers cleanly.

---

## 6. PowerVR TBDR Dynamic Rendering Sanitizer (`src/pvr_tbdr.cpp`)

PowerVR DXT does not support `VK_EXT_dynamic_rendering_unused_attachments`. `pvr_tbdr_begin_rendering()` sanitizes `VkRenderingInfo` before forwarding to `vkCmdBeginRendering`:
- Forces `layerCount = 1` if `layerCount == 0`.
- Sets `pDepthAttachment = nullptr` / `pStencilAttachment = nullptr` if `imageView == VK_NULL_HANDLE`.
- For any color attachment with `imageView == VK_NULL_HANDLE` (using stack storage for `<= 8` attachments to avoid heap allocation on the hot path), forces `loadOp = DONT_CARE`, `storeOp = DONT_CARE`, and `resolveMode = NONE`.

---

## 7. `pNext` Chain Filtering (`src/pnext_utils.h`)

`PvrPNextArena::filter()` removes unsupported `sType` nodes from `pNext` chains:
- **No skipped nodes:** returns `pNext` unchanged (zero-copy).
- **Only leading nodes skipped:** advances past them and returns the tail pointer (zero-copy).
- **Mid-chain skipped nodes:** clones only the kept prefix structs up to the last skipped node into `arena.blocks` and splices onto the untouched tail.
