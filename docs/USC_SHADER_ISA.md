# PowerVR DXT-48-1536 Shader Compiler (`libufwriter.so` & `libusc.so`) & Hardware Pipeline Notes

This document summarizes the OEM shader compilation pipeline and hardware architecture extracted from `/vendor/lib64/libufwriter.so` (55.3 MB), `/vendor/lib64/libusc.so` (2.67 MB), `/vendor/lib64/hw/vulkan.powervr.so` (`Zeus`, 3.21 MB), and `/vendor/etc/powervr.ini` on the Pixel 10 Pro XL (`BVNC 71.2.2448.1212`).

---

## 1. Three-Stage OEM Shader Pipeline

```text
SPIR-V Binary (from VkShaderModule)
   │
   ▼  libufwriter.so (55.3 MB — LLVM/SPIR-V -> UniFlex IR)
      BILInit() -> BILParseStream() / BILParseStreams() -> BILExtractEntryPoint()
      (also hosts GLSLCompileToUniflex and OCLBuildProgram)
   │
   ▼  UniFlex Intermediate Representation (tagUNIFLEX_INSTR / tagUNIFLEX_CONSTBUFFERDESC)
   │
   ▼  libusc.so (2.67 MB — UniFlex -> PowerVR DXT USC2 Hardware Binary)
      PVRUniFlexCreateContext() -> PVRUniFlexCompileToHw() -> tagUNIFLEX_HW
      PVRUniFlexGenerateEndOfTileProgram() / PVRUniFlexCreateRenderTargetSetup()
   │
   ▼  vulkan.powervr.so ("Zeus" — PDS Program Synthesis & Command Stream Encoding)
      CompilePDSProgram() / ExtractPDSProgram() / CopyPDSShader() / CopyUSCShader()
      -> Submitted via libsrv_um.so (RGXKickCDM / RGXKickTA / RGXTDMSubmitTransfer2)
```

---

## 2. Architecture Identification: Series DXT / USC2 (`BVNC 71.2.2448.1212`)

Analysis of `libsrv_um.so` (`RGXPopulateFeatureConfig` @ `0x056060`, BVNC table @ `0x01ad98`) and `/vendor/etc/powervr.ini` confirms:
- **BVNC:** `71.2.2448.1212` (`B=71` = Series DXT / Volcanic-lineage architecture, `V=2`, `N=2448`, `C=1212`).
- **BVNC Feature Bitmask (Entry 14 @ `0x01ad98 + 14 * 0x70`):**
  - `f0 = 0xddffe7aab7bffdbf`
  - `f1 = 0x3fa7fcfd7bfffbfb`
  - `f2 = 0xffffd9ae7c7fd6d7`
- **Shader Core:** **USC2** (confirmed by `USC2F16OverflowToMax`, `USC2F32OverflowToMax`, `USC2DisableF16ALU`, `USC2DisableFOPVectorisation`, `USC2DisableLMSubgroups`, `USC2EnableGather4Opt`, `USC2DisableBRN76829WA`, `USC2RoundingModes` in `libusc.so`).
- **Tile / Memory Subsystem:**
  - **TBDR** (Tile-Based Deferred Rendering) with **FBCDC** (Frame Buffer Compression / Decompression Controller — controllable via `DisableFBCDC` / `DisableFBCDCTilePacking`).
  - **PDS** (Programmable Data Store — e.g. `PDSFragBufferSize=4096`) drives shader dispatch, vertex attribute fetch (`PSC_VERTEXFETCH`), ID fetch (`PSC_IDFETCH`), and uniform/constant DMA into USC2 shared registers.
  - **End-of-Tile (PBE) Programs:** Emitted by `PVRUniFlexGenerateEndOfTileProgram` to flush on-chip tile buffers to DRAM.

---

## 3. Exported Compiler Interfaces

