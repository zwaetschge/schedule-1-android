#include "s1_repack.h"
#include "lz4.h"
#include "lz4hc.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

namespace s1repack {

static constexpr const char *DEFAULT_OBB_GUID = "5363686564756c65495265636f6d7031";
static constexpr int32_t ANDROID_BUILD_TARGET = 13;
static constexpr uint32_t GFX_RENDERER_VULKAN = 21;

static inline uint16_t rd_u16_le(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static inline uint32_t rd_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline int32_t rd_i32_le(const uint8_t *p) { return (int32_t)rd_u32_le(p); }
static inline uint64_t rd_u64_le(const uint8_t *p) {
    return (uint64_t)rd_u32_le(p) | ((uint64_t)rd_u32_le(p + 4) << 32);
}
static inline int64_t rd_i64_le(const uint8_t *p) { return (int64_t)rd_u64_le(p); }
static inline float rd_f32_le(const uint8_t *p) {
    uint32_t u = rd_u32_le(p); float f; std::memcpy(&f, &u, 4); return f;
}
static inline uint32_t rd_u32_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static inline uint64_t rd_u64_be(const uint8_t *p) {
    return ((uint64_t)rd_u32_be(p) << 32) | (uint64_t)rd_u32_be(p + 4);
}
static inline void wr_u16_le(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)(v >> 8); }
static inline void wr_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF); p[3] = (uint8_t)((v >> 24) & 0xFF);
}
static inline void wr_i32_le(uint8_t *p, int32_t v) { wr_u32_le(p, (uint32_t)v); }
static inline void wr_u64_le(uint8_t *p, uint64_t v) {
    wr_u32_le(p, (uint32_t)(v & 0xFFFFFFFFu)); wr_u32_le(p + 4, (uint32_t)(v >> 32));
}
static inline void wr_i64_le(uint8_t *p, int64_t v) { wr_u64_le(p, (uint64_t)v); }
static inline void wr_f32_le(uint8_t *p, float f) { uint32_t u; std::memcpy(&u, &f, 4); wr_u32_le(p, u); }
static inline void wr_u16_be(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)(v & 0xFF); }
static inline void wr_u32_be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)((v >> 16) & 0xFF);
    p[2] = (uint8_t)((v >> 8) & 0xFF); p[3] = (uint8_t)(v & 0xFF);
}
static inline void wr_u64_be(uint8_t *p, uint64_t v) {
    wr_u32_be(p, (uint32_t)(v >> 32)); wr_u32_be(p + 4, (uint32_t)(v & 0xFFFFFFFFu));
}

static bool ends_with(const std::string &s, const char *suf) {
    size_t sl = std::strlen(suf);
    return s.size() >= sl && s.compare(s.size() - sl, sl, suf) == 0;
}

static bool is_raw_non_serialized(const std::string &name) {
    return ends_with(name, ".resS") || ends_with(name, ".resource") || ends_with(name, ".dat") ||
           ends_with(name, ".json") || ends_with(name, ".config") || ends_with(name, ".info") ||
           ends_with(name, ".xml") || ends_with(name, ".dll");
}

static void append_u_str(std::vector<uint8_t> &out, const std::string &s) {
    uint8_t b[4]; wr_i32_le(b, (int32_t)s.size());
    out.insert(out.end(), b, b + 4);
    out.insert(out.end(), s.begin(), s.end());
    size_t pad = (4 - (s.size() & 3)) & 3;
    for (size_t i = 0; i < pad; ++i) out.push_back(0);
}

static std::vector<uint8_t> patch_tree_material(const uint8_t *mat, size_t len) {
    size_t p = 0;
    int32_t nl = rd_i32_le(mat + p);
    std::string mname(reinterpret_cast<const char *>(mat + p + 4), (size_t)nl);
    p += 4 + (((size_t)nl + 3) & ~size_t(3));
    p += 12; // old shader
    for (int kwi = 0; kwi < 2; ++kwi) {
        int32_t cnt = rd_i32_le(mat + p); p += 4;
        for (int i = 0; i < cnt; ++i) {
            int32_t l = rd_i32_le(mat + p);
            p += 4 + (((size_t)l + 3) & ~size_t(3));
        }
    }
    uint32_t lm_flags = rd_u32_le(mat + p);
    uint8_t en_inst = mat[p + 4], ds_gi = mat[p + 5];
    p += 12;
    int32_t stmc = rd_i32_le(mat + p); p += 4;
    for (int i = 0; i < stmc * 2; ++i) {
        int32_t l = rd_i32_le(mat + p);
        p += 4 + (((size_t)l + 3) & ~size_t(3));
    }
    int32_t dpc = rd_i32_le(mat + p); p += 4;
    for (int i = 0; i < dpc; ++i) {
        int32_t l = rd_i32_le(mat + p);
        p += 4 + (((size_t)l + 3) & ~size_t(3));
    }
    std::vector<uint8_t> saved(mat + p, mat + len);
    size_t sp = 0;
    int32_t tec = rd_i32_le(saved.data() + sp); sp += 4;
    for (int i = 0; i < tec; ++i) {
        int32_t l = rd_i32_le(saved.data() + sp);
        sp += 4 + (((size_t)l + 3) & ~size_t(3)) + 28;
    }
    int32_t ic = rd_i32_le(saved.data() + sp); sp += 4;
    for (int i = 0; i < ic; ++i) {
        int32_t l = rd_i32_le(saved.data() + sp);
        sp += 4 + (((size_t)l + 3) & ~size_t(3)) + 4;
    }
    int32_t fc = rd_i32_le(saved.data() + sp); sp += 4;
    for (int i = 0; i < fc; ++i) {
        int32_t l = rd_i32_le(saved.data() + sp);
        std::string k(reinterpret_cast<const char *>(saved.data() + sp + 4), (size_t)l);
        sp += 4 + (((size_t)l + 3) & ~size_t(3));
        if (k == "_AlphaClip") wr_f32_le(saved.data() + sp, 1.0f);
        else if (k == "_Cutoff") wr_f32_le(saved.data() + sp, 0.225f);
        else if (k == "_Cull") wr_f32_le(saved.data() + sp, 0.0f);
        else if (k == "_Smoothness" || k == "_SpecularHighlights") wr_f32_le(saved.data() + sp, 0.0f);
        sp += 4;
    }
    int32_t cc = rd_i32_le(saved.data() + sp); sp += 4;
    for (int i = 0; i < cc; ++i) {
        int32_t l = rd_i32_le(saved.data() + sp);
        std::string k(reinterpret_cast<const char *>(saved.data() + sp + 4), (size_t)l);
        sp += 4 + (((size_t)l + 3) & ~size_t(3));
        if (k == "_BaseColor" || k == "_Color") {
            wr_f32_le(saved.data() + sp + 0, 0.48f);
            wr_f32_le(saved.data() + sp + 4, 0.56f);
            wr_f32_le(saved.data() + sp + 8, 0.44f);
            wr_f32_le(saved.data() + sp + 12, 1.0f);
        }
        sp += 16;
    }

    std::vector<uint8_t> out;
    auto push_i32 = [&](int32_t v) { uint8_t b[4]; wr_i32_le(b, v); out.insert(out.end(), b, b + 4); };
    auto push_u32 = [&](uint32_t v) { uint8_t b[4]; wr_u32_le(b, v); out.insert(out.end(), b, b + 4); };
    auto push_i64 = [&](int64_t v) { uint8_t b[8]; wr_i64_le(b, v); out.insert(out.end(), b, b + 8); };

    append_u_str(out, mname);
    push_i32(3); push_i64(3780); // Universal Render Pipeline/Lit
    push_i32(2); append_u_str(out, "_ALPHATEST_ON"); append_u_str(out, "_NORMALMAP");
    push_i32(0); // invalidKeywords
    push_u32(lm_flags);
    out.push_back(en_inst); out.push_back(ds_gi); out.push_back(0); out.push_back(0);
    push_i32(2450); // AlphaTest
    push_i32(1); append_u_str(out, "RenderType"); append_u_str(out, "TransparentCutout");
    push_i32(0); // disabledShaderPasses
    out.insert(out.end(), saved.begin(), saved.end());
    return out;
}

