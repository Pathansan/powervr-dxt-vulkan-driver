# Configuration & Environment Variables

All runtime behavior of `libvulkan.powervr_compat.so` and `libvulkan_powervr_wrapper.so` is controlled via environment variables. Boolean flags treat `"1"` as enabled and anything else (or unset) as disabled.

---

## Environment Variables Reference

| Variable | Default (`compat` ICD) | Default (`wrapper` ICD) | Effect |
|---|---|---|---|
| `PVR_ICD_EMULATE_BCN` | `0` | `1` | Enables full BC1–BC7 format remapping, image format property remapping, and CPU block decompression during `vkCmdCopyBufferToImage(2)`. |
| `PVR_ICD_SPOOF_BC` | `0` | `1` | Sets `VkPhysicalDeviceFeatures::textureCompressionBC = VK_TRUE` and enables BCn format/image property remapping. |
| `PVR_ICD_SPOOF_PIPELINE_STATS` | `0` | `0` | Sets `VkPhysicalDeviceFeatures::pipelineStatisticsQuery = VK_TRUE` (useful for apps/layers that check for it without strictly needing hardware counters). |
| `PVR_ICD_ALLOW_GPL` | `0` | `0` | By default, `VK_EXT_graphics_pipeline_library` is hidden/disabled because PowerVR DXT GPL can cause pipeline crashes under DXVK. Set `1` to expose it. |
| `PVR_ICD_BLOCK_EDS3` | `0` | `0` | Set `1` to hide `VK_EXT_extended_dynamic_state3` and `VK_EXT_vertex_input_dynamic_state` (enabled by default for DXVK 2.4.1). |
| `PVR_ICD_ALLOW_DESCRIPTOR_BUFFER` | `0` | `0` | By default, `VK_EXT_descriptor_buffer` is hidden. Set `1` to expose it. |
| `PVR_ICD_BLOCK_ROBUSTNESS2` | `0` | `0` | Set `1` to hide `VK_EXT_robustness2` / `VK_KHR_robustness2` (enabled by default for DXVK 2.4.1). |
| `PVR_ICD_ALLOW_HOST_IMAGE_COPY` | `0` | `0` | By default, `VK_EXT_host_image_copy` is hidden. Set `1` to expose it. |
| `PVR_ICD_BLOCK_MAINT56` | `0` | `0` | Set `1` to hide `VK_KHR_maintenance5`, `VK_KHR_maintenance6`, and `VK_KHR_copy_commands2` (enabled by default for DXVK 2.4.1). |
| `PVR_ICD_LOG_FILE` | `/sdcard/Download/pvr_icd.log` | `/sdcard/Download/pvr_icd.log` | File path where ICD initialization, `vkCreateDevice`, `vkAllocateMemory`, and initial draw/copy diagnostics are appended. |
| `PVR_COMPAT_ICD_PATH` | *(auto-search)* | *(auto-search)* | Override path used by `libvulkan_powervr_wrapper.so` to locate `libvulkan.powervr_compat.so`. |

---

## Typical Usage Profiles

### 1. GameNative / Wine / DXVK 2.4.1 (Recommended)
When using `powervr_wrapper_icd.aarch64.json`, `PVR_ICD_EMULATE_BCN=1` and `PVR_ICD_SPOOF_BC=1` are set automatically:
```bash
export VK_ICD_FILENAMES=/path/to/powervr_wrapper_icd.aarch64.json
```
If loading `libvulkan.powervr_compat.so` directly (e.g. via Adrenotools `.zip`), set:
```bash
export PVR_ICD_EMULATE_BCN=1
export PVR_ICD_SPOOF_BC=1
```

### 2. Minimal / Conservative Mode (Fallback if a Game Crashes on Dynamic State or Maint5/6)
```bash
export PVR_ICD_EMULATE_BCN=1
export PVR_ICD_SPOOF_BC=1
export PVR_ICD_BLOCK_EDS3=1
export PVR_ICD_BLOCK_ROBUSTNESS2=1
export PVR_ICD_BLOCK_MAINT56=1
```

---

## Diagnostic Logging

The driver logs both to Android `logcat` (tag `PVR_ICD`) and to `PVR_ICD_LOG_FILE` (default `/sdcard/Download/pvr_icd.log`):

```bash
adb logcat -s PVR_ICD
adb shell cat /sdcard/Download/pvr_icd.log
```

Logged milestones include:
- Backend HAL load (`HMI` -> `vulkan.powervr.so`)
- `vkCreateInstance` result
- `vkCreateDevice` requested extensions and result
- `vkAllocateMemory` result, size, memory type, and FD export status
- Placed `mmap` fallback warnings (if `exported_fd < 0`)
- First 8 `vkCreateImage` calls and first 3 `vkCmdCopyBufferToImage`, `vkCmdCopyBufferToImage2`, and `vkCmdBeginRendering` calls
