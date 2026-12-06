#include "s1_repack.h"
#include "lz4.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace s1repack {

static constexpr uint32_t K_SHADER_COMP_PLATFORM_D3D11  = 4;
static constexpr uint32_t K_SHADER_COMP_PLATFORM_VULKAN = 18;
static constexpr int32_t  K_SHADER_GPU_PROGRAM_VULKAN   = 25;

static constexpr uint32_t VK_STAGE_VS    = 0x04010000u; // Set 1 + VS bit
static constexpr uint32_t VK_STAGE_FS    = 0x08000000u; // Set 0 + FS bit
static constexpr uint32_t VK_STAGE_VS_FS = 0x0C000000u; // Set 0 + VS|FS bits

// ---- FNV-1a 64-bit ----
uint64_t fnv1a_64(const uint8_t *data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= data[i];
        h *= 1099511628211ULL;
    }
    return h ? h : 1ULL;
}

// ---- Minimal self-contained SHA-256 ----
static inline uint32_t rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

void sha256_bytes(const uint8_t *data, size_t len, uint8_t out[32]) {
    static const uint32_t K[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    auto process = [&](const uint8_t blk[64]) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = ((uint32_t)blk[i * 4] << 24) | ((uint32_t)blk[i * 4 + 1] << 16) |
                   ((uint32_t)blk[i * 4 + 2] << 8) | (uint32_t)blk[i * 4 + 3];
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    };

    size_t pos = 0;
    while (pos + 64 <= len) {
        process(data + pos);
        pos += 64;
    }
    uint8_t tail[128] = {};
    size_t rem = len - pos;
    if (rem) std::memcpy(tail, data + pos, rem);
    tail[rem] = 0x80;
    size_t pad_len = (rem < 56) ? 64 : 128;
    uint64_t bit_len = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; ++i) tail[pad_len - 8 + i] = (uint8_t)(bit_len >> (56 - i * 8));
    process(tail);
    if (pad_len == 128) process(tail + 64);
    for (int i = 0; i < 8; ++i) {
        out[i * 4 + 0] = (uint8_t)(h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)(h[i]);
    }
}

// ---- Endian helpers ----
static inline uint16_t rd_u16_le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static inline uint32_t rd_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline int32_t rd_i32_le(const uint8_t *p) { return (int32_t)rd_u32_le(p); }
static inline uint64_t rd_u64_le(const uint8_t *p) {
    return (uint64_t)rd_u32_le(p) | ((uint64_t)rd_u32_le(p + 4) << 32);
}
static inline int64_t rd_i64_le(const uint8_t *p) { return (int64_t)rd_u64_le(p); }
static inline uint32_t rd_u32_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static inline uint64_t rd_u64_be(const uint8_t *p) {
    return ((uint64_t)rd_u32_be(p) << 32) | (uint64_t)rd_u32_be(p + 4);
}
static inline void wr_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)((v >> 8) & 0xFF);
}
static inline void wr_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF); p[3] = (uint8_t)((v >> 24) & 0xFF);
}
static inline void wr_u64_le(uint8_t *p, uint64_t v) {
    wr_u32_le(p, (uint32_t)(v & 0xFFFFFFFFu));
    wr_u32_le(p + 4, (uint32_t)(v >> 32));
}
static inline void wr_u64_be(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; ++i) p[i] = (uint8_t)((v >> (56 - i * 8)) & 0xFF);
}

static inline void app_u8(std::vector<uint8_t> &out, uint8_t v) { out.push_back(v); }
static inline void app_u16(std::vector<uint8_t> &out, uint16_t v) {
    out.push_back((uint8_t)(v & 0xFF)); out.push_back((uint8_t)(v >> 8));
}
static inline void app_u32(std::vector<uint8_t> &out, uint32_t v) {
    uint8_t b[4]; wr_u32_le(b, v); out.insert(out.end(), b, b + 4);
}
static inline void app_i32(std::vector<uint8_t> &out, int32_t v) { app_u32(out, (uint32_t)v); }
static inline void app_i64(std::vector<uint8_t> &out, int64_t v) {
    uint8_t b[8]; wr_u64_le(b, (uint64_t)v); out.insert(out.end(), b, b + 8);
}
static inline void app_bytes(std::vector<uint8_t> &out, const uint8_t *p, size_t n) {
    if (n) out.insert(out.end(), p, p + n);
}
static inline void app_str(std::vector<uint8_t> &out, const std::string &s) {
    app_u32(out, (uint32_t)s.size());
    if (!s.empty()) out.insert(out.end(), s.begin(), s.end());
    size_t pad = (4 - (s.size() & 3)) & 3;
    for (size_t i = 0; i < pad; ++i) out.push_back(0);
}
static inline void app_pad4(std::vector<uint8_t> &out) {
    while (out.size() & 3) out.push_back(0);
}

struct Reader {
    const uint8_t *d;
    size_t n;
    size_t p;
    bool ok = true;

    Reader(const uint8_t *data, size_t len, size_t pos = 0) : d(data), n(len), p(pos) {}
    void a4() { p = (p + 3) & ~size_t(3); if (p > n) { p = n; ok = false; } }
    bool need(size_t k) { if (p + k > n) { ok = false; return false; } return true; }
    uint8_t u8() { if (!need(1)) return 0; return d[p++]; }
    uint16_t u16() { if (!need(2)) return 0; uint16_t v = rd_u16_le(d + p); p += 2; return v; }
    int32_t i32() { if (!need(4)) return 0; int32_t v = rd_i32_le(d + p); p += 4; return v; }
    uint32_t u32() { if (!need(4)) return 0; uint32_t v = rd_u32_le(d + p); p += 4; return v; }
    int64_t i64() { if (!need(8)) return 0; int64_t v = rd_i64_le(d + p); p += 8; return v; }
    void skip(size_t k) { if (!need(k)) { p = n; return; } p += k; }
    std::string str() {
        uint32_t len = u32();
        if (!ok || !need(len)) return {};
        std::string s(reinterpret_cast<const char *>(d + p), len);
        p += len;
        a4();
        return s;
    }
};

// ---- LZ4 block helpers ----
static bool lz4_decompress_block(const uint8_t *src, size_t clen, size_t dlen, std::vector<uint8_t> &dst) {
    dst.resize(dlen);
    if (dlen == 0) return true;
    int rc = LZ4_decompress_safe(
        reinterpret_cast<const char *>(src),
        reinterpret_cast<char *>(dst.data()),
        (int)clen, (int)dlen);
    return rc == (int)dlen;
}

static std::vector<uint8_t> lz4_compress_block(const uint8_t *src, size_t len) {
    if (len == 0) return {};
    int bound = LZ4_compressBound((int)len);
    std::vector<uint8_t> out((size_t)bound);
    int clen = LZ4_compress_default(
        reinterpret_cast<const char *>(src),
        reinterpret_cast<char *>(out.data()),
        (int)len, bound);
    if (clen <= 0) return {};
    out.resize((size_t)clen);
    return out;
}

// ---- Unity Vulkan binding helpers ----
enum StageKind { STAGE_VS = 0, STAGE_FS = 1 };
enum ResKind { RES_CB = 0, RES_SAMP = 1, RES_TEX = 2, RES_BUF = 3, RES_UAV = 4 };

static int32_t pack_vk_bind(StageKind stage, ResKind kind, int32_t slot) {
    if (slot < 0) return -1;
    uint32_t s = (uint32_t)slot & 0xFFFFu;
    uint32_t base = (stage == STAGE_VS) ? VK_STAGE_VS : VK_STAGE_FS;
    switch (kind) {
        case RES_CB:   return (int32_t)(base | s);
        case RES_SAMP: return (int32_t)(base | (16u + s));
        case RES_TEX:
        case RES_BUF:  return (int32_t)(base | (32u + s));
        case RES_UAV:  return (int32_t)(base | (112u + s));
    }
    return (int32_t)(base | (32u + s));
}

// Unity ShaderChannel -> DXBC ISGN (semanticName, semanticIndex)
static bool channel_to_isgn(uint32_t ch, const char *&sem, uint32_t &sidx) {
    switch (ch) {
        case 0:  sem = "POSITION";     sidx = 0; return true;
        case 1:  sem = "NORMAL";       sidx = 0; return true;
        case 2:  sem = "TANGENT";      sidx = 0; return true;
        case 3:  sem = "COLOR";        sidx = 0; return true;
        case 4:  sem = "TEXCOORD";     sidx = 0; return true;
        case 5:  sem = "TEXCOORD";     sidx = 1; return true;
        case 6:  sem = "TEXCOORD";     sidx = 2; return true;
        case 7:  sem = "TEXCOORD";     sidx = 3; return true;
        case 8:  sem = "TEXCOORD";     sidx = 4; return true;
        case 9:  sem = "TEXCOORD";     sidx = 5; return true;
        case 10: sem = "TEXCOORD";     sidx = 6; return true;
        case 11: sem = "TEXCOORD";     sidx = 7; return true;
        case 12: sem = "BLENDWEIGHT";  sidx = 0; return true;
        case 13: sem = "BLENDINDICES"; sidx = 0; return true;
        default: return false;
    }
}