bool patch_serialized_file_for_android(const std::string &name, std::vector<uint8_t> &buf) {
    if (is_raw_non_serialized(name)) return false;
    if (buf.size() < 64 || buf.size() > 600u * 1024u * 1024u) return false;
    uint32_t ver = rd_u32_be(buf.data() + 8);
    uint8_t endian = buf[16];
    if (ver != 22 || endian != 0) return false;

    size_t nul = 48;
    while (nul < buf.size() && nul < 128 && buf[nul] != 0) ++nul;
    if (nul < 52 || nul + 5 > buf.size()) return false;
    if (std::memcmp(buf.data() + 48, "2022.", 5) != 0) return false;

    size_t tp_off = nul + 1;
    int32_t tp = rd_i32_le(buf.data() + tp_off);
    if (tp != 5 && tp != 19) return false;

    wr_i32_le(buf.data() + tp_off, ANDROID_BUILD_TARGET);

    uint64_t data_off = rd_u64_be(buf.data() + 32);
    auto parse_objs = [&](std::vector<int32_t> &types,
                          std::vector<std::tuple<size_t, int64_t, uint64_t, uint32_t, int32_t>> &objs) {
        size_t off = tp_off + 4 + 1;
        int32_t type_cnt = rd_i32_le(buf.data() + off); off += 4;
        types.clear();
        types.reserve((size_t)type_cnt);
        for (int32_t i = 0; i < type_cnt; ++i) {
            int32_t cid = rd_i32_le(buf.data() + off);
            off += 7;
            if (cid == 114) off += 16;
            off += 16;
            types.push_back(cid);
        }
        int32_t obj_cnt = rd_i32_le(buf.data() + off); off += 4;
        objs.clear();
        objs.reserve((size_t)obj_cnt);
        for (int32_t i = 0; i < obj_cnt; ++i) {
            off = (off + 3) & ~size_t(3);
            size_t epos = off;
            int64_t pid = rd_i64_le(buf.data() + off + 0);
            uint64_t bs = rd_u64_le(buf.data() + off + 8);
            uint32_t bsz = rd_u32_le(buf.data() + off + 16);
            int32_t tidx = rd_i32_le(buf.data() + off + 20);
            off += 24;
            objs.emplace_back(epos, pid, bs, bsz, tidx);
        }
    };

    if (name == "globalgamemanagers") {
        std::vector<int32_t> types;
        std::vector<std::tuple<size_t, int64_t, uint64_t, uint32_t, int32_t>> objs;
        parse_objs(types, objs);
        for (const auto &t : objs) {
            auto [epos, pid, bs, bsz, tidx] = t;
            int32_t cid = types[(size_t)tidx];
            if (cid == 141 && bsz >= 8) {
                size_t api_off = (size_t)(data_off + bs + bsz - 8);
                if (rd_u32_le(buf.data() + api_off) == 1 && rd_u32_le(buf.data() + api_off + 4) == 2) {
                    wr_u32_le(buf.data() + api_off + 4, GFX_RENDERER_VULKAN);
                }
            } else if (cid == 47 && bsz >= 776) {
                size_t q0 = (size_t)(data_off + bs);
                if (rd_i32_le(buf.data() + q0) == 0) wr_i32_le(buf.data() + q0, 2);
                const size_t offs[4] = {16, 208, 396, 588};
                for (size_t an : offs) {
                    wr_f32_le(buf.data() + q0 + an + 20, 180.0f);
                    if (rd_f32_le(buf.data() + q0 + an + 84) < 1.15f) {
                        wr_f32_le(buf.data() + q0 + an + 84, 1.15f);
                    }
                }
            }
        }
    } else if (name == "globalgamemanagers.assets") {
        // Version-independent URP Android Forward patching by MonoBehaviour m_Name
        // (works across all Schedule I Steam updates even when m_PathIDs shift).
        static const std::unordered_set<std::string> disable_feature_names = {
            "Liquid Volume Depth PrePass",
            "GrabScreenFeature",
            "Beautify",
            "GodRaysRenderFeature",
            "VFXRainFeature",
            "ScreenSpaceAmbientOcclusion",
            "DecalRendererFeature"
        };
        auto read_mb_name = [&](size_t o0, uint32_t bsz, size_t &p0_out) -> std::string {
            if (bsz < 36) return {};
            int32_t nlen = rd_i32_le(buf.data() + o0 + 28);
            if (nlen <= 0 || nlen > 128 || (uint32_t)(32 + nlen) > bsz) return {};
            p0_out = 32 + (((size_t)nlen + 3) & ~size_t(3));
            return std::string(reinterpret_cast<const char *>(buf.data() + o0 + 32), (size_t)nlen);
        };
        std::vector<int32_t> types;
        std::vector<std::tuple<size_t, int64_t, uint64_t, uint32_t, int32_t>> objs;
        parse_objs(types, objs);
        int64_t post_process_pid = 0;
        for (const auto &t : objs) {
            auto [epos, pid, bs, bsz, tidx] = t;
            if (types[(size_t)tidx] != 114) continue;
            size_t p0 = 0;
            if (read_mb_name((size_t)(data_off + bs), bsz, p0) == "PostProcessData") {
                post_process_pid = pid;
                break;
            }
        }
        for (const auto &t : objs) {
            auto [epos, pid, bs, bsz, tidx] = t;
            if (types[(size_t)tidx] != 114) continue;
            size_t o0 = (size_t)(data_off + bs);
            size_t p0 = 0;
            std::string mb_name = read_mb_name(o0, bsz, p0);
            if (mb_name.empty()) continue;

            if (mb_name == "Deferred Renderer" && bsz >= 300) {
                // In URP UniversalRendererData, all fields from m_PostProcessData onward are fixed-size:
                // m_RenderingMode sits at (bsz - 20) and m_PostProcessData PPtr sits at (bsz - 252).
                size_t rm_off = o0 + bsz - 20;
                if (rd_u32_le(buf.data() + rm_off) == 1) wr_u32_le(buf.data() + rm_off, 0);
                size_t pp_off = o0 + bsz - 252;
                if (post_process_pid != 0 &&
                    rd_i32_le(buf.data() + pp_off) == 0 &&
                    rd_i64_le(buf.data() + pp_off + 4) == post_process_pid) {
                    wr_i32_le(buf.data() + pp_off, 0);
                    wr_i64_le(buf.data() + pp_off + 4, 0);
                }
            } else if ((mb_name == "URP_0Low" || mb_name == "URP_1Med" ||
                        mb_name == "URP_2High" || mb_name == "URP_3Ultra") &&
                       bsz >= p0 + 288) {
                wr_i32_le(buf.data() + o0 + p0 + 72, 0);
                wr_i32_le(buf.data() + o0 + p0 + 84, 0);
                wr_i32_le(buf.data() + o0 + p0 + 92, 1);
                wr_i32_le(buf.data() + o0 + p0 + 112, 0);
                wr_i32_le(buf.data() + o0 + p0 + 132, 2048);
                wr_i32_le(buf.data() + o0 + p0 + 136, 2);
                wr_i32_le(buf.data() + o0 + p0 + 140, 8);
                wr_i32_le(buf.data() + o0 + p0 + 148, 1024);
                wr_f32_le(buf.data() + o0 + p0 + 172, 180.0f);
                wr_i32_le(buf.data() + o0 + p0 + 176, 3);
                wr_f32_le(buf.data() + o0 + p0 + 184, 0.14f);
                wr_f32_le(buf.data() + o0 + p0 + 188, 0.40f);
                wr_f32_le(buf.data() + o0 + p0 + 204, 0.12f);
                wr_f32_le(buf.data() + o0 + p0 + 208, 0.65f);
                wr_f32_le(buf.data() + o0 + p0 + 212, 0.45f);
                buf[o0 + p0 + 216] = 1;
                wr_i32_le(buf.data() + o0 + p0 + 228, (mb_name == "URP_3Ultra") ? 3 : 2);
                wr_i32_le(buf.data() + o0 + p0 + 232, 512);
                wr_i32_le(buf.data() + o0 + p0 + 244, 0);
                wr_i32_le(buf.data() + o0 + p0 + 252, 0);
                wr_i32_le(buf.data() + o0 + p0 + 264, 1);
                wr_i32_le(buf.data() + o0 + p0 + 284, 1);
            } else if (disable_feature_names.count(mb_name) > 0 && bsz > p0) {
                if (buf[o0 + p0] == 1) buf[o0 + p0] = 0;
            }
        }
    } else if (name == "level0") {
        std::vector<int32_t> types;
        std::vector<std::tuple<size_t, int64_t, uint64_t, uint32_t, int32_t>> objs;
        parse_objs(types, objs);
        for (const auto &t : objs) {
            auto [epos, pid, bs, bsz, tidx] = t;
            int32_t cid = types[(size_t)tidx];
            size_t o0 = (size_t)(data_off + bs);
            if (cid == 23 && bsz >= 36) {
                if (rd_u16_le(buf.data() + o0 + 32) != 0xFFFFu) wr_u16_le(buf.data() + o0 + 32, 0xFFFFu);
            } else if (cid == 108 && bsz >= 220 && (pid == 34468 || pid == 34469 || pid == 34472)) {
                wr_f32_le(buf.data() + o0 + 40, (pid == 34468) ? 14.0f : 1.2f);
                if (pid == 34468) wr_f32_le(buf.data() + o0 + 52, 0.0f);
                else wr_i32_le(buf.data() + o0 + 60, 0);
                wr_i32_le(buf.data() + o0 + 172, -1);
                wr_i32_le(buf.data() + o0 + 176, -1);
                wr_i32_le(buf.data() + o0 + 180, 4);
                wr_i32_le(buf.data() + o0 + 184, 2);
                wr_i32_le(buf.data() + o0 + 188, 0);
                wr_i32_le(buf.data() + o0 + 216, 4);
            }
        }
    } else if (name == "level1" || name == "level2") {
        std::unordered_map<int64_t, size_t> disable_gos = (name == "level1")
            ? std::unordered_map<int64_t, size_t>{{83935, 62}, {88480, 86}}
            : std::unordered_map<int64_t, size_t>{{454, 86}, {702, 62}};
        std::vector<int32_t> types;
        std::vector<std::tuple<size_t, int64_t, uint64_t, uint32_t, int32_t>> objs;
        parse_objs(types, objs);
        for (const auto &t : objs) {
            auto [epos, pid, bs, bsz, tidx] = t;
            auto dit = disable_gos.find(pid);
            if (dit != disable_gos.end() && bsz > dit->second) {
                size_t act_off = (size_t)(data_off + bs + dit->second);
                if (buf[act_off] == 1) buf[act_off] = 0;
            } else if (name == "level1" && pid == 95999 && bsz > 58) {
                size_t act_off = (size_t)(data_off + bs + 58);
                if (buf[act_off] == 0) buf[act_off] = 1;
            } else if (name == "level1" && pid == 458061 && bsz >= 76) {
                buf[(size_t)(data_off + bs + 73)] = 0;
                wr_f32_le(buf.data() + data_off + bs + 52, 65.0f);
            } else if (name == "level1" && (pid == 493526 || pid == 480439) && bsz >= 16) {
                buf[(size_t)(data_off + bs + 12)] = 0;
            } else if (name == "level1" && types[(size_t)tidx] == 114 && bsz >= 28) {
                size_t o0 = (size_t)(data_off + bs);
                if (rd_i32_le(buf.data() + o0 + 16) == 1 && rd_i64_le(buf.data() + o0 + 20) == 3033) {
                    buf[o0 + 12] = 0;
                }
            }
        }
    } else if (name == "resources.assets") {
        std::vector<int32_t> types;
        std::vector<std::tuple<size_t, int64_t, uint64_t, uint32_t, int32_t>> objs;
        parse_objs(types, objs);
        int patched_mats = 0;
        for (const auto &t : objs) {
            auto [epos, pid, bs, bsz, tidx] = t;
            if ((pid == 140 || pid == 141) && bsz >= 1000) {
                size_t o0 = (size_t)(data_off + bs);
                auto new_mat = patch_tree_material(buf.data() + o0, bsz);
                while (buf.size() & 7) buf.push_back(0);
                uint64_t new_bs = buf.size() - data_off;
                buf.insert(buf.end(), new_mat.begin(), new_mat.end());
                wr_u64_le(buf.data() + epos + 8, new_bs);
                wr_u32_le(buf.data() + epos + 16, (uint32_t)new_mat.size());
                if (++patched_mats == 2) break;
            }
        }
        if (patched_mats) wr_u64_be(buf.data() + 24, buf.size());
    } else if (name == "sharedassets1.assets") {
        static const std::unordered_set<int64_t> solid_3d = {71, 891, 897, 927, 928, 931, 987};
        std::vector<int32_t> types;
        std::vector<std::tuple<size_t, int64_t, uint64_t, uint32_t, int32_t>> objs;
        parse_objs(types, objs);
        for (const auto &t : objs) {
            auto [epos, pid, bs, bsz, tidx] = t;
            if (types[(size_t)tidx] != 21 || bsz < 44) continue;
            size_t o0 = (size_t)(data_off + bs);
            size_t end = o0 + bsz;
            if (pid == 837) {
                if (rd_i32_le(buf.data() + o0 + 32) == 0 && rd_i64_le(buf.data() + o0 + 36) == 4332) {
                    wr_i32_le(buf.data() + o0 + 32, 5);
                    wr_i64_le(buf.data() + o0 + 36, 3757);
                }
            }
            size_t p = o0;
            int32_t nl = rd_i32_le(buf.data() + p);
            p += 4 + (((size_t)nl + 3) & ~size_t(3));
            if (p + 12 > end) continue;
            int32_t sfid = rd_i32_le(buf.data() + p);
            int64_t spid = rd_i64_le(buf.data() + p + 4);
            p += 12;
            bool has_alphatest = false;
            for (int kwi = 0; kwi < 2 && p + 4 <= end; ++kwi) {
                int32_t cnt = rd_i32_le(buf.data() + p); p += 4;
                for (int i = 0; i < cnt && p + 4 <= end; ++i) {
                    int32_t l = rd_i32_le(buf.data() + p);
                    if (kwi == 0 && l == 13 && p + 4 + 13 <= end &&
                        std::memcmp(buf.data() + p + 4, "_ALPHATEST_ON", 13) == 0) {
                        has_alphatest = true;
                    }
                    p += 4 + (((size_t)l + 3) & ~size_t(3));
                }
            }
            if (p + 12 > end) continue;
            p += 8;
            int32_t rq = rd_i32_le(buf.data() + p); p += 4;
            bool conv_blend = (sfid == 5 && spid == 3780 && rq == 2450 && has_alphatest && !solid_3d.count(pid));
            if (p + 4 > end) continue;
            int32_t stmc = rd_i32_le(buf.data() + p); p += 4;
            for (int i = 0; i < stmc * 2 && p + 4 <= end; ++i) {
                int32_t l = rd_i32_le(buf.data() + p);
                p += 4 + (((size_t)l + 3) & ~size_t(3));
            }
            if (p + 4 > end) continue;
            int32_t dpc = rd_i32_le(buf.data() + p); p += 4;
            for (int i = 0; i < dpc && p + 4 <= end; ++i) {
                int32_t l = rd_i32_le(buf.data() + p);
                p += 4 + (((size_t)l + 3) & ~size_t(3));
            }
            if (p + 4 > end) continue;
            int32_t tec = rd_i32_le(buf.data() + p); p += 4;
            for (int i = 0; i < tec && p + 4 <= end; ++i) {
                int32_t l = rd_i32_le(buf.data() + p);
                p += 4 + (((size_t)l + 3) & ~size_t(3)) + 28;
            }
            if (p + 4 > end) continue;
            int32_t ic = rd_i32_le(buf.data() + p); p += 4;
            for (int i = 0; i < ic && p + 4 <= end; ++i) {
                int32_t l = rd_i32_le(buf.data() + p);
                p += 4 + (((size_t)l + 3) & ~size_t(3)) + 4;
            }
            if (p + 4 > end) continue;
            int32_t fc = rd_i32_le(buf.data() + p); p += 4;
            for (int i = 0; i < fc && p + 4 <= end; ++i) {
                int32_t l = rd_i32_le(buf.data() + p);
                if (p + 4 + (size_t)l > end) break;
                std::string k(reinterpret_cast<const char *>(buf.data() + p + 4), (size_t)l);
                p += 4 + (((size_t)l + 3) & ~size_t(3));
                if (p + 4 <= end) {
                    if (k == "_AlphaToMask") {
                        if (rd_f32_le(buf.data() + p) > 0.0f) wr_f32_le(buf.data() + p, 0.0f);
                    } else if (conv_blend) {
                        if (k == "_Surface") wr_f32_le(buf.data() + p, 1.0f);
                        else if (k == "_SrcBlend") wr_f32_le(buf.data() + p, 5.0f);
                        else if (k == "_DstBlend") wr_f32_le(buf.data() + p, 10.0f);
                        else if (k == "_ZWrite") wr_f32_le(buf.data() + p, 0.0f);
                    }
                }
                p += 4;
            }
        }
    }

    return true;
}

