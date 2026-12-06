#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
UNITY_VER="${UNITY_VER:-2022.3.62f2}"
DST="${ROOT}/third_party/unity-${UNITY_VER}/android"

required_files=(
    "libunity.so"
    "libmain.so"
    "classes.jar"
    "UnityPlayerActivity.java"
)

have_all() {
    local d="$1"
    for f in "${required_files[@]}"; do
        [[ -s "${d}/${f}" ]] || return 1
    done
    return 0
}

if have_all "${DST}"; then
    echo "[unity-android] Ready in ${DST}"
    exit 0
fi

# Auto-import if standard Unity AndroidPlayer tree is already unpacked in DST
if [[ -s "${DST}/Variations/il2cpp/Release/Libs/arm64-v8a/libunity.so" && \
      -s "${DST}/Variations/il2cpp/Release/Libs/arm64-v8a/libmain.so" && \
      -s "${DST}/Variations/il2cpp/Release/Classes/classes.jar" && \
      -s "${DST}/Source/com/unity3d/player/UnityPlayerActivity.java" ]]; then
    cp -f "${DST}/Variations/il2cpp/Release/Libs/arm64-v8a/libunity.so" "${DST}/libunity.so"
    cp -f "${DST}/Variations/il2cpp/Release/Libs/arm64-v8a/libmain.so" "${DST}/libmain.so"
    cp -f "${DST}/Variations/il2cpp/Release/Classes/classes.jar" "${DST}/classes.jar"
    cp -f "${DST}/Source/com/unity3d/player/UnityPlayerActivity.java" "${DST}/UnityPlayerActivity.java"
    echo "[unity-android] Ready in ${DST} (from Unity AndroidPlayer layout)"
    exit 0
fi

# Optional user-specified source directory (e.g. from a local Unity Hub install)
if [[ -n "${UNITY_ANDROID_DIR:-}" ]]; then
    mkdir -p "${DST}"
    if have_all "${UNITY_ANDROID_DIR}"; then
        for f in "${required_files[@]}"; do
            cp -f "${UNITY_ANDROID_DIR}/${f}" "${DST}/${f}"
        done
        echo "[unity-android] Copied Unity ${UNITY_VER} Android runtime from ${UNITY_ANDROID_DIR}"
        exit 0
    fi
    # Standard Unity Editor PlaybackEngines/AndroidPlayer layout
    PLAYBACK="${UNITY_ANDROID_DIR}"
    if [[ -d "${PLAYBACK}/PlaybackEngines/AndroidPlayer" ]]; then
        PLAYBACK="${PLAYBACK}/PlaybackEngines/AndroidPlayer"
    fi
    LIB_DIR="${PLAYBACK}/Variations/il2cpp/Release/Libs/arm64-v8a"
    CLASSES_JAR="${PLAYBACK}/Variations/il2cpp/Release/Classes/classes.jar"
    UPA_JAVA="${PLAYBACK}/Source/com/unity3d/player/UnityPlayerActivity.java"
    if [[ -s "${LIB_DIR}/libunity.so" && -s "${LIB_DIR}/libmain.so" && -s "${CLASSES_JAR}" && -s "${UPA_JAVA}" ]]; then
        cp -f "${LIB_DIR}/libunity.so" "${DST}/libunity.so"
        cp -f "${LIB_DIR}/libmain.so" "${DST}/libmain.so"
        cp -f "${CLASSES_JAR}" "${DST}/classes.jar"
        cp -f "${UPA_JAVA}" "${DST}/UnityPlayerActivity.java"
        echo "[unity-android] Imported Unity ${UNITY_VER} Android IL2CPP runtime into ${DST}"
        exit 0
    fi
fi

cat >&2 <<EOF
ERROR: Missing Unity ${UNITY_VER} Android IL2CPP ARM64 runtime in:
  ${DST}

Proprietary Unity runtime binaries are NOT bundled in this clean-room Git repository.
Install Unity ${UNITY_VER} with the "Android Build Support" module via Unity Hub, then run:

  UNITY_ANDROID_DIR="/path/to/Unity/Hub/Editor/${UNITY_VER}/Editor/Data" ./tools/fetch_unity_android.sh

Required files:
  - Variations/il2cpp/Release/Libs/arm64-v8a/libunity.so
  - Variations/il2cpp/Release/Libs/arm64-v8a/libmain.so
  - Variations/il2cpp/Release/Classes/classes.jar
  - Source/com/unity3d/player/UnityPlayerActivity.java
EOF
exit 1
