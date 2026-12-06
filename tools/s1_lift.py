#!/usr/bin/env python3
"""Deterministic Schedule I (GameAssembly.dll) x86-64 static lifter.

Builds on the verified SE64 x86-64 lifter and adds the tiny set of SSE2/bit
opcodes observed in Schedule I's Unity 2022.3.62f2 IL2CPP binary (punpcklqdq,
divpd, sqrtpd). Generates portable C11 translation units + exact IAT manifest
for both Linux x86-64 host execution and Android arm64-v8a NDK compilation.
"""
from __future__ import annotations

import argparse
import collections
import json
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SE64_DIR = Path(os.environ.get("SE64_DIR", str(ROOT / "third_party" / "se64")))
if str(SE64_DIR) not in sys.path:
    sys.path.insert(0, str(SE64_DIR))

from capstone import x86  # noqa: E402
from pe64 import Image  # noqa: E402
from lift import Function, EXTENSION_HEADERS, Unsupported  # noqa: E402


class S1Function(Function):
    """Extends SE64 Function with opcodes used in Schedule I GameAssembly.dll."""

    def statement(self, ins):
        n = ins.mnemonic
        ops = ins.operands
        locked = 0xF0 in ins.prefix
        base_n = n.removeprefix("lock ") if locked else n
        # fnstcw m16 (used in MSVC _setjmp -> default x87 CW 0x027f)
        if n in ("fnstcw", "fstcw") and len(ops) == 1 and ops[0].type == x86.X86_OP_MEM:
            return f"se_store(c,{self.addr(ins, ops[0])},UINT64_C(0x027f),2);"
        # LOCK CMPXCHG16B m128 (BoehmGC / IL2CPP lock-free queues)
        if base_n == "cmpxchg16b" and len(ops) == 1 and ops[0].type == x86.X86_OP_MEM:
            ea = self.addr(ins, ops[0])
            return (
                f"{{uint64_t ea={ea};if(ea&15)return c->error=SE_ALIGNMENT;"
                f"uint64_t lo=se_load(c,ea,8),hi=se_load(c,ea+8,8);if(c->error)return c->error;"
                f"if(lo==c->r[0]&&hi==c->r[2]){{se_store(c,ea,c->r[3],8);se_store(c,ea+8,c->r[1],8);"
                f"if(c->error)return c->error;c->flags|=ZF;}}"
                f"else{{c->r[0]=lo;c->r[2]=hi;c->flags&=~(uint64_t)ZF;}}"
                f"c->defined_flags|=ZF;}}"
            )
        # BMI2 SHLX / SHRX r32/64, r/m32/64, r32/64 (flags unaffected)
        if n in ("shlx", "shrx") and len(ops) == 3 and ops[0].type == x86.X86_OP_REG and ops[0].size in (4, 8):
            bits = ops[0].size * 8
            mask = "UINT32_MAX" if bits == 32 else "UINT64_MAX"
            op = "<<" if n == "shlx" else ">>"
            return (
                f"a={self.value(ins, ops[1])}&{mask};b={self.value(ins, ops[2])}&{bits-1};"
                f"t=(a{op}b)&{mask};"
                + self.put(ins, ops[0], "t")
            )
        # LOCK ADD/SUB/OR/AND/XOR/INC/DEC on memory (UCRT/IL2CPP/BoehmGC)
        if locked and base_n in ("add", "sub", "or", "and", "xor", "inc", "dec") and ops and ops[0].type == x86.X86_OP_MEM and ops[0].size in (1, 2, 4, 8):
            sz = ops[0].size
            bits = sz * 8
            ea = self.addr(ins, ops[0])
            if base_n in ("add", "sub"):
                rhs = self.value(ins, ops[1])
                op_fn = "se_add" if base_n == "add" else "se_sub"
                return (
                    f"{{uint64_t ea={ea};a=se_load(c,ea,{sz});b={rhs};if(c->error)return c->error;"
                    f"t={op_fn}(c,a,b,{bits});se_store(c,ea,t,{sz});}}"
                )
            if base_n in ("or", "and", "xor"):
                rhs = self.value(ins, ops[1])
                op = {"or": "|", "and": "&", "xor": "^"}[base_n]
                return (
                    f"{{uint64_t ea={ea};a=se_load(c,ea,{sz});b={rhs};if(c->error)return c->error;"
                    f"t=se_logic(c,a{op}b,{bits});se_store(c,ea,t,{sz});}}"
                )
            op_fn = "se_add" if base_n == "inc" else "se_sub"
            return (
                f"{{uint64_t ea={ea};a=se_load(c,ea,{sz});if(c->error)return c->error;"
                f"uint64_t cf=c->flags&CF;t={op_fn}(c,a,1,{bits});"
                f"c->flags=(c->flags&~(uint64_t)CF)|cf;se_store(c,ea,t,{sz});}}"
            )
        # LOCK BTS / BTR on memory
        if locked and base_n in ("bts", "btr") and len(ops) == 2 and ops[0].type == x86.X86_OP_MEM and ops[0].size in (4, 8):
            sz = ops[0].size
            bits = sz * 8
            if ops[1].type == x86.X86_OP_IMM:
                bit_expr = f"(uint64_t)({ops[1].imm & (bits - 1)})"
                addr_expr = self.addr(ins, ops[0])
            else:
                bit_expr = f"(uint64_t)(se_sext({self.value(ins, ops[1])},{ops[1].size*8}))"
                addr_expr = f"({self.addr(ins, ops[0])} + (uint64_t)(((int64_t){bit_expr} >> {5 if sz==4 else 6}) * {sz}))"
            mod = f"se_store(c,ea,a | (UINT64_C(1)<<bi),{sz});" if base_n == "bts" else f"se_store(c,ea,a & ~(UINT64_C(1)<<bi),{sz});"
            return (
                f"{{uint64_t bidx={bit_expr};uint64_t ea={addr_expr};unsigned bi=(unsigned)(bidx&{bits-1});"
                f"a=se_load(c,ea,{sz});if(c->error)return c->error;"
                f"c->flags=(c->flags&~(uint64_t)CF)|((a>>bi)&1);"
                f"c->defined_flags=(c->defined_flags&~(uint64_t)(OF|SF|AF|PF))|CF;{mod}}}"
            )
        # REP MOVS / REP STOS
        if n in ("rep movsb", "rep movsw", "rep movsd", "rep movsq"):
            sz = {"rep movsb": 1, "rep movsw": 2, "rep movsd": 4, "rep movsq": 8}[n]
            return (
                f"{{int64_t step=(c->flags&1024)?-{sz}:{sz};"
                f"while(c->r[1]){{t=se_load(c,c->r[6],{sz});if(c->error)return c->error;"
                f"se_store(c,c->r[7],t,{sz});if(c->error)return c->error;"
                f"c->r[6]+=(uint64_t)step;c->r[7]+=(uint64_t)step;c->r[1]--;}}}}"
            )
        if n in ("rep stosb", "rep stosw", "rep stosd", "rep stosq"):
            sz = {"rep stosb": 1, "rep stosw": 2, "rep stosd": 4, "rep stosq": 8}[n]
            return (
                f"{{int64_t step=(c->flags&1024)?-{sz}:{sz};uint64_t val=c->r[0];"
                f"while(c->r[1]){{se_store(c,c->r[7],val,{sz});if(c->error)return c->error;"
                f"c->r[7]+=(uint64_t)step;c->r[1]--;}}}}"
            )
        # lzcnt r32/r64, r/m32/64
        if n == "lzcnt" and len(ops) == 2 and ops[0].type == x86.X86_OP_REG and ops[0].size in (4, 8):
            bits = ops[0].size * 8
            if bits == 32:
                return (
                    f"a={self.value(ins, ops[1])}&UINT32_MAX;"
                    f"t=a?(uint64_t)__builtin_clz((uint32_t)a):32;"
                    f"c->flags=(c->flags&~(uint64_t)(CF|ZF))|((a==0)?CF:0)|((t==0)?ZF:0);"
                    f"c->defined_flags=(c->defined_flags&~(uint64_t)(OF|SF|AF|PF))|CF|ZF;"
                    + self.put(ins, ops[0], "t")
                )
            return (
                f"a={self.value(ins, ops[1])};"
                f"t=a?(uint64_t)__builtin_clzll(a):64;"
                f"c->flags=(c->flags&~(uint64_t)(CF|ZF))|((a==0)?CF:0)|((t==0)?ZF:0);"
                f"c->defined_flags=(c->defined_flags&~(uint64_t)(OF|SF|AF|PF))|CF|ZF;"
                + self.put(ins, ops[0], "t")
            )
        # pcmpeqq xmm, xmm/m128 (SSE4.1)
        if n == "pcmpeqq" and len(ops) == 2 and ops[0].type == x86.X86_OP_REG:
            dst = self.xmm(ins, ops[0])
            if dst:
                return (
                    self.vector_read(ins, ops[1], "vb")
                    + f"for(unsigned j=0;j<2;++j){{uint64_t da=se_lane({dst},j,8),db=se_lane(vb,j,8);"
                    + f"se_setlane({dst},j,8,(da==db)?UINT64_MAX:0);}}"
                )
        # tzcnt r32/r64, r/m32/64 (BMI1, used in IL2CPP/BoehmGC bitscans)
        if n == "tzcnt" and len(ops) == 2 and ops[0].type == x86.X86_OP_REG and ops[0].size in (4, 8):
            bits = ops[0].size * 8
            mask = "UINT32_MAX" if bits == 32 else "UINT64_MAX"
            return (
                f"a={self.value(ins, ops[1])}&{mask};"
                f"t=a?(uint64_t)__builtin_ctzll(a):{bits};"
                f"c->flags=(c->flags&~(uint64_t)(CF|ZF))|((a==0)?CF:0)|((t==0)?ZF:0);"
                f"c->defined_flags=(c->defined_flags&~(uint64_t)(OF|SF|AF|PF))|CF|ZF;"
                + self.put(ins, ops[0], "t")
            )
        # pminud / pmaxud xmm, xmm/m128 (SSE4.1)
        if n in ("pminud", "pmaxud") and len(ops) == 2 and ops[0].type == x86.X86_OP_REG:
            dst = self.xmm(ins, ops[0])
            if dst:
                cmp = "<" if n == "pminud" else ">"
                return (
                    self.vector_read(ins, ops[1], "vb")
                    + f"for(unsigned j=0;j<4;++j){{uint32_t da=(uint32_t)se_lane({dst},j,4),db=(uint32_t)se_lane(vb,j,4);"
                    + f"se_setlane({dst},j,4,(da{cmp}db)?da:db);}}"
                )
        # AVX/VEX instructions in CPUID-gated fast paths: emit explicit SE_TRAP
        # (runtime CPUID reports no AVX, so original SSE2 fallback path executes;
        # any unexpected AVX execution fails loudly with SE_TRAP)
        if n.startswith("v") and n not in ("verr", "verw"):
            return "return c->error=SE_TRAP;"
        # pmovmskb r32/r64, xmm
        if n == "pmovmskb" and len(ops) == 2 and ops[0].type == x86.X86_OP_REG:
            src = self.xmm(ins, ops[1])
            if src:
                return (
                    f"{{uint64_t m=0;for(unsigned j=0;j<16;++j)m|=((uint64_t)({src}[j]>>7))<<j;"
                    + self.put(ins, ops[0], "m")
                    + "}"
                )
        # pmovzxdq xmm, xmm/m64
        if n == "pmovzxdq" and len(ops) == 2 and ops[0].type == x86.X86_OP_REG:
            dst = self.xmm(ins, ops[0])
            if dst:
                src = self.xmm(ins, ops[1])
                read = (
                    f"memcpy(vb,{src},8);"
                    if src
                    else f"se_vload(c,{self.addr(ins, ops[1])},vb,8);if(c->error)return c->error;"
                )
                return (
                    read
                    + f"{{uint32_t d0,d1;memcpy(&d0,vb,4);memcpy(&d1,vb+4,4);"
                    + f"uint64_t q0=d0,q1=d1;memcpy({dst},&q0,8);memcpy({dst}+8,&q1,8);}}"
                )
        # punpcklqdq xmm, xmm/m128 -> identical bit behavior to unpcklpd
        if n == "punpcklqdq" and len(ops) == 2 and ops[0].type == x86.X86_OP_REG:
            dst = self.xmm(ins, ops[0])
            if dst:
                align = (
                    f"if(({self.addr(ins, ops[1])})&15)return c->error=SE_ALIGNMENT;"
                    if ops[1].type == x86.X86_OP_MEM
                    else ""
                )
                return (
                    align
                    + f"memcpy(va,{dst},16);"
                    + self.vector_read(ins, ops[1], "vb")
                    + f"memcpy({dst},va,8);memcpy({dst}+8,vb,8);"
                )
        # divpd xmm, xmm/m128 -> 2-lane SE_FP_DIV64
        if n == "divpd" and len(ops) == 2 and ops[0].type == x86.X86_OP_REG:
            dst = self.xmm(ins, ops[0])
            if dst:
                align = (
                    f"if(({self.addr(ins, ops[1])})&15)return c->error=SE_ALIGNMENT;"
                    if ops[1].type == x86.X86_OP_MEM
                    else ""
                )
                return (
                    align
                    + f"memcpy(va,{dst},16);"
                    + self.vector_read(ins, ops[1], "vb", 16)
                    + f"{{uint32_t m=c->mxcsr;for(unsigned j=0;j<2;++j){{"
                    + f"a=se_lane(va,j,8);b=se_lane(vb,j,8);"
                    + f"if(se_fp_scalar(c,SE_FP_DIV64,a,b,&t)){{c->mxcsr=m;return c->error;}}"
                    + f"se_setlane(va,j,8,t);}}}}memcpy({dst},va,16);"
                )
        # sqrtpd xmm, xmm/m128 -> 2-lane s1_fp_sqrt64
        if n == "sqrtpd" and len(ops) == 2 and ops[0].type == x86.X86_OP_REG:
            dst = self.xmm(ins, ops[0])
            if dst:
                align = (
                    f"if(({self.addr(ins, ops[1])})&15)return c->error=SE_ALIGNMENT;"
                    if ops[1].type == x86.X86_OP_MEM
                    else ""
                )
                return (
                    align
                    + self.vector_read(ins, ops[1], "vb", 16)
                    + f"{{uint32_t m=c->mxcsr;for(unsigned j=0;j<2;++j){{"
                    + f"a=se_lane(vb,j,8);"
                    + f"if(s1_fp_sqrt64(c,a,&t)){{c->mxcsr=m;return c->error;}}"
                    + f"se_setlane(va,j,8,t);}}}}memcpy({dst},va,16);"
                )
        # sqrtsd xmm, xmm/m64 -> scalar s1_fp_sqrt64
        if n == "sqrtsd" and len(ops) == 2 and ops[0].type == x86.X86_OP_REG:
            dst = self.xmm(ins, ops[0])
            if dst:
                src = self.xmm(ins, ops[1])
                if src:
                    right = f"se_lane({src},0,8)"
                elif ops[1].type == x86.X86_OP_MEM and ops[1].size == 8:
                    right = f"se_load(c,{self.addr(ins, ops[1])},8)"
                else:
                    raise Unsupported("sqrtsd source")
                return f"a={right};if(s1_fp_sqrt64(c,a,&t))return c->error;se_setlane({dst},0,8,t);"
        # bt/btr/bts/btc with register operand (16/32/64-bit, e.g. Unity.InputSystem bitsets)
        if n in ("bt", "btr", "bts", "btc") and len(ops) == 2 and ops[0].type == x86.X86_OP_REG and ops[0].size in (2, 4, 8):
            bits = ops[0].size * 8
            mask = {16: "UINT16_MAX", 32: "UINT32_MAX", 64: "UINT64_MAX"}[bits]
            bexpr = f"(unsigned)(({self.value(ins, ops[1])})&{bits-1})"
            mod = ""
            if n == "btr":
                mod = f"t=(a & ~(UINT64_C(1)<<bi))&{mask};" + self.put(ins, ops[0], "t")
            elif n == "bts":
                mod = f"t=(a | (UINT64_C(1)<<bi))&{mask};" + self.put(ins, ops[0], "t")
            elif n == "btc":
                mod = f"t=(a ^ (UINT64_C(1)<<bi))&{mask};" + self.put(ins, ops[0], "t")
            return (
                f"{{unsigned bi={bexpr};a={self.value(ins, ops[0])}&{mask};"
                f"c->flags=(c->flags&~(uint64_t)CF)|((a>>bi)&1);"
                f"c->defined_flags=(c->defined_flags&~(uint64_t)(OF|SF|AF|PF))|CF;{mod}}}"
            )
        # btr/bts/bt with memory operand (used in BoehmGC / IL2CPP bitmaps)
        if n in ("bt", "btr", "bts") and len(ops) == 2 and ops[0].type == x86.X86_OP_MEM:
            sz = ops[0].size
            if sz in (4, 8):
                bits = sz * 8
                if ops[1].type == x86.X86_OP_IMM:
                    bit_expr = f"(uint64_t)({ops[1].imm & (bits - 1)})"
                    addr_expr = self.addr(ins, ops[0])
                else:
                    # Signed bit offset can span adjacent words
                    bit_expr = f"(uint64_t)(se_sext({self.value(ins, ops[1])},{ops[1].size*8}))"
                    addr_expr = f"({self.addr(ins, ops[0])} + (uint64_t)(((int64_t){bit_expr} >> {5 if sz==4 else 6}) * {sz}))"
                mod = ""
                if n == "btr":
                    mod = f"se_store(c,ea,a & ~(UINT64_C(1)<<bi),{sz});"
                elif n == "bts":
                    mod = f"se_store(c,ea,a | (UINT64_C(1)<<bi),{sz});"
                return (
                    f"{{uint64_t bidx={bit_expr};uint64_t ea={addr_expr};unsigned bi=(unsigned)(bidx&{bits-1});"
                    f"a=se_load(c,ea,{sz});if(c->error)return c->error;"
                    f"c->flags=(c->flags&~(uint64_t)CF)|((a>>bi)&1);"
                    f"c->defined_flags=(c->defined_flags&~(uint64_t)(OF|SF|AF|PF))|CF;{mod}}}"
                )
        return super().statement(ins)


