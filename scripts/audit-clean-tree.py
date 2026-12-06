#!/usr/bin/env python3
"""Pre-release clean-tree IP, binary, and privacy audit for schedule-1-android."""
from __future__ import annotations

import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

FORBIDDEN_EXTS = {
    ".apk", ".aab", ".obb", ".zip", ".7z", ".rar",
    ".dll", ".exe", ".so", ".a", ".o", ".bin", ".dat",
    ".assets", ".ress", ".resource", ".keystore", ".jks", ".p12", ".pem", ".key",
}
ALLOWED_BIN_EXTS = {".jpg", ".jpeg", ".png", ".webp"}
MAX_TRACKED_BYTES = 512 * 1024  # 512 KiB max per tracked file
OVERSIZED_ALLOWLIST = {"repacker/vendor/dxbc/include/vulkan/vulkan_core.h"}

PRIVACY_PATTERNS = [
    (re.compile(r"/mnt/(cache|user|unraid)/"), "private local mount path"),
    (re.compile(r"/srv/plum/"), "private server path"),
    (re.compile(r"\b192\.168\.\d+\.\d+\b"), "private LAN IP"),
    (re.compile(r"Geekom-Plum|plum-code"), "private workspace reference"),
    (re.compile(r"EXPECTED_GA_SHA256|61829050e56ca180d67be592e4bfe61ec97d2e9573f720d90a54e318a7e4381d"), "hardcoded game binary hash"),
]

# Files ignored when walking without git yet
IGNORED_TOP_DIRS = {".git", "build", "out", "work", ".work", "third_party", "gen", "ref"}


def iter_candidate_files() -> list[Path]:
    if (ROOT / ".git").exists():
        out = subprocess.check_output(
            ["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
            cwd=ROOT,
        )
        return [ROOT / p.decode("utf-8") for p in out.split(b"\0") if p]
    files: list[Path] = []
    for dirpath, dirnames, filenames in os.walk(ROOT):
        rel_dir = Path(dirpath).relative_to(ROOT)
        if rel_dir == Path("."):
            dirnames[:] = [d for d in dirnames if d not in IGNORED_TOP_DIRS]
        elif rel_dir.parts[:2] == ("jit", "target"):
            dirnames[:] = []
            continue
        dirnames[:] = [d for d in dirnames if d != "__pycache__"]
        for fn in filenames:
            files.append(Path(dirpath) / fn)
    return sorted(files)


def main() -> int:
    findings: list[str] = []
    files = iter_candidate_files()

    for p in files:
        if not p.is_file():
            continue
        rel = p.relative_to(ROOT).as_posix()
        ext = p.suffix.lower()

        if ext in FORBIDDEN_EXTS:
            findings.append(f"[FORBIDDEN EXT] {rel}")
            continue

        size = p.stat().st_size
        if size > MAX_TRACKED_BYTES and rel not in OVERSIZED_ALLOWLIST:
            findings.append(f"[OVERSIZED >512KB] {rel} ({size} bytes)")

        if ext in ALLOWED_BIN_EXTS:
            continue

        if rel == "scripts/audit-clean-tree.py":
            continue

        try:
            text = p.read_text(encoding="utf-8", errors="ignore")
        except Exception as e:
            findings.append(f"[READ ERROR] {rel}: {e}")
            continue

        for rx, desc in PRIVACY_PATTERNS:
            for m in rx.finditer(text):
                line_no = text.count("\n", 0, m.start()) + 1
                findings.append(f"[PRIVACY/IP: {desc}] {rel}:{line_no}: {m.group(0)}")

    # Check EN/DE launcher string parity
    en_xml = ROOT / "android/res/values/strings.xml"
    de_xml = ROOT / "android/res/values-de/strings.xml"
    if en_xml.is_file() and de_xml.is_file():
        key_rx = re.compile(r'<string\s+name="([^"]+)"')
        en_keys = set(key_rx.findall(en_xml.read_text(encoding="utf-8")))
        de_keys = set(key_rx.findall(de_xml.read_text(encoding="utf-8")))
        missing_de = sorted(en_keys - de_keys)
        extra_de = sorted(de_keys - en_keys)
        if missing_de:
            findings.append(f"[L10N] Missing German translations in strings.xml: {missing_de}")
        if extra_de:
            findings.append(f"[L10N] Extra German keys not in English strings.xml: {extra_de}")
    else:
        findings.append("[L10N] Missing android/res/values/strings.xml or values-de/strings.xml")

    if findings:
        print(f"AUDIT FAILED ({len(findings)} finding(s)):")
        for f in findings:
            print("  -", f)
        return 1

    print(f"AUDIT PASSED: {len(files)} files checked, 0 findings.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
