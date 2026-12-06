#!/usr/bin/env python3
"""Incremental static lifter for additional GameAssembly.dll functions + closures.

Lifts a set of root VAs and their call/tail closures (skipping any addresses
already lifted in the base runtime chunks) into a fast-compiling extra C unit
and `s1_dispatch_extra(SeCpu *c, uint64_t target)` dispatcher.
"""
from __future__ import annotations

import argparse
import collections
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from s1_lift import S1Function, discover_switch_targets, Image, EXTENSION_HEADERS  # noqa: E402


def parse_existing_addrs(dispatch_c: Path) -> set[int]:
    if not dispatch_c.exists():
        return set()
    txt = dispatch_c.read_text()
    return {int(m.group(1), 16) for m in re.finditer(r"extern int se_f_([0-9a-fA-F]+)\(", txt)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dll", type=Path)
    ap.add_argument("--base-dispatch", type=Path, required=True)
    ap.add_argument("--out-dir", type=Path, required=True)
    ap.add_argument("--roots", nargs="+", required=True, help="Hex VAs to lift")
    ap.add_argument("--max-funcs", type=int, default=2000)
    ap.add_argument("--chunk-size", type=int, default=200)
    args = ap.parse_args()

    existing = parse_existing_addrs(args.base_dispatch)
    img = Image(args.dll)
    pdata_ends = {lo: hi for lo, hi, _ in img.unwind_ranges()}
    iat_addrs = {
        int(s["iat"], 16)
        for d in img.imports()
        for s in d["symbols"]
    }

    roots = [int(r, 16) for r in args.roots]
    seen: set[int] = set()
    lifted: dict[int, S1Function] = {}
    failed: dict[int, str] = {}
    q = collections.deque(roots)

    while q and len(lifted) < args.max_funcs:
        addr = q.popleft()
        if addr in seen or addr in existing or addr in iat_addrs:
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
            for callee in sorted(fn.calls | getattr(fn, "tails", set())):
                if callee not in seen and callee not in existing:
                    q.append(callee)
        except Exception as exc:
            failed[addr] = str(exc)[:120]

    args.out_dir.mkdir(parents=True, exist_ok=True)
    # Remove stale extra chunks
    for old in args.out_dir.glob("s1_extra_*.c"):
        old.unlink()

    addrs = sorted(lifted.keys())
    chunks = []
    for ci in range(0, len(addrs), args.chunk_size):
        sub = addrs[ci : ci + args.chunk_size]
        bodies = "\n\n".join(lifted[a].emit() for a in sub) + "\n"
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
        cname = f"s1_extra_{ci // args.chunk_size:03d}.c"
        (args.out_dir / cname).write_text(src)
        chunks.append(cname)

    decls = "\n".join(f"extern int se_f_{a:x}(SeCpu *c);" for a in addrs)
    cases = "\n".join(f"    case UINT64_C(0x{a:x}): return se_f_{a:x}(c);" for a in addrs)
    disp = f"""#include "s1_runtime.h"

{decls}

int s1_dispatch_extra(SeCpu *c, uint64_t target) {{
    switch (target) {{
{cases}
    default:
        return -999;
    }}
}}
"""
    (args.out_dir / "s1_extra_dispatch.c").write_text(disp)
    manifest = {
        "roots": [hex(r) for r in roots],
        "lifted_count": len(lifted),
        "failed_count": len(failed),
        "chunks": chunks,
        "failed": {hex(k): v for k, v in list(failed.items())[:20]},
    }
    (args.out_dir / "extra_manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(json.dumps(manifest, indent=2))


if __name__ == "__main__":
    main()
