#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT_DIR="${ROOT}/build/host-repack"
OBJ_DIR="${OUT_DIR}/obj"
mkdir -p "${OBJ_DIR}"

CC="${CC:-clang}"
CXX="${CXX:-clang++}"
DX="${ROOT}/repacker/vendor/dxbc"
SMOLV="${ROOT}/repacker/vendor/smolv"
LZ4="${ROOT}/repacker/vendor/lz4"
SRC="${ROOT}/repacker/src"

DX_INC=(
    -DDXVK_NATIVE=1
    -I"${DX}/src"
    -I"${DX}/include"
    -I"${DX}/include/native/windows"
    -I"${DX}/include/native/wsi"
    -I"${DX}/include/spirv/include"
    -I"${DX}/include/vulkan/include"
    -I"${SMOLV}"
    -I"${LZ4}"
    -I"${SRC}"
)

C_SRCS=(
    "${DX}/src/util/sha1/sha1.c"
    "${LZ4}/lz4.c"
    "${LZ4}/lz4hc.c"
)

CPP_SRCS=(
    "${DX}/src/dxbc/dxbc_analysis.cpp"
    "${DX}/src/dxbc/dxbc_chunk_isgn.cpp"
    "${DX}/src/dxbc/dxbc_chunk_shex.cpp"
    "${DX}/src/dxbc/dxbc_common.cpp"
    "${DX}/src/dxbc/dxbc_compiler.cpp"
    "${DX}/src/dxbc/dxbc_decoder.cpp"
    "${DX}/src/dxbc/dxbc_defs.cpp"
    "${DX}/src/dxbc/dxbc_header.cpp"
    "${DX}/src/dxbc/dxbc_module.cpp"
    "${DX}/src/dxbc/dxbc_names.cpp"
    "${DX}/src/dxbc/dxbc_reader.cpp"
    "${DX}/src/dxbc/dxbc_util.cpp"
    "${DX}/src/spirv/spirv_code_buffer.cpp"
    "${DX}/src/spirv/spirv_compression.cpp"
    "${DX}/src/spirv/spirv_module.cpp"
    "${DX}/src/util/sha1/sha1_util.cpp"
    "${SMOLV}/smolv.cpp"
    "${SRC}/dxbc_bridge.cpp"
    "${SRC}/s1_shader_repack.cpp"
    "${SRC}/s1_obb_builder.cpp"
    "${SRC}/s1_repack_cli.cpp"
)

OBJS=()
echo "[host-repack] Compiling C/C++ sources in parallel..."
pids=()
for f in "${C_SRCS[@]}"; do
    base="$(basename "$f" .c)"
    obj="${OBJ_DIR}/${base}.o"
    OBJS+=("${obj}")
    "${CC}" -O2 -std=c11 -I"${LZ4}" -I"${DX}/src" -c "$f" -o "${obj}" &
    pids+=($!)
done
for f in "${CPP_SRCS[@]}"; do
    base="$(basename "$f" .cpp)"
    obj="${OBJ_DIR}/${base}.o"
    OBJS+=("${obj}")
    "${CXX}" -O2 -std=c++17 -pthread -Wno-deprecated-declarations "${DX_INC[@]}" -c "$f" -o "${obj}" &
    pids+=($!)
done
for pid in "${pids[@]}"; do
    wait "${pid}"
done

"${CXX}" -O2 -pthread "${OBJS[@]}" -o "${OUT_DIR}/s1-repack-cli"
echo "[host-repack] Built: ${OUT_DIR}/s1-repack-cli"
ls -lh "${OUT_DIR}/s1-repack-cli"
