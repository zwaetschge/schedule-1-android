#!/usr/bin/env python3
"""Extract exact Win64 x86-64 <-> ARM64 AAPCS64 signatures for all Schedule I InternalCalls.

Parses IL2CPP v31 global-metadata.dat + GameAssembly.dll Il2CppMetadataRegistration.types
to emit exact parameter/return register classes (VOID, INT64, F32, F64, STRUCT_BYREF)
for all 2,917 InternalCalls (including all 2,287 UnityEngine/Unity iCalls).
"""
from __future__ import annotations

import argparse
import json
import struct
from pathlib import Path
import pefile

# Il2CppTypeEnum values (ECMA-335 / Unity IL2CPP)
IL2CPP_TYPE_VOID = 0x01
IL2CPP_TYPE_BOOLEAN = 0x02
IL2CPP_TYPE_CHAR = 0x03
IL2CPP_TYPE_I1 = 0x04
IL2CPP_TYPE_U1 = 0x05
IL2CPP_TYPE_I2 = 0x06
IL2CPP_TYPE_U2 = 0x07
IL2CPP_TYPE_I4 = 0x08
IL2CPP_TYPE_U4 = 0x09
IL2CPP_TYPE_I8 = 0x0A
IL2CPP_TYPE_U8 = 0x0B
IL2CPP_TYPE_R4 = 0x0C
IL2CPP_TYPE_R8 = 0x0D
IL2CPP_TYPE_STRING = 0x0E
IL2CPP_TYPE_PTR = 0x0F
IL2CPP_TYPE_BYREF = 0x10
IL2CPP_TYPE_VALUETYPE = 0x11
IL2CPP_TYPE_CLASS = 0x12
IL2CPP_TYPE_VAR = 0x13
IL2CPP_TYPE_ARRAY = 0x14
IL2CPP_TYPE_GENERICINST = 0x15
IL2CPP_TYPE_TYPEDBYREF = 0x16
IL2CPP_TYPE_I = 0x18
IL2CPP_TYPE_U = 0x19
IL2CPP_TYPE_FNPTR = 0x1B
IL2CPP_TYPE_OBJECT = 0x1C
IL2CPP_TYPE_SZARRAY = 0x1D
IL2CPP_TYPE_MVAR = 0x1E

META_REG_VA = 0x183443120


