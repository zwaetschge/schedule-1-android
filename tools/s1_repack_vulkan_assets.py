#!/usr/bin/env python3
"""Re-serialize Unity 2022.3.62f2 SerializedFile v22 .assets files with real Android Vulkan shaders.

Reads original Windows D3D11 Schedule I .assets files (read-only), parses every Shader (ClassID 48)'s
exact Unity 2022.3.62f2 SerializedShader (m_ParsedForm) + D3D11 (platform=4) LZ4 subprogram blobs,
combines compatible (VS, FS) variants into Unity Vulkan (platform=18, kShaderGpuProgramVulkan=25)
VKGpuProgram containers with:
  - 176-byte (0xb0) vk::ShaderSetHeader (flags=0x02000060, stage 0=VS, stage 1=FS, unique 16B hashes)
  - SMOL-V compressed, binding-remapped Vulkan SPIR-V payloads (FS=Set 0, VS=Set 1)
  - Remapped ShaderSubProgram ParserBindChannels (dst = 13 + ISGN register location)
  - Merged & Vulkan-packed bindIndex parameters (m_CommonParameters + ShaderParamBlobs) with
    deduplicated sampler bindings and stage-disambiguated ConstantBuffer names.
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import struct
import sys
import time
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from s1_shader_inspect import lz4_block_decompress  # noqa: E402

K_SHADER_COMP_PLATFORM_D3D11 = 4
K_SHADER_COMP_PLATFORM_VULKAN = 18
K_SHADER_GPU_PROGRAM_VULKAN = 25

# Packed Unity 2022.3 Vulkan bindIndex flags (verified against libunity.so VKGpuProgram::Prepare):
#   bits 0..15  = binding (uint8 in DescriptorSetLayoutBinding)
#   bits 16..22 = descriptorSet (0 = FS + shared VS/FS CBs, 1 = VS-only)
#   bit 26      = VK_SHADER_STAGE_VERTEX_BIT   (0x04000000)
#   bit 27      = VK_SHADER_STAGE_FRAGMENT_BIT (0x08000000)
VK_STAGE_VS = 0x04010000     # Set 1 + VS bit
VK_STAGE_FS = 0x08000000     # Set 0 + FS bit
VK_STAGE_VS_FS = 0x0C000000  # Set 0 + VS|FS bits (shared VS+FS constant buffers!)

_SMOLV_LIB = None


def _get_smolv_lib():
    global _SMOLV_LIB
    if _SMOLV_LIB is None:
        lib_path = Path(__file__).resolve().parent.parent / ".work" / "m4" / "smolv" / "libsmolv.so"
        lib = ctypes.CDLL(str(lib_path))
        lib.smolv_encode_buf.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t]
        lib.smolv_encode_buf.restype = ctypes.c_int
        _SMOLV_LIB = lib
    return _SMOLV_LIB


def patch_vs_spv_shared_cbs(spv_bytes: bytes, vs_to_fs_slot: dict[int, int]) -> bytes:
    """Move shared VS+FS constant buffers in VS SPIR-V from (Set=1, Binding=vs_slot)
    to (Set=0, Binding=fs_slot) so BOTH VS and FS share the exact same Vulkan UBO binding."""
    words = list(struct.unpack(f"<{len(spv_bytes) // 4}I", spv_bytes))
    set_pos: dict[int, tuple[int, int]] = {}
    bind_pos: dict[int, tuple[int, int]] = {}
    i = 5
    n = len(words)
    while i < n:
        w = words[i]
        wc = w >> 16
        if wc == 0:
            break
        if (w & 0xFFFF) == 71 and wc >= 4:  # OpDecorate
            tid = words[i + 1]
            dec = words[i + 2]
            if dec == 34:  # DescriptorSet
                set_pos[tid] = (i + 3, words[i + 3])
            elif dec == 33:  # Binding
                bind_pos[tid] = (i + 3, words[i + 3])
        i += wc
    changed = False
    for tid, (b_idx, b_val) in bind_pos.items():
        s_info = set_pos.get(tid)
        if s_info is not None and s_info[1] == 1 and b_val in vs_to_fs_slot:
            words[s_info[0]] = 0
            words[b_idx] = vs_to_fs_slot[b_val]
            changed = True
    if not changed:
        return spv_bytes
    return struct.pack(f"<{n}I", *words)


def smolv_encode_spv(spv_bytes: bytes) -> bytes:
    lib = _get_smolv_lib()
    cap = len(spv_bytes) * 2 + 4096
    buf = ctypes.create_string_buffer(cap)
    n = lib.smolv_encode_buf(spv_bytes, len(spv_bytes), buf, cap)
    if n <= 0:
        raise RuntimeError(f"smolv_encode_buf failed with rc={n} for spv len={len(spv_bytes)}")
    return buf.raw[:n]

# Unity ShaderChannel -> DXBC ISGN (semanticName, semanticIndex)
CHANNEL_TO_ISGN = {
    0: ("POSITION", 0),
    1: ("NORMAL", 0),
    2: ("TANGENT", 0),
    3: ("COLOR", 0),
    4: ("TEXCOORD", 0),
    5: ("TEXCOORD", 1),
    6: ("TEXCOORD", 2),
    7: ("TEXCOORD", 3),
    8: ("TEXCOORD", 4),
    9: ("TEXCOORD", 5),
    10: ("TEXCOORD", 6),
    11: ("TEXCOORD", 7),
    12: ("BLENDWEIGHT", 0),
    13: ("BLENDINDICES", 0),
}


def fnv1a_64(data: bytes) -> int:
    h = 14695981039346656037
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h if h != 0 else 1


def lz4_block_store(src: bytes) -> bytes:
    """Fast spec-compliant LZ4 raw block compressor (4-byte hash table, 64KB window)."""
    n = len(src)
    if n < 16:
        return bytes([n << 4]) + src if n else b""
    out = bytearray()
    ht = [-1] * 16384
    anchor = 0
    ip = 0
    mflimit = n - 12
    while ip < mflimit:
        v = src[ip] | (src[ip + 1] << 8) | (src[ip + 2] << 16) | (src[ip + 3] << 24)
        h = ((v * 2654435761) & 0xFFFFFFFF) >> 18
        ref = ht[h]
        ht[h] = ip
        if ref >= 0 and ip - ref <= 65535 and src[ref : ref + 4] == src[ip : ip + 4]:
            lit = ip - anchor
            ml = 4
            limit = n - 5
            while ip + ml < limit and src[ref + ml] == src[ip + ml]:
                ml += 1
            mcode = ml - 4
            tok = ((lit if lit < 15 else 15) << 4) | (mcode if mcode < 15 else 15)
            out.append(tok)
            if lit >= 15:
                rem = lit - 15
                while rem >= 255:
                    out.append(255)
                    rem -= 255
                out.append(rem)
            out.extend(src[anchor:ip])
            off = ip - ref
            out.append(off & 0xFF)
            out.append((off >> 8) & 0xFF)
            if mcode >= 15:
                rem = mcode - 15
                while rem >= 255:
                    out.append(255)
                    rem -= 255
                out.append(rem)
            ip += ml
            anchor = ip
        else:
            ip += 1
    lit = n - anchor
    out.append((lit if lit < 15 else 15) << 4)
    if lit >= 15:
        rem = lit - 15
        while rem >= 255:
            out.append(255)
            rem -= 255
        out.append(rem)
    out.extend(src[anchor:n])
    return bytes(out)


def pack_vk_bind(stage: str, kind: str, slot: int) -> int:
    """Pack D3D11 register slot into Unity Vulkan packed bindIndex matching remapped DXVK SPIR-V.
    Both Set 0 (FS) and Set 1 (VS) strictly use bindings < 128 (Unity DescriptorState limit = 128/set).
    """
    if slot < 0:
        return -1
    s = slot & 0xFFFF
    if stage == "vs":
        if kind == "cb":
            return VK_STAGE_VS | s
        if kind == "samp":
            return VK_STAGE_VS | (16 + s)
        if kind in ("tex", "buf"):
            return VK_STAGE_VS | (32 + s)
        if kind == "uav":
            return VK_STAGE_VS | (112 + s)
        return VK_STAGE_VS | (32 + s)
    else:  # fs
        if kind == "cb":
            return VK_STAGE_FS | s
        if kind == "samp":
            return VK_STAGE_FS | (16 + s)
        if kind in ("tex", "buf"):
            return VK_STAGE_FS | (32 + s)
        if kind == "uav":
            return VK_STAGE_FS | (112 + s)
        return VK_STAGE_FS | (32 + s)


def parse_dxbc_isgn(dxbc: bytes) -> dict[tuple[str, int], int]:
    """Parse DXBC ISGN chunk -> {(semanticName, semanticIndex): registerIndex}."""
    res: dict[tuple[str, int], int] = {}
    if len(dxbc) < 32 or dxbc[:4] != b"DXBC":
        return res
    nch = struct.unpack_from("<I", dxbc, 28)[0]
    for ci in range(nch):
        if 32 + (ci + 1) * 4 > len(dxbc):
            break
        coff = struct.unpack_from("<I", dxbc, 32 + ci * 4)[0]
        if coff + 16 > len(dxbc):
            continue
        if dxbc[coff : coff + 4] == b"ISGN":
            cnt = struct.unpack_from("<I", dxbc, coff + 8)[0]
            for ii in range(cnt):
                eoff = coff + 16 + ii * 24
                if eoff + 24 > len(dxbc):
                    break
                noff, sidx, _sysv, _ctype, reg, _mask, _rw = struct.unpack_from("<IIIIIBB", dxbc, eoff)
                nstart = coff + 8 + noff
                nend = dxbc.find(b"\x00", nstart)
                if nend > nstart:
                    sn = dxbc[nstart:nend].decode("ascii", "replace").upper()
                    res[(sn, sidx)] = reg
            break
    return res


def remap_bind_channels_tail(tail: bytes, dxbc: bytes) -> bytes:
    """Remap D3D11 ShaderSubProgram trailing ParserBindChannels to Unity Vulkan attribute slots (13 + loc)."""
    if len(tail) < 8:
        return tail
    source_map, count = struct.unpack_from("<II", tail, 0)
    if count > 32 or 8 + count * 8 > len(tail):
        return tail
    isgn = parse_dxbc_isgn(dxbc)
    out = bytearray(struct.pack("<II", source_map, count))
    for i in range(count):
        src_ch, _old_dst = struct.unpack_from("<II", tail, 8 + i * 8)
        key = CHANNEL_TO_ISGN.get(src_ch)
        loc = isgn.get(key, i) if key else i
        out.extend(struct.pack("<II", src_ch, 13 + loc))
    out.extend(tail[8 + count * 8 :])
    return bytes(out)


def pack_unity_vk_combined(vs_smolv: bytes | None, fs_smolv: bytes | None) -> bytes:
    """Pack VS and/or FS SMOL-V payloads into Unity 2022.3.62f2 176-byte (0xb0) vk::ShaderSetHeader."""
    hdr = bytearray(0xB0)
    # flags = 0x02000020:
    #   byte 3 = 0x02 (version 2 header: 16B hashes at +0x50, outputsMask at +0x4c)
    #   bit 5  = 0x20 (stage flags table at +0x34)
    #   bit 6  = 0    (SEPARATE VkDescriptorType SAMPLED_IMAGE + SAMPLER, matching DXVK SPIR-V!)
    struct.pack_into("<I", hdr, 0x00, 0x02000020)
    # outputsMask at +0x4c: enable all 8 RT attachment write masks so ApplyAttachmentsMask never clears RT0..7
    struct.pack_into("<I", hdr, 0x4C, 0xFF)
    payload = bytearray()
    # Unity places FS first at 0xB0, then VS right after FS
    if fs_smolv:
        fs_off = 0xB0 + len(payload)
        payload.extend(fs_smolv)
        struct.pack_into("<II", hdr, 0x04 + 1 * 8, fs_off, len(fs_smolv))
        hdr[0x50 + 1 * 16 : 0x50 + 2 * 16] = hashlib.sha256(fs_smolv).digest()[:16]
    if vs_smolv:
        vs_off = 0xB0 + len(payload)
        payload.extend(vs_smolv)
        struct.pack_into("<II", hdr, 0x04 + 0 * 8, vs_off, len(vs_smolv))
        hdr[0x50 + 0 * 16 : 0x50 + 1 * 16] = hashlib.sha256(vs_smolv).digest()[:16]
    return bytes(hdr) + bytes(payload)


# ---- Binary Reader / Writer helpers ----
class R:
    def __init__(self, d: bytes, p: int = 0):
        self.d = d
        self.p = p

    def a4(self):
        self.p = (self.p + 3) & ~3

    def u8(self) -> int:
        v = self.d[self.p]
        self.p += 1
        return v

    def u16(self) -> int:
        v = struct.unpack_from("<H", self.d, self.p)[0]
        self.p += 2
        return v

    def i32(self) -> int:
        v = struct.unpack_from("<i", self.d, self.p)[0]
        self.p += 4
        return v

    def u32(self) -> int:
        v = struct.unpack_from("<I", self.d, self.p)[0]
        self.p += 4
        return v

    def i64(self) -> int:
        v = struct.unpack_from("<q", self.d, self.p)[0]
        self.p += 8
        return v

    def f32(self) -> float:
        v = struct.unpack_from("<f", self.d, self.p)[0]
        self.p += 4
        return v

    def s(self) -> str:
        n = self.u32()
        v = self.d[self.p : self.p + n].decode("utf-8", "replace")
        self.p += n
        self.a4()
        return v

    def skip(self, n: int):
        self.p += n


def w_str(out: bytearray, s: str):
    b = s.encode("utf-8")
    out.extend(struct.pack("<I", len(b)))
    out.extend(b)
    pad = (4 - (len(b) % 4)) % 4
    if pad:
        out.extend(b"\x00" * pad)


# ---- ShaderParamBlob (ver 202012090) parse / remap / merge / serialize ----
def parse_pblob(buf: bytes) -> dict | None:
    if len(buf) < 12 or struct.unpack_from("<I", buf, 0)[0] != 202012090:
        return None
    r = R(buf, 4)
    ncb = r.u32()
    cbs = []
    for _ in range(ncb):
        name = r.s()
        size = r.u32()
        nparams = r.u32()
        params = []
        for _ in range(nparams):
            pn = r.s()
            vals = struct.unpack_from("<IIIIII", buf, r.p)
            r.p += 24
            params.append((pn, vals))
        nstructs = r.u32()
        structs = []
        for _ in range(nstructs):
            sn = r.s()
            shdr = struct.unpack_from("<III", buf, r.p)
            r.p += 12
            snp = r.u32()
            sp = []
            for _ in range(snp):
                pn = r.s()
                vals = struct.unpack_from("<IIIIII", buf, r.p)
                r.p += 24
                sp.append((pn, vals))
            structs.append((sn, shdr, sp))
        cbs.append([name, size, params, structs])
    nbind = r.u32()
    binds = []
    for _ in range(nbind):
        nm = r.s()
        bt = r.u32()
        if bt == 0:  # Texture
            bidx, sidx, dim = struct.unpack_from("<IiI", buf, r.p)
            r.p += 12
            binds.append((nm, bt, bidx, sidx, dim))
        elif bt in (1, 2, 3, 4):
            v1, v2 = struct.unpack_from("<II", buf, r.p)
            r.p += 8
            binds.append((nm, bt, v1, v2))
        else:
            return None
    return {"cbs": cbs, "binds": binds}


def serialize_pblob(cbs: list, binds: list) -> bytes:
    out = bytearray()
    out.extend(struct.pack("<II", 202012090, len(cbs)))
    for name, size, params, structs in cbs:
        w_str(out, name)
        out.extend(struct.pack("<II", size, len(params)))
        for pn, vals in params:
            w_str(out, pn)
            out.extend(struct.pack("<IIIIII", *vals))
        out.extend(struct.pack("<I", len(structs)))
        for sn, shdr, sp in structs:
            w_str(out, sn)
            out.extend(struct.pack("<IIII", shdr[0], shdr[1], shdr[2], len(sp)))
            for pn, vals in sp:
                w_str(out, pn)
                out.extend(struct.pack("<IIIIII", *vals))
    out.extend(struct.pack("<I", len(binds)))
    for b in binds:
        w_str(out, b[0])
        bt = b[1]
        out.extend(struct.pack("<I", bt))
        if bt == 0:
            out.extend(struct.pack("<IiI", b[2], b[3], b[4]))
        else:
            out.extend(struct.pack("<II", b[2], b[3]))
    return bytes(out)


def merge_pblobs(
    vs_pb: dict | None,
    fs_pb: dict | None,
    vs_common_samplers: set[int],
    fs_common_samplers: set[int],
    vs_common_cbbs: dict[str, int],
    fs_common_cbbs: dict[str, int],
) -> tuple[bytes, dict[int, int]]:
    """Merge VS + FS ShaderParamBlobs with Vulkan packed bindIndex, preserving exact CB names
    (UnityPerDraw, UnityPerMaterial, $Globals, LightShadows, etc.) AND unifying shared VS+FS CBs
    into a SINGLE Set 0 binding with VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT!
    Returns (pblob_bytes, shared_vs_to_fs_cb_slot_remap).
    """
    # Always start with empty CB[0]
    cb_order: list[str] = []
    cb_map: dict[str, list] = {}

    def merge_cb(c: list):
        nm, sz, params, structs = c[0], c[1], c[2], c[3]
        if not nm:
            return
        if nm not in cb_map:
            cb_order.append(nm)
            cb_map[nm] = [nm, sz, list(params), list(structs)]
        else:
            cur = cb_map[nm]
            if sz > cur[1]:
                cur[1] = sz
            seen_p = {(p[0], p[1][0]) for p in cur[2]}
            for p in params:
                key = (p[0], p[1][0])
                if key not in seen_p:
                    seen_p.add(key)
                    cur[2].append(p)
            seen_s = {(s[0], s[1][0]) for s in cur[3]}
            for s in structs:
                key = (s[0], s[1][0])
                if key not in seen_s:
                    seen_s.add(key)
                    cur[3].append(s)

    if vs_pb:
        for c in vs_pb["cbs"]:
            merge_cb(c)
    if fs_pb:
        for c in fs_pb["cbs"]:
            merge_cb(c)

    merged_cbs: list = [["", 0, [], []]] + [cb_map[nm] for nm in cb_order]

    # Collect effective per-stage CB slots (common + pblob) for this exact (VS, FS) pair!
    vs_cb_slots: dict[str, int] = dict(vs_common_cbbs)
    fs_cb_slots: dict[str, int] = dict(fs_common_cbbs)
    if vs_pb:
        for b in vs_pb["binds"]:
            if b[1] == 1:
                vs_cb_slots[b[0]] = b[2] & 0xFFFF
    if fs_pb:
        for b in fs_pb["binds"]:
            if b[1] == 1:
                fs_cb_slots[b[0]] = b[2] & 0xFFFF

    # Any CB used by BOTH VS and FS is unified onto (Set 0, Binding = fs_slot) with VS|FS stage flags!
    shared_cb_remap: dict[int, int] = {}
    for nm, vs_slot in vs_cb_slots.items():
        if nm in fs_cb_slots:
            shared_cb_remap[vs_slot] = fs_cb_slots[nm]

    merged_binds: list = []
    seen_samp_vs = set(vs_common_samplers)
    seen_samp_fs = set(fs_common_samplers)

    def add_stage_non_cb_binds(pb: dict | None, stage: str, seen_samp: set[int]):
        if not pb:
            return
        # Emit inline samplers (bt==4) first so TextureParams won't duplicate them
        for b in pb["binds"]:
            if b[1] == 4:
                slot = b[2] & 0xFFFF
                if slot not in seen_samp:
                    seen_samp.add(slot)
                    merged_binds.append((b[0], 4, pack_vk_bind(stage, "samp", slot), b[3]))
        for b in pb["binds"]:
            bt = b[1]
            if bt == 0:  # Texture
                t_slot = b[2] & 0xFFFF
                s_raw = b[3]
                if s_raw >= 0:
                    s_slot = s_raw & 0xFFFF
                    if s_slot not in seen_samp:
                        seen_samp.add(s_slot)
                        s_vk = pack_vk_bind(stage, "samp", s_slot)
                    else:
                        s_vk = -1
                else:
                    s_vk = -1
                merged_binds.append((b[0], 0, pack_vk_bind(stage, "tex", t_slot), s_vk, b[4]))
            elif bt == 2:  # Buffer binding (SRV)
                merged_binds.append((b[0], 2, pack_vk_bind(stage, "buf", b[2]), b[3]))
            elif bt == 3:  # UAV
                merged_binds.append((b[0], 3, pack_vk_bind(stage, "uav", b[2]), b[3]))

    add_stage_non_cb_binds(vs_pb, "vs", seen_samp_vs)
    add_stage_non_cb_binds(fs_pb, "fs", seen_samp_fs)

    # Emit ONE unified CB binding per unique CB name across both stages
    all_cb_names = list(dict.fromkeys(list(vs_cb_slots.keys()) + list(fs_cb_slots.keys())))
    for nm in all_cb_names:
        in_vs = nm in vs_cb_slots
        in_fs = nm in fs_cb_slots
        if in_vs and in_fs:
            merged_binds.append((nm, 1, VK_STAGE_VS_FS | fs_cb_slots[nm], 0))
        elif in_fs:
            merged_binds.append((nm, 1, VK_STAGE_FS | fs_cb_slots[nm], 0))
        else:
            merged_binds.append((nm, 1, VK_STAGE_VS | vs_cb_slots[nm], 0))

    return serialize_pblob(merged_cbs, merged_binds), shared_cb_remap


# ---- SerializedProgramParameters parse / merge / serialize ----
def read_serialized_params(r: R) -> dict:
    nv = r.u32()
    vecs = [struct.unpack_from("<iiiBBH", r.d, r.p + i * 16) for i in range(nv)]
    r.skip(nv * 16)
    nm = r.u32()
    mats = [struct.unpack_from("<iiiBBH", r.d, r.p + i * 16) for i in range(nm)]
    r.skip(nm * 16)
    nt = r.u32()
    texs = [struct.unpack_from("<iiiBBH", r.d, r.p + i * 16) for i in range(nt)]
    r.skip(nt * 16)
    nb = r.u32()
    bufs = [struct.unpack_from("<iii", r.d, r.p + i * 12) for i in range(nb)]
    r.skip(nb * 12)
    ncb = r.u32()
    cbs = []
    for _ in range(ncb):
        ni = r.i32()
        nmp = r.u32()
        mp = r.d[r.p : r.p + nmp * 16]
        r.skip(nmp * 16)
        nvp = r.u32()
        vp = r.d[r.p : r.p + nvp * 16]
        r.skip(nvp * 16)
        nsp = r.u32()
        sp_start = r.p
        for _ in range(nsp):
            r.skip(16)
            r.skip(r.u32() * 16)
            r.skip(r.u32() * 16)
        sp_raw = r.d[sp_start : r.p]
        sz = r.i32()
        is_part = r.u8()
        r.a4()
        cbs.append([ni, nmp, mp, nvp, vp, nsp, sp_raw, sz, is_part])
    ncbb = r.u32()
    cbbs = [struct.unpack_from("<iii", r.d, r.p + i * 12) for i in range(ncbb)]
    r.skip(ncbb * 12)
    nuav = r.u32()
    uavs = [struct.unpack_from("<iii", r.d, r.p + i * 12) for i in range(nuav)]
    r.skip(nuav * 12)
    ns = r.u32()
    samps = [struct.unpack_from("<Ii", r.d, r.p + i * 8) for i in range(ns)]
    r.skip(ns * 8)
    return {
        "vecs": vecs,
        "mats": mats,
        "texs": texs,
        "bufs": bufs,
        "cbs": cbs,
        "cbbs": cbbs,
        "uavs": uavs,
        "samps": samps,
    }


def write_serialized_params(out: bytearray, p: dict):
    out.extend(struct.pack("<I", len(p["vecs"])))
    for v in p["vecs"]:
        out.extend(struct.pack("<iiiBBH", *v))
    out.extend(struct.pack("<I", len(p["mats"])))
    for m in p["mats"]:
        out.extend(struct.pack("<iiiBBH", *m))
    out.extend(struct.pack("<I", len(p["texs"])))
    for t in p["texs"]:
        out.extend(struct.pack("<iiiBBH", *t))
    out.extend(struct.pack("<I", len(p["bufs"])))
    for b in p["bufs"]:
        out.extend(struct.pack("<iii", *b))
    out.extend(struct.pack("<I", len(p["cbs"])))
    for ni, nmp, mp, nvp, vp, nsp, sp_raw, sz, is_part in p["cbs"]:
        out.extend(struct.pack("<iI", ni, nmp))
        out.extend(mp)
        out.extend(struct.pack("<I", nvp))
        out.extend(vp)
        out.extend(struct.pack("<I", nsp))
        out.extend(sp_raw)
        out.extend(struct.pack("<iB3x", sz, is_part))
    out.extend(struct.pack("<I", len(p["cbbs"])))
    for cb in p["cbbs"]:
        out.extend(struct.pack("<iii", *cb))
    out.extend(struct.pack("<I", len(p["uavs"])))
    for u in p["uavs"]:
        out.extend(struct.pack("<iii", *u))
    out.extend(struct.pack("<I", len(p["samps"])))
    for s in p["samps"]:
        out.extend(struct.pack("<Ii", *s))


def empty_serialized_params() -> dict:
    return {"vecs": [], "mats": [], "texs": [], "bufs": [], "cbs": [], "cbbs": [], "uavs": [], "samps": []}


def _split_structs(sp_raw: bytes, nsp: int) -> list[tuple[tuple[int, int], bytes]]:
    res = []
    p = 0
    for _ in range(nsp):
        s0 = p
        ni, idx = struct.unpack_from("<ii", sp_raw, p)
        p += 16
        nm = struct.unpack_from("<I", sp_raw, p)[0]
        p += 4 + nm * 16
        nv = struct.unpack_from("<I", sp_raw, p)[0]
        p += 4 + nv * 16
        res.append(((ni, idx), sp_raw[s0:p]))
    return res


def merge_common_params(
    vs_p: dict,
    fs_p: dict,
    name_indices: list[tuple[str, int]],
) -> tuple[dict, set[int], set[int], dict[str, int], dict[str, int]]:
    """Merge VS + FS m_CommonParameters into a single Vulkan SerializedProgramParameters.
    Preserves exact CB definitions in m_CommonParameters while deferring all CB bindings (cbbs)
    to per-variant pblobs so shared VS+FS CBs get unified Set 0 VS|FS stage bindings.
    Returns (merged_params, vs_used_sampler_slots, fs_used_sampler_slots, vs_common_cbbs, fs_common_cbbs).
    """
    out = empty_serialized_params()
    out["vecs"] = list(vs_p["vecs"]) + list(fs_p["vecs"])
    out["mats"] = list(vs_p["mats"]) + list(fs_p["mats"])

    ni_to_name = {idx: nm for nm, idx in name_indices}
    vs_samplers: set[int] = set()
    fs_samplers: set[int] = set()
    vs_common_cbbs: dict[str, int] = {}
    fs_common_cbbs: dict[str, int] = {}
    cb_order: list[int] = []
    cb_map: dict[int, list] = {}

    def merge_common_cb(c: list):
        ni, nmp, mp, nvp, vp, nsp, sp_raw, sz, is_part = c
        if ni not in cb_map:
            cb_order.append(ni)
            cb_map[ni] = [ni, nmp, bytearray(mp), nvp, bytearray(vp), nsp, bytearray(sp_raw), sz, is_part]
        else:
            cur = cb_map[ni]
            # Merge 16B matrixParams deduplicated by (nameIndex, offset)
            seen_m = {struct.unpack_from("<ii", cur[2], i * 16) for i in range(cur[1])}
            for i in range(nmp):
                entry = mp[i * 16 : (i + 1) * 16]
                key = struct.unpack_from("<ii", entry, 0)
                if key not in seen_m:
                    seen_m.add(key)
                    cur[2].extend(entry)
                    cur[1] += 1
            # Merge 16B vectorParams deduplicated by (nameIndex, offset)
            seen_v = {struct.unpack_from("<ii", cur[4], i * 16) for i in range(cur[3])}
            for i in range(nvp):
                entry = vp[i * 16 : (i + 1) * 16]
                key = struct.unpack_from("<ii", entry, 0)
                if key not in seen_v:
                    seen_v.add(key)
                    cur[4].extend(entry)
                    cur[3] += 1
            # Merge structParams deduplicated by (nameIndex, offset)
            if nsp:
                seen_s = {k for k, _ in _split_structs(bytes(cur[6]), cur[5])}
                for k, chunk in _split_structs(sp_raw, nsp):
                    if k not in seen_s:
                        seen_s.add(k)
                        cur[6].extend(chunk)
                        cur[5] += 1
            if sz > cur[7]:
                cur[7] = sz
            cur[8] = 1 if (cur[8] or is_part) else 0

    def process_stage(sp: dict, stage: str, seen_s: set[int]):
        # Inline samplers first
        for flags, bp in sp["samps"]:
            slot = bp & 0xFFFF
            if slot not in seen_s:
                seen_s.add(slot)
                out["samps"].append((flags, pack_vk_bind(stage, "samp", slot)))
        # Textures
        for ni, idx, sidx, ms, dim, pad in sp["texs"]:
            t_vk = pack_vk_bind(stage, "tex", idx)
            if sidx >= 0:
                s_slot = sidx & 0xFFFF
                if s_slot not in seen_s:
                    seen_s.add(s_slot)
                    s_vk = pack_vk_bind(stage, "samp", s_slot)
                else:
                    s_vk = -1
            else:
                s_vk = -1
            out["texs"].append((ni, t_vk, s_vk, ms, dim, pad))
        # Buffers (SRV)
        for ni, idx, arr in sp["bufs"]:
            out["bufs"].append((ni, pack_vk_bind(stage, "buf", idx), arr))
        # CB definitions (merged by exact original nameIndex!)
        for c in sp["cbs"]:
            merge_common_cb(c)
        # CB bindings are deferred to per-variant pblobs so shared VS+FS CBs get unified Set 0 VS|FS bindings!
        cb_dict = vs_common_cbbs if stage == "vs" else fs_common_cbbs
        for ni, idx, _arr in sp["cbbs"]:
            nm = ni_to_name.get(ni)
            if nm is not None:
                cb_dict[nm] = idx & 0xFFFF
        # UAVs
        for ni, idx, orig in sp["uavs"]:
            out["uavs"].append((ni, pack_vk_bind(stage, "uav", idx), orig))

    process_stage(vs_p, "vs", vs_samplers)
    process_stage(fs_p, "fs", fs_samplers)
    for ni in cb_order:
        c = cb_map[ni]
        out["cbs"].append([c[0], c[1], bytes(c[2]), c[3], bytes(c[4]), c[5], bytes(c[6]), c[7], c[8]])
    return out, vs_samplers, fs_samplers, vs_common_cbbs, fs_common_cbbs


# ---- Full SerializedShader parser & Vulkan emitter ----
def skip_fval(r: R):
    r.f32()
    r.s()


def skip_vval(r: R):
    for _ in range(4):
        skip_fval(r)
    r.s()


def skip_tagmap(r: R):
    for _ in range(r.u32()):
        r.s()
        r.s()


def skip_prop(r: R):
    r.s()
    r.s()
    for _ in range(r.u32()):
        r.s()
    r.i32()
    r.u32()
    r.skip(16)
    r.s()
    r.i32()


def skip_state(r: R):
    r.s()
    for _ in range(8):
        for _ in range(7):
            skip_fval(r)
    r.u8()
    r.a4()
    for _ in range(8):
        skip_fval(r)
    for _ in range(3):
        for _ in range(4):
            skip_fval(r)
    for _ in range(6):
        skip_fval(r)
    skip_vval(r)
    r.i32()
    r.i32()
    skip_tagmap(r)
    r.i32()
    r.u8()
    r.a4()


def read_prog(r: R) -> dict:
    n_sub = r.u32()
    assert n_sub == 0, f"Unexpected editor m_SubPrograms={n_sub}"
    n_outer = r.u32()
    players = []
    for _ in range(n_outer):
        n_in = r.u32()
        row = []
        for _ in range(n_in):
            bidx = r.u32()
            nkw = r.u32()
            kws = tuple(r.u16() for _ in range(nkw))
            r.a4()
            reqs = r.i64()
            ptype = r.i32()
            row.append((bidx, kws, reqs, ptype))
        players.append(row)
    n_po = r.u32()
    pblobs = []
    for _ in range(n_po):
        n_pi = r.u32()
        pblobs.append([r.u32() for _ in range(n_pi)])
    common = read_serialized_params(r)
    n_mask = r.u32()
    mask = [r.u16() for _ in range(n_mask)]
    r.a4()
    return {"players": players, "pblobs": pblobs, "common": common, "mask": mask}


def write_prog(out: bytearray, prog: dict):
    out.extend(struct.pack("<II", 0, len(prog["players"])))
    for row in prog["players"]:
        out.extend(struct.pack("<I", len(row)))
        for bidx, kws, reqs, ptype in row:
            out.extend(struct.pack("<II", bidx, len(kws)))
            for kw in kws:
                out.extend(struct.pack("<H", kw))
            if len(kws) % 2:
                out.extend(b"\x00\x00")
            out.extend(struct.pack("<qi", reqs, ptype))
    out.extend(struct.pack("<I", len(prog["pblobs"])))
    for row in prog["pblobs"]:
        out.extend(struct.pack("<I", len(row)))
        if row:
            out.extend(struct.pack(f"<{len(row)}I", *row))
    write_serialized_params(out, prog["common"])
    mask = prog["mask"]
    out.extend(struct.pack("<I", len(mask)))
    for m in mask:
        out.extend(struct.pack("<H", m))
    if len(mask) % 2:
        out.extend(b"\x00\x00")


def empty_prog() -> dict:
    return {"players": [], "pblobs": [], "common": empty_serialized_params(), "mask": []}


def extract_dxbc_from_sub(sub: bytes) -> tuple[bytes | None, bytes, bytes]:
    """Return (dxbc_bytes, head_before_codelen, bind_channels_tail)."""
    dpos = sub.find(b"DXBC")
    if dpos < 42 or dpos + 28 > len(sub):
        return None, b"", b""
    dsz = struct.unpack_from("<I", sub, dpos + 24)[0]
    if dpos + dsz > len(sub):
        return None, b"", b""
    prefix_off = dpos - 42
    if struct.unpack_from("<I", sub, prefix_off)[0] != dsz + 38:
        return None, b"", b""
    dxbc = sub[dpos : dpos + dsz]
    after = (dpos + dsz + 3) & ~3
    tail = sub[after:] if after <= len(sub) else b""
    return dxbc, sub[:prefix_off], tail


def patch_shader_blob(
    blob: bytes,
    smolv_cache: dict[str, bytes],
    stats: dict,
    spv_dir: Path | None = None,
    spv_raw_cache: dict[str, bytes] | None = None,
    remapped_smolv_cache: dict[tuple[str, tuple[tuple[int, int], ...]], bytes] | None = None,
) -> bytes:
    """Convert a Unity 2022.3.62f2 Windows D3D11 Shader asset to Android Vulkan (platform=18, ptype=25)."""
    r = R(blob, 0)
    # 1. Read header prefix up to m_SubShaders
    r.s()  # NamedObject m_Name
    nprops = r.u32()
    for _ in range(nprops):
        skip_prop(r)
    prefix_before_subshaders = blob[: r.p]

    # Parse all subshaders & passes (recording spans to rebuild cleanly)
    nss = r.u32()
    subshaders = []
    for _ in range(nss):
        npass = r.u32()
        passes = []
        for _ in range(npass):
            p_start = r.p
            nh = r.u32()
            r.skip(nh * 16)
            hashes_raw = blob[p_start : r.p]

            npl = r.u32()
            plats_pass = list(blob[r.p : r.p + npl])
            r.skip(npl)
            r.a4()

            nni = r.u32()
            name_indices = [(r.s(), r.i32()) for _ in range(nni)]

            mid_start = r.p
            r.i32()  # m_Type
            skip_state(r)
            r.u32()  # m_ProgramMask
            state_and_mask_raw = blob[mid_start : r.p]

            progs = [read_prog(r) for _ in range(6)]

            post_start = r.p
            r.u8()
            r.u8()
            r.a4()
            r.s()
            r.s()
            r.s()
            skip_tagmap(r)
            pass_tail_raw = blob[post_start : r.p]

            passes.append(
                {
                    "hashes_raw": hashes_raw,
                    "plats_pass": plats_pass,
                    "name_indices": name_indices,
                    "state_and_mask_raw": state_and_mask_raw,
                    "progs": progs,
                    "pass_tail_raw": pass_tail_raw,
                }
            )
        ss_tail_start = r.p
        skip_tagmap(r)
        r.i32()  # m_LOD
        subshaders.append((passes, blob[ss_tail_start : r.p]))

    mid_after_ss_start = r.p
    nkw_names = r.u32()
    for _ in range(nkw_names):
        r.s()
    nkw_fl = r.u32()
    r.skip(nkw_fl)
    r.a4()
    _s_name = r.s()
    r.s()
    r.s()
    for _ in range(r.u32()):
        r.s()
        r.s()
    for _ in range(r.u32()):
        r.s()
        r.s()
    r.u8()
    r.a4()
    after_subshaders_before_plats = blob[mid_after_ss_start : r.p]

    # Parse platforms + compressedBlob
    nplats = r.u32()
    plats = [r.u32() for _ in range(nplats)]
    if K_SHADER_COMP_PLATFORM_D3D11 not in plats or K_SHADER_COMP_PLATFORM_VULKAN in plats:
        return blob
    d3d_pi = plats.index(K_SHADER_COMP_PLATFORM_D3D11)

    assert r.u32() == nplats
    offs_all = []
    for _ in range(nplats):
        k = r.u32()
        offs_all.append([r.u32() for _ in range(k)])
    assert r.u32() == nplats
    clens_all = []
    for _ in range(nplats):
        k = r.u32()
        clens_all.append([r.u32() for _ in range(k)])
    assert r.u32() == nplats
    dlens_all = []
    for _ in range(nplats):
        k = r.u32()
        dlens_all.append([r.u32() for _ in range(k)])
    blen = r.u32()
    cblob = blob[r.p : r.p + blen]
    r.skip(blen)
    r.a4()
    shader_final_tail = blob[r.p :]

    # Decompress ALL D3D11 segments:
    # - When k == 1: seg[0] contains directory + payloads (sidx == 0).
    # - When k > 1:  seg[0] is the directory ONLY, and entries reference seg[sidx][eo : eo + el] (sidx >= 1)!
    d3d_offs = offs_all[d3d_pi]
    d3d_clens = clens_all[d3d_pi]
    d3d_dlens = dlens_all[d3d_pi]
    segs = [
        lz4_block_decompress(cblob[d3d_offs[bi] : d3d_offs[bi] + d3d_clens[bi]], d3d_dlens[bi])
        for bi in range(len(d3d_offs))
    ]
    orig_entries: list[bytes] = []
    if segs and len(segs[0]) >= 4:
        dir_raw = segs[0]
        scnt = struct.unpack_from("<I", dir_raw, 0)[0]
        for ei in range(scnt):
            eo, el, sidx = struct.unpack_from("<III", dir_raw, 4 + ei * 12)
            if 0 <= sidx < len(segs):
                orig_entries.append(segs[sidx][eo : eo + el])
            else:
                orig_entries.append(b"")

    # Parse caches for original entries
    parsed_pblobs: dict[int, dict | None] = {}
    parsed_dxbc: dict[int, tuple[bytes | None, bytes, bytes, bytes | None, str | None]] = {}

    def get_pblob(idx: int) -> dict | None:
        if idx not in parsed_pblobs:
            parsed_pblobs[idx] = parse_pblob(orig_entries[idx]) if 0 <= idx < len(orig_entries) else None
        return parsed_pblobs[idx]

    def get_stage_info(idx: int) -> tuple[bytes | None, bytes, bytes, bytes | None, str | None]:
        """Returns (dxbc, head_before_codelen, bind_channels_tail, smolv_bytes, dxbc_hash)."""
        if idx not in parsed_dxbc:
            if 0 <= idx < len(orig_entries):
                dxbc, head, tail = extract_dxbc_from_sub(orig_entries[idx])
                if dxbc is not None:
                    h = f"{fnv1a_64(dxbc):016x}"
                    smv = smolv_cache.get(h)
                    if smv is None:
                        stats["missing_smolv"] += 1
                    parsed_dxbc[idx] = (dxbc, head, tail, smv, h)
                else:
                    parsed_dxbc[idx] = (None, b"", b"", None, None)
            else:
                parsed_dxbc[idx] = (None, b"", b"", None, None)
        return parsed_dxbc[idx]

    def get_vs_smolv_for_remap(v_hash: str, default_smv: bytes, remap: dict[int, int]) -> bytes:
        if not remap or spv_dir is None:
            return default_smv
        rkey = (v_hash, tuple(sorted(remap.items())))
        if remapped_smolv_cache is not None and rkey in remapped_smolv_cache:
            return remapped_smolv_cache[rkey]
        raw_spv = spv_raw_cache.get(v_hash) if spv_raw_cache is not None else None
        if raw_spv is None:
            spv_path = spv_dir / f"{v_hash}.spv"
            if not spv_path.exists():
                return default_smv
            raw_spv = spv_path.read_bytes()
            if spv_raw_cache is not None:
                spv_raw_cache[v_hash] = raw_spv
        patched_spv = patch_vs_spv_shared_cbs(raw_spv, remap)
        enc = smolv_encode_spv(patched_spv) if patched_spv is not raw_spv else default_smv
        if remapped_smolv_cache is not None:
            remapped_smolv_cache[rkey] = enc
        stats["vs_shared_cb_remaps"] = stats.get("vs_shared_cb_remaps", 0) + 1
        return enc

    # New Vulkan blob pool (deduplicated bytes -> new blobIndex!)
    vk_entries: list[bytes] = []
    vk_entry_dedup: dict[bytes, int] = {}

    def intern_vk_entry(payload: bytes) -> int:
        existing = vk_entry_dedup.get(payload)
        if existing is not None:
            return existing
        idx = len(vk_entries)
        vk_entries.append(payload)
        vk_entry_dedup[payload] = idx
        return idx

    # Rewrite every pass's progs[0] (VS) + progs[1] (FS) into combined Vulkan progs[0] (ptype=25)!
    for passes, _ss_tail in subshaders:
        for ps in passes:
            # Update m_Platforms on pass: replace D3D11 (4) with Vulkan (18)
            ps["plats_pass"] = [K_SHADER_COMP_PLATFORM_VULKAN if x == K_SHADER_COMP_PLATFORM_D3D11 else x for x in ps["plats_pass"]]

            p_vs = ps["progs"][0]
            p_fs = ps["progs"][1]
            merged_common, vs_csamp, fs_csamp, vs_ccbbs, fs_ccbbs = merge_common_params(
                p_vs["common"], p_fs["common"], ps["name_indices"]
            )

            ntiers = max(len(p_vs["players"]), len(p_fs["players"]))
            new_players: list[list[tuple[int, tuple[int, ...], int, int]]] = []
            new_pblobs: list[list[int]] = []

            for t in range(ntiers):
                vs_list = p_vs["players"][t] if t < len(p_vs["players"]) else []
                fs_list = p_fs["players"][t] if t < len(p_fs["players"]) else []
                vs_pb_list = p_vs["pblobs"][t] if t < len(p_vs["pblobs"]) else []
                fs_pb_list = p_fs["pblobs"][t] if t < len(p_fs["pblobs"]) else []

                row_players = []
                row_pblobs = []
                if not vs_list:
                    new_players.append(row_players)
                    new_pblobs.append(row_pblobs)
                    continue

                if not fs_list:
                    # Vertex-only pass (e.g. shadow/depth without FS)
                    for vi, (vb, vkws, vreq, _vpt) in enumerate(vs_list):
                        v_dxbc, _v_head, v_tail, v_smv, _v_hash = get_stage_info(vb)
                        if not v_smv:
                            continue
                        vk_prog = pack_unity_vk_combined(v_smv, None)
                        remapped_tail = remap_bind_channels_tail(v_tail, v_dxbc) if v_dxbc else v_tail
                        pad = (4 - (len(vk_prog) % 4)) % 4
                        code_sub = (
                            struct.pack("<IIIIII", 202012090, K_SHADER_GPU_PROGRAM_VULKAN, 0, 0, 0, 0)
                            + struct.pack("<II", 0, len(vk_prog))
                            + vk_prog
                            + (b"\x00" * pad)
                            + remapped_tail
                        )
                        new_code_idx = intern_vk_entry(code_sub)
                        v_pbi = vs_pb_list[vi] if vi < len(vs_pb_list) else -1
                        pblob_bytes, _ = merge_pblobs(
                            get_pblob(v_pbi) if v_pbi >= 0 else None, None, vs_csamp, fs_csamp, vs_ccbbs, {}
                        )
                        new_pb_idx = intern_vk_entry(pblob_bytes)
                        row_players.append((new_code_idx, vkws, vreq, K_SHADER_GPU_PROGRAM_VULKAN))
                        row_pblobs.append(new_pb_idx)
                        stats["converted_subprograms"] += 1
                else:
                    # Pair compatible (VS, FS) variants on shared keyword universe
                    uvs = set().union(*(x[1] for x in vs_list))
                    ufs = set().union(*(x[1] for x in fs_list))
                    shared = uvs & ufs
                    fs_by_sh: dict[frozenset[int], list[int]] = defaultdict(list)
                    for fi, fitem in enumerate(fs_list):
                        fs_by_sh[frozenset(fitem[1]) & shared].append(fi)

                    for vi, (vb, vkws, vreq, _vpt) in enumerate(vs_list):
                        v_dxbc, _v_head, v_tail, v_smv, v_hash = get_stage_info(vb)
                        if not v_smv or not v_hash:
                            continue
                        remapped_tail = remap_bind_channels_tail(v_tail, v_dxbc) if v_dxbc else v_tail
                        v_pbi = vs_pb_list[vi] if vi < len(vs_pb_list) else -1
                        v_pb_obj = get_pblob(v_pbi) if v_pbi >= 0 else None
                        key = frozenset(vkws) & shared
                        matched_fs = fs_by_sh.get(key, [])
                        for fi in matched_fs:
                            fb, fkws, freq, _fpt = fs_list[fi]
                            _f_dxbc, _f_head, _f_tail, f_smv, _f_hash = get_stage_info(fb)
                            if not f_smv:
                                continue
                            f_pbi = fs_pb_list[fi] if fi < len(fs_pb_list) else -1
                            f_pb_obj = get_pblob(f_pbi) if f_pbi >= 0 else None
                            pblob_bytes, shared_cb_remap = merge_pblobs(
                                v_pb_obj, f_pb_obj, vs_csamp, fs_csamp, vs_ccbbs, fs_ccbbs
                            )
                            v_smv_use = get_vs_smolv_for_remap(v_hash, v_smv, shared_cb_remap)
                            vk_prog = pack_unity_vk_combined(v_smv_use, f_smv)
                            pad = (4 - (len(vk_prog) % 4)) % 4
                            code_sub = (
                                struct.pack("<IIIIII", 202012090, K_SHADER_GPU_PROGRAM_VULKAN, 0, 0, 0, 0)
                                + struct.pack("<II", 0, len(vk_prog))
                                + vk_prog
                                + (b"\x00" * pad)
                                + remapped_tail
                            )
                            new_code_idx = intern_vk_entry(code_sub)
                            new_pb_idx = intern_vk_entry(pblob_bytes)
                            comb_kws = tuple(sorted(set(vkws) | set(fkws)))
                            row_players.append((new_code_idx, comb_kws, vreq | freq, K_SHADER_GPU_PROGRAM_VULKAN))
                            row_pblobs.append(new_pb_idx)
                            stats["converted_subprograms"] += 1

                new_players.append(row_players)
                new_pblobs.append(row_pblobs)

            # Union keyword state mask
            comb_mask = sorted(set(p_vs["mask"]) | set(p_fs["mask"]))
            ps["progs"][0] = {
                "players": new_players,
                "pblobs": new_pblobs,
                "common": merged_common,
                "mask": comb_mask,
            }
            # Vulkan is combined into m_ProgVertex; clear m_ProgFragment (matching official unity default resources)
            ps["progs"][1] = empty_prog()

    # Build Vulkan compressedBlob segments matching Unity 2022.3 exact multi-segment convention:
    # - If total uncompressed <= 4 MB: single seg[0] with directory + payloads (sidx=0).
    # - Otherwise: seg[0] = directory table ONLY, seg[1..N] = <= 4 MB payload segments (sidx=1..N).
    total_payload_est = 4 + len(vk_entries) * 12 + sum((len(e) + 3) & ~3 for e in vk_entries)
    raw_segs: list[bytes] = []
    if total_payload_est <= 4 * 1024 * 1024:
        raw_seg = bytearray()
        raw_seg.extend(struct.pack("<I", len(vk_entries)))
        tbl_pos = len(raw_seg)
        raw_seg.extend(b"\x00" * (len(vk_entries) * 12))
        for ei, payload in enumerate(vk_entries):
            while len(raw_seg) % 4:
                raw_seg.append(0)
            eo = len(raw_seg)
            raw_seg.extend(payload)
            struct.pack_into("<III", raw_seg, tbl_pos + ei * 12, eo, len(payload), 0)
        raw_segs.append(bytes(raw_seg))
    else:
        dir_seg = bytearray()
        dir_seg.extend(struct.pack("<I", len(vk_entries)))
        tbl_pos = len(dir_seg)
        dir_seg.extend(b"\x00" * (len(vk_entries) * 12))
        pay_segs: list[bytearray] = [bytearray()]
        for ei, payload in enumerate(vk_entries):
            cur = pay_segs[-1]
            if cur and len(cur) + len(payload) + 4 > 4 * 1024 * 1024:
                pay_segs.append(bytearray())
                cur = pay_segs[-1]
            while len(cur) % 4:
                cur.append(0)
            eo = len(cur)
            cur.extend(payload)
            struct.pack_into("<III", dir_seg, tbl_pos + ei * 12, eo, len(payload), len(pay_segs))
        raw_segs.append(bytes(dir_seg))
        for ps_buf in pay_segs:
            raw_segs.append(bytes(ps_buf))

    vk_offs = []
    vk_clens = []
    vk_dlens = []
    vk_cblobs = []
    cur_off = 0
    for raw_bytes in raw_segs:
        comp = lz4_block_store(raw_bytes)
        vk_offs.append(cur_off)
        vk_clens.append(len(comp))
        vk_dlens.append(len(raw_bytes))
        vk_cblobs.append(comp)
        cur_off += len(comp)

    new_cblob = b"".join(vk_cblobs)
    cblob_pad = (4 - (len(new_cblob) % 4)) % 4

    # Re-serialize entire Shader object!
    out = bytearray(prefix_before_subshaders)
    out.extend(struct.pack("<I", len(subshaders)))
    for passes, ss_tail in subshaders:
        out.extend(struct.pack("<I", len(passes)))
        for ps in passes:
            out.extend(ps["hashes_raw"])
            pp = bytes(ps["plats_pass"])
            out.extend(struct.pack("<I", len(pp)))
            out.extend(pp)
            if len(pp) % 4:
                out.extend(b"\x00" * (4 - (len(pp) % 4)))
            # Write m_NameIndices sorted by key (std::map / flat_map order!)
            nis = sorted(ps["name_indices"], key=lambda x: x[0])
            out.extend(struct.pack("<I", len(nis)))
            for nm, idx in nis:
                w_str(out, nm)
                out.extend(struct.pack("<i", idx))
            out.extend(ps["state_and_mask_raw"])
            for k in range(6):
                write_prog(out, ps["progs"][k])
            out.extend(ps["pass_tail_raw"])
        out.extend(ss_tail)

    out.extend(after_subshaders_before_plats)

    # Emit platforms = [18 (Vulkan)] ONLY!
    k = len(vk_offs)
    out.extend(struct.pack("<II", 1, K_SHADER_COMP_PLATFORM_VULKAN))
    out.extend(struct.pack(f"<II{k}I", 1, k, *vk_offs))
    out.extend(struct.pack(f"<II{k}I", 1, k, *vk_clens))
    out.extend(struct.pack(f"<II{k}I", 1, k, *vk_dlens))
    out.extend(struct.pack("<I", len(new_cblob)))
    out.extend(new_cblob)
    if cblob_pad:
        out.extend(b"\x00" * cblob_pad)
    out.extend(shader_final_tail)

    stats["patched_shaders"] += 1
    stats["unique_vk_entries"] += len(vk_entries)
    return bytes(out)


def load_smolv_cache(smolv_dir: Path) -> dict[str, bytes]:
    cache = {}
    for p in smolv_dir.glob("*.smolv"):
        cache[p.stem] = p.read_bytes()
    return cache


def repack_assets_file(
    in_path: Path,
    smolv_cache: dict[str, bytes],
    out_path: Path,
    spv_dir: Path | None = None,
) -> dict:
    t0 = time.time()
    if spv_dir is None:
        default_spv_dir = Path(__file__).resolve().parent.parent / ".work" / "m4" / "all_spv_v2_remapped"
        if default_spv_dir.is_dir():
            spv_dir = default_spv_dir
    spv_raw_cache: dict[str, bytes] = {}
    remapped_smolv_cache: dict[tuple[str, tuple[tuple[int, int], ...]], bytes] = {}
    data = in_path.read_bytes()
    _m_meta, _m_fsize, m_ver, _m_doff = struct.unpack_from(">IIII", data, 0)
    if m_ver < 22:
        raise ValueError(f"Expected SerializedFile v22+, got v{m_ver}")
    endian = data[16]
    _file_sz, data_off, _unk = struct.unpack_from(">QQQ", data, 24)
    e = "<" if endian == 0 else ">"

    pos = 48
    end = data.index(b"\x00", pos)
    pos = end + 1 + 5
    type_cnt = struct.unpack_from(e + "i", data, pos)[0]
    pos += 4
    types = []
    for _ in range(type_cnt):
        cid, _stripped, _stype = struct.unpack_from(e + "iBh", data, pos)
        pos += 7
        if cid == 114:
            pos += 16
        pos += 16
        types.append(cid)

    obj_cnt = struct.unpack_from(e + "i", data, pos)[0]
    pos += 4
    objs = []
    for _ in range(obj_cnt):
        if pos % 4:
            pos += 4 - (pos % 4)
        entry_pos = pos
        path_id, byte_start, byte_size, type_idx = struct.unpack_from(e + "qQIi", data, pos)
        pos += 24
        objs.append([entry_pos, path_id, byte_start, byte_size, type_idx])

    new_header_meta = bytearray(data[:data_off])
    new_payload = bytearray()
    stats = {
        "input_file": in_path.name,
        "input_size": len(data),
        "total_objects": obj_cnt,
        "patched_shaders": 0,
        "converted_subprograms": 0,
        "unique_vk_entries": 0,
        "missing_smolv": 0,
        "errors": 0,
    }

    for entry_pos, path_id, byte_start, byte_size, type_idx in objs:
        while len(new_payload) % 8:
            new_payload.append(0)
        new_start = len(new_payload)
        obj_bytes = data[data_off + byte_start : data_off + byte_start + byte_size]
        if types[type_idx] == 48:
            try:
                obj_bytes = patch_shader_blob(
                    obj_bytes, smolv_cache, stats, spv_dir, spv_raw_cache, remapped_smolv_cache
                )
            except Exception as exc:
                stats["errors"] += 1
                print(f"WARN: failed shader pid={path_id} in {in_path.name}: {exc}", file=sys.stderr)
        new_payload.extend(obj_bytes)
        struct.pack_into(e + "qQIi", new_header_meta, entry_pos, path_id, new_start, len(obj_bytes), type_idx)

    total_sz = len(new_header_meta) + len(new_payload)
    struct.pack_into(">Q", new_header_meta, 24, total_sz)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(bytes(new_header_meta) + bytes(new_payload))
    stats["output_size"] = total_sz
    stats["elapsed_sec"] = round(time.time() - t0, 2)
    return stats


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("input_assets", type=Path)
    ap.add_argument("--smolv-dir", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    cache = load_smolv_cache(args.smolv_dir)
    stats = repack_assets_file(args.input_assets, cache, args.out)
    print(json.dumps(stats, indent=2))


if __name__ == "__main__":
    main()
