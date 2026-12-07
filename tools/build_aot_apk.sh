#!/usr/bin/env bash
# Reproducible Self-Build ARM64 AOT APK builder for Schedule I (with automatic Lazy-JIT fallback).
# Compiles the user's own local GameAssembly.dll into optimized aarch64-linux-android machine code
# and bundles it into Schedule1-Android-AOT-<version>.apk (zero game files committed to repo).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
GAME_INPUT="${1:-}"
if [[ -z "${GAME_INPUT}" ]]; then
    echo "Usage: $0 \"</path/to/Schedule I or GameAssembly.dll>\" [--limit N]" >&2
    exit 1
fi
shift || true

AOT_DIR="${ROOT}/build/aot"
rm -rf "${AOT_DIR}"
mkdir -p "${AOT_DIR}"

echo "[aot-apk] 1/2 Building host Cranelift ARM64 AOT cross-compiler..."
(cd "${ROOT}/jit" && cargo build --release --bin aot_compile)

echo "[aot-apk] 2/2 Precompiling GameAssembly.dll -> aarch64-linux-android AOT bundle..."
"${ROOT}/jit/target/release/aot_compile" "${GAME_INPUT}" "${AOT_DIR}" --jobs "${JOBS:-$(nproc 2>/dev/null || echo 8)}" "$@"

AOT_DIR="${AOT_DIR}" bash "${ROOT}/tools/build_lazy_apk.sh"