// ---- Streaming ZIP32 Writer (STORE, strictly < 4 GiB) ----
static uint32_t crc32_table[256];
static bool crc32_init_done = false;
static void ensure_crc32_table() {
    if (crc32_init_done) return;
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc32_table[i] = c;
    }
    crc32_init_done = true;
}
static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, size_t len) {
    crc ^= 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) crc = crc32_table[(crc ^ buf[i]) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

class Zip32Writer {
public:
    struct CentralEntry {
        std::string name;
        uint32_t crc = 0;
        uint32_t size = 0;
        uint32_t local_off = 0;
    };

    bool open(const fs::path &p) {
        ensure_crc32_table();
        f_ = std::fopen(p.string().c_str(), "wb");
        pos_ = 0;
        entries_.clear();
        return f_ != nullptr;
    }

    bool add_bytes(const std::string &arcname, const uint8_t *data, size_t len) {
        if (!f_ || pos_ + 30 + arcname.size() + len > 0xFFFFFFFEULL) return false;
        uint32_t crc = crc32_update(0, data, len);
        uint32_t loff = (uint32_t)pos_;
        write_local_header(arcname, crc, (uint32_t)len);
        if (len && std::fwrite(data, 1, len, f_) != len) return false;
        pos_ += len;
        entries_.push_back({arcname, crc, (uint32_t)len, loff});
        return true;
    }

    bool add_file(const std::string &arcname, const fs::path &src) {
        if (!f_) return false;
        std::error_code ec;
        uint64_t fsz = fs::file_size(src, ec);
        if (ec || fsz > 0xFFFFFFFEULL || pos_ + 30 + arcname.size() + fsz > 0xFFFFFFFEULL) return false;

        FILE *in = std::fopen(src.string().c_str(), "rb");
        if (!in) return false;
        std::vector<uint8_t> buf(1024 * 1024);

        // Compute CRC32 while streaming? Write placeholder header, stream & CRC, then seek back and patch CRC!
        uint32_t loff = (uint32_t)pos_;
        write_local_header(arcname, 0, (uint32_t)fsz);

        uint32_t crc = 0;
        uint64_t written = 0;
        while (written < fsz) {
            size_t n = std::fread(buf.data(), 1, buf.size(), in);
            if (n == 0) break;
            crc = crc32_update(crc, buf.data(), n);
            if (std::fwrite(buf.data(), 1, n, f_) != n) { std::fclose(in); return false; }
            written += n;
        }
        std::fclose(in);
        if (written != fsz) return false;
        pos_ += written;

        // Patch CRC32 at loff + 14
        if (fseeko(f_, (off_t)(loff + 14), SEEK_SET) != 0) return false;
        uint8_t cb[4]; wr_u32_le(cb, crc);
        if (std::fwrite(cb, 1, 4, f_) != 4) return false;
        if (fseeko(f_, (off_t)pos_, SEEK_SET) != 0) return false;

        entries_.push_back({arcname, crc, (uint32_t)fsz, loff});
        return true;
    }

    bool finish() {
        if (!f_) return false;
        uint64_t cd_off = pos_;
        uint64_t cd_sz = 0;
        for (const auto &e : entries_) {
            uint8_t hdr[46] = {};
            wr_u32_le(hdr + 0, 0x02014b50u); // Central file header sig
            wr_u16_le(hdr + 4, 20);          // version made by
            wr_u16_le(hdr + 6, 20);          // version needed
            wr_u16_le(hdr + 8, 0);           // flags
            wr_u16_le(hdr + 10, 0);          // method = STORE
            wr_u32_le(hdr + 16, e.crc);
            wr_u32_le(hdr + 20, e.size);
            wr_u32_le(hdr + 24, e.size);
            wr_u16_le(hdr + 28, (uint16_t)e.name.size());
            wr_u32_le(hdr + 42, e.local_off);
            if (std::fwrite(hdr, 1, 46, f_) != 46) return false;
            if (std::fwrite(e.name.data(), 1, e.name.size(), f_) != e.name.size()) return false;
            cd_sz += 46 + e.name.size();
        }
        uint8_t eocd[22] = {};
        wr_u32_le(eocd + 0, 0x06054b50u);
        wr_u16_le(eocd + 8, (uint16_t)entries_.size());
        wr_u16_le(eocd + 10, (uint16_t)entries_.size());
        wr_u32_le(eocd + 12, (uint32_t)cd_sz);
        wr_u32_le(eocd + 16, (uint32_t)cd_off);
        bool ok = (std::fwrite(eocd, 1, 22, f_) == 22);
        if (std::fclose(f_) != 0) ok = false;
        f_ = nullptr;
        return ok;
    }

    ~Zip32Writer() { if (f_) std::fclose(f_); }

private:
    void write_local_header(const std::string &arcname, uint32_t crc, uint32_t sz) {
        uint8_t hdr[30] = {};
        wr_u32_le(hdr + 0, 0x04034b50u);
        wr_u16_le(hdr + 4, 20); // version needed
        wr_u16_le(hdr + 8, 0);  // STORE
        wr_u32_le(hdr + 14, crc);
        wr_u32_le(hdr + 18, sz);
        wr_u32_le(hdr + 22, sz);
        wr_u16_le(hdr + 26, (uint16_t)arcname.size());
        std::fwrite(hdr, 1, 30, f_);
        std::fwrite(arcname.data(), 1, arcname.size(), f_);
        pos_ += 30 + arcname.size();
    }

    FILE *f_ = nullptr;
    uint64_t pos_ = 0;
    std::vector<CentralEntry> entries_;
};

// ---- Parallel UnityFS v6 (128 KB LZ4HC blocks) archive builder ----
struct ArchiveNodeSpec {
    std::string rel_path;
    fs::path disk_path;
    uint64_t size = 0;
    uint32_t flags = 0;
};

static bool build_unityfs_archive(
    const std::vector<ArchiveNodeSpec> &nodes,
    const fs::path &out_path,
    S1RepackProgressFn cb,
    void *cb_user) {

    static constexpr size_t BLOCK_SIZE = 128 * 1024;
    static constexpr int HC_LEVEL = 4; // Fast & ~50% ratio on mobile ARM64

    struct DirNode { uint64_t off; uint64_t sz; uint32_t flags; std::string path; };
    std::vector<DirNode> dir_nodes;
    std::unordered_map<std::string, DirNode> node_map;
    uint64_t voff = 0;
    for (const auto &n : nodes) {
        DirNode dn{voff, n.size, n.flags, n.rel_path};
        dir_nodes.push_back(dn);
        node_map[n.rel_path] = dn;
        voff += n.size;
    }
    // Alias: "unity default resources" -> "Resources/unity default resources"
    auto ait = node_map.find("Resources/unity default resources");
    if (ait != node_map.end()) {
        DirNode alias = ait->second;
        alias.path = "unity default resources";
        dir_nodes.push_back(alias);
    }

    uint64_t total_blocks = (voff + BLOCK_SIZE - 1) / BLOCK_SIZE;
    fs::path payload_tmp = out_path;
    payload_tmp += ".payload.tmp";
    FILE *pf = std::fopen(payload_tmp.string().c_str(), "wb");
    if (!pf) return false;

    struct BlockMeta { uint32_t ulen; uint32_t clen; uint16_t flags; };
    std::vector<BlockMeta> blocks_meta;
    blocks_meta.reserve((size_t)total_blocks);

    unsigned nthreads = std::thread::hardware_concurrency();
    if (nthreads < 2) nthreads = 2;
    if (nthreads > 8) nthreads = 8;
    const size_t batch_blocks = (size_t)nthreads * 8;

    int bound = LZ4_compressBound((int)BLOCK_SIZE);
    std::vector<std::vector<uint8_t>> batch_in;
    batch_in.reserve(batch_blocks);
    uint64_t blocks_done = 0;
    uint64_t total_comp_data = 0;

    auto flush_batch = [&]() -> bool {
        if (batch_in.empty()) return true;
        size_t cnt = batch_in.size();
        std::vector<std::vector<uint8_t>> batch_out(cnt);
        std::vector<BlockMeta> metas(cnt);
        std::atomic<size_t> next_idx{0};

        std::vector<std::thread> workers;
        unsigned tw = (unsigned)std::min<size_t>(nthreads, cnt);
        workers.reserve(tw);
        for (unsigned t = 0; t < tw; ++t) {
            workers.emplace_back([&]() {
                std::vector<uint8_t> dst((size_t)bound);
                while (true) {
                    size_t idx = next_idx.fetch_add(1);
                    if (idx >= cnt) break;
                    const auto &src = batch_in[idx];
                    int ulen = (int)src.size();
                    int clen = LZ4_compress_HC(
                        reinterpret_cast<const char *>(src.data()),
                        reinterpret_cast<char *>(dst.data()),
                        ulen, bound, HC_LEVEL);
                    if (clen > 0 && clen < ulen) {
                        metas[idx] = {(uint32_t)ulen, (uint32_t)clen, 3};
                        batch_out[idx].assign(dst.begin(), dst.begin() + clen);
                    } else {
                        metas[idx] = {(uint32_t)ulen, (uint32_t)ulen, 0};
                        batch_out[idx] = src;
                    }
                }
            });
        }
        for (auto &w : workers) w.join();

        for (size_t i = 0; i < cnt; ++i) {
            blocks_meta.push_back(metas[i]);
            if (std::fwrite(batch_out[i].data(), 1, batch_out[i].size(), pf) != batch_out[i].size()) {
                return false;
            }
            total_comp_data += batch_out[i].size();
        }
        blocks_done += cnt;
        batch_in.clear();
        if (cb) cb(4, (int)blocks_done, (int)total_blocks, "data.unity3d", cb_user);
        return true;
    };

    std::vector<uint8_t> cur_blk;
    cur_blk.reserve(BLOCK_SIZE);
    for (const auto &n : nodes) {
        FILE *in = std::fopen(n.disk_path.string().c_str(), "rb");
        if (!in) { std::fclose(pf); fs::remove(payload_tmp); return false; }
        uint64_t rem = n.size;
        while (rem > 0) {
            size_t need = BLOCK_SIZE - cur_blk.size();
            size_t take = (size_t)std::min<uint64_t>(need, rem);
            size_t old_sz = cur_blk.size();
            cur_blk.resize(old_sz + take);
            if (std::fread(cur_blk.data() + old_sz, 1, take, in) != take) {
                std::fclose(in); std::fclose(pf); fs::remove(payload_tmp); return false;
            }
            rem -= take;
            if (cur_blk.size() == BLOCK_SIZE) {
                batch_in.push_back(std::move(cur_blk));
                cur_blk.clear();
                cur_blk.reserve(BLOCK_SIZE);
                if (batch_in.size() >= batch_blocks && !flush_batch()) {
                    std::fclose(in); std::fclose(pf); fs::remove(payload_tmp); return false;
                }
            }
        }
        std::fclose(in);
    }
    if (!cur_blk.empty()) batch_in.push_back(std::move(cur_blk));
    if (!flush_batch()) { std::fclose(pf); fs::remove(payload_tmp); return false; }
    std::fclose(pf);

    // Build big-endian BlocksAndDirectoryInfo
    std::vector<uint8_t> raw_info(16, 0); // uncompressedDataHash
    auto app_be32 = [&](std::vector<uint8_t> &v, uint32_t x) { uint8_t b[4]; wr_u32_be(b, x); v.insert(v.end(), b, b + 4); };
    auto app_be16 = [&](std::vector<uint8_t> &v, uint16_t x) { uint8_t b[2]; wr_u16_be(b, x); v.insert(v.end(), b, b + 2); };
    auto app_be64 = [&](std::vector<uint8_t> &v, uint64_t x) { uint8_t b[8]; wr_u64_be(b, x); v.insert(v.end(), b, b + 8); };

    app_be32(raw_info, (uint32_t)blocks_meta.size());
    for (const auto &bm : blocks_meta) {
        app_be32(raw_info, bm.ulen);
        app_be32(raw_info, bm.clen);
        app_be16(raw_info, bm.flags);
    }
    app_be32(raw_info, (uint32_t)dir_nodes.size());
    for (const auto &dn : dir_nodes) {
        app_be64(raw_info, dn.off);
        app_be64(raw_info, dn.sz);
        app_be32(raw_info, dn.flags);
        raw_info.insert(raw_info.end(), dn.path.begin(), dn.path.end());
        raw_info.push_back(0);
    }

    int info_bound = LZ4_compressBound((int)raw_info.size());
    std::vector<uint8_t> comp_info((size_t)info_bound);
    int info_clen = LZ4_compress_HC(
        reinterpret_cast<const char *>(raw_info.data()),
        reinterpret_cast<char *>(comp_info.data()),
        (int)raw_info.size(), info_bound, HC_LEVEL);
    uint32_t hdr_flags = 0x40;
    if (info_clen > 0 && (size_t)info_clen < raw_info.size()) {
        comp_info.resize((size_t)info_clen);
        hdr_flags = 0x43;
    } else {
        comp_info = raw_info;
    }

    // UnityFS v6 header
    std::vector<uint8_t> hdr;
    const char *sig = "UnityFS";
    hdr.insert(hdr.end(), sig, sig + 8);
    app_be32(hdr, 6);
    const char *ver1 = "5.x.x"; hdr.insert(hdr.end(), ver1, ver1 + 6);
    const char *ver2 = "2022.3.62f2"; hdr.insert(hdr.end(), ver2, ver2 + 12);
    uint64_t header_size = hdr.size() + 8 + 4 + 4 + 4;
    uint64_t total_size = header_size + comp_info.size() + total_comp_data;
    app_be64(hdr, total_size);
    app_be32(hdr, (uint32_t)comp_info.size());
    app_be32(hdr, (uint32_t)raw_info.size());
    app_be32(hdr, hdr_flags);

    FILE *outf = std::fopen(out_path.string().c_str(), "wb");
    if (!outf) { fs::remove(payload_tmp); return false; }
    bool ok = (std::fwrite(hdr.data(), 1, hdr.size(), outf) == hdr.size()) &&
              (std::fwrite(comp_info.data(), 1, comp_info.size(), outf) == comp_info.size());
    FILE *pin = std::fopen(payload_tmp.string().c_str(), "rb");
    if (ok && pin) {
        std::vector<uint8_t> cpbuf(4 * 1024 * 1024);
        while (true) {
            size_t n = std::fread(cpbuf.data(), 1, cpbuf.size(), pin);
            if (n == 0) break;
            if (std::fwrite(cpbuf.data(), 1, n, outf) != n) { ok = false; break; }
        }
    } else {
        ok = false;
    }
    if (pin) std::fclose(pin);
    if (std::fclose(outf) != 0) ok = false;
    fs::remove(payload_tmp);
    return ok;
}

static bool read_file_bytes(const fs::path &p, std::vector<uint8_t> &out) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (!f) return false;
    auto sz = f.tellg();
    if (sz < 0) return false;
    out.resize((size_t)sz);
    f.seekg(0);
    return sz == 0 || (bool)f.read(reinterpret_cast<char *>(out.data()), sz);
}

