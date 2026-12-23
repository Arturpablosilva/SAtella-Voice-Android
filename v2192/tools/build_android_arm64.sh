#!/usr/bin/env bash
# SAtella Voice V219.2 — Offline Android ARM64 Build Detector (no installs, no real hooks)
set -euo pipefail

echo "=== SATELLA V219.2 ANDROID ARM64 TOOLCHAIN CHECK ==="
for tool in clang clang++ readelf objdump llvm-objdump python3; do
    if command -v "$tool" >/dev/null 2>&1; then
        echo "FOUND: $tool ($(command -v "$tool"))"
    else
        echo "MISSING: $tool"
    fi
done

NDK_DIR="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}"
if [[ -n "$NDK_DIR" && -d "$NDK_DIR" ]]; then
    echo "FOUND: NDK ($NDK_DIR)"
else
    echo "MISSING: ANDROID_NDK_HOME / ANDROID_NDK_ROOT"
fi

AML_INC="${SATELLA_AML_INCLUDE:-}"
GLOSS_INC="${SATELLA_GLOSS_INCLUDE:-}"
[[ -n "$AML_INC" && -d "$AML_INC" ]] && echo "FOUND: AML headers ($AML_INC)" || echo "MISSING: SATELLA_AML_INCLUDE"
[[ -n "$GLOSS_INC" && -d "$GLOSS_INC" ]] && echo "FOUND: GlossHook headers ($GLOSS_INC)" || echo "MISSING: SATELLA_GLOSS_INCLUDE"

if [[ "${1:-}" == "--build-objects-only" ]]; then
    OUT_DIR="${2:-./build_v2192_obj}"
    mkdir -p "$OUT_DIR"
    echo "=== COMPILING STATIC AARCH64 OBJECTS (ANDROID35) ==="
    clang -target aarch64-linux-android35 -Wall -Wextra -c \
        v2192/abi/voice_arm64_fixed.S -o "$OUT_DIR/voice_arm64_fixed.o"
    clang -target aarch64-linux-android35 -Wall -Wextra -c \
        v2192/abi/voice_arm64_shadow.S -o "$OUT_DIR/voice_arm64_shadow.o"
    echo "OBJECTS_OK: $OUT_DIR"
    exit 0
fi

echo "NOTE: Full AML/GlossHook .so link requires NDK + AML 1.4/1.5 compatibility check + GlossHook."
echo "NOTE: SATELLA_V219_ALLOW_INSTALL remains 0."