def discover_switch_targets(img: Image, fn: S1Function, func_lo: int, func_hi: int) -> dict[int, list[int]]:
    """Auto-recover MSVC x64 RVA switch jump tables inside [func_lo, func_hi)."""
    import struct
    found: dict[int, list[int]] = {}
    pcs = sorted(fn.instructions.keys())
    for idx, pc in enumerate(pcs):
        ins = fn.instructions[pc]
        if ins.mnemonic == "jmp" and len(ins.operands) == 1 and ins.operands[0].type == x86.X86_OP_REG:
            # Look back up to 6 instructions for `mov reg32, dword ptr [base + idx*4 + table_rva]`
            for back in range(1, min(8, idx + 1)):
                prev = fn.instructions[pcs[idx - back]]
                if prev.mnemonic in ("mov", "movsxd") and len(prev.operands) == 2 and prev.operands[1].type == x86.X86_OP_MEM:
                    mem = prev.operands[1].mem
                    if mem.scale == 4 and mem.disp > 0x1000:
                        tbl_off = mem.disp
                        tbl_va = img.base + tbl_off
                        hi_bound = min(func_hi, tbl_va) if tbl_va > func_lo else func_hi
                        targets = []
                        for k in range(256):
                            if tbl_off + (k + 1) * 4 > len(img.data):
                                break
                            rva = struct.unpack_from("<I", img.data, tbl_off + k * 4)[0]
                            tgt = img.base + rva
                            if func_lo < tgt < hi_bound:
                                targets.append(tgt)
                            else:
                                break
                        if targets:
                            found[pc] = sorted(set(targets))
                            break
    return found


