#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${VERSION:-0.4.10}"
UNITY_VER="${UNITY_VER:-2022.3.62f2}"
UNITY_DIR="${UNITY_DIR:-${ROOT}/third_party/unity-${UNITY_VER}/android}"
BUILD_DIR="${ROOT}/build/android-lazy"
OUT_DIR="${ROOT}/out"
AOT_DIR="${AOT_DIR:-}"
if [[ -n "${AOT_DIR}" ]]; then
    APK_OUT="${OUT_DIR}/Schedule1-Android-AOT-${VERSION}.apk"
else
    APK_OUT="${OUT_DIR}/Schedule1-Android-Lazy-${VERSION}.apk"
fi

bash "${ROOT}/tools/fetch_unity_android.sh"

# Locate Android SDK & NDK
ANDROID_SDK="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-/sdk}}"
if [[ -z "${ANDROID_NDK:-}" ]]; then
    ANDROID_NDK="$(ls -d "${ANDROID_SDK}"/ndk/* 2>/dev/null | sort -V | tail -n 1 || true)"
fi
BUILD_TOOLS="$(ls -d "${ANDROID_SDK}"/build-tools/* 2>/dev/null | sort -V | tail -n 1 || true)"
ANDROID_JAR="$(ls "${ANDROID_SDK}"/platforms/android-*/android.jar 2>/dev/null | sort -V | tail -n 1 || true)"

for p in "${ANDROID_NDK}" "${BUILD_TOOLS}" "${ANDROID_JAR}"; do
    if [[ -z "${p}" || ! -e "${p}" ]]; then
        echo "ERROR: Android SDK/NDK component missing (SDK=${ANDROID_SDK}, NDK=${ANDROID_NDK}, BT=${BUILD_TOOLS}, JAR=${ANDROID_JAR})" >&2
        exit 1
    fi
done

TOOLCHAIN="${ANDROID_NDK}/toolchains/llvm/prebuilt/linux-x86_64"
CC_ARM64="${TOOLCHAIN}/bin/aarch64-linux-android29-clang"
CXX_ARM64="${TOOLCHAIN}/bin/aarch64-linux-android29-clang++"
AR_ARM64="${TOOLCHAIN}/bin/llvm-ar"
NM_ARM64="${TOOLCHAIN}/bin/llvm-nm"
READELF="${TOOLCHAIN}/bin/llvm-readelf"
STRIP="${TOOLCHAIN}/bin/llvm-strip"

mkdir -p "${BUILD_DIR}/obj" "${BUILD_DIR}/obj_repack" "${BUILD_DIR}/jni/arm64-v8a" \
         "${BUILD_DIR}/java_src" "${BUILD_DIR}/classes" "${BUILD_DIR}/res_flat" "${BUILD_DIR}/gen" "${OUT_DIR}"

echo "[lazy-apk] 1/6 Building Rust Cranelift ARM64 JIT staticlib (aarch64-linux-android)..."
(
    cd "${ROOT}/jit"
    CC_aarch64_linux_android="${CC_ARM64}" \
    AR_aarch64_linux_android="${AR_ARM64}" \
    CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER="${CC_ARM64}" \
    cargo build --release --target aarch64-linux-android --lib
)
JIT_LIB="${ROOT}/jit/target/aarch64-linux-android/release/libs1jit.a"
ls -lh "${JIT_LIB}"

echo "[lazy-apk] 2/6 Cross-compiling clean-room Lazy JIT libil2cpp.so + libadrenotools (arm64-v8a, 16-KB page aligned)..."
ADRENO_SRC="${ROOT}/third_party/libadrenotools"
if [[ ! -f "${ADRENO_SRC}/CMakeLists.txt" ]]; then
    mkdir -p "${ROOT}/third_party"
    git clone --depth 1 --recursive https://github.com/bylaws/libadrenotools.git "${ADRENO_SRC}"