static std::map<std::pair<std::string, uint32_t>, uint32_t> parse_dxbc_isgn(const uint8_t *dxbc, size_t len) {
    std::map<std::pair<std::string, uint32_t>, uint32_t> res;
    if (!dxbc || len < 32 || std::memcmp(dxbc, "DXBC", 4) != 0) return res;
    uint32_t nch = rd_u32_le(dxbc + 28);
    for (uint32_t ci = 0; ci < nch; ++ci) {
        if (32 + (size_t)(ci + 1) * 4 > len) break;
        uint32_t coff = rd_u32_le(dxbc + 32 + ci * 4);
        if (coff + 16 > len) continue;
        if (std::memcmp(dxbc + coff, "ISGN", 4) == 0) {
            uint32_t cnt = rd_u32_le(dxbc + coff + 8);
            for (uint32_t ii = 0; ii < cnt; ++ii) {
                size_t eoff = (size_t)coff + 16 + (size_t)ii * 24;
                if (eoff + 24 > len) break;
                uint32_t noff = rd_u32_le(dxbc + eoff + 0);
                uint32_t sidx = rd_u32_le(dxbc + eoff + 4);
                uint32_t reg  = rd_u32_le(dxbc + eoff + 16);
                size_t nstart = (size_t)coff + 8 + noff;
                if (nstart < len) {
                    size_t nend = nstart;
                    while (nend < len && dxbc[nend] != 0) ++nend;
                    std::string sn(reinterpret_cast<const char *>(dxbc + nstart), nend - nstart);
                    for (char &c : sn) if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
                    res[{sn, sidx}] = reg;
                }
            }
            break;
        }
    }
    return res;
}

static std::vector<uint8_t> remap_bind_channels_tail(
    const uint8_t *tail, size_t tail_len, const uint8_t *dxbc, size_t dxbc_len) {
    if (tail_len < 8) return std::vector<uint8_t>(tail, tail + tail_len);
    uint32_t source_map = rd_u32_le(tail + 0);
    uint32_t count = rd_u32_le(tail + 4);
    if (count > 32 || 8 + (size_t)count * 8 > tail_len) {
        return std::vector<uint8_t>(tail, tail + tail_len);
    }
    auto isgn = parse_dxbc_isgn(dxbc, dxbc_len);
    std::vector<uint8_t> out;
    out.reserve(tail_len);
    app_u32(out, source_map);
    app_u32(out, count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t src_ch = rd_u32_le(tail + 8 + i * 8);
        uint32_t loc = i;
        const char *sem = nullptr;
        uint32_t sidx = 0;
        if (channel_to_isgn(src_ch, sem, sidx)) {
            auto it = isgn.find({sem, sidx});
            if (it != isgn.end()) loc = it->second;
        }
        app_u32(out, src_ch);
        app_u32(out, 13u + loc);
    }
    size_t rest_off = 8 + (size_t)count * 8;
    app_bytes(out, tail + rest_off, tail_len - rest_off);
    return out;
}

static std::vector<uint8_t> pack_unity_vk_combined(
    const std::vector<uint8_t> *vs_smolv, const std::vector<uint8_t> *fs_smolv) {
    std::vector<uint8_t> out(0xB0, 0);
    wr_u32_le(out.data() + 0x00, 0x02000020u); // v2 header, stage flags, separate sampled_image + sampler
    wr_u32_le(out.data() + 0x4C, 0xFFu);       // outputsMask RT0..7
    if (fs_smolv && !fs_smolv->empty()) {
        uint32_t fs_off = (uint32_t)out.size();
        uint32_t fs_sz  = (uint32_t)fs_smolv->size();
        out.insert(out.end(), fs_smolv->begin(), fs_smolv->end());
        wr_u32_le(out.data() + 0x04 + 1 * 8 + 0, fs_off);
        wr_u32_le(out.data() + 0x04 + 1 * 8 + 4, fs_sz);
        uint8_t h[32]; sha256_bytes(fs_smolv->data(), fs_smolv->size(), h);
        std::memcpy(out.data() + 0x50 + 1 * 16, h, 16);
    }
    if (vs_smolv && !vs_smolv->empty()) {
        uint32_t vs_off = (uint32_t)out.size();
        uint32_t vs_sz  = (uint32_t)vs_smolv->size();
        out.insert(out.end(), vs_smolv->begin(), vs_smolv->end());
        wr_u32_le(out.data() + 0x04 + 0 * 8 + 0, vs_off);
        wr_u32_le(out.data() + 0x04 + 0 * 8 + 4, vs_sz);
        uint8_t h[32]; sha256_bytes(vs_smolv->data(), vs_smolv->size(), h);
        std::memcpy(out.data() + 0x50 + 0 * 16, h, 16);
    }
    return out;
}

// ---- ShaderParamBlob (ver 202012090) ----
struct PBParam {
    std::string name;
    std::array<uint32_t, 6> vals;
};
struct PBStruct {
    std::string name;
    std::array<uint32_t, 3> hdr;
    std::vector<PBParam> params;
};
struct PBCB {
    std::string name;
    uint32_t size = 0;
    std::vector<PBParam> params;
    std::vector<PBStruct> structs;
};
struct PBBind {
    std::string name;
    uint32_t bt = 0;
    uint32_t v1 = 0;
    int32_t  sidx = 0; // bt==0: signed sampler index; bt!=0: v2 as uint32
    uint32_t dim = 0;
};
struct ParamBlob {
    std::vector<PBCB> cbs;
    std::vector<PBBind> binds;
};

static bool parse_pblob(const uint8_t *buf, size_t len, ParamBlob &out) {
    if (len < 12 || rd_u32_le(buf) != 202012090u) return false;
    Reader r(buf, len, 4);
    uint32_t ncb = r.u32();
    out.cbs.reserve(ncb);
    for (uint32_t i = 0; i < ncb; ++i) {
        PBCB cb;
        cb.name = r.str();
        cb.size = r.u32();
        uint32_t nparams = r.u32();
        cb.params.reserve(nparams);
        for (uint32_t j = 0; j < nparams; ++j) {
            PBParam p;
            p.name = r.str();
            for (int k = 0; k < 6; ++k) p.vals[k] = r.u32();
            cb.params.push_back(std::move(p));
        }
        uint32_t nstructs = r.u32();
        cb.structs.reserve(nstructs);
        for (uint32_t j = 0; j < nstructs; ++j) {
            PBStruct st;
            st.name = r.str();
            for (int k = 0; k < 3; ++k) st.hdr[k] = r.u32();
            uint32_t snp = r.u32();
            st.params.reserve(snp);
            for (uint32_t m = 0; m < snp; ++m) {
                PBParam sp;
                sp.name = r.str();
                for (int k = 0; k < 6; ++k) sp.vals[k] = r.u32();
                st.params.push_back(std::move(sp));
            }
            cb.structs.push_back(std::move(st));
        }
        out.cbs.push_back(std::move(cb));
    }
    uint32_t nbind = r.u32();
    out.binds.reserve(nbind);
    for (uint32_t i = 0; i < nbind; ++i) {
        PBBind b;
        b.name = r.str();
        b.bt = r.u32();
        if (b.bt == 0) {
            b.v1 = r.u32();
            b.sidx = r.i32();
            b.dim = r.u32();
        } else if (b.bt >= 1 && b.bt <= 4) {
            b.v1 = r.u32();
            b.sidx = r.i32();
        } else {
            return false;
        }
        out.binds.push_back(std::move(b));
    }
    return r.ok;
}

static std::vector<uint8_t> serialize_pblob(const std::vector<PBCB> &cbs, const std::vector<PBBind> &binds) {
    std::vector<uint8_t> out;
    app_u32(out, 202012090u);
    app_u32(out, (uint32_t)cbs.size());
    for (const auto &cb : cbs) {
        app_str(out, cb.name);
        app_u32(out, cb.size);
        app_u32(out, (uint32_t)cb.params.size());
        for (const auto &p : cb.params) {
            app_str(out, p.name);
            for (int k = 0; k < 6; ++k) app_u32(out, p.vals[k]);
        }
        app_u32(out, (uint32_t)cb.structs.size());
        for (const auto &st : cb.structs) {
            app_str(out, st.name);
            for (int k = 0; k < 3; ++k) app_u32(out, st.hdr[k]);
            app_u32(out, (uint32_t)st.params.size());
            for (const auto &p : st.params) {
                app_str(out, p.name);
                for (int k = 0; k < 6; ++k) app_u32(out, p.vals[k]);
            }
        }
    }
    app_u32(out, (uint32_t)binds.size());
    for (const auto &b : binds) {
        app_str(out, b.name);
        app_u32(out, b.bt);
        if (b.bt == 0) {
            app_u32(out, b.v1);
            app_i32(out, b.sidx);
            app_u32(out, b.dim);
        } else {
            app_u32(out, b.v1);
            app_i32(out, b.sidx);
        }
    }
    return out;
}