def abi_class(type_enum: int, byref: bool, val_size: int) -> str:
    if byref:
        return "P"  # pointer in GPR
    if type_enum == IL2CPP_TYPE_VOID:
        return "V"
    if type_enum == IL2CPP_TYPE_R4:
        return "F"  # float32 (XMM on Win64, S-reg on ARM64)
    if type_enum == IL2CPP_TYPE_R8:
        return "D"  # float64 (XMM on Win64, D-reg on ARM64)
    if type_enum == IL2CPP_TYPE_VALUETYPE:
        if val_size <= 8:
            return "I"  # <= 8B struct/enum fits in GPR on both Win64 & ARM64
        return f"S{val_size}"  # >8B struct (Win64 passes by hidden ptr; ARM64 HFA or indirect)
    return "I"  # integer / pointer / object ref / string / array


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("game_dir", type=Path)
    ap.add_argument("--out-json", type=Path, required=True)
    ap.add_argument("--out-c", type=Path, required=True)
    args = ap.parse_args()

    meta_bytes = (args.game_dir / "Schedule I_Data/il2cpp_data/Metadata/global-metadata.dat").read_bytes()
    pe = pefile.PE(str(args.game_dir / "GameAssembly.dll"), fast_load=True)
    base = pe.OPTIONAL_HEADER.ImageBase

    def rd64(va: int) -> int:
        return struct.unpack("<Q", pe.get_data(va - base, 8))[0]

    def rd32(va: int) -> int:
        return struct.unpack("<I", pe.get_data(va - base, 4))[0]

    types_cnt = rd32(META_REG_VA + 0x30)
    types_arr = rd64(META_REG_VA + 0x38)
    td_sizes_cnt = rd32(META_REG_VA + 0x60)
    td_sizes_arr = rd64(META_REG_VA + 0x68)

    # Read Il2CppTypeDefinitionSizes[i] -> {uint32_t instance_size; int32_t native_size; ...}
    td_inst_size: list[int] = []
    td_ptr_table = pe.get_data(td_sizes_arr - base, td_sizes_cnt * 8)
    for i in range(td_sizes_cnt):
        p = struct.unpack_from("<Q", td_ptr_table, i * 8)[0]
        if p:
            inst_sz, nat_sz = struct.unpack("<Ii", pe.get_data(p - base, 8))
            # ValueType instance_size includes 16-byte Il2CppObject header!
            td_inst_size.append(max(0, inst_sz - 16))
        else:
            td_inst_size.append(8)

    # Read Il2CppType table: struct Il2CppType { union { void* dummy; TypeDefinitionIndex klassIndex; ... } data; uint32_t attrs:16, type:8, num_mods:5, byref:1, pinned:1, valuetype:1; }
    type_ptrs = pe.get_data(types_arr - base, types_cnt * 8)
    type_cache: dict[int, tuple[int, bool, int]] = {}

    def get_il2cpp_type(idx: int) -> tuple[int, bool, int]:
        if idx in type_cache:
            return type_cache[idx]
        if idx < 0 or idx >= types_cnt:
            return (IL2CPP_TYPE_I8, False, 8)
        p = struct.unpack_from("<Q", type_ptrs, idx * 8)[0]
        raw = pe.get_data(p - base, 16)
        data_u64, bits = struct.unpack_from("<QI", raw, 0)
        t_enum = (bits >> 16) & 0xFF
        byref = bool((bits >> 29) & 1)
        val_sz = 8
        if t_enum == IL2CPP_TYPE_VALUETYPE:
            td_idx = data_u64 & 0xFFFFFFFF
            if td_idx < len(td_inst_size):
                val_sz = td_inst_size[td_idx]
        res = (t_enum, byref, val_sz)
        type_cache[idx] = res
        return res

    # Parse global-metadata.dat v31
    hdr = struct.unpack_from("<80I", meta_bytes, 0)
    str_off, str_sz = hdr[6], hdr[7]
    meth_off, meth_sz = hdr[12], hdr[13]
    param_off, param_sz = hdr[22], hdr[23]
    type_off, type_sz = hdr[40], hdr[41]

    def get_str(idx: int) -> str:
        if idx < 0 or idx >= str_sz:
            return ""
        p = str_off + idx
        e = meta_bytes.index(b"\x00", p)
        return meta_bytes[p:e].decode("utf-8", "replace")

    # Il2CppTypeDefinition stride = 88 in v31 (verified in il2cpp_meta.py)
    td_stride = 88
    n_types = type_sz // td_stride
    type_names = []
    for i in range(n_types):
        nidx, nsidx = struct.unpack_from("<II", meta_bytes, type_off + i * td_stride)
        ns, nm = get_str(nsidx), get_str(nidx)
        type_names.append(f"{ns}.{nm}" if ns else nm)

    # Il2CppParameterDefinition stride = 12 bytes (nameIndex, token, typeIndex)
    param_stride = 12
    n_meth = meth_sz // 36

    icall_sigs = []
    sig_hist: dict[str, int] = {}
    for i in range(n_meth):
        nidx, dt, rt, rpt, ps, gc, tok, flags, iflags, slot, pcnt = struct.unpack_from(
            "<iiiiiiIHHHH", meta_bytes, meth_off + i * 36
        )
        if not (iflags & 0x1000):
            continue
        mname = get_str(nidx)
        tname = type_names[dt] if (0 <= dt < len(type_names)) else f"Type#{dt}"
        is_static = bool(flags & 0x0010)
        ret_t = abi_class(*get_il2cpp_type(rt))
        pclasses = []
        if not is_static:
            pclasses.append("I")  # implicit `this` pointer
        for k in range(pcnt):
            _, _, ptype_idx = struct.unpack_from("<iIi", meta_bytes, param_off + (ps + k) * param_stride)
            pclasses.append(abi_class(*get_il2cpp_type(ptype_idx)))
        sig = f"{ret_t}({','.join(pclasses)})"
        sig_hist[sig] = sig_hist.get(sig, 0) + 1
        icall_sigs.append({
            "name": f"{tname}::{mname}",
            "ret": ret_t,
            "params": pclasses,
            "sig": sig,
            "is_unity": tname.startswith(("UnityEngine.", "Unity.")),
        })

    # Compute summary: how many iCalls are pure GPR/pointer/float/double vs >8B struct
    simple_cnt = sum(1 for x in icall_sigs if "S" not in x["sig"])
    struct_cnt = len(icall_sigs) - simple_cnt
    summary = {
        "total_icalls": len(icall_sigs),
        "unity_icalls": sum(1 for x in icall_sigs if x["is_unity"]),
        "pure_scalar_icalls": simple_cnt,
        "large_struct_icalls": struct_cnt,
        "top_signatures": sorted(sig_hist.items(), key=lambda kv: -kv[1])[:30],
    }
    args.out_json.parent.mkdir(parents=True, exist_ok=True)
    args.out_json.write_text(json.dumps({"summary": summary, "icalls": icall_sigs}, indent=2) + "\n")

    # Emit compact C table of iCall ABI signatures for runtime marshaling
    rows = []
    for x in icall_sigs:
        # Compact code: first char ret ('V','I','F','D','S'), remaining chars params
        def code(c: str) -> str:
            return c[0] if c else "I"
        compact = code(x["ret"]) + "".join(code(p) for p in x["params"])
        nm = x["name"].replace("\\", "\\\\").replace('"', '\\"')
        rows.append(f'    {{"{nm}", "{compact}"}},')

    c_src = f"""/* Auto-generated Schedule I InternalCall Win64 <-> ARM64 ABI signature table. */
#include <stddef.h>

typedef struct {{
    const char *name;
    const char *sig; /* [0]=ret ('V','I','F','D','S'), [1..]=params ('I','P','F','D','S') */
}} S1ICallSig;

const S1ICallSig s1_icall_sigs[] = {{
{chr(10).join(rows)}
    {{NULL, NULL}}
}};
const size_t s1_icall_sig_count = {len(rows)};
"""
    args.out_c.parent.mkdir(parents=True, exist_ok=True)
    args.out_c.write_text(c_src)
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