fi
ADRENO_BD="${BUILD_DIR}/adrenotools"
CMAKE="$(ls -d "${ANDROID_SDK}"/cmake/*/bin/cmake 2>/dev/null | sort -V | tail -n 1 || command -v cmake)"
NINJA="$(ls -d "${ANDROID_SDK}"/cmake/*/bin/ninja 2>/dev/null | sort -V | tail -n 1 || command -v ninja)"
"${CMAKE}" -S "${ADRENO_SRC}" -B "${ADRENO_BD}" -G Ninja \
    -DCMAKE_MAKE_PROGRAM="${NINJA}" \
    -DCMAKE_TOOLCHAIN_FILE="${ANDROID_NDK}/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
    -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release \
    "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384" \
    > "${BUILD_DIR}/adrenotools.cmake.log" 2>&1 || { tail -30 "${BUILD_DIR}/adrenotools.cmake.log"; exit 1; }
"${NINJA}" -C "${ADRENO_BD}" -j8 adrenotools main_hook file_redirect_hook gsl_alloc_hook hook_impl
for h in libmain_hook.so libfile_redirect_hook.so libgsl_alloc_hook.so libhook_impl.so; do
    HSRC="$(find "${ADRENO_BD}" -name "$h" | head -n 1)"
    [[ -n "${HSRC}" ]] && "${STRIP}" --strip-unneeded -o "${BUILD_DIR}/jni/arm64-v8a/$h" "${HSRC}"
done
ADRENO_A="$(find "${ADRENO_BD}" -name libadrenotools.a | head -n 1)"
NSBYPASS_A="$(find "${ADRENO_BD}" -name liblinkernsbypass.a | head -n 1)"

CFLAGS=(
    -O2 -fPIC -fvisibility=hidden -pthread
    -DS1_LAZY_JIT=1
    -I"${ROOT}/runtime"
    -I"${ROOT}/runtime/se64"
)
SRCS=(
    "${ROOT}/runtime/s1_win64_shim.c"
    "${ROOT}/runtime/s1_steam_shim.c"
    "${ROOT}/runtime/s1_il2cpp_so.c"
    "${ROOT}/runtime/s1_il2cpp_exports_lazy.c"
    "${ROOT}/runtime/s1_icall_sigs.c"
)
OBJS=()
for src in "${SRCS[@]}"; do
    base="$(basename "${src}" .c)"
    obj="${BUILD_DIR}/obj/${base}.o"
    "${CC_ARM64}" "${CFLAGS[@]}" -c "${src}" -o "${obj}"
    OBJS+=("${obj}")
done
"${CXX_ARM64}" -O2 -fPIC -fvisibility=hidden -std=c++17 -DS1_ADRENOTOOLS=1 \
    -I"${ADRENO_SRC}/include" \
    -c "${ROOT}/runtime/s1_vk_driver.cpp" -o "${BUILD_DIR}/obj/s1_vk_driver.o"
OBJS+=("${BUILD_DIR}/obj/s1_vk_driver.o")

LIB_IL2CPP="${BUILD_DIR}/jni/arm64-v8a/libil2cpp.so"
"${CXX_ARM64}" -shared -Wl,-soname,libil2cpp.so \
    -Wl,-z,max-page-size=16384 \
    -Wl,-z,common-page-size=16384 \
    -Wl,--gc-sections \
    -Wl,--exclude-libs,libadrenotools.a:liblinkernsbypass.a \
    -static-libstdc++ \
    "${OBJS[@]}" \
    "${JIT_LIB}" \
    "${ADRENO_A}" "${NSBYPASS_A}" \
    -landroid -llog -lm -ldl \
    -o "${LIB_IL2CPP}"
"${STRIP}" --strip-unneeded "${LIB_IL2CPP}"

