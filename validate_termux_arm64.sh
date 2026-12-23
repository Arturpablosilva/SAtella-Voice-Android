#!/usr/bin/env bash
# SAtella Voice V219.2 / V220 — Single-Entry Offline Termux ARM64 Validation Script
# - No dependency installation
# - No credential/network access
# - No modifications to installed mods, GTA, or repository sources
# - Isolated output directory
set -u

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT_DIR="${SATELLA_VALIDATE_OUT:-$(mktemp -d "${TMPDIR:-/tmp}/satella_v2192_XXXXXX")}"
mkdir -p "$OUT_DIR"

PASS=0
FAIL=0
SKIP=0
SUMMARY="$OUT_DIR/summary.txt"
: > "$SUMMARY"

rec() {
    local status="$1" name="$2" detail="${3:-}"
    printf '[%s] %s %s\n' "$status" "$name" "$detail" | tee -a "$SUMMARY"
    case "$status" in
        PASS) PASS=$((PASS + 1)) ;;
        FAIL) FAIL=$((FAIL + 1)) ;;
        SKIP) SKIP=$((SKIP + 1)) ;;
    esac
}

echo "=== SAtella V219.2/V220 Offline Validation ===" | tee -a "$SUMMARY"
echo "ARCH=$(uname -m) OUT_DIR=$OUT_DIR" | tee -a "$SUMMARY"

# 1. Verify V218 SHA256
if (cd "$REPO_ROOT" && sha256sum -c v2192/V218_SHA256SUMS.txt > "$OUT_DIR/v218_sha.log" 2>&1); then
    rec PASS "V218_SHA256" "12/12 intact"
else
    rec FAIL "V218_SHA256" "see $OUT_DIR/v218_sha.log"
fi

CXX=""
if command -v clang++ >/dev/null 2>&1; then CXX="clang++"
elif command -v g++ >/dev/null 2>&1; then CXX="g++"
fi

if [[ -z "$CXX" ]]; then
    rec SKIP "CXX_TESTS" "no clang++ or g++ available"
else
    # 2. SRS host logic
    if "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror -pthread \
        "$REPO_ROOT/v2192/abi/shadow_return_stack.cpp" \
        "$REPO_ROOT/v2192/abi/test_srs_logic.cpp" \
        -o "$OUT_DIR/test_srs" > "$OUT_DIR/srs.log" 2>&1 && "$OUT_DIR/test_srs" >> "$OUT_DIR/srs.log" 2>&1; then
        rec PASS "SRS_LOGIC" "$CXX"
    else
        rec FAIL "SRS_LOGIC" "see $OUT_DIR/srs.log"
    fi

    # 3. MPSC queue tests
    if "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror -pthread \
        "$REPO_ROOT/v2192/queue/test_mpsc_queue.cpp" \
        -o "$OUT_DIR/test_mpsc" > "$OUT_DIR/mpsc.log" 2>&1 && "$OUT_DIR/test_mpsc" >> "$OUT_DIR/mpsc.log" 2>&1; then
        rec PASS "MPSC_QUEUE" "$CXX"
    else
        rec FAIL "MPSC_QUEUE" "see $OUT_DIR/mpsc.log"
    fi

    # 4. Hook lifecycle & bounded logger tests
    if "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror -pthread \
        "$REPO_ROOT/v2192/hooks/test_hook_lifecycle.cpp" \
        -o "$OUT_DIR/test_lc" > "$OUT_DIR/lc.log" 2>&1 && "$OUT_DIR/test_lc" >> "$OUT_DIR/lc.log" 2>&1; then
        rec PASS "HOOK_LIFECYCLE" "$CXX"
    else
        rec FAIL "HOOK_LIFECYCLE" "see $OUT_DIR/lc.log"
    fi

    # 5. V220 offline TTS pipeline tests
    if "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror -pthread \
        "$REPO_ROOT/v220/test_tts_pipeline.cpp" \
        -o "$OUT_DIR/test_v220" > "$OUT_DIR/v220.log" 2>&1 && "$OUT_DIR/test_v220" >> "$OUT_DIR/v220.log" 2>&1; then
        rec PASS "V220_TTS_MOCK" "$CXX"
    else
        rec FAIL "V220_TTS_MOCK" "see $OUT_DIR/v220.log"
    fi

    # 6. Standalone ARM64 ABI lab (executes only on aarch64)
    if [[ "$(uname -m)" == "aarch64" ]]; then
        if clang++ -std=c++17 -O2 -pthread -fno-exceptions -fno-rtti \
            "$REPO_ROOT/v2192/lab/abi_lab_arm64.cpp" \
            "$REPO_ROOT/v2192/abi/shadow_return_stack.cpp" \
            "$REPO_ROOT/v2192/abi/voice_arm64_fixed.S" \
            "$REPO_ROOT/v2192/abi/voice_arm64_shadow.S" \
            -o "$OUT_DIR/abi_lab_arm64" > "$OUT_DIR/abi_lab.log" 2>&1 && \
            "$OUT_DIR/abi_lab_arm64" >> "$OUT_DIR/abi_lab.log" 2>&1; then
            rec PASS "ARM64_ABI_LAB" "executed on aarch64"
        else
            rec FAIL "ARM64_ABI_LAB" "see $OUT_DIR/abi_lab.log"
        fi
    else
        rec SKIP "ARM64_ABI_LAB" "requires aarch64 (current=$(uname -m))"
    fi
fi

# 7. ELF Audit (optional target passed as $1)
if [[ -n "${1:-}" && -f "$1" ]] && command -v python3 >/dev/null 2>&1; then
    if python3 "$REPO_ROOT/v2192/tools/audit_elf.py" "$1" > "$OUT_DIR/elf_audit.log" 2>&1; then
        rec PASS "ELF_AUDIT" "$1"
    else
        rec FAIL "ELF_AUDIT" "see $OUT_DIR/elf_audit.log"
    fi
else
    rec SKIP "ELF_AUDIT" "no .so argument provided"
fi

echo "TOTAL: PASS=$PASS FAIL=$FAIL SKIP=$SKIP" | tee -a "$SUMMARY"
echo "REPORT: $SUMMARY"
[[ "$FAIL" -eq 0 ]]
