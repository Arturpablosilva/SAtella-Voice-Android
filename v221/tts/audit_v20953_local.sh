#!/usr/bin/env bash
set -euo pipefail

# SAtella Voice V221 — Local Auditable Manifest for Historical V20953 Sources
# READ-ONLY: never copies files, never reads credentials, never modifies Request Guard.

SRC_DIR="${1:-$HOME/SAtella_Bridge_Android/satella_voice_v2_1bfk8T/aml_voice_v2095_vkwtuu6d/build_v20953_gsvphysm}"
OUT_MANIFEST="${2:-./v20953_manifest.txt}"

ALLOWLIST=(
  "credential_validator.h"
  "request_guard.cpp"
  "tts_engine.cpp"
  "https_native.cpp"
  "decoder.cpp"
  "wav_memory.cpp"
  "voice_native.cpp"
  "aml_voice_integrated.cpp"
)

echo "# SAtella V20953 Local Audit Manifest" > "$OUT_MANIFEST"
echo "# Source dir: $SRC_DIR" >> "$OUT_MANIFEST"
echo "# Generated: $(date -u +%Y-%m-%dT%H:%M:%SZ)" >> "$OUT_MANIFEST"
echo "" >> "$OUT_MANIFEST"

if [[ ! -d "$SRC_DIR" ]]; then
  echo "SKIP: V20953 source dir not found: $SRC_DIR" | tee -a "$OUT_MANIFEST"
  exit 0
fi

found=0
missing=0
secret_hits=0

for f in "${ALLOWLIST[@]}"; do
  p="$SRC_DIR/$f"
  if [[ -f "$p" ]]; then
    hash=$(sha256sum "$p" | awk '{print $1}')
    echo "FOUND  $hash  $f" >> "$OUT_MANIFEST"
    # Scan only for literal key patterns without printing matched values
    if grep -Eq 'AIza[0-9A-Za-z_-]{35}|BEGIN (RSA |EC )?PRIVATE KEY' "$p"; then
      echo "WARN   LITERAL_CREDENTIAL_PATTERN  $f" >> "$OUT_MANIFEST"
      secret_hits=$((secret_hits + 1))
    fi
    found=$((found + 1))
  else
    echo "MISSING  $f" >> "$OUT_MANIFEST"
    missing=$((missing + 1))
  fi
done

echo "" >> "$OUT_MANIFEST"
echo "SUMMARY: found=$found missing=$missing secret_hits=$secret_hits" | tee -a "$OUT_MANIFEST"
if [[ "$secret_hits" -gt 0 ]]; then
  echo "FAIL: potential literal credential pattern detected; DO NOT PUBLISH."
  exit 2
fi
echo "OK: manifest written to $OUT_MANIFEST (read-only, no files copied)."
