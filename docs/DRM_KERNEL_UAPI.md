# Pixel 10 Pro XL `pvrsrvkm` DRM Kernel UAPI Reference

This document records the reverse-engineered Linux DRM and Imagination `pvrsrvkm` bridge UAPI extracted from `/vendor/lib64/libsrv_um.so` and verified against `/dev/dri/renderD128` on the **Google Pixel 10 Pro XL** (`Tensor G5 / PowerVR DXT-48-1536 MC1`, `BVNC 71.2.2448.1212`, DDK `26.1` build `0x006a5136`).

---

## 1. Kernel Device & Sysfs Topology

| Property | Observed Value |
|---|---|
| Render Node | `/dev/dri/renderD128` (`crw-rw-rw-`, major `226`, minor `128`) |
| Kernel Platform Driver | `pvrsrvkm` (`/sys/bus/platform/drivers/pvrsrvkm`) |
| Device Tree Node | `/gpu0@34800000` (`google,lga-gpu`, `img,gpu`) |
| IOMMU | ARM SMMUv3 @ `0x34c00000` (`iommu_group 18`) |
| Devfreq Node | `/sys/class/drm/renderD128/device/devfreq/34f00000.gpu0` |
| GPU Clock OPPs (15 steps) | `198, 253, 300, 396, 448, 512, 576, 633, 691, 748, 806, 864, 921, 998, 1094` MHz |
| APM Latency / Max Deferral | `apm_latency_ms = 1`, `scheduling_max_deferral = 2` |

---

## 2. Raw `ioctl` Table (Extracted from all 15 `ioctl` call sites in `libsrv_um.so`)

| Hex Request | `_IOC` Macro | Name | Struct Size | Target FD |
|---|---|---|---|---|
| `0xC0406400` | `_IOWR('d', 0x00, struct drm_version)` | `DRM_IOCTL_VERSION` | 64 B | `/dev/dri/renderD128` |
| `0xC0106407` | `_IOWR('d', 0x07, struct drm_unique)` | `DRM_IOCTL_GET_UNIQUE` / `SET_BUSID` | 16 B | `/dev/dri/renderD128` |
| `0x40086409` | `_IOW('d', 0x09, struct drm_gem_close)` | `DRM_IOCTL_GEM_CLOSE` | 8 B | `/dev/dri/renderD128` |
| `0xC00C642D` | `_IOWR('d', 0x2d, struct drm_prime_handle)` | `DRM_IOCTL_PRIME_HANDLE_TO_FD` | 12 B | `/dev/dri/renderD128` |
| `0xC0206440` | `_IOWR('d', 0x40, struct drm_pvr_srvkm_cmd)` | **`DRM_IOCTL_PVR_SRVKM_CMD`** | 32 B | `/dev/dri/renderD128` |
| `0x40206441` | `_IOW('d', 0x41, char[32])` | `PVR_SYNC_IOC_RENAME` | 32 B | Sync timeline FD |
| `0x00006442` | `_IO('d', 0x42)` | `PVR_SYNC_IOC_FORCE_SW_ONLY` | 0 B | Sync timeline FD |
| `0xC0306443` | `_IOWR('d', 0x43, struct pvr_sw_sync_create)` | `PVR_SW_SYNC_IOC_CREATE_FENCE` | 48 B | Sync timeline FD |
| `0x80086444` | `_IOR('d', 0x44, uint64_t)` | `PVR_SW_SYNC_IOC_INC` | 8 B | Sync timeline FD |
| `0xC0306446` | `_IOWR('d', 0x46, ...)` | `PVR_EXP_FENCE_SYNC_FORCE` | 48 B | Export fence FD |
| `0xC0306447` | `_IOWR('d', 0x47, ...)` | `PVR_SYNC_CREATE_EXPORT_FENCE_CMD` | 48 B | Export fence FD |

### Master Bridge Dispatch (`0xC0206440` @ `libsrv_um.so:0x03ba90`)
```c
struct drm_pvr_srvkm_cmd {
    uint32_t bridge_id;       // +0x00 (masked with 0xff)
    uint32_t bridge_func_id;  // +0x04
    uint64_t in_data_ptr;     // +0x08
    uint64_t out_data_ptr;    // +0x10
    uint32_t in_data_size;    // +0x18
    uint32_t out_data_size;   // +0x1c
}; // 32 bytes; retries on EINTR (4) and EAGAIN (11)
```

---

## 3. Complete Bridge Group Map (144 Call Sites Across 18 Groups)

