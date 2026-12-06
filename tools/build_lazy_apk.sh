#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${VERSION:-0.2.0}"
UNITY_VER="${UNITY_VER:-2022.3.62f2}"
UNITY_DIR="${UNITY_DIR:-${ROOT}/third_party/unity-${UNITY_VER}/android}"
BUILD_DIR="${ROOT}/build/android-lazy"
OUT_DIR="${ROOT}/out"
APK_OUT="${OUT_DIR}/Schedule1-Android-Lazy-${VERSION}.apk"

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
AR_ARM64="${TOOLCHAIN}/bin/llvm-ar"
NM_ARM64="${TOOLCHAIN}/bin/llvm-nm"
READELF="${TOOLCHAIN}/bin/llvm-readelf"
STRIP="${TOOLCHAIN}/bin/llvm-strip"

mkdir -p "${BUILD_DIR}/obj" "${BUILD_DIR}/jni/arm64-v8a" "${BUILD_DIR}/java_src" "${BUILD_DIR}/classes" "${BUILD_DIR}/res_flat" "${BUILD_DIR}/gen" "${OUT_DIR}"

echo "[lazy-apk] 1/5 Building Rust Cranelift ARM64 JIT staticlib (aarch64-linux-android)..."
(
    cd "${ROOT}/jit"
    CC_aarch64_linux_android="${CC_ARM64}" \
    AR_aarch64_linux_android="${AR_ARM64}" \
    CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER="${CC_ARM64}" \
    cargo build --release --target aarch64-linux-android
)
JIT_LIB="${ROOT}/jit/target/aarch64-linux-android/release/libs1jit.a"
ls -lh "${JIT_LIB}"

echo "[lazy-apk] 2/5 Cross-compiling clean-room Lazy JIT libil2cpp.so (arm64-v8a, 16-KB page aligned)..."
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

LIB_IL2CPP="${BUILD_DIR}/jni/arm64-v8a/libil2cpp.so"
"${CC_ARM64}" -shared -Wl,-soname,libil2cpp.so \
    -Wl,-z,max-page-size=16384 \
    -Wl,-z,common-page-size=16384 \
    -Wl,--gc-sections \
    "${OBJS[@]}" \
    "${JIT_LIB}" \
    -llog -lm -ldl \
    -o "${LIB_IL2CPP}"
"${STRIP}" --strip-unneeded "${LIB_IL2CPP}"

# Verify exports and 16-KB alignment
IL2CPP_EXPORTS="$("${NM_ARM64}" -D --defined-only "${LIB_IL2CPP}" | grep -c ' T il2cpp_' || true)"
JNI_EXPORTS="$("${NM_ARM64}" -D --defined-only "${LIB_IL2CPP}" | grep -c ' T Java_com_schedule1_recomp_Schedule1Bridge_' || true)"
echo "[lazy-apk] libil2cpp.so: $(ls -lh "${LIB_IL2CPP}" | awk '{print $5}'), il2cpp_* exports=${IL2CPP_EXPORTS}, JNI exports=${JNI_EXPORTS}"
if [[ "${IL2CPP_EXPORTS}" -lt 200 || "${JNI_EXPORTS}" -lt 6 ]]; then
    echo "ERROR: Unexpected export count in libil2cpp.so" >&2
    exit 1
fi
"${READELF}" -lW "${LIB_IL2CPP}" | grep -E 'LOAD|Align' | head -n 8

echo "[lazy-apk] 3/5 Staging Unity 2022.3.62f2 runtime libs & compiling Android resources..."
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

echo "[lazy-apk] 4/5 Compiling Java & DEX..."
mkdir -p "${BUILD_DIR}/java_src/com/unity3d/player"
cp -f "${UNITY_DIR}/UnityPlayerActivity.java" "${BUILD_DIR}/java_src/com/unity3d/player/UnityPlayerActivity.java"
find "${ROOT}/android/src" "${BUILD_DIR}/gen" "${BUILD_DIR}/java_src" -name '*.java' > "${BUILD_DIR}/sources.list"
javac -source 11 -target 11 \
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

echo "[lazy-apk] 5/5 Packaging, 16-KB zipaligning, and signing ${APK_OUT}..."
STAGE="${BUILD_DIR}/stage"
rm -rf "${STAGE}"
mkdir -p "${STAGE}/lib/arm64-v8a"
cp -f "${BUILD_DIR}/base.apk" "${BUILD_DIR}/unsigned.apk"
cp -f "${BUILD_DIR}/classes.dex" "${STAGE}/classes.dex"
cp -f "${BUILD_DIR}/jni/arm64-v8a/libil2cpp.so" "${STAGE}/lib/arm64-v8a/libil2cpp.so"
cp -f "${BUILD_DIR}/jni/arm64-v8a/libunity.so" "${STAGE}/lib/arm64-v8a/libunity.so"
cp -f "${BUILD_DIR}/jni/arm64-v8a/libmain.so" "${STAGE}/lib/arm64-v8a/libmain.so"

python3 - "${BUILD_DIR}/unsigned.apk" "${STAGE}" <<'PY'
import os, sys, zipfile
apk_path, stage_dir = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(apk_path, "a") as zf:
    # classes.dex compressed; .so files stored uncompressed for android:extractNativeLibs="false"
    zf.write(os.path.join(stage_dir, "classes.dex"), "classes.dex", compress_type=zipfile.ZIP_DEFLATED)
    for so in ("libil2cpp.so", "libunity.so", "libmain.so"):
        p = os.path.join(stage_dir, "lib", "arm64-v8a", so)
        zf.write(p, f"lib/arm64-v8a/{so}", compress_type=zipfile.ZIP_STORED)
PY

# -p aligns uncompressed .so entries on page boundaries (4 KiB); -P 16 aligns on 16 KiB if supported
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
    --ks "${KEYSTORE}" \
    --ks-key-alias "${KEY_ALIAS}" \
    --ks-pass "pass:${KEY_PASS}" \
    --key-pass "pass:${KEY_PASS}" \
    --out "${APK_OUT}" \
    "${BUILD_DIR}/aligned.apk"

"${BUILD_TOOLS}/apksigner" verify --verbose "${APK_OUT}" | head -n 12
echo "[lazy-apk] SUCCESS: ${APK_OUT} ($(ls -lh "${APK_OUT}" | awk '{print $5}'))"
