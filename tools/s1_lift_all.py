#!/usr/bin/env python3
"""Parallel multi-core AOT lifter for Schedule I GameAssembly.dll.

Lifts either specific managed assemblies (by Il2CppCodeGenModule name) or the entire
211,950-function .pdata surface of GameAssembly.dll across all CPU cores into clean
chunked C11 translation units + sorted binary-search dispatch table (O(log N) lookup).
"""
from __future__ import annotations

import argparse
import collections
import json
import multiprocessing as mp
import os
import struct
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from s1_lift import S1Function, discover_switch_targets, Image, EXTENSION_HEADERS  # noqa: E402

CODE_REG_VA = 0x182F141C0

# Per-worker globals (populated once per process via initializer)
_G_IMG: Image | None = None
_G_PDATA_ENDS: dict[int, int] = {}
_G_IAT_ADDRS: set[int] = set()


def _init_worker(dll_path: str):
    global _G_IMG, _G_PDATA_ENDS, _G_IAT_ADDRS
    _G_IMG = Image(Path(dll_path))
    _G_PDATA_ENDS = {lo: hi for lo, hi, _ in _G_IMG.unwind_ranges()}
    _G_IAT_ADDRS = {
        int(s["iat"], 16)
        for d in _G_IMG.imports()
        for s in d["symbols"]
    }


def _lift_chunk(args: tuple[int, list[int], str]) -> dict:
    chunk_idx, addrs, out_dir_str = args
    out_dir = Path(out_dir_str)
    img = _G_IMG
    assert img is not None

    lifted_addrs: list[int] = []
    bodies: list[str] = []
    failed: dict[str, str] = {}

    for addr in addrs:
        if addr in _G_IAT_ADDRS:
            continue
        if not (img.base <= addr < img.base + len(img.data)):
            continue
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
            func_hi = max(
                _G_PDATA_ENDS.get(addr, addr + 0x4000),
                max(fn.instructions.keys(), default=addr) + 0x4000,
            )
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
            bodies.append(fn.emit().replace("static int se_f_", "int se_f_"))
            lifted_addrs.append(addr)
        except Exception as exc:
            failed[hex(addr)] = str(exc).split(" at ")[0][:90]

    cname = f"s1_aot_{chunk_idx:04d}.c"
    if bodies:
        joined = "\n\n".join(bodies) + "\n"
        headers = sorted(
            h for h, markers in EXTENSION_HEADERS.items() if any(m in joined for m in markers)
        )
        src = (
            '#include "s1_runtime.h"\n'
            + "".join(f'#include "{h}"\n' for h in headers)
            + "\n"
            + joined
        )
        (out_dir / cname).write_text(src)
    return {
        "chunk": cname if bodies else None,
        "lifted": lifted_addrs,
        "failed": failed,
    }