| Group ID | Hex | Subsystem | Function Count | Key Functions |
|---:|---|---|---:|---|
| 1 | `0x01` | `SRVCORE` | 22 | `BridgeConnect` (F=0), `BridgeDisconnect` (F=1), `BridgeGetDevClockSpeed` (F=8), `BridgeAlignmentCheck` (F=10), `BridgeGetDeviceStatus` (F=11), `BridgeGetMultiCoreInfo` (F=12), `BridgeGetSLCSize` (F=17), `BridgeGetUSCTimerFreq` (F=20), `BridgeGetMaxClockSpeed` (F=21) |
| 2 | `0x02` | `SYNC` | 5 | `BridgeAllocSyncPrimitiveBlock` (F=0), `BridgeFreeSyncPrimitiveBlock` (F=1), `BridgeSyncPrimSet` (F=2) |
| 6 | `0x06` | `MM` | 31 | `BridgePMRUnrefPMR` (F=7), `BridgePhysmemNewRamBackedPMR` (F=8), `BridgeDevmemIntCtxCreate` (F=9), `BridgeDevmemIntHeapCreate` (F=11), `BridgeDevmemIntReserveRangeAndMapPMR` (F=16), `BridgeHeapCfgHeapCount` (F=23), `BridgeHeapCfgHeapDetails` (F=25) |
| 8 | `0x08` | `MMEXTMEM` | 3 | `BridgeDevmemIntExportCtx`, `BridgeDevmemIntUnexportCtx`, `BridgeDevmemIntAcquireRemoteCtx` |
| 11 | `0x0b` | `DMABUF` | 4 | `BridgePhysmemImportDmaBuf` (F=0), `BridgePhysmemExportDmaBuf` (F=1), `BridgePhysmemExportGemHandle` (F=2), `BridgePhysmemImportSparseDmaBuf` (F=3) |
| 13 | `0x0d` | `CACHE` | 2 | `BridgeCacheOpQueue` (F=0), `BridgeCacheOpExec` (F=1) |
| 15 | `0x0f` | `PVRTL` | 8 | Transport Layer stream open/acquire/release/discover |
| 19 | `0x13` | `DEVMEMHISTORY` | 5 | Device memory history tracking |
| 22 | `0x16` | `MMWRAPEXTMEM` | 1 | `BridgePhysmemWrapExtMem` |
| 23 | `0x17` | `SYNCTRACKING` | 2 | `BridgeSyncRecordAdd`, `BridgeSyncRecordRemoveByHandle` |
| 25 | `0x19` | `DI` | 5 | Debug Info context/read/write/list |
| 129 | `0x81` | `RGXCMP` | 8 | `BridgeRGXCreateComputeContext` (F=0, in=56, out=12), `BridgeRGXDestroyComputeContext` (F=1), `BridgeRGXFlushComputeData` (F=2), `BridgeRGXKickCDM` (F=8, in=112, out=12) |
| 130 | `0x82` | `RGXTA3D` | 13 | `BridgeRGXCreateRenderContext` (F=13, in=72, out=12), `BridgeRGXCreateHWRTDataSet` (F=11, in=50, out=12), `BridgeRGXCreateFreeList` (F=12, in=41, out=12), `BridgeRGXCreateZSBuffer` (F=1) |
| 132 | `0x84` | `RGXFWDBG` | 13 | Firmware debug / log / HCS deadline / priority |
| 134 | `0x86` | `RGXHWPERF` | 9 | HWPerf counter blocks & BVNC feature flags |
| 136 | `0x88` | `RGXKICKSYNC` | 3 | `BridgeRGXCreateKickSyncContext` (F=0), `BridgeRGXKickSync` (F=2, in=64, out=8) |
| 137 | `0x89` | `RGXTQ2` | 6 | `BridgeRGXTDMCreateTransferContext` (F=0, in=44, out=12), `BridgeRGXTDMSubmitTransfer2` (F=4, in=112, out=8) |
| 138 | `0x8a` | `RGXTIMERQUERY` | 3 | `BridgeRGXBeginTimerQuery`, `BridgeRGXEndTimerQuery`, `BridgeRGXQueryTimer` |

---

## 4. Verified Handshake & Core Wire Structs

### `BridgeConnect` (G=1, F=0, `in=16`, `out=17`)
Handshake constants observed in `OpenServicesDevice` (`libsrv_um.so:0x03b494..0x03b4bc`):
- `ui32BuildOptions = 0x80020010`
- `ui32DDKVersion   = 0x001a0001` (DDK `26.1`)
- `ui32DDKBuild     = 0x006a5136` (`6967606`)
- `ui32Flags        = 0x00000020` (native fence sync)

Returns `ui64BVNC = 0x00470002099004bc` (`71.2.2448.1212`), `eError = 0`, `ui32CapabilityFlags`, and `ui8KernelArch = 64`.

### `BridgePhysmemNewRamBackedPMR` (G=6, F=8, `in=56`, `out=20`)
Allocates physical RAM-backed GPU memory (4 KiB pages, `log2_page_size = 12`). Followed by:
- `BridgePhysmemExportDmaBuf` (G=11, F=1, `in=8`, `out=8`) -> Linux DMA-BUF FD for `mmap()` and `VK_EXT_map_memory_placed`
- `BridgePhysmemExportGemHandle` (G=11, F=2, `in=8`, `out=8`) -> DRM GEM handle (closed with `DRM_IOCTL_GEM_CLOSE`)
- `BridgePMRUnrefPMR` (G=6, F=7, `in=8`, `out=4`) -> releases kernel PMR reference

Full C++ packed definitions live in [`src/dxt/pvr_uapi.h`](../src/dxt/pvr_uapi.h) and are implemented in [`src/dxt/dxt_drm.cpp`](../src/dxt/dxt_drm.cpp).