static std::vector<uint8_t> merge_pblobs(
    const ParamBlob *vs_pb,
    const ParamBlob *fs_pb,
    const std::unordered_set<uint32_t> &vs_common_samplers,
    const std::unordered_set<uint32_t> &fs_common_samplers,
    const std::vector<std::pair<std::string, uint32_t>> &vs_common_cbbs,
    const std::vector<std::pair<std::string, uint32_t>> &fs_common_cbbs,
    std::unordered_map<uint32_t, uint32_t> &shared_cb_remap) {

    std::vector<std::string> cb_order;
    std::unordered_map<std::string, PBCB> cb_map;

    auto merge_cb = [&](const PBCB &c) {
        if (c.name.empty()) return;
        auto it = cb_map.find(c.name);
        if (it == cb_map.end()) {
            cb_order.push_back(c.name);
            cb_map[c.name] = c;
        } else {
            PBCB &cur = it->second;
            if (c.size > cur.size) cur.size = c.size;
            std::set<std::pair<std::string, uint32_t>> seen_p;
            for (const auto &p : cur.params) seen_p.insert({p.name, p.vals[0]});
            for (const auto &p : c.params) {
                if (seen_p.insert({p.name, p.vals[0]}).second) cur.params.push_back(p);
            }
            std::set<std::pair<std::string, uint32_t>> seen_s;
            for (const auto &s : cur.structs) seen_s.insert({s.name, s.hdr[0]});
            for (const auto &s : c.structs) {
                if (seen_s.insert({s.name, s.hdr[0]}).second) cur.structs.push_back(s);
            }
        }
    };
    if (vs_pb) for (const auto &c : vs_pb->cbs) merge_cb(c);
    if (fs_pb) for (const auto &c : fs_pb->cbs) merge_cb(c);

    std::vector<PBCB> merged_cbs;
    merged_cbs.reserve(1 + cb_order.size());
    merged_cbs.push_back(PBCB{}); // always start with empty CB[0]
    for (const auto &nm : cb_order) merged_cbs.push_back(std::move(cb_map[nm]));

    std::vector<std::string> cb_names_order;
    std::unordered_map<std::string, uint32_t> vs_cb_slots, fs_cb_slots;
    auto record_cb = [&](std::unordered_map<std::string, uint32_t> &m, const std::string &nm, uint32_t slot) {
        if (vs_cb_slots.find(nm) == vs_cb_slots.end() && fs_cb_slots.find(nm) == fs_cb_slots.end()) {
            cb_names_order.push_back(nm);
        }
        m[nm] = slot;
    };
    for (const auto &kv : vs_common_cbbs) record_cb(vs_cb_slots, kv.first, kv.second);
    if (vs_pb) for (const auto &b : vs_pb->binds) if (b.bt == 1) record_cb(vs_cb_slots, b.name, b.v1 & 0xFFFFu);
    for (const auto &kv : fs_common_cbbs) record_cb(fs_cb_slots, kv.first, kv.second);
    if (fs_pb) for (const auto &b : fs_pb->binds) if (b.bt == 1) record_cb(fs_cb_slots, b.name, b.v1 & 0xFFFFu);

    shared_cb_remap.clear();
    for (const auto &kv : vs_cb_slots) {
        auto fit = fs_cb_slots.find(kv.first);
        if (fit != fs_cb_slots.end()) shared_cb_remap[kv.second] = fit->second;
    }

    std::vector<PBBind> merged_binds;
    std::unordered_set<uint32_t> seen_samp_vs = vs_common_samplers;
    std::unordered_set<uint32_t> seen_samp_fs = fs_common_samplers;

    auto add_stage_non_cb = [&](const ParamBlob *pb, StageKind st, std::unordered_set<uint32_t> &seen_samp) {
        if (!pb) return;
        for (const auto &b : pb->binds) {
            if (b.bt == 4) {
                uint32_t slot = b.v1 & 0xFFFFu;
                if (seen_samp.insert(slot).second) {
                    merged_binds.push_back({b.name, 4, (uint32_t)pack_vk_bind(st, RES_SAMP, (int32_t)slot), b.sidx, 0});
                }
            }
        }
        for (const auto &b : pb->binds) {
            if (b.bt == 0) {
                uint32_t t_slot = b.v1 & 0xFFFFu;
                int32_t s_vk = -1;
                if (b.sidx >= 0) {
                    uint32_t s_slot = (uint32_t)b.sidx & 0xFFFFu;
                    if (seen_samp.insert(s_slot).second) {
                        s_vk = pack_vk_bind(st, RES_SAMP, (int32_t)s_slot);
                    }
                }
                merged_binds.push_back({b.name, 0, (uint32_t)pack_vk_bind(st, RES_TEX, (int32_t)t_slot), s_vk, b.dim});
            } else if (b.bt == 2) {
                merged_binds.push_back({b.name, 2, (uint32_t)pack_vk_bind(st, RES_BUF, (int32_t)b.v1), b.sidx, 0});
            } else if (b.bt == 3) {
                merged_binds.push_back({b.name, 3, (uint32_t)pack_vk_bind(st, RES_UAV, (int32_t)b.v1), b.sidx, 0});
            }
        }
    };
    add_stage_non_cb(vs_pb, STAGE_VS, seen_samp_vs);
    add_stage_non_cb(fs_pb, STAGE_FS, seen_samp_fs);

    for (const auto &nm : cb_names_order) {
        auto vit = vs_cb_slots.find(nm);
        auto fit = fs_cb_slots.find(nm);
        if (vit != vs_cb_slots.end() && fit != fs_cb_slots.end()) {
            merged_binds.push_back({nm, 1, VK_STAGE_VS_FS | fit->second, 0, 0});
        } else if (fit != fs_cb_slots.end()) {
            merged_binds.push_back({nm, 1, VK_STAGE_FS | fit->second, 0, 0});
        } else if (vit != vs_cb_slots.end()) {
            merged_binds.push_back({nm, 1, VK_STAGE_VS | vit->second, 0, 0});
        }
    }
    return serialize_pblob(merged_cbs, merged_binds);
}

// ---- SerializedProgramParameters ----
struct Raw16 { uint8_t b[16]; };
struct TexParam { int32_t ni, idx, sidx; uint8_t ms, dim; uint16_t pad; };
struct I3 { int32_t a, b, c; };
struct SampParam { uint32_t flags; int32_t bp; };
struct CommonCB {
    int32_t ni = 0;
    uint32_t nmp = 0;
    std::vector<uint8_t> mp;
    uint32_t nvp = 0;
    std::vector<uint8_t> vp;
    uint32_t nsp = 0;
    std::vector<uint8_t> sp_raw;
    int32_t sz = 0;
    uint8_t is_part = 0;
};
struct SerializedParams {
    std::vector<Raw16> vecs;
    std::vector<Raw16> mats;
    std::vector<TexParam> texs;
    std::vector<I3> bufs;
    std::vector<CommonCB> cbs;
    std::vector<I3> cbbs;
    std::vector<I3> uavs;
    std::vector<SampParam> samps;
};

static SerializedParams read_serialized_params(Reader &r) {
    SerializedParams p;
    uint32_t nv = r.u32();
    if (r.need((size_t)nv * 16)) {
        p.vecs.resize(nv);
        if (nv) std::memcpy(p.vecs.data(), r.d + r.p, (size_t)nv * 16);
        r.p += (size_t)nv * 16;
    }
    uint32_t nm = r.u32();
    if (r.need((size_t)nm * 16)) {
        p.mats.resize(nm);
        if (nm) std::memcpy(p.mats.data(), r.d + r.p, (size_t)nm * 16);
        r.p += (size_t)nm * 16;
    }
    uint32_t nt = r.u32();
    p.texs.reserve(nt);
    for (uint32_t i = 0; i < nt; ++i) {
        TexParam t;
        t.ni = r.i32(); t.idx = r.i32(); t.sidx = r.i32();
        t.ms = r.u8(); t.dim = r.u8(); t.pad = r.u16();
        p.texs.push_back(t);
    }
    uint32_t nb = r.u32();
    p.bufs.reserve(nb);
    for (uint32_t i = 0; i < nb; ++i) p.bufs.push_back({r.i32(), r.i32(), r.i32()});
    uint32_t ncb = r.u32();
    p.cbs.reserve(ncb);
    for (uint32_t i = 0; i < ncb; ++i) {
        CommonCB cb;
        cb.ni = r.i32();
        cb.nmp = r.u32();
        if (r.need((size_t)cb.nmp * 16)) {
            cb.mp.assign(r.d + r.p, r.d + r.p + (size_t)cb.nmp * 16);
            r.p += (size_t)cb.nmp * 16;
        }
        cb.nvp = r.u32();
        if (r.need((size_t)cb.nvp * 16)) {
            cb.vp.assign(r.d + r.p, r.d + r.p + (size_t)cb.nvp * 16);
            r.p += (size_t)cb.nvp * 16;
        }
        cb.nsp = r.u32();
        size_t sp_start = r.p;
        for (uint32_t j = 0; j < cb.nsp; ++j) {
            r.skip(16);
            uint32_t sm = r.u32(); r.skip((size_t)sm * 16);
            uint32_t sv = r.u32(); r.skip((size_t)sv * 16);
        }
        if (r.ok && r.p >= sp_start) cb.sp_raw.assign(r.d + sp_start, r.d + r.p);
        cb.sz = r.i32();
        cb.is_part = r.u8();
        r.a4();
        p.cbs.push_back(std::move(cb));
    }
    uint32_t ncbb = r.u32();
    p.cbbs.reserve(ncbb);
    for (uint32_t i = 0; i < ncbb; ++i) p.cbbs.push_back({r.i32(), r.i32(), r.i32()});
    uint32_t nuav = r.u32();
    p.uavs.reserve(nuav);
    for (uint32_t i = 0; i < nuav; ++i) p.uavs.push_back({r.i32(), r.i32(), r.i32()});
    uint32_t ns = r.u32();
    p.samps.reserve(ns);
    for (uint32_t i = 0; i < ns; ++i) {
        uint32_t fl = r.u32(); int32_t bp = r.i32();
        p.samps.push_back({fl, bp});
    }
    return p;
}