def collect_assembly_addrs(img: Image, want_assemblies: list[str]) -> list[int]:
    pe = img.pe
    base = img.base

    def rd64(va: int) -> int:
        return struct.unpack("<Q", pe.get_data(va - base, 8))[0]

    def rd32(va: int) -> int:
        return struct.unpack("<I", pe.get_data(va - base, 4))[0]

    def cstr(va: int) -> str:
        return pe.get_data(va - base, 128).split(b"\x00", 1)[0].decode("utf-8", "replace")

    want = set(want_assemblies)
    cg_cnt, cg_arr = rd32(CODE_REG_VA + 0x78), rd64(CODE_REG_VA + 0x80)
    addrs: set[int] = set()
    for i in range(cg_cnt):
        mod = rd64(cg_arr + i * 8)
        nm = cstr(rd64(mod))
        if "*" not in want and nm not in want:
            continue
        mcnt, mptr = rd32(mod + 8), rd64(mod + 16)
        buf = pe.get_data(mptr - base, mcnt * 8)
        for k in range(mcnt):
            p = struct.unpack_from("<Q", buf, k * 8)[0]
            if img.base <= p < img.base + len(img.data):
                addrs.add(p)
    return sorted(addrs)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dll", type=Path)
    ap.add_argument("--out-dir", type=Path, required=True)
    ap.add_argument("--assemblies", nargs="*", help="Filter to specific managed assemblies (or '*' for all)")
    ap.add_argument("--all-pdata", action="store_true", help="Lift all 211,950 .pdata functions")
    ap.add_argument("--exclude-dispatch", type=Path, help="Skip addresses already declared in base s1_dispatch.c")
    ap.add_argument("--chunk-size", type=int, default=400)
    ap.add_argument("--workers", type=int, default=max(1, (os.cpu_count() or 4)))
    ap.add_argument("--limit", type=int, default=0, help="Optional cap on functions (0 = all)")
    args = ap.parse_args()

    t0 = time.time()
    img = Image(args.dll)

    skip: set[int] = set()
    if args.exclude_dispatch and args.exclude_dispatch.exists():
        import re
        txt = args.exclude_dispatch.read_text()
        skip = {int(m.group(1), 16) for m in re.finditer(r"extern int se_f_([0-9a-fA-F]+)\(", txt)}

    if args.all_pdata:
        targets = sorted({lo for lo, _, _ in img.unwind_ranges()} - skip)
    elif args.assemblies:
        targets = sorted(set(collect_assembly_addrs(img, args.assemblies)) - skip)
    else:
        raise SystemExit("Pass either --all-pdata or --assemblies ...")

    if args.limit > 0:
        targets = targets[: args.limit]

    args.out_dir.mkdir(parents=True, exist_ok=True)
    for old in args.out_dir.glob("s1_aot_*.c"):
        old.unlink()

    work = [
        (ci, targets[i : i + args.chunk_size], str(args.out_dir))
        for ci, i in enumerate(range(0, len(targets), args.chunk_size))
    ]
    print(f"Lifting {len(targets):,} functions in {len(work)} chunks using {args.workers} workers...")

    all_lifted: list[int] = []
    all_failed: dict[str, str] = {}
    chunks: list[str] = []

    with mp.Pool(processes=args.workers, initializer=_init_worker, initargs=(str(args.dll),)) as pool:
        for res in pool.imap_unordered(_lift_chunk, work):
            if res["chunk"]:
                chunks.append(res["chunk"])
            all_lifted.extend(res["lifted"])
            all_failed.update(res["failed"])

    all_lifted.sort()
    chunks.sort()

    # Emit O(log N) binary-search dispatch table (scales cleanly to 211,950 functions!)
    decls = "\n".join(f"extern int se_f_{a:x}(SeCpu *c);" for a in all_lifted)
    entries = "\n".join(
        f"    {{UINT64_C(0x{a:x}), se_f_{a:x}}}," for a in all_lifted
    )
    disp = f"""#include "s1_runtime.h"

{decls}

typedef int (*S1LiftedFn)(SeCpu *c);
typedef struct {{
    uint64_t addr;
    S1LiftedFn fn;
}} S1AotEntry;

static const S1AotEntry s1_aot_table[] = {{
{entries}
}};
static const size_t s1_aot_count = {len(all_lifted)};

int s1_dispatch_aot(SeCpu *c, uint64_t target) {{
    size_t lo = 0, hi = s1_aot_count;
    while (lo < hi) {{
        size_t mid = lo + ((hi - lo) >> 1);
        uint64_t a = s1_aot_table[mid].addr;
        if (a == target) return s1_aot_table[mid].fn(c);
        if (a < target) lo = mid + 1;
        else hi = mid;
    }}
    return -999;
}}
"""
    (args.out_dir / "s1_aot_dispatch.c").write_text(disp)

    dt = time.time() - t0
    fail_hist = collections.Counter(all_failed.values()).most_common(15)
    manifest = {
        "input_sha256": img.sha256,
        "elapsed_sec": round(dt, 2),
        "target_count": len(targets),
        "lifted_count": len(all_lifted),
        "failed_count": len(all_failed),
        "lift_rate_pct": round(100.0 * len(all_lifted) / max(1, len(targets)), 3),
        "chunk_count": len(chunks),
        "failed_summary": dict(fail_hist),
        "sample_failed": dict(list(all_failed.items())[:20]),
    }
    (args.out_dir / "aot_manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(json.dumps(manifest, indent=2))


if __name__ == "__main__":
    main()
