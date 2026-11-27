#pragma once

#include <stdint.h>
#include <sys/ioctl.h>

// Reverse-engineered Linux DRM & Imagination pvrsrvkm UAPI for:
//   Google Pixel 10 Pro XL (Tensor G5 / PowerVR DXT-48-1536 MC1)
//   BVNC: 71.2.2448.1212 (0x00470002099004bc)
//   DDK:  26.1 (0x001a0001), Build: 0x006a5136 (6967606)
//   Device: /dev/dri/renderD128 (DRIVER=pvrsrvkm, OF_COMPATIBLE=google,lga-gpu / img,gpu)

#define PVR_DRM_IOCTL_BASE 'd'
#define PVR_DRM_COMMAND_BASE 0x40

// Standard Linux DRM ioctls used by libsrv_um.so
struct pvr_drm_version {
    int version_major;
    int version_minor;
    int version_patchlevel;
    size_t name_len;
    char* name;
    size_t date_len;
    char* date;
    size_t desc_len;
    char* desc;
};

struct pvr_drm_gem_close {
    uint32_t handle;
    uint32_t pad;
};

struct pvr_drm_prime_handle {
    uint32_t handle;
    uint32_t flags;
    int32_t fd;
};

#define PVR_DRM_IOCTL_VERSION            _IOWR(PVR_DRM_IOCTL_BASE, 0x00, struct pvr_drm_version)      // 0xC0406400
#define PVR_DRM_IOCTL_GEM_CLOSE          _IOW(PVR_DRM_IOCTL_BASE,  0x09, struct pvr_drm_gem_close)    // 0x40086409
#define PVR_DRM_IOCTL_PRIME_HANDLE_TO_FD _IOWR(PVR_DRM_IOCTL_BASE, 0x2d, struct pvr_drm_prime_handle) // 0xC00C642D

// Master pvrsrvkm bridge ioctl (proven at libsrv_um.so 0x03ba90: mov w1, #0x6440; movk w1, #0xc020, lsl #16)
struct drm_pvr_srvkm_cmd {
    uint32_t bridge_id;
    uint32_t bridge_func_id;
    uint64_t in_data_ptr;
    uint64_t out_data_ptr;
    uint32_t in_data_size;
    uint32_t out_data_size;
};

static_assert(sizeof(struct drm_pvr_srvkm_cmd) == 32, "drm_pvr_srvkm_cmd must be 32 bytes");
#define DRM_IOCTL_PVR_SRVKM_CMD _IOWR(PVR_DRM_IOCTL_BASE, PVR_DRM_COMMAND_BASE + 0x00, struct drm_pvr_srvkm_cmd) // 0xC0206440

// Sync timeline / export fence ioctls observed in libsrv_um.so (0x07e3d8..0x07f154)
#define PVR_SYNC_IOC_RENAME              0x40206441U
#define PVR_SYNC_IOC_FORCE_SW_ONLY       0x00006442U
#define PVR_SW_SYNC_IOC_CREATE_FENCE     0xC0306443U
#define PVR_SW_SYNC_IOC_INC              0x80086444U
#define PVR_EXP_FENCE_SYNC_FORCE         0xC0306446U
#define PVR_SYNC_CREATE_EXPORT_FENCE_CMD 0xC0306447U

// Bridge Group IDs (extracted from all 144 call sites to 0x03ba90 in libsrv_um.so)
enum PvrBridgeGroup : uint32_t {
    PVR_BRIDGE_SRVCORE        = 1,
    PVR_BRIDGE_SYNC           = 2,
    PVR_BRIDGE_MM             = 6,
    PVR_BRIDGE_MMEXTMEM       = 8,
    PVR_BRIDGE_DMABUF         = 11,
    PVR_BRIDGE_CACHE          = 13,
    PVR_BRIDGE_PVRTL          = 15,
    PVR_BRIDGE_DEVMEMHISTORY  = 19,
    PVR_BRIDGE_MMWRAPEXTMEM   = 22,
    PVR_BRIDGE_SYNCTRACKING   = 23,
    PVR_BRIDGE_DI             = 25,
    PVR_BRIDGE_RGXCMP         = 129,
    PVR_BRIDGE_RGXTA3D        = 130,
    PVR_BRIDGE_RGXFWDBG       = 132,
    PVR_BRIDGE_RGXHWPERF      = 134,
    PVR_BRIDGE_RGXKICKSYNC    = 136,
    PVR_BRIDGE_RGXTQ2         = 137,
    PVR_BRIDGE_RGXTIMERQUERY  = 138,
};