static void write_serialized_params(std::vector<uint8_t> &out, const SerializedParams &p) {
    app_u32(out, (uint32_t)p.vecs.size());
    for (const auto &v : p.vecs) app_bytes(out, v.b, 16);
    app_u32(out, (uint32_t)p.mats.size());
    for (const auto &m : p.mats) app_bytes(out, m.b, 16);
    app_u32(out, (uint32_t)p.texs.size());
    for (const auto &t : p.texs) {
        app_i32(out, t.ni); app_i32(out, t.idx); app_i32(out, t.sidx);
        app_u8(out, t.ms); app_u8(out, t.dim); app_u16(out, t.pad);
    }
    app_u32(out, (uint32_t)p.bufs.size());
    for (const auto &b : p.bufs) { app_i32(out, b.a); app_i32(out, b.b); app_i32(out, b.c); }
    app_u32(out, (uint32_t)p.cbs.size());
    for (const auto &cb : p.cbs) {
        app_i32(out, cb.ni);
        app_u32(out, cb.nmp); app_bytes(out, cb.mp.data(), cb.mp.size());
        app_u32(out, cb.nvp); app_bytes(out, cb.vp.data(), cb.vp.size());
        app_u32(out, cb.nsp); app_bytes(out, cb.sp_raw.data(), cb.sp_raw.size());
        app_i32(out, cb.sz);
        app_u8(out, cb.is_part);
        app_u8(out, 0); app_u8(out, 0); app_u8(out, 0);
    }
    app_u32(out, (uint32_t)p.cbbs.size());
    for (const auto &cb : p.cbbs) { app_i32(out, cb.a); app_i32(out, cb.b); app_i32(out, cb.c); }
    app_u32(out, (uint32_t)p.uavs.size());
    for (const auto &u : p.uavs) { app_i32(out, u.a); app_i32(out, u.b); app_i32(out, u.c); }
    app_u32(out, (uint32_t)p.samps.size());
    for (const auto &s : p.samps) { app_u32(out, s.flags); app_i32(out, s.bp); }
}

static std::vector<std::pair<std::pair<int32_t, int32_t>, std::pair<size_t, size_t>>>
split_structs(const std::vector<uint8_t> &sp_raw, uint32_t nsp) {
    std::vector<std::pair<std::pair<int32_t, int32_t>, std::pair<size_t, size_t>>> res;
    size_t p = 0;
    for (uint32_t i = 0; i < nsp && p + 24 <= sp_raw.size(); ++i) {
        size_t s0 = p;
        int32_t ni = rd_i32_le(sp_raw.data() + p);
        int32_t idx = rd_i32_le(sp_raw.data() + p + 4);
        p += 16;
        uint32_t nm = rd_u32_le(sp_raw.data() + p); p += 4 + (size_t)nm * 16;
        if (p + 4 > sp_raw.size()) break;
        uint32_t nv = rd_u32_le(sp_raw.data() + p); p += 4 + (size_t)nv * 16;
        if (p > sp_raw.size()) break;
        res.push_back({{ni, idx}, {s0, p - s0}});
    }
    return res;
}

static SerializedParams merge_common_params(
    const SerializedParams &vs_p,
    const SerializedParams &fs_p,
    const std::vector<std::pair<std::string, int32_t>> &name_indices,
    std::unordered_set<uint32_t> &vs_samplers,
    std::unordered_set<uint32_t> &fs_samplers,
    std::vector<std::pair<std::string, uint32_t>> &vs_common_cbbs,
    std::vector<std::pair<std::string, uint32_t>> &fs_common_cbbs) {

    SerializedParams out;
    out.vecs = vs_p.vecs;
    out.vecs.insert(out.vecs.end(), fs_p.vecs.begin(), fs_p.vecs.end());
    out.mats = vs_p.mats;
    out.mats.insert(out.mats.end(), fs_p.mats.begin(), fs_p.mats.end());

    std::unordered_map<int32_t, std::string> ni_to_name;
    for (const auto &kv : name_indices) ni_to_name[kv.second] = kv.first;

    std::vector<int32_t> cb_order;
    std::unordered_map<int32_t, CommonCB> cb_map;

    auto merge_common_cb = [&](const CommonCB &c) {
        auto it = cb_map.find(c.ni);
        if (it == cb_map.end()) {
            cb_order.push_back(c.ni);
            cb_map[c.ni] = c;
        } else {
            CommonCB &cur = it->second;
            std::set<std::pair<int32_t, int32_t>> seen_m;
            for (uint32_t i = 0; i < cur.nmp; ++i)
                seen_m.insert({rd_i32_le(cur.mp.data() + i * 16), rd_i32_le(cur.mp.data() + i * 16 + 4)});
            for (uint32_t i = 0; i < c.nmp; ++i) {
                const uint8_t *e = c.mp.data() + i * 16;
                if (seen_m.insert({rd_i32_le(e), rd_i32_le(e + 4)}).second) {
                    cur.mp.insert(cur.mp.end(), e, e + 16);
                    cur.nmp++;
                }
            }
            std::set<std::pair<int32_t, int32_t>> seen_v;
            for (uint32_t i = 0; i < cur.nvp; ++i)
                seen_v.insert({rd_i32_le(cur.vp.data() + i * 16), rd_i32_le(cur.vp.data() + i * 16 + 4)});
            for (uint32_t i = 0; i < c.nvp; ++i) {
                const uint8_t *e = c.vp.data() + i * 16;
                if (seen_v.insert({rd_i32_le(e), rd_i32_le(e + 4)}).second) {
                    cur.vp.insert(cur.vp.end(), e, e + 16);
                    cur.nvp++;
                }
            }
            if (c.nsp) {
                std::set<std::pair<int32_t, int32_t>> seen_s;
                for (const auto &it2 : split_structs(cur.sp_raw, cur.nsp)) seen_s.insert(it2.first);
                for (const auto &it2 : split_structs(c.sp_raw, c.nsp)) {
                    if (seen_s.insert(it2.first).second) {
                        cur.sp_raw.insert(cur.sp_raw.end(),
                            c.sp_raw.begin() + (ptrdiff_t)it2.second.first,
                            c.sp_raw.begin() + (ptrdiff_t)(it2.second.first + it2.second.second));
                        cur.nsp++;
                    }
                }
            }
            if (c.sz > cur.sz) cur.sz = c.sz;
            if (c.is_part) cur.is_part = 1;
        }
    };

    auto process_stage = [&](const SerializedParams &sp, StageKind st,
                             std::unordered_set<uint32_t> &seen_s,
                             std::vector<std::pair<std::string, uint32_t>> &cbb_list) {
        for (const auto &s : sp.samps) {
            uint32_t slot = (uint32_t)s.bp & 0xFFFFu;
            if (seen_s.insert(slot).second) {
                out.samps.push_back({s.flags, pack_vk_bind(st, RES_SAMP, (int32_t)slot)});
            }
        }
        for (const auto &t : sp.texs) {
            int32_t t_vk = pack_vk_bind(st, RES_TEX, t.idx);
            int32_t s_vk = -1;
            if (t.sidx >= 0) {
                uint32_t s_slot = (uint32_t)t.sidx & 0xFFFFu;
                if (seen_s.insert(s_slot).second) s_vk = pack_vk_bind(st, RES_SAMP, (int32_t)s_slot);
            }
            out.texs.push_back({t.ni, t_vk, s_vk, t.ms, t.dim, t.pad});
        }
        for (const auto &b : sp.bufs) out.bufs.push_back({b.a, pack_vk_bind(st, RES_BUF, b.b), b.c});
        for (const auto &c : sp.cbs) merge_common_cb(c);
        for (const auto &cb : sp.cbbs) {
            auto nit = ni_to_name.find(cb.a);
            if (nit != ni_to_name.end()) cbb_list.push_back({nit->second, (uint32_t)cb.b & 0xFFFFu});
        }
        for (const auto &u : sp.uavs) out.uavs.push_back({u.a, pack_vk_bind(st, RES_UAV, u.b), u.c});
    };

    process_stage(vs_p, STAGE_VS, vs_samplers, vs_common_cbbs);
    process_stage(fs_p, STAGE_FS, fs_samplers, fs_common_cbbs);
    for (int32_t ni : cb_order) out.cbs.push_back(std::move(cb_map[ni]));
    return out;
}

// ---- SerializedShader parser & rewriter ----
static void skip_fval(Reader &r) { r.skip(4); r.str(); }
static void skip_vval(Reader &r) { for (int i = 0; i < 4; ++i) skip_fval(r); r.str(); }
static void skip_tagmap(Reader &r) {
    uint32_t n = r.u32();
    for (uint32_t i = 0; i < n && r.ok; ++i) { r.str(); r.str(); }
}
static void skip_prop(Reader &r) {
    r.str(); r.str();
    uint32_t na = r.u32();
    for (uint32_t i = 0; i < na && r.ok; ++i) r.str();
    r.i32(); r.u32(); r.skip(16); r.str(); r.i32();
}
static void skip_state(Reader &r) {
    r.str();
    for (int i = 0; i < 8; ++i) for (int j = 0; j < 7; ++j) skip_fval(r);
    r.u8(); r.a4();
    for (int i = 0; i < 8; ++i) skip_fval(r);
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 4; ++j) skip_fval(r);
    for (int i = 0; i < 6; ++i) skip_fval(r);
    skip_vval(r);
    r.i32(); r.i32();
    skip_tagmap(r);
    r.i32(); r.u8(); r.a4();
}

struct PlayerEntry {
    uint32_t bidx = 0;
    std::vector<uint16_t> kws;
    int64_t reqs = 0;
    int32_t ptype = 0;
};
struct SerializedProg {
    std::vector<std::vector<PlayerEntry>> players;
    std::vector<std::vector<uint32_t>> pblobs;
    SerializedParams common;
    std::vector<uint16_t> mask;
};

