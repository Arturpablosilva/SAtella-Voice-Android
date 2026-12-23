#pragma once

/*
 * SAtella Voice V219.2 — ARM64 ABI Wrapper Contracts
 *
 * Independent V219.2 implementation continuing from V218 baseline
 * (commit 32b03eb7de1ab2cf2d30c6c5d82cebb81b0b62b1).
 *
 * Installation MUST remain blocked until Moto G54 5G runtime validation.
 */

#include <stddef.h>
#include <stdint.h>

#ifndef SATELLA_V219_ALLOW_INSTALL
#define SATELLA_V219_ALLOW_INSTALL 0
#endif

#if SATELLA_V219_ALLOW_INSTALL != 0
#error "SATELLA_V219_ALLOW_INSTALL must remain 0 during offline V219.2 development"
#endif

/* Bounded shadow return stack limits (zero dynamic allocation). */
#define SATELLA_SRS_MAX_THREADS 64u
#define SATELLA_SRS_CAPACITY    32u

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Shared atomic state read by both ARM64 wrappers using acquire loads (ldar).
 * Must be written only with release ordering after full validation.
 */
extern uintptr_t g_satellaVoiceOriginal;
extern uint32_t  g_satellaVoiceCaptureEnabled;

/*
 * Callback invoked by both wrappers after the original function returns.
 * Implementations MUST preserve errno and avoid modifying caller-visible state.
 */
void SAtellaVoiceCaptureV2192(uint32_t model, uintptr_t result);

/*
 * Wrapper A — Fixed ABI frame (256-byte frame while enabled; tail-branch bypass when disabled).
 * Preserves X0-X8, Q0-Q7, NZCV, FPSR, FPCR across SAtellaVoiceCaptureV2192.
 * LIMITATION: Shifts SP by -256 bytes before calling original when enabled,
 *             so stack-passed arguments are NOT forwarded while enabled.
 */
void SAtellaVoiceEntryFixed(void);

/*
 * Wrapper B — Experimental Shadow Return Stack (tail-branch with original SP).
 * EXPERIMENTAL ONLY: Do NOT use in production due to unresolved unwind/exception/longjmp risks.
 */
void SAtellaVoiceEntryShadow(void);
void SAtellaVoiceShadowReturn(void);

/*
 * Shadow Return Stack runtime helpers called from voice_arm64_shadow.S.
 * Both preserve errno and perform zero dynamic memory allocation.
 *
 * satella_srs_push:
 *   Returns 1 if frame was pushed (caller must redirect x30 to SAtellaVoiceShadowReturn).
 *   Returns 0 to bypass safely (disabled, uninitialized, pool exhausted, depth full, or re-entrant capture).
 *
 * satella_srs_pop_and_capture:
 *   Matches current_sp against the thread's LIFO stack (discarding orphaned deeper entries
 *   left by exceptions/longjmp when current_sp > frame.expected_sp).
 *   Invokes SAtellaVoiceCaptureV2192 if capture is still enabled and returns orig_lr.
 *   Returns 0 only on fatal state corruption/underflow (caller traps with brk #0x2).
 */
uint32_t  satella_srs_push(uintptr_t orig_lr,
                           uintptr_t expected_sp,
                           uint32_t  model,
                           uintptr_t x8_entry);
uintptr_t satella_srs_pop_and_capture(uintptr_t current_sp);

/*
 * Lifecycle and validation helpers.
 */
int  satella_srs_init(void);
void satella_srs_reset_for_test(void);

/*
 * Validates a candidate original function pointer before publishing it for the wrappers.
 * Rejects NULL and non-4-byte-aligned addresses (ARM64 instructions are 4-byte aligned).
 * Publishes with release ordering only on success.
 * Returns 1 on success, 0 on rejection (leaving g_satellaVoiceOriginal unchanged).
 */
int  satella_validate_and_publish_original(uintptr_t candidate);

/*
 * Enables or disables the capture gate with release ordering.
 * Enabling is refused (returns 0) if g_satellaVoiceOriginal is NULL.
 */
int  satella_set_capture_enabled(uint32_t enabled);

struct SatellaSrsStats {
    uint64_t pushed;
    uint64_t popped;
    uint64_t bypassedDisabled;
    uint64_t bypassedNoInit;
    uint64_t bypassedNoThreadSlot;
    uint64_t bypassedDepthFull;
    uint64_t bypassedInCapture;
    uint64_t bypassedInvalidLr;
    uint64_t orphanDiscarded;
    uint64_t underflows;
};

void satella_srs_get_stats(struct SatellaSrsStats* out);

#ifdef __cplusplus
} /* extern "C" */
#endif
