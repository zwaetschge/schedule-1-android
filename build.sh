#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
MODE="${1:---lazy}"

usage() {
    cat <<'EOF'
Usage:
  ./build.sh --lazy      Build Clean-Room ARM64 Lazy JIT APK (default, zero game files needed)
  ./build.sh --host      Build Linux x86-64 Lazy JIT verification host (build/host-lazy/s1-host-lazy)
  ./build.sh --audit     Run clean-tree IP / binary / privacy audit
EOF
}

case "${MODE}" in
    --lazy|"")
        exec bash "${ROOT}/tools/build_lazy_apk.sh"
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
        echo "Unknown option: ${MODE}" >&2
        usage >&2
        exit 1
        ;;
esac