static SerializedProg read_prog(Reader &r) {
    SerializedProg pr;
    uint32_t n_sub = r.u32();
    if (n_sub != 0) { r.ok = false; return pr; }
    uint32_t n_outer = r.u32();
    pr.players.resize(n_outer);
    for (uint32_t i = 0; i < n_outer && r.ok; ++i) {
        uint32_t n_in = r.u32();
        pr.players[i].reserve(n_in);
        for (uint32_t j = 0; j < n_in && r.ok; ++j) {
            PlayerEntry e;
            e.bidx = r.u32();
            uint32_t nkw = r.u32();
            e.kws.resize(nkw);
            for (uint32_t k = 0; k < nkw; ++k) e.kws[k] = r.u16();
            r.a4();
            e.reqs = r.i64();
            e.ptype = r.i32();
            pr.players[i].push_back(std::move(e));
        }
    }
    uint32_t n_po = r.u32();
    pr.pblobs.resize(n_po);
    for (uint32_t i = 0; i < n_po && r.ok; ++i) {
        uint32_t n_pi = r.u32();
        pr.pblobs[i].resize(n_pi);
        for (uint32_t j = 0; j < n_pi; ++j) pr.pblobs[i][j] = r.u32();
    }
    pr.common = read_serialized_params(r);
    uint32_t n_mask = r.u32();
    pr.mask.resize(n_mask);
    for (uint32_t i = 0; i < n_mask; ++i) pr.mask[i] = r.u16();
    r.a4();
    return pr;
}

static void write_prog(std::vector<uint8_t> &out, const SerializedProg &pr) {
    app_u32(out, 0);
    app_u32(out, (uint32_t)pr.players.size());
    for (const auto &row : pr.players) {
        app_u32(out, (uint32_t)row.size());
        for (const auto &e : row) {
            app_u32(out, e.bidx);
            app_u32(out, (uint32_t)e.kws.size());
            for (uint16_t kw : e.kws) app_u16(out, kw);
            if (e.kws.size() & 1) app_u16(out, 0);
            app_i64(out, e.reqs);
            app_i32(out, e.ptype);
        }
    }
    app_u32(out, (uint32_t)pr.pblobs.size());
    for (const auto &row : pr.pblobs) {
        app_u32(out, (uint32_t)row.size());
        for (uint32_t v : row) app_u32(out, v);
    }
    write_serialized_params(out, pr.common);
    app_u32(out, (uint32_t)pr.mask.size());
    for (uint16_t m : pr.mask) app_u16(out, m);
    if (pr.mask.size() & 1) app_u16(out, 0);
}

struct SubDxbcView {
    const uint8_t *dxbc = nullptr;
    size_t dxbc_len = 0;
    const uint8_t *tail = nullptr;
    size_t tail_len = 0;
    uint64_t hash = 0;
    bool valid = false;
};

static SubDxbcView extract_dxbc_from_sub(const std::vector<uint8_t> &sub) {
    SubDxbcView v;
    const uint8_t *p = sub.data();
    size_t n = sub.size();
    // Search for "DXBC" magic at offset >= 42
    for (size_t dpos = 42; dpos + 28 <= n; ++dpos) {
        if (p[dpos] == 'D' && p[dpos + 1] == 'X' && p[dpos + 2] == 'B' && p[dpos + 3] == 'C') {
            uint32_t dsz = rd_u32_le(p + dpos + 24);
            if (dpos + dsz <= n && rd_u32_le(p + dpos - 42) == dsz + 38) {
                v.dxbc = p + dpos;
                v.dxbc_len = dsz;
                size_t after = (dpos + dsz + 3) & ~size_t(3);
                if (after <= n) {
                    v.tail = p + after;
                    v.tail_len = n - after;
                }
                v.hash = fnv1a_64(v.dxbc, v.dxbc_len);
                v.valid = true;
                return v;
            }
        }
    }
    return v;
}

// Parse SerializedFile v22 header & object table
struct SfObj {
    size_t entry_pos;
    int64_t path_id;
    uint64_t byte_start;
    uint32_t byte_size;
    int32_t type_idx;
};
struct SfHeader {
    uint64_t data_off = 0;
    std::vector<int32_t> types;
    std::vector<SfObj> objs;
};

static bool parse_sf_v22(const std::vector<uint8_t> &data, SfHeader &sf) {
    if (data.size() < 64) return false;
    uint32_t m_ver = rd_u32_be(data.data() + 8);
    uint8_t endian = data[16];
    if (m_ver < 22 || endian != 0) return false;
    sf.data_off = rd_u64_be(data.data() + 32);
    if (sf.data_off > data.size()) return false;

    size_t pos = 48;
    while (pos < data.size() && data[pos] != 0) ++pos;
    if (pos >= data.size()) return false;
    pos += 1 + 5; // NUL + targetPlatform(4) + enableTypeTree(1)
    if (pos + 4 > data.size()) return false;

    int32_t type_cnt = rd_i32_le(data.data() + pos);
    pos += 4;
    if (type_cnt < 0 || type_cnt > 100000) return false;
    sf.types.reserve((size_t)type_cnt);
    for (int32_t i = 0; i < type_cnt; ++i) {
        if (pos + 23 > data.size()) return false;
        int32_t cid = rd_i32_le(data.data() + pos);
        pos += 7; // cid(4) + isStripped(1) + scriptTypeIndex(2)
        if (cid == 114) pos += 16;
        pos += 16;
        sf.types.push_back(cid);
    }
    if (pos + 4 > data.size()) return false;
    int32_t obj_cnt = rd_i32_le(data.data() + pos);
    pos += 4;
    if (obj_cnt < 0 || obj_cnt > 5000000) return false;
    sf.objs.reserve((size_t)obj_cnt);
    for (int32_t i = 0; i < obj_cnt; ++i) {
        pos = (pos + 3) & ~size_t(3);
        if (pos + 24 > data.size()) return false;
        SfObj o;
        o.entry_pos  = pos;
        o.path_id    = rd_i64_le(data.data() + pos + 0);
        o.byte_start = rd_u64_le(data.data() + pos + 8);
        o.byte_size  = rd_u32_le(data.data() + pos + 16);
        o.type_idx   = rd_i32_le(data.data() + pos + 20);
        pos += 24;
        sf.objs.push_back(o);
    }
    return true;
}

// Skip directly to platforms + compressedBlob inside a ClassID 48 Shader blob
static bool read_shader_d3d11_entries(
    const uint8_t *blob, size_t blob_len, std::vector<std::vector<uint8_t>> &out_entries) {
    Reader r(blob, blob_len, 0);
    r.str(); // m_Name
    uint32_t nprops = r.u32();
    for (uint32_t i = 0; i < nprops && r.ok; ++i) skip_prop(r);
    uint32_t nss = r.u32();
    for (uint32_t si = 0; si < nss && r.ok; ++si) {
        uint32_t npass = r.u32();
        for (uint32_t pi = 0; pi < npass && r.ok; ++pi) {
            uint32_t nh = r.u32(); r.skip((size_t)nh * 16);
            uint32_t npl = r.u32(); r.skip(npl); r.a4();
            uint32_t nni = r.u32();
            for (uint32_t i = 0; i < nni && r.ok; ++i) { r.str(); r.i32(); }
            r.i32(); skip_state(r); r.u32();
            for (int k = 0; k < 6 && r.ok; ++k) (void)read_prog(r);
            r.u8(); r.u8(); r.a4();
            r.str(); r.str(); r.str();
            skip_tagmap(r);
        }
        skip_tagmap(r);
        r.i32();
    }
    uint32_t nkw_names = r.u32();
    for (uint32_t i = 0; i < nkw_names && r.ok; ++i) r.str();
    uint32_t nkw_fl = r.u32(); r.skip(nkw_fl); r.a4();
    r.str(); r.str(); r.str();
    for (int t = 0; t < 2; ++t) {
        uint32_t cnt = r.u32();
        for (uint32_t i = 0; i < cnt && r.ok; ++i) { r.str(); r.str(); }
    }
    r.u8(); r.a4();

    uint32_t nplats = r.u32();
    int d3d_pi = -1;
    bool has_vk = false;
    for (uint32_t i = 0; i < nplats && r.ok; ++i) {
        uint32_t pl = r.u32();
        if (pl == K_SHADER_COMP_PLATFORM_D3D11) d3d_pi = (int)i;
        if (pl == K_SHADER_COMP_PLATFORM_VULKAN) has_vk = true;
    }
    if (!r.ok || d3d_pi < 0 || has_vk) return false;

    auto read_vec_vec = [&]() {
        uint32_t np = r.u32();
        std::vector<std::vector<uint32_t>> vv(np);
        for (uint32_t i = 0; i < np && r.ok; ++i) {
            uint32_t k = r.u32();
            vv[i].resize(k);
            for (uint32_t j = 0; j < k; ++j) vv[i][j] = r.u32();
        }
        return vv;
    };
    auto offs_all  = read_vec_vec();
    auto clens_all = read_vec_vec();
    auto dlens_all = read_vec_vec();
    uint32_t blen = r.u32();
    if (!r.ok || !r.need(blen)) return false;
    const uint8_t *cblob = r.d + r.p;

    const auto &offs = offs_all[(size_t)d3d_pi];
    const auto &clens = clens_all[(size_t)d3d_pi];
    const auto &dlens = dlens_all[(size_t)d3d_pi];
    std::vector<std::vector<uint8_t>> segs(offs.size());
    for (size_t bi = 0; bi < offs.size(); ++bi) {
        if ((size_t)offs[bi] + clens[bi] > blen) return false;
        if (!lz4_decompress_block(cblob + offs[bi], clens[bi], dlens[bi], segs[bi])) return false;
    }
    if (segs.empty() || segs[0].size() < 4) return true;
    uint32_t scnt = rd_u32_le(segs[0].data());
    out_entries.resize(scnt);
    for (uint32_t ei = 0; ei < scnt; ++ei) {
        if (4 + (size_t)(ei + 1) * 12 > segs[0].size()) break;
        uint32_t eo = rd_u32_le(segs[0].data() + 4 + ei * 12 + 0);
        uint32_t el = rd_u32_le(segs[0].data() + 4 + ei * 12 + 4);
        uint32_t si = rd_u32_le(segs[0].data() + 4 + ei * 12 + 8);
        if (si < segs.size() && (size_t)eo + el <= segs[si].size()) {
            out_entries[ei].assign(segs[si].begin() + eo, segs[si].begin() + eo + el);
        }
    }
    return true;
}