// Bridge Group 1 (SRVCORE) Function IDs
enum PvrSrvCoreFunc : uint32_t {
    PVR_SRVCORE_CONNECT              = 0,
    PVR_SRVCORE_DISCONNECT           = 1,
    PVR_SRVCORE_GET_DEV_CLOCK_SPEED  = 8,
    PVR_SRVCORE_ALIGNMENT_CHECK      = 10,
    PVR_SRVCORE_GET_DEVICE_STATUS    = 11,
    PVR_SRVCORE_GET_MULTICORE_INFO   = 12,
    PVR_SRVCORE_GET_SLC_SIZE         = 17,
    PVR_SRVCORE_GET_SOC_FREQ         = 18,
    PVR_SRVCORE_GET_PLATFORM_INFO    = 19,
    PVR_SRVCORE_GET_USC_TIMER_FREQ   = 20,
    PVR_SRVCORE_GET_MAX_CLOCK_SPEED  = 21,
};

// Bridge Group 2 (SYNC) Function IDs
enum PvrSyncFunc : uint32_t {
    PVR_SYNC_ALLOC_PRIM_BLOCK = 0,
    PVR_SYNC_FREE_PRIM_BLOCK  = 1,
    PVR_SYNC_PRIM_SET         = 2,
    PVR_SYNC_ALLOC_EVENT      = 7,
    PVR_SYNC_FREE_EVENT       = 8,
};

// Bridge Group 6 (MM) Function IDs
enum PvrMmFunc : uint32_t {
    PVR_MM_PMR_GET_UID                      = 2,
    PVR_MM_PMR_UNREF_PMR                    = 7,
    PVR_MM_PHYSMEM_NEW_RAM_BACKED_PMR       = 8,
    PVR_MM_DEVMEM_INT_CTX_CREATE            = 9,
    PVR_MM_DEVMEM_INT_CTX_DESTROY           = 10,
    PVR_MM_DEVMEM_INT_HEAP_CREATE           = 11,
    PVR_MM_DEVMEM_INT_HEAP_DESTROY          = 12,
    PVR_MM_DEVMEM_INT_RESERVE_RANGE         = 15,
    PVR_MM_DEVMEM_INT_RESERVE_AND_MAP_PMR   = 16,
    PVR_MM_DEVMEM_INT_UNRESERVE_RANGE       = 17,
    PVR_MM_HEAP_CFG_HEAP_COUNT              = 23,
    PVR_MM_HEAP_CFG_HEAP_DETAILS            = 25,
    PVR_MM_GET_DEFAULT_PHYSICAL_HEAP        = 28,
};

// Bridge Group 11 (DMABUF) Function IDs
enum PvrDmaBufFunc : uint32_t {
    PVR_DMABUF_IMPORT         = 0,
    PVR_DMABUF_EXPORT         = 1,
    PVR_DMABUF_EXPORT_GEM     = 2,
    PVR_DMABUF_IMPORT_SPARSE  = 3,
};

// Bridge Group 129 (RGXCMP) Function IDs
enum PvrRgxCmpFunc : uint32_t {
    PVR_RGXCMP_CREATE_CTX     = 0,
    PVR_RGXCMP_DESTROY_CTX    = 1,
    PVR_RGXCMP_FLUSH_DATA     = 2,
    PVR_RGXCMP_KICK_CDM       = 8,
};

// Bridge Group 130 (RGXTA3D) Function IDs
enum PvrRgxTa3dFunc : uint32_t {
    PVR_RGXTA3D_DESTROY_RENDER_CTX = 6,
    PVR_RGXTA3D_KICK_TA3D2         = 10,
    PVR_RGXTA3D_CREATE_RENDER_CTX  = 13,
};

