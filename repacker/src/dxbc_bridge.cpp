#include "s1_repack.h"

#include <cstring>
#include <iostream>
#include <sstream>

#include "dxbc/dxbc_module.h"
#include "dxbc/dxbc_reader.h"
#include "dxvk/dxvk_shader.h"
#include "util/log/log.h"
#include "smolv.h"

namespace dxvk {

  Logger Logger::s_instance("s1_repack.log");
  Logger::Logger(const std::string&) : m_minLevel(LogLevel::Error) {}
  Logger::~Logger() {}
  void Logger::trace(const std::string&) {}
  void Logger::debug(const std::string&) {}
  void Logger::info(const std::string&) {}
  void Logger::warn(const std::string&) {}
  void Logger::err(const std::string&) {}
  void Logger::log(LogLevel, const std::string&) {}

  DxbcOptions::DxbcOptions() {}

  DxvkShaderConstData::DxvkShaderConstData() {}
  DxvkShaderConstData::DxvkShaderConstData(size_t dwordCount, const uint32_t* dwordArray)
  : m_size(dwordCount), m_data(new uint32_t[dwordCount]) {
    for (size_t i = 0; i < dwordCount; i++)
      m_data[i] = dwordArray[i];
  }
  DxvkShaderConstData::DxvkShaderConstData(DxvkShaderConstData&& other)
  : m_size(other.m_size), m_data(other.m_data) {
    other.m_size = 0;
    other.m_data = nullptr;
  }
  DxvkShaderConstData& DxvkShaderConstData::operator=(DxvkShaderConstData&& other) {
    delete[] m_data;
    m_size = other.m_size;
    m_data = other.m_data;
    other.m_size = 0;
    other.m_data = nullptr;
    return *this;
  }
  DxvkShaderConstData::~DxvkShaderConstData() { delete[] m_data; }

  DxvkShader::DxvkShader(
          VkShaderStageFlagBits   stage,
          uint32_t                slotCount,
    const DxvkResourceSlot*       slotInfos,
    const DxvkInterfaceSlots&     iface,
          SpirvCodeBuffer         code,
    const DxvkShaderOptions&      options,
          DxvkShaderConstData&&   constData)
  : m_stage(stage), m_code(code), m_interface(iface), m_options(options),
    m_constData(std::move(constData)) {
    for (uint32_t i = 0; i < slotCount; i++)
      m_slots.push_back(slotInfos[i]);
  }

  DxvkShader::~DxvkShader() {}

  void DxvkShader::dump(std::ostream& outputStream) const {
    SpirvCodeBuffer raw = m_code.decompress();
    raw.store(outputStream);
  }

  DxvkShaderKey::DxvkShaderKey() : m_type(VK_SHADER_STAGE_FLAG_BITS_MAX_ENUM), m_sha1() {}
  std::string DxvkShaderKey::toString() const { return "s1"; }
  size_t DxvkShaderKey::hash() const { return 0; }
  bool DxvkShaderKey::eq(const DxvkShaderKey&) const { return true; }

} // namespace dxvk