IL2CPP_EXPORTS="$("${NM_ARM64}" -D --defined-only "${LIB_IL2CPP}" | grep -c ' T il2cpp_' || true)"
JNI_EXPORTS="$("${NM_ARM64}" -D --defined-only "${LIB_IL2CPP}" | grep -c ' T Java_com_schedule1_recomp_Schedule1Bridge_' || true)"
echo "[lazy-apk] libil2cpp.so: $(ls -lh "${LIB_IL2CPP}" | awk '{print $5}'), il2cpp_* exports=${IL2CPP_EXPORTS}, JNI exports=${JNI_EXPORTS}"
if [[ "${IL2CPP_EXPORTS}" -lt 200 || "${JNI_EXPORTS}" -lt 6 ]]; then
    echo "ERROR: Unexpected export count in libil2cpp.so" >&2
    exit 1
fi

echo "[lazy-apk] 3/6 Cross-compiling on-device Steam->Vulkan repacker libs1repack.so (arm64-v8a, 16-KB aligned)..."
DX="${ROOT}/repacker/vendor/dxbc"
SMOLV="${ROOT}/repacker/vendor/smolv"
LZ4="${ROOT}/repacker/vendor/lz4"
RSRC="${ROOT}/repacker/src"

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
    -I"${RSRC}"
)
REPACK_C_SRCS=(
    "${DX}/src/util/sha1/sha1.c"
    "${LZ4}/lz4.c"
    "${LZ4}/lz4hc.c"
)
REPACK_CPP_SRCS=(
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
    "${RSRC}/dxbc_bridge.cpp"
    "${RSRC}/s1_shader_repack.cpp"
    "${RSRC}/s1_obb_builder.cpp"
    "${RSRC}/s1_repack_jni.cpp"
)

ROBJS=()
pids=()
for f in "${REPACK_C_SRCS[@]}"; do
    base="$(basename "$f" .c)"
    obj="${BUILD_DIR}/obj_repack/${base}.o"
    ROBJS+=("${obj}")
    "${CC_ARM64}" -O2 -fPIC -std=c11 -I"${LZ4}" -I"${DX}/src" -c "$f" -o "${obj}" &
    pids+=($!)
done
for f in "${REPACK_CPP_SRCS[@]}"; do
    base="$(basename "$f" .cpp)"
    obj="${BUILD_DIR}/obj_repack/${base}.o"
    ROBJS+=("${obj}")
    "${CXX_ARM64}" -O2 -fPIC -std=c++17 -pthread -Wno-deprecated-declarations "${DX_INC[@]}" -c "$f" -o "${obj}" &
    pids+=($!)
done
for pid in "${pids[@]}"; do
    wait "${pid}"
done

LIB_REPACK="${BUILD_DIR}/jni/arm64-v8a/libs1repack.so"
"${CXX_ARM64}" -shared -Wl,-soname,libs1repack.so \
    -Wl,-z,max-page-size=16384 \
    -Wl,-z,common-page-size=16384 \
    -Wl,--gc-sections \
    -static-libstdc++ \
    "${ROBJS[@]}" \
    -llog -lm \
    -o "${LIB_REPACK}"
"${STRIP}" --strip-unneeded "${LIB_REPACK}"

REPACK_JNI="$("${NM_ARM64}" -D --defined-only "${LIB_REPACK}" | grep -c ' T Java_com_schedule1_recomp_Schedule1Repacker_' || true)"
echo "[lazy-apk] libs1repack.so: $(ls -lh "${LIB_REPACK}" | awk '{print $5}'), JNI exports=${REPACK_JNI}"
if [[ "${REPACK_JNI}" -lt 1 ]]; then
    echo "ERROR: Missing JNI export in libs1repack.so" >&2
    exit 1
fi
"${READELF}" -lW "${LIB_IL2CPP}" | grep -E 'LOAD|Align' | head -n 6
"${READELF}" -lW "${LIB_REPACK}" | grep -E 'LOAD|Align' | head -n 6

