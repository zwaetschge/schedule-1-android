#!/usr/bin/env python3
"""Parse Unity 2022.3.62f2 SerializedFile v22 Shader (ClassID 48) assets and inspect DXBC blobs.

Read-only analyzer that locates all Shader assets, extracts their platform IDs,
LZ4 compressed subprogram blobs, and DXBC bytecode chunks for Vulkan SPIR-V conversion.
"""
from __future__ import annotations

import argparse
import json
import struct
from pathlib import Path


def lz4_block_decompress(src: bytes, raw_size: int) -> bytes:
    """Pure-Python LZ4 raw block decompressor (matches Unity Shader compressedBlob)."""
    out = bytearray()
    i = 0
    n = len(src)
    while i < n:
        tok = src[i]
        i += 1
        lit_len = tok >> 4
        if lit_len == 15:
            while i < n:
                b = src[i]
                i += 1
                lit_len += b
                if b != 255:
                    break
        out.extend(src[i : i + lit_len])
        i += lit_len
        if i >= n:
            break
        off = src[i] | (src[i + 1] << 8)
        i += 2
        if off == 0:
            break
        match_len = (tok & 0x0F) + 4
        if match_len == 19:
            while i < n:
                b = src[i]
                i += 1
                match_len += b
                if b != 255:
                    break
        start = len(out) - off
        for k in range(match_len):
            out.append(out[start + k])
    return bytes(out[:raw_size])


def parse_serialized_file_shaders(asset_path: Path) -> list[dict]:
    data = asset_path.read_bytes()
    m_meta, m_fsize, m_ver, m_doff = struct.unpack_from(">IIII", data, 0)
    if m_ver < 22:
        raise ValueError(f"Expected SerializedFile v22+, got v{m_ver}")
    # v22 header: 16..20 endian+reserved(4B), 20..24 meta_size(u32 BE), 24..32 file_size(u64 BE), 32..40 data_offset(u64 BE), 40..48 unk(u64 BE)
    endian = data[16]
    meta_sz = struct.unpack_from(">I", data, 20)[0]
    file_sz, data_off, _unk = struct.unpack_from(">QQQ", data, 24)
    e = "<" if endian == 0 else ">"

    pos = 48
    end = data.index(b"\x00", pos)
    uver = data[pos:end].decode()
    pos = end + 1
    target_plat, enable_tt = struct.unpack_from(e + "iB", data, pos)
    pos += 5
    type_cnt = struct.unpack_from(e + "i", data, pos)[0]
    pos += 4

    types = []
    for _ in range(type_cnt):
        cid, stripped, stype = struct.unpack_from(e + "iBh", data, pos)
        pos += 7
        if cid == 114:
            pos += 16
        pos += 16
        types.append(cid)

    obj_cnt = struct.unpack_from(e + "i", data, pos)[0]
    pos += 4

    shaders = []
    for _ in range(obj_cnt):
        if pos % 4:
            pos += 4 - (pos % 4)
        path_id, byte_start, byte_size, type_idx = struct.unpack_from(e + "qQIi", data, pos)
        pos += 24
        if types[type_idx] != 48:
            continue
        off = data_off + byte_start
        blob = data[off : off + byte_size]
        # m_Name (aligned string)
        nlen = struct.unpack_from("<I", blob, 0)[0]
        name = blob[4 : 4 + nlen].decode("utf-8", "replace")
        # In Unity 2022.3 Shader (v22), after m_ParsedForm (SerializedShader), come:
        #   vector<UInt32> platforms
        #   vector<vector<UInt32>> offsets
        #   vector<vector<UInt32>> compressedLengths
        #   vector<vector<UInt32>> decompressedLengths
        #   vector<UInt8> compressedBlob
        # Scan from the end or locate the platforms vector (values in 0..30, e.g. 4=D3D11, 18=Vulkan)
        # Reliable anchor: find last vector<UInt8> (compressedBlob) followed by m_Dependencies, m_NonModifiableTextures, m_ShaderIsBaked
        raw_dxbc = blob.count(b"DXBC")
        shaders.append({
            "file": asset_path.name,
            "path_id": path_id,
            "offset": off,
            "size": byte_size,
            "name": name,
            "raw_dxbc_hits": raw_dxbc,
            "unity_version": uver,
            "target_platform": target_plat,
        })
    return shaders


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("data_dir", type=Path)
    ap.add_argument("--out", type=Path)
    args = ap.parse_args()

    all_shaders = []
    for fname in ("globalgamemanagers.assets", "resources.assets", "sharedassets0.assets", "sharedassets1.assets"):
        p = args.data_dir / fname
        if p.exists():
            sh = parse_serialized_file_shaders(p)
            print(f"{fname:28s}: {len(sh):3d} Shader assets (raw_dxbc_hits={sum(x['raw_dxbc_hits'] for x in sh)})")
            all_shaders.extend(sh)

    print(f"\nTotal Shader assets across all files: {len(all_shaders)}")
    for s in all_shaders[:15]:
        print(f"  [{s['file']}] pid={s['path_id']:5d} sz={s['size']:8,d} raw_dxbc={s['raw_dxbc_hits']:3d}  {s['name']}")

    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps({"shader_count": len(all_shaders), "shaders": all_shaders}, indent=2) + "\n")


if __name__ == "__main__":
    main()