// Bridge Group 137 (RGXTQ2 / TDM) Function IDs
enum PvrRgxTq2Func : uint32_t {
    PVR_RGXTQ2_CREATE_CTX     = 0,
    PVR_RGXTQ2_DESTROY_CTX    = 1,
    PVR_RGXTQ2_SUBMIT_XFER2   = 4,
};

// Handshake constants proven at libsrv_um.so 0x03b494..0x03b4bc
static constexpr uint32_t PVR_DDK_BUILD_OPTIONS = 0x80020010U;
static constexpr uint32_t PVR_DDK_VERSION       = 0x001a0001U; // 26.1
static constexpr uint32_t PVR_DDK_BUILD         = 0x006a5136U; // 6967606
static constexpr uint32_t PVR_CONNECT_FLAGS     = 0x00000020U; // Native fence sync
static constexpr uint32_t PVRSRV_OK             = 0;
static constexpr uint32_t PVRSRV_ERR_BRIDGE     = 0x25;

// PMR allocation flags (PVRSRV_MEMALLOCFLAG_*)
static constexpr uint32_t PVR_MEMALLOC_GPU_READABLE        = (1u << 0);
static constexpr uint32_t PVR_MEMALLOC_GPU_WRITEABLE       = (1u << 1);
static constexpr uint32_t PVR_MEMALLOC_CPU_READABLE        = (1u << 4);
static constexpr uint32_t PVR_MEMALLOC_CPU_WRITEABLE       = (1u << 5);
static constexpr uint32_t PVR_MEMALLOC_GPU_CACHE_INCOHERENT = (1u << 8);
static constexpr uint32_t PVR_MEMALLOC_GPU_UNCACHED        = (3u << 8);
static constexpr uint32_t PVR_MEMALLOC_CPU_CACHE_INCOHERENT = (1u << 11);
static constexpr uint32_t PVR_MEMALLOC_CPU_WRITE_COMBINE   = (2u << 11);
static constexpr uint32_t PVR_MEMALLOC_ZERO_ON_ALLOC       = (1u << 31);

// Packed wire structures proven from libsrv_um.so disassembly
#pragma pack(push, 1)

struct PvrBridgeConnectIn {
    uint32_t build_options; // +0x00
    uint32_t ddk_build;     // +0x04
    uint32_t ddk_version;   // +0x08
    uint32_t flags;         // +0x0c
};
static_assert(sizeof(PvrBridgeConnectIn) == 16, "BridgeConnectIn == 16");

struct PvrBridgeConnectOut {
    uint64_t bvnc;             // +0x00
    uint32_t error;            // +0x08
    uint32_t capability_flags; // +0x0c
    uint8_t  kernel_arch;      // +0x10
};
static_assert(sizeof(PvrBridgeConnectOut) == 17, "BridgeConnectOut == 17");

struct PvrBridgeErrorOut {
    uint32_t error;
};
static_assert(sizeof(PvrBridgeErrorOut) == 4, "ErrorOut == 4");

struct PvrBridgeU32Out {
    uint32_t error;
    uint32_t value;
};
static_assert(sizeof(PvrBridgeU32Out) == 8, "U32Out == 8");

struct PvrBridgeHandleIn {
    uint64_t handle;
};
static_assert(sizeof(PvrBridgeHandleIn) == 8, "HandleIn == 8");

struct PvrBridgeHeapCountIn {
    uint32_t heap_config_index;
};
static_assert(sizeof(PvrBridgeHeapCountIn) == 4, "HeapCountIn == 4");

struct PvrBridgeHeapDetailsIn {
    uint64_t heap_name_ptr;     // +0x00 (x4)
    uint32_t heap_config_index; // +0x08 (w1)
    uint32_t heap_index;        // +0x0c (w2)
    uint32_t heap_name_buf_sz;  // +0x10 (w3)
};
static_assert(sizeof(PvrBridgeHeapDetailsIn) == 20, "HeapDetailsIn == 20");

struct PvrBridgeHeapDetailsOut {
    uint64_t base_vaddr;        // +0x00
    uint64_t size;              // +0x08
    uint64_t reserved_size;     // +0x10
    uint64_t heap_name_ptr;     // +0x18
    uint32_t error;             // +0x20
    uint32_t log2_page_size;    // +0x24
    uint32_t log2_import_align; // +0x28
    uint32_t reserved0;         // +0x2c
    uint32_t reserved1;         // +0x30
};
static_assert(sizeof(PvrBridgeHeapDetailsOut) == 52, "HeapDetailsOut == 52");

