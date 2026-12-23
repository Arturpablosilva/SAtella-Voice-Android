#!/usr/bin/env bash
set -euo pipefail

# SAtella Voice V221 — Single Entry-Point Validation for Moto G54 5G (Termux ARM64)
# Safe: isolated temp dir, timeouts, PASS/FAIL/SKIP, no installs, no creds, no Gemini calls.

ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
ARCH="$(uname -m)"
WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/satella_v221_val.XXXXXX")"
trap 'rm -rf "$WORK_DIR"' EXIT

PASS=0
FAIL=0
SKIP=0

pass() { echo "[PASS] $1"; PASS=$((PASS + 1)); }
fail() { echo "[FAIL] $1"; FAIL=$((FAIL + 1)); }
skip() { echo "[SKIP] $1"; SKIP=$((SKIP + 1)); }

echo "=== SAtella V221 Validation (arch=$ARCH, work=$WORK_DIR) ==="
echo "Commit: $(git -C "$ROOT_DIR" rev-parse HEAD 2>/dev/null || echo unknown)"

# 1. Mandatory V218 baseline integrity check
if (cd "$ROOT_DIR" && sha256sum -c v2192/V218_SHA256SUMS.txt >/dev/null 2>&1); then
  pass "V218_SHA256SUMS (12/12 intact)"
else
  fail "V218_SHA256SUMS (integrity failed — aborting)"
  exit 1
fi

CXX="${CXX:-g++}"
if ! command -v "$CXX" >/dev/null 2>&1; then
  CXX="clang++"
fi

# 2. MPSC queue test
if timeout 30 "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror \
    "$ROOT_DIR/v2192/queue/test_mpsc_queue.cpp" -pthread -o "$WORK_DIR/test_mpsc" 2>"$WORK_DIR/mpsc.err" && \
   timeout 30 "$WORK_DIR/test_mpsc" >/dev/null; then
  pass "MPSC_QUEUE"
else
  fail "MPSC_QUEUE"
fi

# 3. Hook lifecycle test
if timeout 30 "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror \
    "$ROOT_DIR/v2192/hooks/test_hook_lifecycle.cpp" -pthread -o "$WORK_DIR/test_lifecycle" 2>"$WORK_DIR/lc.err" && \
   timeout 30 "$WORK_DIR/test_lifecycle" >/dev/null; then
  pass "HOOK_LIFECYCLE"
else
  fail "HOOK_LIFECYCLE"
fi

# 4. V220 TTS mock pipeline test
if timeout 30 "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror \
    "$ROOT_DIR/v220/test_tts_pipeline.cpp" -pthread -o "$WORK_DIR/test_v220" 2>"$WORK_DIR/v220.err" && \
   timeout 30 "$WORK_DIR/test_v220" >/dev/null; then
  pass "V220_TTS_MOCK"
else
  fail "V220_TTS_MOCK"
fi

# 5. V221 integrated pipeline + AML preflight test
if timeout 30 "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror \
    "$ROOT_DIR/v221/tts/test_v221_pipeline.cpp" -pthread -o "$WORK_DIR/test_v221" 2>"$WORK_DIR/v221.err" && \
   timeout 30 "$WORK_DIR/test_v221" >/dev/null; then
  pass "V221_PIPELINE_MOCK"
else
  fail "V221_PIPELINE_MOCK"
fi

# 6. Dynamic ARM64 ABI lab (real execution ONLY on aarch64)
if [[ "$ARCH" == "aarch64" ]]; then
  if command -v clang++ >/dev/null 2>&1 && \
     timeout 60 clang++ -std=c++17 -O2 -Wall -Wextra \
       "$ROOT_DIR/v2192/lab/abi_lab_arm64.cpp" \
       "$ROOT_DIR/v2192/abi/voice_arm64_fixed.S" \
       "$ROOT_DIR/v2192/abi/voice_arm64_shadow.S" \
       "$ROOT_DIR/v2192/abi/shadow_return_stack.cpp" \
       -pthread -o "$WORK_DIR/abi_lab_arm64" 2>"$WORK_DIR/abi.err" && \
     timeout 60 "$WORK_DIR/abi_lab_arm64"; then
    pass "ARM64_ABI_LAB (real aarch64)"
  else
    fail "ARM64_ABI_LAB"
  fi
else
  skip "ARM64_ABI_LAB (host is $ARCH, not aarch64)"
fi

# 7. Optional ELF audit if .so path passed as arg 1
if [[ $# -ge 1 && -f "$1" ]]; then
  if timeout 20 python3 "$ROOT_DIR/v2192/tools/audit_elf.py" "$1"; then
    pass "ELF_AUDIT ($1)"
  else
    fail "ELF_AUDIT ($1)"
  fi
else
  skip "ELF_AUDIT (no .so path provided)"
fi

echo "=== SUMMARY: PASS=$PASS FAIL=$FAIL SKIP=$SKIP ==="
[[ "$FAIL" -eq 0 ]]