namespace s1repack {

bool dxbc_to_remapped_spirv(
    const uint8_t *dxbc,
    size_t len,
    std::vector<uint32_t> &spv_out,
    uint32_t *exec_model_out) {
    if (!dxbc || len < 32) return false;
    try {
        dxvk::DxbcReader reader(reinterpret_cast<const char *>(dxbc), len);
        dxvk::DxbcModule mod(reader);
        dxvk::DxbcModuleInfo info = {};
        info.options.minSsboAlignment = 16;
        auto shader = mod.compile(info, "s1");
        if (shader == nullptr) return false;

        std::ostringstream oss(std::ios::binary);
        shader->dump(oss);
        std::string raw = oss.str();
        if (raw.size() < 20 || (raw.size() % 4) != 0) return false;

        size_t nwords = raw.size() / 4;
        spv_out.resize(nwords);
        std::memcpy(spv_out.data(), raw.data(), raw.size());

        // Inspect OpEntryPoint ExecutionModel (0 = Vertex, 4 = Fragment) and
        // remap Vertex Shader DXVK bindings: (Set=0, bind>=160) -> (Set=1, bind-160).
        uint32_t exec_model = 0xFFFFFFFFu;
        struct PairIdx { size_t set_idx = 0; size_t bind_idx = 0; };
        std::unordered_map<uint32_t, PairIdx> decs;

        size_t i = 5;
        while (i < nwords) {
            uint32_t w = spv_out[i];
            uint32_t wc = w >> 16;
            uint32_t op = w & 0xFFFFu;
            if (wc == 0 || i + wc > nwords) break;
            if (op == 15 && wc >= 4) { // OpEntryPoint
                exec_model = spv_out[i + 1];
            } else if (op == 71 && wc >= 4) { // OpDecorate
                uint32_t tid = spv_out[i + 1];
                uint32_t dec = spv_out[i + 2];
                if (dec == 34) decs[tid].set_idx = i + 3;       // DescriptorSet
                else if (dec == 33) decs[tid].bind_idx = i + 3; // Binding
            }
            i += wc;
        }

        if (exec_model == 0) { // Vertex shader
            for (const auto &kv : decs) {
                if (kv.second.set_idx && kv.second.bind_idx) {
                    uint32_t cur_set = spv_out[kv.second.set_idx];
                    uint32_t cur_bind = spv_out[kv.second.bind_idx];
                    if (cur_set == 0 && cur_bind >= 160) {
                        spv_out[kv.second.set_idx] = 1;
                        spv_out[kv.second.bind_idx] = cur_bind - 160;
                    }
                }
            }
        }
        if (exec_model_out) *exec_model_out = exec_model;
        return true;
    } catch (...) {
        return false;
    }
}

bool spv_to_smolv(
    const uint32_t *spv_words,
    size_t word_count,
    std::vector<uint8_t> &smolv_out) {
    if (!spv_words || word_count < 5) return false;
    smolv::ByteArray out;
    if (!smolv::Encode(spv_words, word_count * 4, out, 0)) return false;
    smolv_out.assign(out.begin(), out.end());
    return !smolv_out.empty();
}

bool patch_vs_spv_shared_cbs(
    const std::vector<uint32_t> &in_words,
    const std::unordered_map<uint32_t, uint32_t> &vs_to_fs_slot,
    std::vector<uint32_t> &out_words) {
    if (vs_to_fs_slot.empty() || in_words.size() < 5) return false;
    out_words = in_words;
    size_t n = out_words.size();
    struct PairIdx { size_t set_idx = 0; size_t bind_idx = 0; };
    std::unordered_map<uint32_t, PairIdx> decs;

    size_t i = 5;
    while (i < n) {
        uint32_t w = out_words[i];
        uint32_t wc = w >> 16;
        uint32_t op = w & 0xFFFFu;
        if (wc == 0 || i + wc > n) break;
        if (op == 71 && wc >= 4) {
            uint32_t tid = out_words[i + 1];
            uint32_t dec = out_words[i + 2];
            if (dec == 34) decs[tid].set_idx = i + 3;
            else if (dec == 33) decs[tid].bind_idx = i + 3;
        }
        i += wc;
    }

    bool changed = false;
    for (const auto &kv : decs) {
        if (kv.second.set_idx && kv.second.bind_idx) {
            if (out_words[kv.second.set_idx] == 1) {
                auto it = vs_to_fs_slot.find(out_words[kv.second.bind_idx]);
                if (it != vs_to_fs_slot.end()) {
                    out_words[kv.second.set_idx] = 0;
                    out_words[kv.second.bind_idx] = it->second;
                    changed = true;
                }
            }
        }
    }
    return changed;
}

} // namespace s1repack