size_t collect_unique_dxbc_from_assets(
    const std::vector<uint8_t> &data,
    std::unordered_map<uint64_t, std::vector<uint8_t>> &unique_dxbc) {
    SfHeader sf;
    if (!parse_sf_v22(data, sf)) return 0;
    size_t shader_cnt = 0;
    for (const auto &o : sf.objs) {
        if (o.type_idx < 0 || (size_t)o.type_idx >= sf.types.size()) continue;
        if (sf.types[(size_t)o.type_idx] != 48) continue;
        if (sf.data_off + o.byte_start + o.byte_size > data.size()) continue;
        shader_cnt++;
        std::vector<std::vector<uint8_t>> entries;
        if (!read_shader_d3d11_entries(data.data() + sf.data_off + o.byte_start, o.byte_size, entries)) continue;
        for (const auto &sub : entries) {
            SubDxbcView v = extract_dxbc_from_sub(sub);
            if (v.valid && unique_dxbc.find(v.hash) == unique_dxbc.end()) {
                unique_dxbc.emplace(v.hash, std::vector<uint8_t>(v.dxbc, v.dxbc + v.dxbc_len));
            }
        }
    }
    return shader_cnt;
}

struct RemapKey {
    uint64_t v_hash;
    std::vector<std::pair<uint32_t, uint32_t>> remap;
    bool operator==(const RemapKey &o) const { return v_hash == o.v_hash && remap == o.remap; }
};
struct RemapKeyHash {
    size_t operator()(const RemapKey &k) const {
        size_t h = (size_t)k.v_hash;
        for (const auto &p : k.remap) h ^= (size_t)((p.first * 1315423911u) ^ p.second) + 0x9e3779b9u + (h << 6) + (h >> 2);
        return h;
    }
};
struct BytesHash {
    size_t operator()(const std::vector<uint8_t> &v) const {
        return (size_t)fnv1a_64(v.data(), v.size());
    }
};

