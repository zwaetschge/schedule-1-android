#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT_DIR="${ROOT}/build/host-lazy"
mkdir -p "${OUT_DIR}"

echo "[host-lazy] Building Rust Cranelift JIT staticlib (host x86_64)..."
(cd "${ROOT}/jit" && cargo build --release)

JIT_LIB="${ROOT}/jit/target/release/libs1jit.a"
if [[ ! -f "${JIT_LIB}" ]]; then
    echo "ERROR: ${JIT_LIB} not found" >&2
    exit 1
fi

CC="${CC:-clang}"
if ! command -v "${CC}" >/dev/null 2>&1; then
    CC=gcc
fi

echo "[host-lazy] Compiling s1-host-lazy with ${CC}..."
"${CC}" -O2 -g -pthread \
    -DS1_LAZY_JIT=1 \
    -I"${ROOT}/runtime" \
    -I"${ROOT}/runtime/se64" \
    "${ROOT}/runtime/s1_win64_shim.c" \
    "${ROOT}/runtime/s1_steam_shim.c" \
    "${ROOT}/runtime/s1_host_boot.c" \
    "${JIT_LIB}" \
    -lpthread -ldl -lm \
    -o "${OUT_DIR}/s1-host-lazy"

echo "[host-lazy] Built: ${OUT_DIR}/s1-host-lazy"
ls -lh "${OUT_DIR}/s1-host-lazy"