echo "[lazy-apk] 4/6 Staging Unity 2022.3.62f2 runtime libs & compiling Android resources..."
cp -f "${UNITY_DIR}/libunity.so" "${BUILD_DIR}/jni/arm64-v8a/libunity.so"
cp -f "${UNITY_DIR}/libmain.so" "${BUILD_DIR}/jni/arm64-v8a/libmain.so"

rm -rf "${BUILD_DIR}/res_flat"/* "${BUILD_DIR}/gen"/* "${BUILD_DIR}/classes"/*
"${BUILD_TOOLS}/aapt2" compile --dir "${ROOT}/android/res" -o "${BUILD_DIR}/res_flat/res.zip"
"${BUILD_TOOLS}/aapt2" link \
    -I "${ANDROID_JAR}" \
    --manifest "${ROOT}/android/AndroidManifest.xml" \
    --java "${BUILD_DIR}/gen" \
    --min-sdk-version 29 \
    --target-sdk-version 35 \
    --auto-add-overlay \
    -o "${BUILD_DIR}/base.apk" \
    "${BUILD_DIR}/res_flat/res.zip"

echo "[lazy-apk] 5/6 Compiling Java & DEX..."
mkdir -p "${BUILD_DIR}/java_src/com/unity3d/player"
cp -f "${UNITY_DIR}/UnityPlayerActivity.java" "${BUILD_DIR}/java_src/com/unity3d/player/UnityPlayerActivity.java"
find "${ROOT}/android/src" "${BUILD_DIR}/gen" "${BUILD_DIR}/java_src" -name '*.java' > "${BUILD_DIR}/sources.list"
javac -encoding UTF-8 -source 11 -target 11 \
    -classpath "${ANDROID_JAR}:${UNITY_DIR}/classes.jar" \
    -d "${BUILD_DIR}/classes" \
    @"${BUILD_DIR}/sources.list"

(cd "${BUILD_DIR}/classes" && jar cf "${BUILD_DIR}/app_classes.jar" .)
"${BUILD_TOOLS}/d8" \
    --min-api 29 \
    --lib "${ANDROID_JAR}" \
    --output "${BUILD_DIR}" \
    "${BUILD_DIR}/app_classes.jar" \
    "${UNITY_DIR}/classes.jar"

echo "[lazy-apk] 6/6 Packaging Unity assets, 16-KB zipaligning, and signing ${APK_OUT}..."
STAGE="${BUILD_DIR}/stage"
rm -rf "${STAGE}"
mkdir -p "${STAGE}/lib/arm64-v8a"
cp -f "${BUILD_DIR}/base.apk" "${BUILD_DIR}/unsigned.apk"
cp -f "${BUILD_DIR}/classes.dex" "${STAGE}/classes.dex"
cp -f "${BUILD_DIR}/jni/arm64-v8a/libil2cpp.so" "${STAGE}/lib/arm64-v8a/libil2cpp.so"
cp -f "${BUILD_DIR}/jni/arm64-v8a/libs1repack.so" "${STAGE}/lib/arm64-v8a/libs1repack.so"
cp -f "${BUILD_DIR}/jni/arm64-v8a/libunity.so" "${STAGE}/lib/arm64-v8a/libunity.so"
cp -f "${BUILD_DIR}/jni/arm64-v8a/libmain.so" "${STAGE}/lib/arm64-v8a/libmain.so"
for h in libmain_hook.so libfile_redirect_hook.so libgsl_alloc_hook.so libhook_impl.so; do
    cp -f "${BUILD_DIR}/jni/arm64-v8a/$h" "${STAGE}/lib/arm64-v8a/$h"
done

python3 - "${BUILD_DIR}/unsigned.apk" "${STAGE}" "${AOT_DIR}" <<'PY'
import glob, os, sys, zipfile
apk_path, stage_dir, aot_dir = sys.argv[1], sys.argv[2], sys.argv[3]
boot_cfg = (
    b"gfx-enable-gfx-jobs=1\n"
    b"gfx-enable-native-gfx-jobs=1\n"
    b"vulkan-disable-pre-transform=1\n"
    b"wait-for-native-debugger=0\n"
    b"hdr-display-enabled=0\n"
    b"gc-max-time-slice=3\n"
)
with zipfile.ZipFile(apk_path, "a", allowZip64=True) as zf:
    # Required by Unity 2022.3.62f2 libunity.so MountObbs() to mount main.1.com.schedule1.recomp.obb
    zf.writestr("assets/unity_obb_guid", b"5363686564756c65495265636f6d7031", compress_type=zipfile.ZIP_STORED)
    zf.writestr("assets/bin/Data/unity_app_guid", b"5363686564756c65495265636f6d7031", compress_type=zipfile.ZIP_STORED)
    zf.writestr("assets/bin/Data/boot.config", boot_cfg, compress_type=zipfile.ZIP_STORED)
    if aot_dir and os.path.isdir(aot_dir):
        for bp in sorted(glob.glob(os.path.join(aot_dir, "*.bin"))):
            bn = os.path.basename(bp)
            zf.write(bp, f"assets/aot/{bn}", compress_type=zipfile.ZIP_STORED)
            print(f"[aot-apk] Bundled assets/aot/{bn} ({os.path.getsize(bp) / (1024*1024):.1f} MiB)")
    zf.write(os.path.join(stage_dir, "classes.dex"), "classes.dex", compress_type=zipfile.ZIP_DEFLATED)
    for so in ("libil2cpp.so", "libs1repack.so", "libunity.so", "libmain.so",
               "libmain_hook.so", "libfile_redirect_hook.so", "libgsl_alloc_hook.so", "libhook_impl.so"):
        p = os.path.join(stage_dir, "lib", "arm64-v8a", so)
        zf.write(p, f"lib/arm64-v8a/{so}", compress_type=zipfile.ZIP_STORED)
PY

if "${BUILD_TOOLS}/zipalign" -P 16 -f -v 4 "${BUILD_DIR}/unsigned.apk" "${BUILD_DIR}/aligned.apk" >/dev/null 2>&1; then
    echo "[lazy-apk] zipalign -P 16 (16-KB page aligned) OK"
else
    "${BUILD_TOOLS}/zipalign" -p -f 4 "${BUILD_DIR}/unsigned.apk" "${BUILD_DIR}/aligned.apk"
    echo "[lazy-apk] zipalign -p 4 OK"
fi

KEYSTORE="${KEYSTORE:-${ROOT}/work/release.keystore}"
KEY_ALIAS="${KEY_ALIAS:-schedule1}"
KEY_PASS="${KEY_PASS:-schedule1-lazy-jit}"
if [[ ! -f "${KEYSTORE}" ]]; then
    mkdir -p "$(dirname "${KEYSTORE}")"
    keytool -genkeypair -v \
        -keystore "${KEYSTORE}" \
        -alias "${KEY_ALIAS}" \
        -keyalg RSA -keysize 2048 -validity 10000 \
        -storepass "${KEY_PASS}" -keypass "${KEY_PASS}" \
        -dname "CN=Schedule I Android Port, OU=CleanRoom, O=BYOG, L=Local, ST=NA, C=CH" >/dev/null 2>&1
fi

"${BUILD_TOOLS}/apksigner" sign \
    --v2-signing-enabled true \
    --v3-signing-enabled true \
    --v4-signing-enabled false \
    --ks "${KEYSTORE}" \
    --ks-key-alias "${KEY_ALIAS}" \
    --ks-pass "pass:${KEY_PASS}" \
    --key-pass "pass:${KEY_PASS}" \
    --out "${APK_OUT}" \
    "${BUILD_DIR}/aligned.apk"
rm -f "${APK_OUT}.idsig"

"${BUILD_TOOLS}/apksigner" verify --verbose "${APK_OUT}" | head -n 12
echo "[lazy-apk] SUCCESS: ${APK_OUT} ($(ls -lh "${APK_OUT}" | awk '{print $5}'))"