static bool patch_shader_blob(
    const uint8_t *blob,
    size_t blob_len,
    const ShaderCache &cache,
    std::unordered_map<RemapKey, std::vector<uint8_t>, RemapKeyHash> &remapped_smolv_cache,
    std::vector<uint8_t> &out_blob,
    RepackStats &stats) {

    Reader r(blob, blob_len, 0);
    r.str(); // m_Name
    uint32_t nprops = r.u32();
    for (uint32_t i = 0; i < nprops && r.ok; ++i) skip_prop(r);
    size_t prefix_end = r.p;

    struct PassData {
        size_t hashes_off, hashes_len;
        std::vector<uint8_t> plats_pass;
        std::vector<std::pair<std::string, int32_t>> name_indices;
        size_t state_off, state_len;
        std::array<SerializedProg, 6> progs;
        size_t tail_off, tail_len;
    };
    struct SubShaderData {
        std::vector<PassData> passes;
        size_t tail_off, tail_len;
    };

    uint32_t nss = r.u32();
    std::vector<SubShaderData> subshaders(nss);
    for (uint32_t si = 0; si < nss && r.ok; ++si) {
        uint32_t npass = r.u32();
        subshaders[si].passes.resize(npass);
        for (uint32_t pi = 0; pi < npass && r.ok; ++pi) {
            PassData &ps = subshaders[si].passes[pi];
            ps.hashes_off = r.p;
            uint32_t nh = r.u32(); r.skip((size_t)nh * 16);
            ps.hashes_len = r.p - ps.hashes_off;

            uint32_t npl = r.u32();
            if (r.need(npl)) {
                ps.plats_pass.assign(r.d + r.p, r.d + r.p + npl);
                r.p += npl;
            }
            r.a4();

            uint32_t nni = r.u32();
            ps.name_indices.reserve(nni);
            for (uint32_t i = 0; i < nni && r.ok; ++i) {
                std::string nm = r.str();
                int32_t idx = r.i32();
                ps.name_indices.push_back({std::move(nm), idx});
            }

            ps.state_off = r.p;
            r.i32(); skip_state(r); r.u32();
            ps.state_len = r.p - ps.state_off;

            for (int k = 0; k < 6 && r.ok; ++k) ps.progs[k] = read_prog(r);

            ps.tail_off = r.p;
            r.u8(); r.u8(); r.a4();
            r.str(); r.str(); r.str();
            skip_tagmap(r);
            ps.tail_len = r.p - ps.tail_off;
        }
        subshaders[si].tail_off = r.p;
        skip_tagmap(r);
        r.i32();
        subshaders[si].tail_len = r.p - subshaders[si].tail_off;
    }

    size_t mid_after_ss_start = r.p;
    uint32_t nkw_names = r.u32();
    for (uint32_t i = 0; i < nkw_names && r.ok; ++i) r.str();
    uint32_t nkw_fl = r.u32(); r.skip(nkw_fl); r.a4();
    r.str(); r.str(); r.str();
    for (int t = 0; t < 2; ++t) {
        uint32_t cnt = r.u32();
        for (uint32_t i = 0; i < cnt && r.ok; ++i) { r.str(); r.str(); }
    }
    r.u8(); r.a4();
    size_t mid_after_ss_end = r.p;

    uint32_t nplats = r.u32();
    int d3d_pi = -1;
    bool has_vk = false;
    for (uint32_t i = 0; i < nplats && r.ok; ++i) {
        uint32_t pl = r.u32();
        if (pl == K_SHADER_COMP_PLATFORM_D3D11) d3d_pi = (int)i;
        if (pl == K_SHADER_COMP_PLATFORM_VULKAN) has_vk = true;
    }
    if (!r.ok || d3d_pi < 0 || has_vk) return false;

    auto read_vec_vec = [&]() {
        uint32_t np = r.u32();
        std::vector<std::vector<uint32_t>> vv(np);
        for (uint32_t i = 0; i < np && r.ok; ++i) {
            uint32_t k = r.u32();
            vv[i].resize(k);
            for (uint32_t j = 0; j < k; ++j) vv[i][j] = r.u32();
        }
        return vv;
    };
    auto offs_all  = read_vec_vec();
    auto clens_all = read_vec_vec();
    auto dlens_all = read_vec_vec();
    uint32_t blen = r.u32();
    if (!r.ok || !r.need(blen)) return false;
    const uint8_t *cblob = r.d + r.p;
    r.skip(blen);
    r.a4();
    size_t final_tail_off = r.p;
    size_t final_tail_len = (final_tail_off <= blob_len) ? (blob_len - final_tail_off) : 0;

    // Decompress D3D11 segments
    const auto &offs = offs_all[(size_t)d3d_pi];
    const auto &clens = clens_all[(size_t)d3d_pi];
    const auto &dlens = dlens_all[(size_t)d3d_pi];
    std::vector<std::vector<uint8_t>> segs(offs.size());
    for (size_t bi = 0; bi < offs.size(); ++bi) {
        if ((size_t)offs[bi] + clens[bi] > blen) return false;
        if (!lz4_decompress_block(cblob + offs[bi], clens[bi], dlens[bi], segs[bi])) return false;
    }
    std::vector<std::vector<uint8_t>> orig_entries;
    if (!segs.empty() && segs[0].size() >= 4) {
        uint32_t scnt = rd_u32_le(segs[0].data());
        orig_entries.resize(scnt);
        for (uint32_t ei = 0; ei < scnt; ++ei) {
            if (4 + (size_t)(ei + 1) * 12 > segs[0].size()) break;
            uint32_t eo = rd_u32_le(segs[0].data() + 4 + ei * 12 + 0);
            uint32_t el = rd_u32_le(segs[0].data() + 4 + ei * 12 + 4);
            uint32_t si = rd_u32_le(segs[0].data() + 4 + ei * 12 + 8);
            if (si < segs.size() && (size_t)eo + el <= segs[si].size()) {
                orig_entries[ei].assign(segs[si].begin() + eo, segs[si].begin() + eo + el);
            }
        }
    }

    // Per-shader parse caches
    std::unordered_map<uint32_t, std::pair<bool, ParamBlob>> parsed_pblobs;
    auto get_pblob = [&](int32_t idx) -> const ParamBlob * {
        if (idx < 0 || (size_t)idx >= orig_entries.size()) return nullptr;
        auto it = parsed_pblobs.find((uint32_t)idx);
        if (it == parsed_pblobs.end()) {
            ParamBlob pb;
            bool ok = parse_pblob(orig_entries[(size_t)idx].data(), orig_entries[(size_t)idx].size(), pb);
            it = parsed_pblobs.emplace((uint32_t)idx, std::make_pair(ok, std::move(pb))).first;
        }
        return it->second.first ? &it->second.second : nullptr;
    };

    struct StageInfo {
        SubDxbcView view;
        const std::vector<uint8_t> *smolv = nullptr;
    };
    std::unordered_map<uint32_t, StageInfo> parsed_dxbc;
    auto get_stage_info = [&](uint32_t idx) -> const StageInfo & {
        auto it = parsed_dxbc.find(idx);
        if (it == parsed_dxbc.end()) {
            StageInfo si;
            if (idx < orig_entries.size()) {
                si.view = extract_dxbc_from_sub(orig_entries[idx]);
                if (si.view.valid) {
                    auto sit = cache.smolv.find(si.view.hash);
                    if (sit != cache.smolv.end()) si.smolv = &sit->second;
                    else stats.missing_smolv++;
                }
            }
            it = parsed_dxbc.emplace(idx, si).first;
        }
        return it->second;
    };

    auto get_vs_smolv_for_remap = [&](uint64_t v_hash, const std::vector<uint8_t> *default_smv,
                                      const std::unordered_map<uint32_t, uint32_t> &remap) -> const std::vector<uint8_t> * {
        if (remap.empty()) return default_smv;
        RemapKey rk;
        rk.v_hash = v_hash;
        rk.remap.assign(remap.begin(), remap.end());
        std::sort(rk.remap.begin(), rk.remap.end());
        auto rit = remapped_smolv_cache.find(rk);
        if (rit != remapped_smolv_cache.end()) return &rit->second;

        auto sit = cache.vs_spv.find(v_hash);
        if (sit == cache.vs_spv.end()) return default_smv;
        std::vector<uint32_t> patched;
        if (!patch_vs_spv_shared_cbs(sit->second, remap, patched)) return default_smv;
        std::vector<uint8_t> enc;
        if (!spv_to_smolv(patched.data(), patched.size(), enc)) return default_smv;
        stats.vs_shared_cb_remaps++;
        auto ins = remapped_smolv_cache.emplace(std::move(rk), std::move(enc));
        return &ins.first->second;
    };

    // Deduplicated Vulkan blob pool
    std::vector<std::vector<uint8_t>> vk_entries;
    std::unordered_map<std::vector<uint8_t>, uint32_t, BytesHash> vk_dedup;
    auto intern_vk = [&](std::vector<uint8_t> &&payload) -> uint32_t {
        auto it = vk_dedup.find(payload);
        if (it != vk_dedup.end()) return it->second;
        uint32_t idx = (uint32_t)vk_entries.size();
        vk_dedup.emplace(payload, idx);
        vk_entries.push_back(std::move(payload));
        return idx;
    };

    auto make_code_sub = [&](const std::vector<uint8_t> &vk_prog, const std::vector<uint8_t> &remapped_tail) {
        std::vector<uint8_t> sub;
        sub.reserve(32 + vk_prog.size() + 4 + remapped_tail.size());
        app_u32(sub, 202012090u);
        app_u32(sub, (uint32_t)K_SHADER_GPU_PROGRAM_VULKAN);
        app_u32(sub, 0); app_u32(sub, 0); app_u32(sub, 0); app_u32(sub, 0);
        app_u32(sub, 0);
        app_u32(sub, (uint32_t)vk_prog.size());
        app_bytes(sub, vk_prog.data(), vk_prog.size());
        app_pad4(sub);
        app_bytes(sub, remapped_tail.data(), remapped_tail.size());
        return sub;
    };

    // Rewrite every pass progs[0]+progs[1] -> combined Vulkan progs[0]
    for (auto &ss : subshaders) {
        for (auto &ps : ss.passes) {
            for (uint8_t &pl : ps.plats_pass) {
                if (pl == K_SHADER_COMP_PLATFORM_D3D11) pl = (uint8_t)K_SHADER_COMP_PLATFORM_VULKAN;
            }
            const auto &p_vs = ps.progs[0];
            const auto &p_fs = ps.progs[1];
            std::unordered_set<uint32_t> vs_csamp, fs_csamp;
            std::vector<std::pair<std::string, uint32_t>> vs_ccbbs, fs_ccbbs;
            SerializedParams merged_common = merge_common_params(
                p_vs.common, p_fs.common, ps.name_indices,
                vs_csamp, fs_csamp, vs_ccbbs, fs_ccbbs);

            size_t ntiers = std::max(p_vs.players.size(), p_fs.players.size());
            SerializedProg new_p0;
            new_p0.players.resize(ntiers);
            new_p0.pblobs.resize(ntiers);
            new_p0.common = std::move(merged_common);

            for (size_t t = 0; t < ntiers; ++t) {
                static const std::vector<PlayerEntry> empty_pl;
                static const std::vector<uint32_t> empty_pb;
                const auto &vs_list = (t < p_vs.players.size()) ? p_vs.players[t] : empty_pl;
                const auto &fs_list = (t < p_fs.players.size()) ? p_fs.players[t] : empty_pl;
                const auto &vs_pbl  = (t < p_vs.pblobs.size())  ? p_vs.pblobs[t]  : empty_pb;
                const auto &fs_pbl  = (t < p_fs.pblobs.size())  ? p_fs.pblobs[t]  : empty_pb;
                if (vs_list.empty()) continue;

                auto &row_pl = new_p0.players[t];
                auto &row_pb = new_p0.pblobs[t];

                if (fs_list.empty()) {
                    // Vertex-only pass
                    for (size_t vi = 0; vi < vs_list.size(); ++vi) {
                        const auto &ve = vs_list[vi];
                        const auto &vinfo = get_stage_info(ve.bidx);
                        if (!vinfo.smolv) continue;
                        auto vk_prog = pack_unity_vk_combined(vinfo.smolv, nullptr);
                        auto rtail = vinfo.view.valid
                            ? remap_bind_channels_tail(vinfo.view.tail, vinfo.view.tail_len, vinfo.view.dxbc, vinfo.view.dxbc_len)
                            : std::vector<uint8_t>{};
                        uint32_t new_code_idx = intern_vk(make_code_sub(vk_prog, rtail));
                        int32_t v_pbi = (vi < vs_pbl.size()) ? (int32_t)vs_pbl[vi] : -1;
                        std::unordered_map<uint32_t, uint32_t> dummy_remap;
                        auto pblob_bytes = merge_pblobs(
                            get_pblob(v_pbi), nullptr, vs_csamp, fs_csamp, vs_ccbbs, {}, dummy_remap);
                        uint32_t new_pb_idx = intern_vk(std::move(pblob_bytes));
                        row_pl.push_back({new_code_idx, ve.kws, ve.reqs, K_SHADER_GPU_PROGRAM_VULKAN});
                        row_pb.push_back(new_pb_idx);
                        stats.converted_subprograms++;
                    }
                } else {
                    std::unordered_set<uint16_t> uvs, ufs, shared;
                    for (const auto &x : vs_list) for (uint16_t k : x.kws) uvs.insert(k);
                    for (const auto &x : fs_list) for (uint16_t k : x.kws) ufs.insert(k);
                    for (uint16_t k : uvs) if (ufs.count(k)) shared.insert(k);

                    auto make_shared_key = [&](const std::vector<uint16_t> &kws) {
                        std::vector<uint16_t> k;
                        for (uint16_t w : kws) if (shared.count(w)) k.push_back(w);
                        std::sort(k.begin(), k.end());
                        k.erase(std::unique(k.begin(), k.end()), k.end());
                        return k;
                    };

                    std::map<std::vector<uint16_t>, std::vector<size_t>> fs_by_sh;
                    for (size_t fi = 0; fi < fs_list.size(); ++fi) {
                        fs_by_sh[make_shared_key(fs_list[fi].kws)].push_back(fi);
                    }

                    for (size_t vi = 0; vi < vs_list.size(); ++vi) {
                        const auto &ve = vs_list[vi];
                        const auto &vinfo = get_stage_info(ve.bidx);
                        if (!vinfo.smolv || !vinfo.view.valid) continue;
                        auto rtail = remap_bind_channels_tail(
                            vinfo.view.tail, vinfo.view.tail_len, vinfo.view.dxbc, vinfo.view.dxbc_len);
                        int32_t v_pbi = (vi < vs_pbl.size()) ? (int32_t)vs_pbl[vi] : -1;
                        const ParamBlob *v_pb_obj = get_pblob(v_pbi);
                        auto fit_list = fs_by_sh.find(make_shared_key(ve.kws));
                        if (fit_list == fs_by_sh.end()) continue;

                        for (size_t fi : fit_list->second) {
                            const auto &fe = fs_list[fi];
                            const auto &finfo = get_stage_info(fe.bidx);
                            if (!finfo.smolv) continue;
                            int32_t f_pbi = (fi < fs_pbl.size()) ? (int32_t)fs_pbl[fi] : -1;
                            const ParamBlob *f_pb_obj = get_pblob(f_pbi);
                            std::unordered_map<uint32_t, uint32_t> shared_cb_remap;
                            auto pblob_bytes = merge_pblobs(
                                v_pb_obj, f_pb_obj, vs_csamp, fs_csamp, vs_ccbbs, fs_ccbbs, shared_cb_remap);
                            const auto *v_smv_use = get_vs_smolv_for_remap(vinfo.view.hash, vinfo.smolv, shared_cb_remap);
                            auto vk_prog = pack_unity_vk_combined(v_smv_use, finfo.smolv);
                            uint32_t new_code_idx = intern_vk(make_code_sub(vk_prog, rtail));
                            uint32_t new_pb_idx = intern_vk(std::move(pblob_bytes));

                            std::vector<uint16_t> comb_kws = ve.kws;
                            comb_kws.insert(comb_kws.end(), fe.kws.begin(), fe.kws.end());
                            std::sort(comb_kws.begin(), comb_kws.end());
                            comb_kws.erase(std::unique(comb_kws.begin(), comb_kws.end()), comb_kws.end());

                            row_pl.push_back({new_code_idx, std::move(comb_kws), ve.reqs | fe.reqs, K_SHADER_GPU_PROGRAM_VULKAN});
                            row_pb.push_back(new_pb_idx);
                            stats.converted_subprograms++;
                        }
                    }
                }
            }

            std::vector<uint16_t> comb_mask = p_vs.mask;
            comb_mask.insert(comb_mask.end(), p_fs.mask.begin(), p_fs.mask.end());
            std::sort(comb_mask.begin(), comb_mask.end());
            comb_mask.erase(std::unique(comb_mask.begin(), comb_mask.end()), comb_mask.end());
            new_p0.mask = std::move(comb_mask);

            ps.progs[0] = std::move(new_p0);
            ps.progs[1] = SerializedProg{};
        }
    }

    // Build Vulkan compressedBlob segments (<= 4 MB single seg, else dir seg + payload segs)
    size_t total_est = 4 + vk_entries.size() * 12;
    for (const auto &e : vk_entries) total_est += (e.size() + 3) & ~size_t(3);

    std::vector<std::vector<uint8_t>> raw_segs;
    if (total_est <= 4u * 1024u * 1024u) {
        std::vector<uint8_t> seg;
        seg.reserve(total_est + 16);
        app_u32(seg, (uint32_t)vk_entries.size());
        size_t tbl_pos = seg.size();
        seg.resize(tbl_pos + vk_entries.size() * 12, 0);
        for (size_t ei = 0; ei < vk_entries.size(); ++ei) {
            app_pad4(seg);
            uint32_t eo = (uint32_t)seg.size();
            app_bytes(seg, vk_entries[ei].data(), vk_entries[ei].size());
            wr_u32_le(seg.data() + tbl_pos + ei * 12 + 0, eo);
            wr_u32_le(seg.data() + tbl_pos + ei * 12 + 4, (uint32_t)vk_entries[ei].size());
            wr_u32_le(seg.data() + tbl_pos + ei * 12 + 8, 0);
        }
        raw_segs.push_back(std::move(seg));
    } else {
        std::vector<uint8_t> dir_seg(4 + vk_entries.size() * 12, 0);
        wr_u32_le(dir_seg.data(), (uint32_t)vk_entries.size());
        std::vector<std::vector<uint8_t>> pay_segs(1);
        for (size_t ei = 0; ei < vk_entries.size(); ++ei) {
            auto *cur = &pay_segs.back();
            if (!cur->empty() && cur->size() + vk_entries[ei].size() + 4 > 4u * 1024u * 1024u) {
                pay_segs.emplace_back();
                cur = &pay_segs.back();
            }
            app_pad4(*cur);
            uint32_t eo = (uint32_t)cur->size();
            app_bytes(*cur, vk_entries[ei].data(), vk_entries[ei].size());
            wr_u32_le(dir_seg.data() + 4 + ei * 12 + 0, eo);
            wr_u32_le(dir_seg.data() + 4 + ei * 12 + 4, (uint32_t)vk_entries[ei].size());
            wr_u32_le(dir_seg.data() + 4 + ei * 12 + 8, (uint32_t)pay_segs.size());
        }
        raw_segs.push_back(std::move(dir_seg));
        for (auto &psb : pay_segs) raw_segs.push_back(std::move(psb));
    }

    std::vector<uint32_t> vk_offs, vk_clens, vk_dlens;
    std::vector<uint8_t> new_cblob;
    uint32_t cur_off = 0;
    for (const auto &rs : raw_segs) {
        auto comp = lz4_compress_block(rs.data(), rs.size());
        vk_offs.push_back(cur_off);
        vk_clens.push_back((uint32_t)comp.size());
        vk_dlens.push_back((uint32_t)rs.size());
        app_bytes(new_cblob, comp.data(), comp.size());
        cur_off += (uint32_t)comp.size();
    }

    // Re-serialize entire Shader object
    out_blob.clear();
    out_blob.reserve(blob_len);
    app_bytes(out_blob, blob, prefix_end);
    app_u32(out_blob, (uint32_t)subshaders.size());
    for (auto &ss : subshaders) {
        app_u32(out_blob, (uint32_t)ss.passes.size());
        for (auto &ps : ss.passes) {
            app_bytes(out_blob, blob + ps.hashes_off, ps.hashes_len);
            app_u32(out_blob, (uint32_t)ps.plats_pass.size());
            app_bytes(out_blob, ps.plats_pass.data(), ps.plats_pass.size());
            app_pad4(out_blob);

            std::sort(ps.name_indices.begin(), ps.name_indices.end(),
                      [](const auto &a, const auto &b) { return a.first < b.first; });
            app_u32(out_blob, (uint32_t)ps.name_indices.size());
            for (const auto &kv : ps.name_indices) {
                app_str(out_blob, kv.first);
                app_i32(out_blob, kv.second);
            }
            app_bytes(out_blob, blob + ps.state_off, ps.state_len);
            for (int k = 0; k < 6; ++k) write_prog(out_blob, ps.progs[k]);
            app_bytes(out_blob, blob + ps.tail_off, ps.tail_len);
        }
        app_bytes(out_blob, blob + ss.tail_off, ss.tail_len);
    }
    app_bytes(out_blob, blob + mid_after_ss_start, mid_after_ss_end - mid_after_ss_start);

    // Emit platforms = [18 (Vulkan)] ONLY
    uint32_t k = (uint32_t)vk_offs.size();
    app_u32(out_blob, 1); app_u32(out_blob, K_SHADER_COMP_PLATFORM_VULKAN);
    app_u32(out_blob, 1); app_u32(out_blob, k); for (uint32_t v : vk_offs)  app_u32(out_blob, v);
    app_u32(out_blob, 1); app_u32(out_blob, k); for (uint32_t v : vk_clens) app_u32(out_blob, v);
    app_u32(out_blob, 1); app_u32(out_blob, k); for (uint32_t v : vk_dlens) app_u32(out_blob, v);
    app_u32(out_blob, (uint32_t)new_cblob.size());
    app_bytes(out_blob, new_cblob.data(), new_cblob.size());
    app_pad4(out_blob);
    app_bytes(out_blob, blob + final_tail_off, final_tail_len);

    stats.patched_shaders++;
    stats.unique_vk_entries += vk_entries.size();
    return true;
}