static bool write_file_bytes(const fs::path &p, const std::vector<uint8_t> &data) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    if (!f) return false;
    if (!data.empty()) f.write(reinterpret_cast<const char *>(data.data()), (std::streamsize)data.size());
    return (bool)f;
}

static bool copy_file_overwrite(const fs::path &src, const fs::path &dst) {
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    return fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
}

static bool find_steam_layout(const fs::path &root, fs::path &data_dir, fs::path &ga_dll) {
    auto check_pair = [&](const fs::path &d) -> bool {
        if (fs::is_regular_file(d / "globalgamemanagers")) {
            data_dir = d;
            if (fs::is_regular_file(d.parent_path() / "GameAssembly.dll")) {
                ga_dll = d.parent_path() / "GameAssembly.dll";
            }
            return true;
        }
        return false;
    };
    if (check_pair(root)) return true;
    if (check_pair(root / "Schedule I_Data")) return true;
    // Search 1 level deep (e.g. ZIP with wrapper folder "Schedule I/Schedule I_Data")
    std::error_code ec;
    for (const auto &ent : fs::directory_iterator(root, ec)) {
        if (ent.is_directory()) {
            if (check_pair(ent.path())) return true;
            if (check_pair(ent.path() / "Schedule I_Data")) return true;
        }
    }
    return false;
}

} // namespace s1repack

