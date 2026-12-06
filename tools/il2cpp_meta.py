#!/usr/bin/env python3
"""Parse Schedule I IL2CPP v31 global-metadata.dat and GameAssembly.dll ABI surface.

Read-only analysis tool: emits type/method counts, InternalCall signatures,
P/Invoke targets, and GameAssembly.dll export/import surface for bridge codegen.
"""
import argparse
import json
import struct
from pathlib import Path
import pefile


def parse_metadata_v31(meta_path: Path) -> dict:
    data = meta_path.read_bytes()
    hdr = struct.unpack_from("<80I", data, 0)
    magic, version = hdr[0], hdr[1]
    if magic != 0xFAB11BAF or version != 31:
        raise ValueError(f"Expected IL2CPP v31 metadata, got magic=0x{magic:08x} version={version}")

    str_off, str_sz = hdr[6], hdr[7]
    meth_off, meth_sz = hdr[12], hdr[13]
    param_off, param_sz = hdr[22], hdr[23]
    type_off, type_sz = hdr[40], hdr[41]
    img_off, img_sz = hdr[42], hdr[43]

    def get_str(idx: int) -> str:
        if idx < 0 or idx >= str_sz:
            return ""
        p = str_off + idx
        e = data.index(b"\x00", p)
        return data[p:e].decode("utf-8", "replace")

    # Determine Il2CppTypeDefinition stride dynamically (check valid nameIndex)
    td_stride = None
    for cand in (88, 92, 96, 100, 104, 108, 112):
        if type_sz % cand == 0:
            ok = 0
            for i in range(min(30, type_sz // cand)):
                nidx, nsidx = struct.unpack_from("<II", data, type_off + i * cand)
                if nidx < str_sz and nsidx < str_sz and (nidx == 0 or data[str_off + nidx - 1] == 0):
                    ok += 1
            if ok >= 28:
                td_stride = cand
                break

    type_names = []
    if td_stride:
        n_types = type_sz // td_stride
        for i in range(n_types):
            nidx, nsidx = struct.unpack_from("<II", data, type_off + i * td_stride)
            ns = get_str(nsidx)
            nm = get_str(nidx)
            type_names.append(f"{ns}.{nm}" if ns else nm)

    # Parse Il2CppMethodDefinition (stride = 36 in v31)
    n_meth = meth_sz // 36
    icalls = []
    pinvokes = []
    unity_icalls = []
    for i in range(n_meth):
        nidx, dt, rt, rpt, ps, gc, tok, flags, iflags, slot, pcnt = struct.unpack_from(
            "<iiiiiiIHHHH", data, meth_off + i * 36
        )
        mname = get_str(nidx)
        tname = type_names[dt] if (0 <= dt < len(type_names)) else f"Type#{dt}"
        full = f"{tname}::{mname}"
        if iflags & 0x1000:
            entry = {
                "full_name": full,
                "type": tname,
                "method": mname,
                "param_count": pcnt,
                "return_type_idx": rt,
                "is_static": bool(flags & 0x0010),
                "token": f"0x{tok:08x}",
            }
            icalls.append(entry)
            if tname.startswith(("UnityEngine.", "Unity.")):
                unity_icalls.append(entry)
        if flags & 0x2000:
            pinvokes.append({"full_name": full, "param_count": pcnt, "token": f"0x{tok:08x}"})

    return {
        "metadata_version": version,
        "type_stride": td_stride,
        "type_count": len(type_names),
        "method_count": n_meth,
        "internal_call_count": len(icalls),
        "unity_internal_call_count": len(unity_icalls),
        "pinvoke_count": len(pinvokes),
        "sample_unity_icalls": unity_icalls[:40],
        "sample_pinvokes": pinvokes[:40],
    }


def parse_gameassembly(dll_path: Path) -> dict:
    pe = pefile.PE(str(dll_path), fast_load=True)
    pe.parse_data_directories(
        directories=[
            pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_EXPORT"],
            pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"],
            pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_EXCEPTION"],
        ]
    )
    base = pe.OPTIONAL_HEADER.ImageBase
    exports = {}
    for sym in pe.DIRECTORY_ENTRY_EXPORT.symbols:
        if sym.name:
            exports[sym.name.decode("utf-8", "replace")] = hex(base + sym.address)
    imports = {}
    for entry in pe.DIRECTORY_ENTRY_IMPORT:
        dll = entry.dll.decode("utf-8", "replace")
        imports[dll] = [
            imp.name.decode("utf-8", "replace") if imp.name else f"#{imp.ordinal}"
            for imp in entry.imports
        ]
    exc = pe.OPTIONAL_HEADER.DATA_DIRECTORY[3]
    return {
        "image_base": hex(base),
        "entry_point": hex(base + pe.OPTIONAL_HEADER.AddressOfEntryPoint),
        "pdata_entries": exc.Size // 12,
        "export_count": len(exports),
        "il2cpp_export_count": sum(1 for k in exports if k.startswith("il2cpp_")),
        "import_dll_count": len(imports),
        "import_func_count": sum(len(v) for v in imports.values()),
        "imports": imports,
        "il2cpp_exports": {k: v for k, v in sorted(exports.items()) if k.startswith("il2cpp_")},
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("game_dir", type=Path)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    meta = parse_metadata_v31(args.game_dir / "Schedule I_Data/il2cpp_data/Metadata/global-metadata.dat")
    ga = parse_gameassembly(args.game_dir / "GameAssembly.dll")
    out = {"metadata": meta, "gameassembly": ga}
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(out, indent=2) + "\n")
    print(
        f"Wrote {args.out}: types={meta['type_count']:,} methods={meta['method_count']:,} "
        f"icalls={meta['internal_call_count']:,} (Unity={meta['unity_internal_call_count']:,}) "
        f"pinvokes={meta['pinvoke_count']:,} | exports={ga['export_count']} (il2cpp={ga['il2cpp_export_count']}) "
        f"imports={ga['import_func_count']}/{ga['import_dll_count']} DLLs"
    )


if __name__ == "__main__":
    main()