def lift_closure(
    dll_path: Path,
    roots: list[int],
    out_dir: Path,
    max_funcs: int = 2500,
    chunk_size: int = 200,
) -> dict:
    img = Image(dll_path)
    out_dir.mkdir(parents=True, exist_ok=True)
    # Build pdata end lookup so function bounds stay clean
    pdata_ends = {lo: hi for lo, hi, _ in img.unwind_ranges()}
    flat_imports = []
    for d in img.imports():
        for s in d["symbols"]:
            flat_imports.append((int(s["iat"], 16), d["dll"], s["name"]))
    iat_addrs = {addr for addr, _, _ in flat_imports}

    # Also harvest MSVC CRT initializer tables (__xi_a..__xi_z, __xc_a..__xc_z) & CFG dispatch
    import struct
    rdata = next((s for s in img.pe.sections if s.Name.startswith(b".rdata")), None)
    if rdata is not None:
        rb = img.data[rdata.VirtualAddress : rdata.VirtualAddress + rdata.Misc_VirtualSize]
        # Scan contiguous pointer table around _guard_dispatch_icall_nop (0x180416480) & CRT tables
        for tbl_start, tbl_end in [(0x182e5c798, 0x182e5cb40), (0x182e5c5a0, 0x182e5c798)]:
            off0 = tbl_start - (img.base + rdata.VirtualAddress)
            off1 = tbl_end - (img.base + rdata.VirtualAddress)
            if 0 <= off0 < off1 <= len(rb):
                for o in range(off0, off1, 8):
                    v = struct.unpack_from("<Q", rb, o)[0]
                    if img.base + 0x1000 <= v < img.base + 0x3000000 and v not in iat_addrs:
                        roots.append(v)
    # Also include ALL .pdata functions AND all .rdata/.data leaf pointers in the
    # libil2cpp + BoehmGC + CRT/UCRT runtime range (0x180310000..0x18041bcbc)
    for lo, hi, _ in img.unwind_ranges():
        if 0x180310000 <= lo < 0x18041bcbc and lo not in iat_addrs:
            roots.append(lo)
    for sec in img.pe.sections:
        if sec.Name.startswith((b".rdata", b".data")):
            sb = img.data[sec.VirtualAddress : sec.VirtualAddress + sec.Misc_VirtualSize]
            for o in range(0, len(sb) - 7, 8):
                v = struct.unpack_from("<Q", sb, o)[0]
                if 0x180310000 <= v < 0x18041bcbc and v not in iat_addrs:
                    roots.append(v)
    roots.extend([0x180416480, 0x1804032bc, 0x18014ddd0, 0x180317bd0, 0x1803b2530])

    seen: set[int] = set()
    lifted: dict[int, S1Function] = {}
    failed: dict[int, str] = {}
    q = collections.deque(roots)

    while q and len(seen) < max_funcs:
        addr = q.popleft()
        if addr in seen or addr in iat_addrs:
            continue
        if not (img.base <= addr < img.base + len(img.data)):
            continue
        seen.add(addr)
        try:
            fn = S1Function(
                img,
                addr,
                end=None,
                max_instructions=65536,
                max_span=0x10000,
                allow_calls=True,
                allow_indirect_calls=True,
                allow_tail=True,
            )
            # If the function contains an MSVC switch jump table, recover all cases and re-lift
            func_hi = max(pdata_ends.get(addr, addr + 0x4000), max(fn.instructions.keys(), default=addr) + 0x4000)
            sw = discover_switch_targets(img, fn, addr, func_hi)
            if sw:
                try:
                    fn = S1Function(
                        img,
                        addr,
                        end=None,
                        max_instructions=65536,
                        max_span=262144,
                        allow_calls=True,
                        allow_indirect_calls=True,
                        allow_tail=True,
                        local_indirect_targets=sw,
                    )
                except Exception:
                    pass
            lifted[addr] = fn
            for callee in sorted(fn.calls):
                if callee not in seen:
                    q.append(callee)
            for tail in sorted(getattr(fn, "tails", ())):
                if tail not in seen:
                    q.append(tail)
            # Harvest RIP-relative LEA code pointers into runtime range (catches leaf callbacks like 0x1803b2b00)
            for ins in fn.instructions.values():
                if ins.mnemonic == "lea" and len(ins.operands) == 2 and ins.operands[1].type == x86.X86_OP_MEM:
                    if ins.operands[1].mem.base == x86.X86_REG_RIP:
                        tgt = ins.address + ins.size + ins.operands[1].mem.disp
                        if 0x180310000 <= tgt < 0x18041bcbc and (tgt & 0xF) == 0 and tgt not in seen:
                            q.append(tgt)
        except Exception as exc:
            failed[addr] = str(exc)[:120]

    # Emit chunked C files for fast parallel compilation
    addrs = sorted(lifted.keys())
    chunks = []
    for ci in range(0, len(addrs), chunk_size):
        sub = addrs[ci : ci + chunk_size]
        bodies = "\n\n".join(lifted[a].emit() for a in sub) + "\n"
        # Promote `static int se_f_` -> `int se_f_` so dispatch unit can reference them
        bodies = bodies.replace("static int se_f_", "int se_f_")
        headers = sorted(
            h for h, markers in EXTENSION_HEADERS.items() if any(m in bodies for m in markers)
        )
        src = (
            '#include "s1_runtime.h"\n'
            + "".join(f'#include "{h}"\n' for h in headers)
            + "\n"
            + bodies
        )
        cname = f"s1_chunk_{ci // chunk_size:03d}.c"
        (out_dir / cname).write_text(src)
        chunks.append(cname)

    # Emit dispatch table + import table
    decls = "\n".join(f"extern int se_f_{a:x}(SeCpu *c);" for a in addrs)
    cases = "\n".join(
        f"    case UINT64_C(0x{a:x}): return se_f_{a:x}(c);" for a in addrs
    )
    imp_entries = []
    for iat_addr, dll, sym in flat_imports:
        dll_esc = dll.replace('"', '\\"')
        sym_esc = str(sym).replace('"', '\\"')
        imp_entries.append(f'    {{UINT64_C(0x{iat_addr:x}), "{dll_esc}", "{sym_esc}"}},')

    dispatch_c = f"""#include "s1_runtime.h"

{decls}

const S1ImportEntry s1_imports[] = {{
{chr(10).join(imp_entries)}
    {{0, NULL, NULL}}
}};
const size_t s1_import_count = {len(imp_entries)};

int s1_dispatch_lifted(SeCpu *c, uint64_t target) {{
    switch (target) {{
{cases}
    default:
        return s1_dispatch_untranslated(c, target);
    }}
}}
"""
    (out_dir / "s1_dispatch.c").write_text(dispatch_c)

    manifest = {
        "input_sha256": img.sha256,
        "image_base": hex(img.base),
        "entry_point": hex(img.entry),
        "roots_count": len(roots),
        "visited_count": len(seen),
        "lifted_count": len(lifted),
        "failed_count": len(failed),
        "queue_remaining": len(q),
        "chunks": chunks,
        "failed_summary": dict(
            collections.Counter(v.split(" at ")[0][:65] for v in failed.values()).most_common(15)
        ),
        "sample_failed": {hex(k): v for k, v in list(failed.items())[:20]},
    }
    (out_dir / "lift_manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    return manifest


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dll", type=Path)
    ap.add_argument("--surface", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--max-funcs", type=int, default=2500)
    ap.add_argument("--boot-only", action="store_true")
    args = ap.parse_args()

    surf = json.loads(args.surface.read_text())
    ga = surf["gameassembly"]
    roots = [int(ga["entry_point"], 16)]
    if args.boot_only:
        for k in (
            "il2cpp_set_data_dir",
            "il2cpp_set_config_dir",
            "il2cpp_set_temp_dir",
            "il2cpp_set_commandline_arguments",
            "il2cpp_init",
            "il2cpp_init_utf16",
            "il2cpp_shutdown",
            "il2cpp_add_internal_call",
            "il2cpp_resolve_icall",
            "il2cpp_domain_get",
            "il2cpp_domain_get_assemblies",
            "il2cpp_assembly_get_image",
            "il2cpp_image_get_name",
            "il2cpp_set_memory_callbacks",
            "il2cpp_set_find_plugin_callback",
            "il2cpp_register_log_callback",
        ):
            if k in ga["il2cpp_exports"]:
                roots.append(int(ga["il2cpp_exports"][k], 16))
    else:
        roots.extend(int(v, 16) for v in ga["il2cpp_exports"].values())

    m = lift_closure(args.dll, roots, args.out, max_funcs=args.max_funcs)
    print(json.dumps(m, indent=2))


if __name__ == "__main__":
    main()
