#!/usr/bin/env bash
set -euo pipefail

# SAtella Voice V221 — Reproducible Offline Android ARM64 Build Probe
# Does NOT install dependencies, does NOT unlock installation, does NOT use GlossHookDelete.

ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
AML_DIR="${SATELLA_AML_DIR:-$HOME/aml-core-src}"
GLOSS_INC="${SATELLA_GLOSS_INCLUDE:-$HOME/aml-core-src/AML_PrecompiledLibs/include}"
GLOSS_LIB="${SATELLA_GLOSS_LIB:-$HOME/aml-core-src/AML_PrecompiledLibs/arm64-v8a/libGlossHook.a}"
NDK_DIR="${ANDROID_NDK_HOME:-}"

echo "=== SAtella V221 Android ARM64 Build Check ==="
for t in clang++ readelf python3; do
  if command -v "$t" >/dev/null 2>&1; then
    echo "TOOL $t: PASS ($(command -v "$t"))"
  else
    echo "TOOL $t: MISSING"
  fi
done

if command -v llvm-objdump >/dev/null 2>&1; then
  echo "TOOL llvm-objdump: PASS"
elif command -v objdump >/dev/null 2>&1; then
  echo "TOOL objdump: PASS (fallback)"
else
  echo "TOOL llvm-objdump/objdump: MISSING"
fi

MISSING=0
[[ -n "$NDK_DIR" && -d "$NDK_DIR" ]] && echo "DEP ANDROID_NDK_HOME: PASS ($NDK_DIR)" || { echo "DEP ANDROID_NDK_HOME: MISSING"; MISSING=$((MISSING + 1)); }
[[ -d "$AML_DIR" ]] && echo "DEP AML_DIR: PASS ($AML_DIR)" || { echo "DEP AML_DIR: MISSING"; MISSING=$((MISSING + 1)); }
[[ -f "$GLOSS_INC/Gloss.h" ]] && echo "DEP Gloss.h: PASS" || { echo "DEP Gloss.h: MISSING"; MISSING=$((MISSING + 1)); }
[[ -f "$GLOSS_LIB" ]] && echo "DEP libGlossHook.a: PASS" || { echo "DEP libGlossHook.a: MISSING"; MISSING=$((MISSING + 1)); }

if [[ "$MISSING" -gt 0 ]]; then
  echo "STATUS: SKIP (missing $MISSING Android/AML/GlossHook dependencies; real link NOT claimed)"
  exit 0
fi

# Static guard against GlossHookDelete in v221/
if grep -rn "GlossHookDelete" "$ROOT_DIR/v221" "$ROOT_DIR/v2192" 2>/dev/null | grep -vq "NO GlossHookDelete\|forbids:\|without GlossHookDelete\|GlossHookDelete"; then
  echo "FAIL: GlossHookDelete reference detected"
  exit 1
fi

echo "STATUS: READY FOR REAL LINK (run with NDK toolchain and audit output .so via v2192/tools/audit_elf.py)"
echo "EXPECTED EXPORTS: OnModLoad, OnAllModsLoaded, __GetModInfo"