bool repack_assets_shaders(
    const std::vector<uint8_t> &in_data,
    const std::string & /*filename*/,
    const ShaderCache &cache,
    std::vector<uint8_t> &out_data,
    RepackStats &stats) {

    SfHeader sf;
    if (!parse_sf_v22(in_data, sf)) return false;

    bool has_shader = false;
    for (const auto &o : sf.objs) {
        if (o.type_idx >= 0 && (size_t)o.type_idx < sf.types.size() && sf.types[(size_t)o.type_idx] == 48) {
            has_shader = true;
            break;
        }
    }
    if (!has_shader) return false;

    std::unordered_map<RemapKey, std::vector<uint8_t>, RemapKeyHash> remapped_smolv_cache;
    std::vector<uint8_t> header_meta(in_data.begin(), in_data.begin() + (ptrdiff_t)sf.data_off);
    std::vector<uint8_t> payload;
    payload.reserve(in_data.size() - (size_t)sf.data_off);

    size_t before_patched = stats.patched_shaders;
    std::vector<uint8_t> patched_obj;

    for (const auto &o : sf.objs) {
        while (payload.size() & 7) payload.push_back(0);
        uint64_t new_start = payload.size();
        if (sf.data_off + o.byte_start + o.byte_size > in_data.size()) {
            stats.errors++;
            continue;
        }
        const uint8_t *obj_ptr = in_data.data() + sf.data_off + o.byte_start;
        uint32_t obj_sz = o.byte_size;

        if (o.type_idx >= 0 && (size_t)o.type_idx < sf.types.size() && sf.types[(size_t)o.type_idx] == 48) {
            if (patch_shader_blob(obj_ptr, obj_sz, cache, remapped_smolv_cache, patched_obj, stats)) {
                payload.insert(payload.end(), patched_obj.begin(), patched_obj.end());
                obj_sz = (uint32_t)patched_obj.size();
            } else {
                payload.insert(payload.end(), obj_ptr, obj_ptr + obj_sz);
            }
        } else {
            payload.insert(payload.end(), obj_ptr, obj_ptr + obj_sz);
        }
        wr_u64_le(header_meta.data() + o.entry_pos + 8, new_start);
        wr_u32_le(header_meta.data() + o.entry_pos + 16, obj_sz);
    }

    if (stats.patched_shaders == before_patched) return false;

    uint64_t total_sz = header_meta.size() + payload.size();
    wr_u64_be(header_meta.data() + 24, total_sz);

    out_data.clear();
    out_data.reserve((size_t)total_sz);
    out_data.insert(out_data.end(), header_meta.begin(), header_meta.end());
    out_data.insert(out_data.end(), payload.begin(), payload.end());
    return true;
}

} // namespace s1repack