// BridgePhysmemNewRamBackedPMR (G=6, F=8, in=56, out=20)
// Offsets verified from libsrv_um.so 0x081670..0x0816b8 (+ caller 0x041e48..0x041e98)
struct PvrBridgeNewRamBackedPmrIn {
    uint64_t flags;            // +0x00 (x6)
    uint64_t size;             // +0x08 (x1)
    uint64_t mapping_table_ptr;// +0x10 (x4)
    uint64_t annotation_ptr;   // +0x18 (x8 = [x29, #0x10])
    uint32_t annotation_len;   // +0x20 (w7)
    uint32_t log2_page_size;   // +0x24 (w5)
    uint32_t phys_chunks;      // +0x28 (w2)
    uint32_t virt_chunks;      // +0x2c (w3)
    uint32_t pdump_flags;      // +0x30 (w10)
    uint32_t pid;              // +0x34 (w9)
};
static_assert(sizeof(PvrBridgeNewRamBackedPmrIn) == 56, "NewRamBackedPmrIn == 56");

struct PvrBridgeNewRamBackedPmrOut {
    uint64_t out_flags;        // +0x00 (returned allocation flags)
    uint64_t pmr_handle;       // +0x08 (kernel PMR handle)
    uint32_t error;            // +0x10
};
static_assert(sizeof(PvrBridgeNewRamBackedPmrOut) == 20, "NewRamBackedPmrOut == 20");

struct PvrBridgeExportDmaBufOut {
    uint32_t error;
    int32_t  fd;
};
static_assert(sizeof(PvrBridgeExportDmaBufOut) == 8, "ExportDmaBufOut == 8");

struct PvrBridgeExportGemOut {
    uint32_t error;
    uint32_t gem_handle;
};
static_assert(sizeof(PvrBridgeExportGemOut) == 8, "ExportGemOut == 8");

struct PvrBridgeDevmemCtxCreateIn {
    uint8_t kernel_memory_ctx;
};
static_assert(sizeof(PvrBridgeDevmemCtxCreateIn) == 1, "DevmemCtxCreateIn == 1");

struct PvrBridgeDevmemCtxCreateOut {
    uint64_t devmem_server_ctx; // +0x00
    uint64_t priv_data;         // +0x08
    uint32_t error;             // +0x10
    uint32_t reserved;          // +0x14
};
static_assert(sizeof(PvrBridgeDevmemCtxCreateOut) == 24, "DevmemCtxCreateOut == 24");

// Generic 64-bit handle + 32-bit error output (12 bytes)
struct PvrBridgeHandleErrorOut {
    uint64_t handle; // +0x00
    uint32_t error;  // +0x08
};
static_assert(sizeof(PvrBridgeHandleErrorOut) == 12, "HandleErrorOut == 12");

// BridgeDevmemIntHeapCreate (G=6, F=11, in=16, out=12)
struct PvrBridgeDevmemHeapCreateIn {
    uint64_t devmem_ctx;      // +0x00
    uint32_t heap_cfg_index;  // +0x08
    uint32_t heap_index;      // +0x0c
};
static_assert(sizeof(PvrBridgeDevmemHeapCreateIn) == 16, "DevmemHeapCreateIn == 16");

// BridgeDevmemIntReserveRange (G=6, F=15, in=32, out=12)
struct PvrBridgeDevmemReserveRangeIn {
    uint64_t gpu_vaddr;   // +0x00
    uint64_t flags;       // +0x08 (masked with PVR_MEMALLOC_DEVMEM_MAP_MASK = 0x0c17bf33)
    uint64_t size;        // +0x10
    uint64_t devmem_heap; // +0x18
};
static_assert(sizeof(PvrBridgeDevmemReserveRangeIn) == 32, "DevmemReserveRangeIn == 32");

