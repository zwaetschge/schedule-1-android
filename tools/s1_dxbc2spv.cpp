/* Standalone DXBC (SM4/SM5) -> Vulkan SPIR-V compiler built on DXVK's dxbc_compiler.
 * Used to convert Schedule I's 206 Unity 2022.3.62f2 DXBC shaders (51,765 subprograms)
 * to Vulkan SPIR-V for native Android ARM64 UnityPlayer (libunity.so -force-vulkan).
 */
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "dxbc/dxbc_module.h"
#include "dxbc/dxbc_reader.h"
#include "dxvk/dxvk_shader.h"
#include "util/log/log.h"

namespace dxvk {

  Logger Logger::s_instance("s1_dxbc2spv.log");
  Logger::Logger(const std::string&) : m_minLevel(LogLevel::Warn) {}
  Logger::~Logger() {}
  void Logger::trace(const std::string&) {}
  void Logger::debug(const std::string&) {}
  void Logger::info(const std::string&) {}
  void Logger::warn(const std::string& m) { std::cerr << "[dxbc warn] " << m << "\n"; }
  void Logger::err(const std::string& m) { std::cerr << "[dxbc err] " << m << "\n"; }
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

}

int main(int argc, char** argv) {
  if (argc < 3) {
    std::cerr << "usage: " << argv[0] << " <in.dxbc> <out.spv>\n";
    return 2;
  }
  std::ifstream in(argv[1], std::ios::binary);
  if (!in) {
    std::cerr << "cannot open " << argv[1] << "\n";
    return 3;
  }
  std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (bytes.size() < 32) {
    std::cerr << "DXBC too small: " << bytes.size() << "\n";
    return 4;
  }
  try {
    dxvk::DxbcReader reader(bytes.data(), bytes.size());
    dxvk::DxbcModule mod(reader);
    dxvk::DxbcModuleInfo info = {};
    info.options.minSsboAlignment = 16;
    auto shader = mod.compile(info, argv[1]);
    std::ofstream out(argv[2], std::ios::binary);
    shader->dump(out);
    out.close();
    std::cout << "OK stage=" << static_cast<uint32_t>(shader->stage())
              << " in_bytes=" << bytes.size() << "\n";
    return 0;
  } catch (const dxvk::DxvkError& e) {
    std::cerr << "DXBC compile error: " << e.message() << "\n";
    return 5;
  }
}
