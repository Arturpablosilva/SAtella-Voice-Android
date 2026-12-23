#pragma once

/*
 * SAtella Voice V221 — AML 1.4/1.5 & GlossHook Preflight Integration Skeleton
 *
 * Strictly enforces:
 * - SATELLA_V219_ALLOW_INSTALL == 0 and SATELLA_V221_ALLOW_INSTALL == 0.
 * - NO GlossHookDelete reference anywhere in this header.
 * - NO assumption that historical offsets match the current device binary.
 * - NO assumption that AML 1.4 and AML 1.5 vtables/interfaces are ABI-identical.
 * - Resident trampolines only; never unload live hook code.
 */

#include "../../v2192/hooks/hook_lifecycle.h"

#include <stdint.h>

#ifndef SATELLA_V221_ALLOW_INSTALL
#define SATELLA_V221_ALLOW_INSTALL 0
#endif

#if SATELLA_V221_ALLOW_INSTALL != 0
#error "SATELLA_V221_ALLOW_INSTALL must remain 0 until device validation completes"
#endif

namespace satella::v221 {

/* Historical reference constants ONLY — NOT proof of compatibility with current APK/mod. */
struct HistoricalGeminiNpcRef {
    static constexpr const char* kHistoricalSha256 =
        "0ac80be0d0d9424fc981592a051dfe9ec5525a6ad6e10c7c246d1e6e0f52430c";
    static constexpr uintptr_t kSite0 = 0x2948cu;
    static constexpr uint32_t  kInsn0 = 0x94000e98u;
    static constexpr uintptr_t kSite1 = 0x295f4u;
    static constexpr uint32_t  kInsn1 = 0x94000e3eu;
    static constexpr uintptr_t kSite2 = 0x29748u;
    static constexpr uint32_t  kInsn2 = 0x94000de9u;
    static constexpr uintptr_t kTargetOffset = 0x2ceecu;
    static constexpr uint32_t  kTargetPrologue = 0xfc180feau;
};

struct PreflightResult {
    bool elfOk{false};
    bool execSegmentOk{false};
    bool insnsMatch{false};
    bool branchTargetsMatch{false};
    bool prologueMatch{false};
    bool originalPtrValid{false};
    bool amlCompatVerified{false};
    bool allowInstall{false};

    bool canPatch() const {
        return elfOk && execSegmentOk && insnsMatch && branchTargetsMatch &&
               prologueMatch && originalPtrValid && amlCompatVerified &&
               allowInstall && (SATELLA_V219_ALLOW_INSTALL == 0 ? false : true) &&
               (SATELLA_V221_ALLOW_INSTALL == 0 ? false : true);
    }
};

/*
 * Decode ARM64 BL (imm26) target address from instruction word and PC.
 * Returns 0 if `insn` is not an unconditional BL (opcode top 6 bits == 0b100101).
 */
static inline uintptr_t decodeArm64BlTarget(uintptr_t pc, uint32_t insn) {
    if ((insn & 0xfc000000u) != 0x94000000u) {
        return 0u;
    }
    int32_t imm26 = static_cast<int32_t>(insn & 0x03ffffffu);
    if (imm26 & 0x02000000) {
        imm26 |= ~0x03ffffff;
    }
    const int64_t offset = static_cast<int64_t>(imm26) << 2;
    return static_cast<uintptr_t>(static_cast<int64_t>(pc) + offset);
}

static inline bool verifyHistoricalBlTargets() {
    const uintptr_t t0 = decodeArm64BlTarget(
        HistoricalGeminiNpcRef::kSite0, HistoricalGeminiNpcRef::kInsn0);
    const uintptr_t t1 = decodeArm64BlTarget(
        HistoricalGeminiNpcRef::kSite1, HistoricalGeminiNpcRef::kInsn1);
    const uintptr_t t2 = decodeArm64BlTarget(
        HistoricalGeminiNpcRef::kSite2, HistoricalGeminiNpcRef::kInsn2);
    return t0 == HistoricalGeminiNpcRef::kTargetOffset &&
           t1 == HistoricalGeminiNpcRef::kTargetOffset &&
           t2 == HistoricalGeminiNpcRef::kTargetOffset;
}

static inline PreflightResult runStaticPreflightDisabled() {
    PreflightResult r{};
    r.branchTargetsMatch = verifyHistoricalBlTargets();
    r.allowInstall = false;
    return r;
}

} // namespace satella::v221
