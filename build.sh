#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
MODE="${1:---lazy}"

usage() {
    cat <<'EOF'
Usage:
  ./build.sh --lazy                       Build Clean-Room ARM64 Lazy JIT APK (default, zero game files needed)
  ./build.sh --aot "/path/to/Schedule I"  Self-Build ARM64 AOT APK from your own PC copy (with Lazy-JIT fallback)
  ./build.sh "/path/to/Schedule I"        Shorthand for --aot
  ./build.sh --host                       Build Linux x86-64 Lazy JIT verification host (build/host-lazy/s1-host-lazy)
  ./build.sh --audit                      Run clean-tree IP / binary / privacy audit
EOF
}

case "${MODE}" in
    --lazy|"")
        exec bash "${ROOT}/tools/build_lazy_apk.sh"
        ;;
    --aot)
        shift
        exec bash "${ROOT}/tools/build_aot_apk.sh" "$@"
        ;;
    --host)
        exec bash "${ROOT}/tools/build_host_lazy.sh"
        ;;
    --audit)
        exec python3 "${ROOT}/scripts/audit-clean-tree.py"
        ;;
    -h|--help)
        usage
        exit 0
        ;;
    *)
        if [[ -d "${MODE}" || -f "${MODE}" ]]; then
            exec bash "${ROOT}/tools/build_aot_apk.sh" "$@"
        fi
        echo "Unknown option: ${MODE}" >&2
        usage >&2
        exit 1
        ;;
esac