// BridgeDevmemIntReserveRangeAndMapPMR (G=6, F=16, in=40, out=12)
static constexpr uint64_t PVR_MEMALLOC_DEVMEM_MAP_MASK = 0x0c17bf33ULL;
struct PvrBridgeDevmemReserveAndMapIn {
    uint64_t gpu_vaddr;   // +0x00
    uint64_t flags;       // +0x08 (masked with 0x0c17bf33)
    uint64_t size;        // +0x10
    uint64_t devmem_heap; // +0x18
    uint64_t pmr_handle;  // +0x20
};
static_assert(sizeof(PvrBridgeDevmemReserveAndMapIn) == 40, "DevmemReserveAndMapIn == 40");

// BridgeAllocSyncPrimitiveBlock (G=2, F=0, in=0, out=28)
struct PvrBridgeAllocSyncPrimBlockOut {
    uint64_t sync_block_handle; // +0x00
    uint64_t pmr_handle;        // +0x08
    uint32_t error;             // +0x10
    uint32_t size;              // +0x14 (4096)
    uint32_t fw_addr;           // +0x18 (0x40xxxxxx)
};
static_assert(sizeof(PvrBridgeAllocSyncPrimBlockOut) == 28, "AllocSyncPrimBlockOut == 28");

// BridgeSyncPrimSet (G=2, F=2, in=16, out=4)
struct PvrBridgeSyncPrimSetIn {
    uint64_t sync_block_handle; // +0x00
    uint32_t index;             // +0x08
    uint32_t value;             // +0x0c
};
static_assert(sizeof(PvrBridgeSyncPrimSetIn) == 16, "SyncPrimSetIn == 16");

// BridgeRGXCreateComputeContext (G=129, F=0, in=56, out=12)
struct PvrBridgeCreateComputeCtxIn {
    uint64_t devmem_ctx;         // +0x00
    uint64_t priv_data;          // +0x08
    uint64_t static_cmd_ptr;     // +0x10 (120 bytes)
    uint64_t notify_addr_ptr;    // +0x18 (16 bytes)
    uint32_t priority;           // +0x20
    uint32_t static_cmd_size;    // +0x24 (120)
    uint32_t context_flags;      // +0x28
    uint32_t max_deadline_ms;    // +0x2c
    uint32_t robustness_addr;    // +0x30
    uint32_t packed_flags;       // +0x34
};
static_assert(sizeof(PvrBridgeCreateComputeCtxIn) == 56, "CreateComputeCtxIn == 56");

// BridgeRGXKickCDM (G=129, F=8, in=112, out=12)
struct PvrBridgeKickCdmIn {
    uint64_t max_deadline_us;       // +0x00
    uint64_t compute_ctx;           // +0x08
    uint64_t update_sync_offset_ptr;// +0x10
    uint64_t update_sync_value_ptr; // +0x18
    uint64_t work_est_cmd_ptr;      // +0x20
    uint64_t cdm_cmd_ptr;           // +0x28 (120 bytes)
    uint64_t timeline_name_ptr;     // +0x30
    uint64_t update_sync_pmr_ptr;   // +0x38
    uint64_t sync_pmr_ptr;          // +0x40
    int32_t  check_fence;           // +0x48
    int32_t  update_fence;          // +0x4c
    int32_t  update_timeline;       // +0x50 (-1 = no Android sync timeline)
    uint32_t client_update_count;   // +0x54
    uint32_t cdm_cmd_size;          // +0x58 (120)
    uint32_t pdump_flags;           // +0x5c
    uint32_t sync_pmr_count;        // +0x60
    uint32_t sync_pmr_flags;        // +0x64
    uint32_t kick_flags;            // +0x68
    uint32_t robustness_val;        // +0x6c
};
static_assert(sizeof(PvrBridgeKickCdmIn) == 112, "KickCdmIn == 112");

struct PvrBridgeKickCdmOut {
    uint32_t error;       // +0x00
    uint32_t int_job_ref; // +0x04
    int32_t  out_fence;   // +0x08
};
static_assert(sizeof(PvrBridgeKickCdmOut) == 12, "KickCdmOut == 12");

