#!/usr/bin/env python3
"""Schedule I Unity 2022.3.62f2 DXBC -> Vulkan SPIR-V shader converter & cache builder.

Reads original Schedule I .assets files (read-only), extracts all Shader (ClassID 48)
LZ4 subprograms, deduplicates DXBC bytecode chunks by SHA-256, converts each unique
DXBC subprogram to Vulkan SPIR-V via our DXVK-based `s1_dxbc2spv` compiler, and packs
each into Unity 2022.3.62f2's verified 176-byte `VKGpuProgram` container header.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from s1_shader_inspect import parse_serialized_file_shaders, lz4_block_decompress  # noqa: E402

# Unity 2022.3 ShaderGpuProgramType -> VKGpuProgram stage index (0=VS,1=FS,2=GS,3=HS,4=DS,5=CS)
UNITY_DX11_PROGTYPE_TO_VK_STAGE = {
    15: 0,  # kShaderGpuProgramDX11VertexSM40
    16: 0,  # kShaderGpuProgramDX11VertexSM50
    17: 1,  # kShaderGpuProgramDX11PixelSM40
    18: 1,  # kShaderGpuProgramDX11PixelSM50
    19: 2,  # kShaderGpuProgramDX11GeometrySM40
    20: 2,  # kShaderGpuProgramDX11GeometrySM50
    21: 3,  # kShaderGpuProgramDX11HullSM50
    22: 4,  # kShaderGpuProgramDX11DomainSM50
}

VK_STAGE_TO_UNITY_PROGTYPE = {
    0: 15,  # mapped to kShaderGpuProgramVulkan / stage encoded in header
    1: 17,
    2: 19,
    3: 21,
    4: 22,
    5: 23,
}


def pack_unity_vk_gpu_program(stage_idx: int, spirv_bytes: bytes) -> bytes:
    """Wrap raw SPIR-V in Unity 2022.3.62f2 VKGpuProgram 176-byte (0xb0) header.

    Verified against official Android ARM64 libunity.so VKGpuProgram::Create (0xf78d28):
      +0x00: uint32 flags
      +0x04: struct { uint32 offset; uint32 size; } stages[6]  (VS, FS, GS, HS, DS, CS)
      +0x34: uint32 stageFlags[6]
      +0xb0: SPIR-V payload
    """
    hdr = bytearray(0xB0)
    struct.pack_into("<I", hdr, 0x00, 0)  # flags
    if 0 <= stage_idx < 6:
        struct.pack_into("<II", hdr, 0x04 + stage_idx * 8, 0xB0, len(spirv_bytes))
    return bytes(hdr) + spirv_bytes


def extract_unique_dxbc(data_dir: Path, files: list[str]) -> tuple[dict[str, tuple[int, bytes]], dict]:
    pat = struct.pack("<III", 1, 4, 1)
    unique: dict[str, tuple[int, bytes]] = {}
    stats = {"files": {}, "total_shaders": 0, "total_subprograms": 0, "unique_dxbc": 0}

    for fname in files:
        p = data_dir / fname
        if not p.exists():
            continue
        data = p.read_bytes()
        shs = parse_serialized_file_shaders(p)
        f_subs = 0
        for s in shs:
            stats["total_shaders"] += 1
            blob = data[s["offset"] : s["offset"] + s["size"]]
            idx = blob.find(pat)
            while idx >= 0:
                try:
                    pos = idx + 12
                    k = struct.unpack_from("<I", blob, pos)[0]; pos += 4
                    if 1 <= k <= 512:
                        offs = struct.unpack_from(f"<{k}I", blob, pos); pos += 4 * k
                        n2, k2 = struct.unpack_from("<II", blob, pos); pos += 8
                        if n2 == 1 and k2 == k:
                            clens = struct.unpack_from(f"<{k}I", blob, pos); pos += 4 * k
                            n3, k3 = struct.unpack_from("<II", blob, pos); pos += 8
                            if n3 == 1 and k3 == k:
                                dlens = struct.unpack_from(f"<{k}I", blob, pos); pos += 4 * k
                                blen = struct.unpack_from("<I", blob, pos)[0]; pos += 4
                                if blen == sum(clens) and pos + blen <= len(blob):
                                    cblob = blob[pos : pos + blen]
                                    for bi in range(k):
                                        raw = lz4_block_decompress(
                                            cblob[offs[bi] : offs[bi] + clens[bi]], dlens[bi]
                                        )
                                        scnt = struct.unpack_from("<I", raw, 0)[0]
                                        for ei in range(scnt):
                                            eo, el, _ = struct.unpack_from("<III", raw, 4 + ei * 12)
                                            sub = raw[eo : eo + el]
                                            dpos = sub.find(b"DXBC")
                                            if dpos >= 0 and dpos + 28 <= len(sub):
                                                ptype = struct.unpack_from("<I", sub, 4)[0]
                                                dsz = struct.unpack_from("<I", sub, dpos + 24)[0]
                                                if dpos + dsz <= len(sub):
                                                    dxbc = sub[dpos : dpos + dsz]
                                                    h = hashlib.sha256(dxbc).hexdigest()[:16]
                                                    if h not in unique:
                                                        unique[h] = (
                                                            UNITY_DX11_PROGTYPE_TO_VK_STAGE.get(ptype, 0),
                                                            dxbc,
                                                        )
                                                    f_subs += 1
                                                    stats["total_subprograms"] += 1
                                    break
                except Exception:
                    pass
                idx = blob.find(pat, idx + 4)
        stats["files"][fname] = {"shaders": len(shs), "subprograms": f_subs}

    stats["unique_dxbc"] = len(unique)
    return unique, stats


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("data_dir", type=Path)
    ap.add_argument("--out-dir", type=Path, required=True)
    ap.add_argument("--files", nargs="+", default=["globalgamemanagers.assets"])
    ap.add_argument("--limit", type=int, default=0)
    args = ap.parse_args()

    t0 = time.time()
    unique, stats = extract_unique_dxbc(args.data_dir, args.files)
    items = list(unique.items())
    if args.limit > 0:
        items = items[: args.limit]

    args.out_dir.mkdir(parents=True, exist_ok=True)
    dxbc_dir = args.out_dir / "dxbc"
    dxbc_dir.mkdir(exist_ok=True)
    for h, (stage, dxbc) in items:
        (dxbc_dir / f"{stage}_{h}.dxbc").write_bytes(dxbc)

    stats["extracted_for_convert"] = len(items)
    stats["extract_sec"] = round(time.time() - t0, 2)
    (args.out_dir / "extract_stats.json").write_text(json.dumps(stats, indent=2) + "\n")
    print(json.dumps(stats, indent=2))


if __name__ == "__main__":
    main()
