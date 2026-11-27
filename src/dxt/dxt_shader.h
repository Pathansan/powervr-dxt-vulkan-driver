#pragma once

#include <stdint.h>
#include <vector>

namespace dxt {

enum class DxtShaderStage : uint32_t {
    kUnknown  = 0,
    kVertex   = 1,
    kFragment = 2,
    kCompute  = 3,
};

struct DxtSpirvBinding {
    uint32_t set = 0;
    uint32_t binding = 0;
};

struct DxtSpirvInfo {
    bool valid = false;
    DxtShaderStage stage = DxtShaderStage::kUnknown;
    uint32_t local_size_x = 1;
    uint32_t local_size_y = 1;
    uint32_t local_size_z = 1;
    uint32_t op_count = 0;
    std::vector<DxtSpirvBinding> bindings;
};

// Compiled PowerVR DXT USC2 + PDS shader binary ready for GPU heap upload.
struct DxtCompiledShader {
    DxtShaderStage stage = DxtShaderStage::kUnknown;
    uint32_t local_size_x = 1;
    uint32_t local_size_y = 1;
    uint32_t local_size_z = 1;
    uint32_t temp_count = 4;
    uint32_t shared_count = 0;
    std::vector<uint64_t> usc2_words; // 64-bit USC2 instruction packets
    std::vector<uint32_t> pds_words;  // 32-bit PDS program words (DOUTD/DOUTU/HALT)
};

// Parse SPIR-V binary (magic 0x07230203) for stage, local workgroup size, and descriptor bindings.
DxtSpirvInfo parse_spirv(const uint32_t* code, size_t word_count);

// Compile SPIR-V into USC2 + PDS machine words for PowerVR DXT-48-1536 (BVNC 71.2.2448.1212).
DxtCompiledShader compile_spirv_to_usc2(const uint32_t* code, size_t word_count, uint64_t usc_gpu_va);

// Encode PDS instructions (Peripheral Data Store).
uint32_t encode_pds_doutu(uint64_t usc_exec_addr, uint32_t temp_count, bool sample_rate = false);
uint32_t encode_pds_doutd(uint32_t dst_shared_reg, uint32_t burst_len_dwords);
uint32_t encode_pds_halt();

// Encode CDM (Compute Data Master) control stream packets for RGXKickCDM.
std::vector<uint32_t> encode_cdm_dispatch(uint64_t pds_code_gpu_va, uint64_t pds_data_gpu_va,
                                          uint32_t group_x, uint32_t group_y, uint32_t group_z,
                                          uint32_t local_x, uint32_t local_y, uint32_t local_z,
                                          uint32_t pds_data_size_dwords, uint32_t pds_temp_count);

} // namespace dxt