// RGXFWIF_CMD_COMPUTE (120 bytes = 0x78)
struct PvrRgxCmdCompute {
    uint64_t cdm_ctrl_stream_base;    // +0x00
    uint64_t cdm_ctrl_stream_term;    // +0x08
    uint64_t reserved_10;             // +0x10
    uint64_t reserved_18;             // +0x18
    uint64_t cdm_context_pds0;        // +0x20
    uint64_t cdm_context_state_base;  // +0x28
    uint64_t cdm_context_pds1;        // +0x30
    uint64_t reserved_38;             // +0x38
    uint32_t flags;                   // +0x40
    uint32_t max_num_cdm_pds_temps;   // +0x44
    uint64_t reserved_48;             // +0x48
    uint64_t reserved_50;             // +0x50
    uint64_t cdm_terminate_pds;       // +0x58
    uint64_t cdm_terminate_pds1;      // +0x60
    uint64_t cdm_resume_pds0;         // +0x68
    uint64_t cdm_resume_pds1;         // +0x70
};
static_assert(sizeof(PvrRgxCmdCompute) == 120, "RgxCmdCompute == 120");

// BridgeRGXCreateRenderContext (G=130, F=13, in=72, out=12)
struct PvrBridgeCreateRenderCtxIn {
    uint64_t devmem_ctx;         // +0x00
    uint64_t priv_data;          // +0x08
    uint64_t static_cmd_ptr;     // +0x10
    uint64_t ta_notify_ptr;      // +0x18
    uint64_t td_notify_ptr;      // +0x20
    uint32_t priority;           // +0x28
    uint32_t robustness_addr;    // +0x2c
    uint32_t static_cmd_size;    // +0x30
    uint32_t max_deadline_ms;    // +0x34
    uint32_t ccb_size;           // +0x38
    uint32_t context_flags;      // +0x3c
    uint32_t call_flags;         // +0x40
    uint32_t packed_flags;       // +0x44
};
static_assert(sizeof(PvrBridgeCreateRenderCtxIn) == 72, "CreateRenderCtxIn == 72");

// BridgeRGXTDMCreateTransferContext (G=137, F=0, in=44, out=12)
struct PvrBridgeCreateTdmCtxIn {
    uint64_t devmem_ctx;       // +0x00
    uint64_t priv_data;        // +0x08
    uint64_t notify_addr_ptr;  // +0x10 (16 bytes)
    uint32_t priority;         // +0x18
    uint32_t max_deadline_ms;  // +0x1c
    uint32_t context_flags;    // +0x20
    uint32_t ccb_size;         // +0x24
    uint32_t packed_flags;     // +0x28
};
static_assert(sizeof(PvrBridgeCreateTdmCtxIn) == 44, "CreateTdmCtxIn == 44");

// BridgeRGXTDMSubmitTransfer2 (G=137, F=4, in=112, out=8)
struct PvrBridgeTdmSubmit2In {
    uint64_t max_deadline_us;       // +0x00
    uint64_t tdm_ctx;               // +0x08
    uint64_t update_sync_offset_ptr;// +0x10
    uint64_t update_sync_value_ptr; // +0x18
    uint64_t check_sync_pmr_ptr;    // +0x20
    uint64_t tdm_cmd_ptr;           // +0x28 (56 bytes)
    uint64_t timeline_name_ptr;     // +0x30
    uint64_t reserved_38;           // +0x38
    uint64_t reserved_40;           // +0x40
    int32_t  update_timeline;       // +0x48 (-1)
    int32_t  update_fence;          // +0x4c (-1)
    uint32_t ext_job_ref;           // +0x50
    uint32_t reserved_54;           // +0x54
    uint32_t reserved_58;           // +0x58
    uint32_t update_sync_pmr_u32;   // +0x5c
    uint32_t tdm_cmd_size;          // +0x60 (56)
    uint32_t pdump_flags;           // +0x64
    uint32_t client_update_count;   // +0x68
    uint32_t reserved_6c;           // +0x6c
};
static_assert(sizeof(PvrBridgeTdmSubmit2In) == 112, "TdmSubmit2In == 112");

struct PvrBridgeTdmSubmit2Out {
    uint32_t error;     // +0x00
    int32_t  out_fence; // +0x04
};
static_assert(sizeof(PvrBridgeTdmSubmit2Out) == 8, "TdmSubmit2Out == 8");

#pragma pack(pop)