### `libufwriter.so` (31 Exports)
- **SPIR-V (BIL = Binary Intermediate Language):** `BILInit`, `BILParseStream`, `BILParseStreams`, `BILExtractEntryPoint`, `BILEntryPointUsesViewportIndex`, `BILDeInit`, `BILDestroy`
- **GLSL:** `GLSLInitCompiler`, `GLSLCompileToUniflex`, `GLSLGetSupportedLanguageVersions`, `GLSLShutDownCompiler`, `GLSLFreeCompiledUniflexProgram`, `GLSLFreeComputeKernel`
- **OpenCL / Binary Cache:** `OCLBuildProgram`, `OCLCompileProgram`, `OCLLinkProgram`, `OCLFinaliseKernel`, `RGXBS_CreateBinary`, `RGXBS_UpdateBinary`

### `libusc.so` (26 Exports)
- **Core Compiler:** `PVRUniFlexCreateContext`, `PVRUniFlexDestroyContext`, `PVRUniFlexInitInst`, `PVRUniFlexCompileToHw`, `PVRCleanupUniflexHw`, `PVRUniFlexGetErrorString`, `PVRUniFlexGetInputInstDesc`
- **Tile / Render Target / PBE:** `PVRUniFlexCreateMRTDesc`, `PVRUniFlexCreateRenderTargetSetup`, `PVRUniFlexDestroyRenderTargetSetup`, `PVRUniFlexGetTileBufferSize`, `PVRUniFlexGenerateEndOfTileProgram`, `PVRUniFlexCleanupEndOfTileProgram`
- **Pixel Blend / Pack / Unpack / MatMul:** `PVRUniFlexEncodePixelBlendParams`, `PVRUniFlexDecodePixelBlend`, `PVRUniFlexPixToPackFormat`, `PVRUniFlexPixToUnpackFormat`, `PVRUniFlexDepthPixToUnpackFormat`, `PVRUniFlexEncodeMatMulParams`, `PVRUniFlexDecodeMatMulParams`
- **HW Binary Serialization & Debug:** `PVRUniflexReadHWBinary`, `PVRUniflexWriteHWBinary`, `PVRUniFlexSymbolicDebug`, `PVRCleanupUniFlexSymbolicDebug`

---

## 4. OEM Quirks & Hardware Workarounds (`/vendor/etc/powervr.ini`)

Relevant hardware/compiler behaviors documented in Pixel 10 Pro XL's `/vendor/etc/powervr.ini`:
1. **FP16 Overflow:** `USC2F16OverflowToMax=1` prevents FP16 Inf/NaN corruption in bloom/lighting passes (also mitigated by `ForceFragmentShaderHighp=all`).
2. **Packed RGB8 AHB:** `EnablePackedRGB8=0` — packed RGB8 into RGBX AHBs causes GPU page faults.
3. **FBCDC Tile Packing:** `DisableFBCDCTilePacking=1` / `DisableFBCDC=1` works around rare tile-packing black-square artifacts.
4. **OpKill Before Derivatives:** `FallbackOpKillToDemote=1` converts `OpKill` to helper-invocation demote so fragment derivatives remain valid.
5. **AHB Host Visibility:** `AllowAhbHostVisibleMemory=1` allows Android Hardware Buffers to be CPU-mapped.

---

## 5. Roadmap for Open-Source Shader Compilation in Turnip-DXT

For `libvulkan_dxt.so` to execute arbitrary SPIR-V compute and graphics shaders on DXT-48-1536 hardware, two progressive paths are viable:
1. **Phase A (Bring-up / Verification):** Emit minimal hand-assembled USC2 compute kernels (e.g., buffer copy / fill / NOP + `END`) + PDS CDM control stream words to validate `BridgeRGXCreateComputeContext` (G=129, F=0) and `BridgeRGXKickCDM` (G=129, F=8) end-to-end on `/dev/dri/renderD128`.
2. **Phase B (Full Open-Source Compiler):** Port Mesa's **NIR -> Rogue/Volcanic compiler (`src/imagination/rogue` / `pvr`)** to target **Series DXT USC2 (`BVNC 71.2.2448.1212`)**, reusing Mesa's SPIR-V -> NIR frontend (`spirv_to_nir`) and pairing it with our `src/dxt/dxt_drm.cpp` `pvrsrvkm` winsys backend.
