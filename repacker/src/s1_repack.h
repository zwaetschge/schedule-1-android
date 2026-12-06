#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef __cplusplus
extern "C" {
#endif

/* Progress phases reported by s1_repack_convert_steam_dir():
 *   1 = Scanning Steam assets & extracting unique DXBC shaders
 *   2 = Compiling DXBC -> Vulkan SPIR-V -> SMOL-V (parallel)
 *   3 = Repacking Unity .assets shaders & applying Android Vulkan patches
 *   4 = Packing UnityFS data.unity3d (LZ4HC)
 *   5 = Writing main.1.com.schedule1.recomp.obb & staging runtime files
 */
typedef void (*S1RepackProgressFn)(int phase, int done, int total, const char *detail, void *user);

/* Convert a raw PC/Steam Schedule I directory (containing GameAssembly.dll +
 * Schedule I_Data/) into a single ready-to-play Android Vulkan OBB + extracted
 * runtime files (GameAssembly.dll, global-metadata.dat, StreamingAssets/).
 * Returns 0 on success, non-zero on error (with message written to err_buf).
 */
int s1_repack_convert_steam_dir(
    const char *steam_root_or_data_dir,
    const char *out_obb_path,
    const char *out_runtime_dir,
    S1RepackProgressFn progress_cb,
    void *progress_user,
    char *err_buf,
    size_t err_cap
);

#ifdef __cplusplus
}

namespace s1repack {

/* Compile a DXBC SM4/SM5 shader blob in memory into Unity-Vulkan binding-remapped SPIR-V.
 * VS (stage 0): DXVK (Set=0, bind>=160) -> (Set=1, bind-160).
 * FS (stage 4): Set=0 unchanged.
 */
bool dxbc_to_remapped_spirv(
    const uint8_t *dxbc,
    size_t len,
    std::vector<uint32_t> &spv_out,
    uint32_t *exec_model_out = nullptr
);

/* Encode a SPIR-V binary (uint32_t words) into Unity SMOL-V format. */
bool spv_to_smolv(
    const uint32_t *spv_words,
    size_t word_count,
    std::vector<uint8_t> &smolv_out
);

/* Patch VS SPIR-V in-place (copy) to move shared VS+FS constant buffers
 * from (Set=1, vs_slot) to (Set=0, fs_slot). Returns true if modified.
 */
bool patch_vs_spv_shared_cbs(
    const std::vector<uint32_t> &in_words,
    const std::unordered_map<uint32_t, uint32_t> &vs_to_fs_slot,
    std::vector<uint32_t> &out_words
);

/* FNV-1a 64-bit hash (nonzero, matches tools/s1_repack_vulkan_assets.py). */
uint64_t fnv1a_64(const uint8_t *data, size_t len);

/* SHA-256 (32-byte digest). */
void sha256_bytes(const uint8_t *data, size_t len, uint8_t out[32]);

struct ShaderCache {
    /* fnv1a_64(dxbc) -> SMOL-V bytes */
    std::unordered_map<uint64_t, std::vector<uint8_t>> smolv;
    /* fnv1a_64(dxbc) -> remapped SPIR-V words (stored for VS shaders that need shared-CB patching) */
    std::unordered_map<uint64_t, std::vector<uint32_t>> vs_spv;
};

struct RepackStats {
    size_t patched_shaders = 0;
    size_t converted_subprograms = 0;
    size_t unique_vk_entries = 0;
    size_t missing_smolv = 0;
    size_t vs_shared_cb_remaps = 0;
    size_t errors = 0;
};

/* Scan a Unity SerializedFile v22 buffer for ClassID 48 (Shader) D3D11 DXBC chunks.
 * Appends unique (fnv1a_64 -> raw DXBC bytes) into `unique_dxbc`.
 * Returns number of Shader objects found (0 if file has no shaders or isn't SerializedFile v22).
 */
size_t collect_unique_dxbc_from_assets(
    const std::vector<uint8_t> &data,
    std::unordered_map<uint64_t, std::vector<uint8_t>> &unique_dxbc
);

/* Re-serialize a Unity SerializedFile v22 buffer replacing all Windows D3D11 shaders
 * with Android Vulkan (platform=18, kShaderGpuProgramVulkan=25) combined VS+FS SMOL-V shaders.
 * Returns true if at least one shader was patched (output placed in `out_data`).
 */
bool repack_assets_shaders(
    const std::vector<uint8_t> &in_data,
    const std::string &filename,
    const ShaderCache &cache,
    std::vector<uint8_t> &out_data,
    RepackStats &stats
);

/* Patch a Unity SerializedFile v22 buffer from Windows (5/19) to Android (13) and apply
 * verified Schedule I Vulkan/URP/scene patches (exact port of build_android_obb.py).
 * Returns true if modified in-place.
 */
bool patch_serialized_file_for_android(
    const std::string &filename,
    std::vector<uint8_t> &buf
);

} // namespace s1repack
#endif