extern "C" int s1_repack_convert_steam_dir(
    const char *steam_root_or_data_dir,
    const char *out_obb_path,
    const char *out_runtime_dir,
    S1RepackProgressFn cb,
    void *cb_user,
    char *err_buf,
    size_t err_cap) {

    using namespace s1repack;
    auto set_err = [&](const std::string &msg) -> int {
        if (err_buf && err_cap > 0) {
            std::snprintf(err_buf, err_cap, "%s", msg.c_str());
        }
        return -1;
    };

    if (!steam_root_or_data_dir || !out_obb_path) {
        return set_err("Invalid null arguments");
    }

    fs::path data_dir, ga_dll;
    if (!find_steam_layout(fs::path(steam_root_or_data_dir), data_dir, ga_dll)) {
        return set_err("Could not find Schedule I_Data/globalgamemanagers in selected directory");
    }
    if (ga_dll.empty() && out_runtime_dir && out_runtime_dir[0]) {
        fs::path cand = fs::path(out_runtime_dir) / "GameAssembly.dll";
        if (fs::is_regular_file(cand)) ga_dll = cand;
    }

    // Create temp directory next to output OBB for patched assets & data.unity3d
    fs::path obb_path(out_obb_path);
    fs::path tmp_work = obb_path.parent_path() / ".s1_repack_tmp";
    std::error_code ec;
    fs::remove_all(tmp_work, ec);
    fs::create_directories(tmp_work / "patched", ec);
    if (ec) return set_err("Failed to create temp directory: " + ec.message());

    struct Cleanup {
        fs::path p;
        ~Cleanup() { std::error_code e; fs::remove_all(p, e); }
    } cleanup{tmp_work};

    // Enumerate all files in Schedule I_Data (skipping Plugins/)
    struct InputEntry {
        fs::path abs_path;
        std::string rel_posix;
        std::string fname;
        std::string top_dir;
        uint64_t size;
    };
    std::vector<InputEntry> all_files;
    for (const auto &ent : fs::recursive_directory_iterator(data_dir, ec)) {
        if (!ent.is_regular_file()) continue;
        fs::path rel = fs::relative(ent.path(), data_dir, ec);
        if (ec) continue;
        std::string rel_posix = rel.generic_string();
        std::string top = rel.begin()->string();
        if (top == "Plugins") continue;
        all_files.push_back({ent.path(), rel_posix, ent.path().filename().string(), top, ent.file_size(ec)});
    }
    std::sort(all_files.begin(), all_files.end(),
              [](const auto &a, const auto &b) { return a.rel_posix < b.rel_posix; });

    // ---- Phase 1: Scan candidate SerializedFile v22 files & extract unique DXBC shaders ----
    std::vector<size_t> shader_file_indices;
    std::unordered_map<uint64_t, std::vector<uint8_t>> unique_dxbc;
    for (size_t i = 0; i < all_files.size(); ++i) {
        const auto &fe = all_files[i];
        if (cb) cb(1, (int)(i + 1), (int)all_files.size(), fe.fname.c_str(), cb_user);
        if (fe.top_dir == "il2cpp_data" || fe.top_dir == "StreamingAssets" || is_raw_non_serialized(fe.fname)) {
            continue;
        }
        if (fe.size < 64 || fe.size > 600u * 1024u * 1024u) continue;
        // Quick header check before full read
        uint8_t hdr[20];
        FILE *f = std::fopen(fe.abs_path.string().c_str(), "rb");
        if (!f) continue;
        bool ok_hdr = (std::fread(hdr, 1, 20, f) == 20);
        std::fclose(f);
        if (!ok_hdr || rd_u32_be(hdr + 8) < 22 || hdr[16] != 0) continue;

        std::vector<uint8_t> bytes;
        if (!read_file_bytes(fe.abs_path, bytes)) continue;
        size_t sc = collect_unique_dxbc_from_assets(bytes, unique_dxbc);
        if (sc > 0) shader_file_indices.push_back(i);
    }

    // ---- Phase 2: Parallel DXBC -> remapped Vulkan SPIR-V -> SMOL-V ----
    ShaderCache scache;
    {
        std::vector<std::pair<uint64_t, std::vector<uint8_t>>> work;
        work.reserve(unique_dxbc.size());
        for (auto &kv : unique_dxbc) work.emplace_back(kv.first, std::move(kv.second));
        unique_dxbc.clear();

        unsigned nthreads = std::thread::hardware_concurrency();
        if (nthreads < 2) nthreads = 2;
        if (nthreads > 8) nthreads = 8;

        struct OutSlot {
            uint64_t hash = 0;
            std::vector<uint8_t> smolv;
            std::vector<uint32_t> vs_spv;
            bool ok = false;
        };
        std::vector<OutSlot> results(work.size());
        std::atomic<size_t> next_i{0};
        std::atomic<size_t> done_cnt{0};

        std::vector<std::thread> pool;
        pool.reserve(nthreads);
        for (unsigned t = 0; t < nthreads; ++t) {
            pool.emplace_back([&]() {
                std::vector<uint32_t> spv;
                while (true) {
                    size_t idx = next_i.fetch_add(1);
                    if (idx >= work.size()) break;
                    uint32_t exec_model = 0xFFFFFFFFu;
                    spv.clear();
                    if (dxbc_to_remapped_spirv(work[idx].second.data(), work[idx].second.size(), spv, &exec_model)) {
                        std::vector<uint8_t> smv;
                        if (spv_to_smolv(spv.data(), spv.size(), smv)) {
                            results[idx].hash = work[idx].first;
                            results[idx].smolv = std::move(smv);
                            if (exec_model == 0) results[idx].vs_spv = spv; // keep VS SPIR-V for shared-CB patching
                            results[idx].ok = true;
                        }
                    }
                    // Free raw DXBC immediately to keep peak RAM low on mobile!
                    std::vector<uint8_t>().swap(work[idx].second);
                    done_cnt.fetch_add(1);
                }
            });
        }
        // Report progress strictly from the calling thread (JNI-safe!)
        if (cb && !work.empty()) {
            size_t last_reported = 0;
            while (true) {
                size_t cur = done_cnt.load();
                if (cur != last_reported) {
                    cb(2, (int)cur, (int)work.size(), "DXBC -> Vulkan SPIR-V", cb_user);
                    last_reported = cur;
                }
                if (cur >= work.size()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
        for (auto &th : pool) th.join();

        scache.smolv.reserve(results.size());
        for (auto &r : results) {
            if (!r.ok) continue;
            scache.smolv.emplace(r.hash, std::move(r.smolv));
            if (!r.vs_spv.empty()) scache.vs_spv.emplace(r.hash, std::move(r.vs_spv));
        }
    }

    // ---- Phase 3: Repack shaders & apply Android Vulkan SerializedFile patches ----
    std::unordered_set<size_t> shader_file_set(shader_file_indices.begin(), shader_file_indices.end());
    std::vector<ArchiveNodeSpec> archive_nodes;
    std::vector<std::pair<fs::path, std::string>> direct_entries; // (src_disk, arcname)
    RepackStats rstats;

    for (size_t i = 0; i < all_files.size(); ++i) {
        const auto &fe = all_files[i];
        if (cb) cb(3, (int)(i + 1), (int)all_files.size(), fe.fname.c_str(), cb_user);

        if (fe.top_dir == "il2cpp_data") {
            // Schedule I_Data/il2cpp_data/... -> assets/bin/Data/Managed/...
            std::string sub = fe.rel_posix.substr(std::strlen("il2cpp_data/"));
            direct_entries.push_back({fe.abs_path, "assets/bin/Data/Managed/" + sub});
            continue;
        }
        if (fe.top_dir == "StreamingAssets") {
            direct_entries.push_back({fe.abs_path, "assets/bin/Data/" + fe.rel_posix});
            continue;
        }
        if (ends_with(fe.fname, ".resource")) {
            direct_entries.push_back({fe.abs_path, "assets/bin/Data/" + fe.rel_posix});
            continue;
        }

        // Core Unity assets / .resS -> goes into UnityFS data.unity3d
        bool need_shader_repack = shader_file_set.count(i) > 0;
        bool is_raw = is_raw_non_serialized(fe.fname);
        fs::path src_for_archive = fe.abs_path;
        uint64_t final_size = fe.size;

        if (!is_raw && fe.size >= 64 && fe.size <= 600u * 1024u * 1024u) {
            std::vector<uint8_t> buf;
            if (read_file_bytes(fe.abs_path, buf)) {
                bool modified = false;
                if (need_shader_repack) {
                    std::vector<uint8_t> repacked;
                    if (repack_assets_shaders(buf, fe.fname, scache, repacked, rstats)) {
                        buf = std::move(repacked);
                        modified = true;
                    }
                }
                if (patch_serialized_file_for_android(fe.fname, buf)) {
                    modified = true;
                }
                if (modified) {
                    fs::path ppath = tmp_work / "patched" / fe.rel_posix;
                    if (!write_file_bytes(ppath, buf)) {
                        return set_err("Failed writing patched asset: " + fe.rel_posix);
                    }
                    src_for_archive = ppath;
                    final_size = buf.size();
                }
            }
        }
        archive_nodes.push_back({fe.rel_posix, src_for_archive, final_size, is_raw ? 0u : 4u});
    }

    // Release shader cache RAM before building UnityFS!
    scache.smolv.clear();
    scache.vs_spv.clear();

    // Sort small files before large .resS for tight metadata locality
    std::sort(archive_nodes.begin(), archive_nodes.end(),
              [](const auto &a, const auto &b) {
                  if (a.size != b.size) return a.size < b.size;
                  return a.rel_path < b.rel_path;
              });

    // ---- Phase 4: Build UnityFS v6 data.unity3d (128 KB LZ4HC parallel blocks) ----
    fs::path data_unity3d = tmp_work / "data.unity3d";
    if (!build_unityfs_archive(archive_nodes, data_unity3d, cb, cb_user)) {
        return set_err("Failed to build UnityFS data.unity3d");
    }

    // ---- Phase 5: Write single ZIP32 main.1.com.schedule1.recomp.obb + stage runtime files ----
    if (!ga_dll.empty() && fs::is_regular_file(ga_dll)) {
        direct_entries.push_back({ga_dll, "schedule1_recomp/GameAssembly.dll"});
    }
    std::sort(direct_entries.begin(), direct_entries.end(), [&](const auto &a, const auto &b) {
        uint64_t sa = fs::file_size(a.first, ec);
        uint64_t sb = fs::file_size(b.first, ec);
        if (sa != sb) return sa < sb;
        return a.second < b.second;
    });

    fs::create_directories(obb_path.parent_path(), ec);
    fs::path obb_part = obb_path;
    obb_part += ".part";

    Zip32Writer zw;
    if (!zw.open(obb_part)) return set_err("Failed to open output OBB: " + obb_part.string());
    const uint8_t *guid_ptr = reinterpret_cast<const uint8_t *>(DEFAULT_OBB_GUID);
    size_t guid_len = std::strlen(DEFAULT_OBB_GUID);
    if (!zw.add_bytes("unity_obb_guid", guid_ptr, guid_len) ||
        !zw.add_bytes("assets/bin/Data/unity_app_guid", guid_ptr, guid_len)) {
        return set_err("Failed writing unity_obb_guid to OBB");
    }

    int total_zip = (int)direct_entries.size() + 1;
    for (size_t i = 0; i < direct_entries.size(); ++i) {
        if (cb) cb(5, (int)(i + 1), total_zip, direct_entries[i].second.c_str(), cb_user);
        if (!zw.add_file(direct_entries[i].second, direct_entries[i].first)) {
            return set_err("Failed packing into OBB: " + direct_entries[i].second);
        }
    }
    if (cb) cb(5, total_zip, total_zip, "assets/bin/Data/data.unity3d", cb_user);
    if (!zw.add_file("assets/bin/Data/data.unity3d", data_unity3d)) {
        return set_err("Failed packing data.unity3d into OBB (exceeded 4 GiB ZIP32 limit?)");
    }
    if (!zw.finish()) return set_err("Failed finalizing OBB ZIP32 archive");

    fs::remove(obb_path, ec);
    fs::rename(obb_part, obb_path, ec);
    if (ec) return set_err("Failed renaming OBB: " + ec.message());

    // Stage runtime files directly so launcher is ready immediately without re-extracting OBB!
    if (out_runtime_dir && out_runtime_dir[0]) {
        fs::path rroot(out_runtime_dir);
        fs::path rdata = rroot / "Schedule I_Data";
        if (!ga_dll.empty() && fs::is_regular_file(ga_dll)) {
            copy_file_overwrite(ga_dll, rroot / "GameAssembly.dll");
        }
        fs::path meta_src = data_dir / "il2cpp_data" / "Metadata" / "global-metadata.dat";
        if (fs::is_regular_file(meta_src)) {
            copy_file_overwrite(meta_src, rdata / "il2cpp_data" / "Metadata" / "global-metadata.dat");
        }
        fs::path sa_src = data_dir / "StreamingAssets";
        if (fs::is_directory(sa_src)) {
            for (const auto &ent : fs::recursive_directory_iterator(sa_src, ec)) {
                if (!ent.is_regular_file()) continue;
                fs::path rel = fs::relative(ent.path(), sa_src, ec);
                if (!ec) copy_file_overwrite(ent.path(), rdata / "StreamingAssets" / rel);
            }
        }
    }

    return 0;
}
