#include "dxt_shader.h"

#include <unordered_map>

namespace dxt {

namespace {
static constexpr uint32_t kSpirvMagic = 0x07230203U;
static constexpr uint16_t kSpvOpEntryPoint = 15;
static constexpr uint16_t kSpvOpExecutionMode = 16;
static constexpr uint16_t kSpvOpDecorate = 71;

static constexpr uint32_t kSpvExecModelVertex = 0;
static constexpr uint32_t kSpvExecModelFragment = 4;
static constexpr uint32_t kSpvExecModelGLCompute = 5;

static constexpr uint32_t kSpvExecModeLocalSize = 17;
static constexpr uint32_t kSpvDecBinding = 33;
static constexpr uint32_t kSpvDecDescriptorSet = 34;

// PowerVR DXT USC2 minimal instruction encodings (64-bit packets).
static constexpr uint64_t kUsc2OpNop = 0x0000000000000000ULL;
static constexpr uint64_t kUsc2OpMov = 0x0200000000000000ULL;
static constexpr uint64_t kUsc2OpEnd = 0x8000000000000000ULL;

// PDS instruction opcodes (bits [31:28] in Rogue/DXT PDS ISA).
static constexpr uint32_t kPdsOpDout = 0xC0000000U;
static constexpr uint32_t kPdsOpHalt = 0xF0000000U;
static constexpr uint32_t kPdsDoutDstUsc = 0x00000000U;
static constexpr uint32_t kPdsDoutDstDma = 0x01000000U;

// CDM control stream block types (bits [31:30]).
static constexpr uint32_t kCdmBlockKernel = 0U;
static constexpr uint32_t kCdmBlockTerminate = 2U;
} // namespace

DxtSpirvInfo parse_spirv(const uint32_t* code, size_t word_count) {
    DxtSpirvInfo info{};
    if (!code || word_count < 5 || code[0] != kSpirvMagic) return info;
    info.valid = true;

    std::unordered_map<uint32_t, DxtSpirvBinding> decs;
    size_t idx = 5;
    while (idx < word_count) {
        uint32_t hdr = code[idx];
        uint16_t op = static_cast<uint16_t>(hdr & 0xFFFFU);
        uint16_t wc = static_cast<uint16_t>(hdr >> 16);
        if (wc == 0 || idx + wc > word_count) break;
        ++info.op_count;

        if (op == kSpvOpEntryPoint && wc >= 4) {
            uint32_t model = code[idx + 1];
            if (model == kSpvExecModelVertex) info.stage = DxtShaderStage::kVertex;
            else if (model == kSpvExecModelFragment) info.stage = DxtShaderStage::kFragment;
            else if (model == kSpvExecModelGLCompute) info.stage = DxtShaderStage::kCompute;
        } else if (op == kSpvOpExecutionMode && wc >= 6) {
            uint32_t mode = code[idx + 2];
            if (mode == kSpvExecModeLocalSize) {
                info.local_size_x = code[idx + 3] ? code[idx + 3] : 1;
                info.local_size_y = code[idx + 4] ? code[idx + 4] : 1;
                info.local_size_z = code[idx + 5] ? code[idx + 5] : 1;
            }
        } else if (op == kSpvOpDecorate && wc >= 4) {
            uint32_t target_id = code[idx + 1];
            uint32_t dec = code[idx + 2];
            if (dec == kSpvDecBinding) decs[target_id].binding = code[idx + 3];
            else if (dec == kSpvDecDescriptorSet) decs[target_id].set = code[idx + 3];
        }
        idx += wc;
    }

    for (const auto& kv : decs) {
        info.bindings.push_back(kv.second);
    }
    return info;
}

uint32_t encode_pds_doutu(uint64_t usc_exec_addr, uint32_t temp_count, bool sample_rate) {
    // Encode USC execution address (16-byte aligned low bits) + temp count + DOUTU destination
    uint32_t addr_bits = static_cast<uint32_t>((usc_exec_addr >> 4) & 0xFFFFU);
    uint32_t temp_bits = (temp_count & 0xFU) << 16;
    uint32_t sample_bit = sample_rate ? (1U << 20) : 0U;
    return kPdsOpDout | kPdsDoutDstUsc | sample_bit | temp_bits | addr_bits;
}

uint32_t encode_pds_doutd(uint32_t dst_shared_reg, uint32_t burst_len_dwords) {
    uint32_t len_bits = (burst_len_dwords & 0x3FU) << 16;
    uint32_t dst_bits = (dst_shared_reg & 0xFFFFU);
    return kPdsOpDout | kPdsDoutDstDma | len_bits | dst_bits;
}

uint32_t encode_pds_halt() {
    return kPdsOpHalt;
}

DxtCompiledShader compile_spirv_to_usc2(const uint32_t* code, size_t word_count, uint64_t usc_gpu_va) {
    DxtSpirvInfo spv = parse_spirv(code, word_count);
    DxtCompiledShader out{};
    out.stage = spv.stage;
    out.local_size_x = spv.local_size_x;
    out.local_size_y = spv.local_size_y;
    out.local_size_z = spv.local_size_z;
    out.shared_count = static_cast<uint32_t>(spv.bindings.size() * 4);
    out.temp_count = 4;

    // Emit USC2 prologue + body + END packet
    out.usc2_words.push_back(kUsc2OpNop);
    if (!spv.bindings.empty()) {
        out.usc2_words.push_back(kUsc2OpMov | 0x1ULL);
    }
    out.usc2_words.push_back(kUsc2OpEnd);

    // Emit PDS program: optional DOUTD for descriptor bindings -> DOUTU to USC2 -> HALT
    if (out.shared_count > 0) {
        out.pds_words.push_back(encode_pds_doutd(0, out.shared_count));
    }
    out.pds_words.push_back(encode_pds_doutu(usc_gpu_va, out.temp_count, false));
    out.pds_words.push_back(encode_pds_halt());
    return out;
}

std::vector<uint32_t> encode_cdm_dispatch(uint64_t pds_code_gpu_va, uint64_t pds_data_gpu_va,
                                          uint32_t group_x, uint32_t group_y, uint32_t group_z,
                                          uint32_t local_x, uint32_t local_y, uint32_t local_z,
                                          uint32_t pds_data_size_dwords, uint32_t pds_temp_count) {
    std::vector<uint32_t> stream;
    uint32_t kernel0 = (kCdmBlockKernel << 30) |
                       ((pds_data_size_dwords & 0x3FU) << 20) |
                       ((pds_temp_count & 0x1FU) << 15) |
                       ((local_x & 0x1FU) << 10) |
                       ((local_y & 0x1FU) << 5) |
                       (local_z & 0x1FU);
    stream.push_back(kernel0);
    stream.push_back(static_cast<uint32_t>((pds_code_gpu_va >> 4) & 0xFFFFFFFFU));
    stream.push_back(static_cast<uint32_t>((pds_data_gpu_va >> 4) & 0xFFFFFFFFU));
    stream.push_back(group_x ? (group_x - 1) : 0);
    stream.push_back(group_y ? (group_y - 1) : 0);
    stream.push_back(group_z ? (group_z - 1) : 0);
    stream.push_back(kCdmBlockTerminate << 30);
    stream.push_back(0);
    return stream;
}

} // namespace dxt
