/*
 * SAtella Voice V219.2 — Wrapper A: Fixed ABI Frame (Experimental)
 *
 * Independent reconstruction continuing from V218 (32b03eb).
 *
 * Design:
 * - BTI landing pad (hint #38 = bti jc) at entry; NOP on ARMv8.0-v8.4.
 * - Acquire load (ldar) of g_satellaVoiceOriginal and g_satellaVoiceCaptureEnabled.
 * - Null original traps deterministically via brk #0x1 (never invents return values).
 *   Installation MUST validate g_satellaVoiceOriginal before patching.
 * - When capture is disabled (gate == 0): immediate tail-branch (br x16) with
 *   original SP, preserving stack arguments, X0-X8, Q0-Q7, NZCV, X18, X29, X30.
 * - When capture is enabled (gate != 0): allocates a 256-byte 16-byte-aligned frame,
 *   saves entry X8 (SRET pointer) and W2 (model), calls original via blr x16,
 *   then re-checks gate. If still enabled, preserves X0-X8, Q0-Q7, NZCV, FPSR, FPCR
 *   across SAtellaVoiceCaptureV2192(model, entry_x8).
 * - Never reads or modifies platform register X18 (Android ShadowCallStack).
 * - errno is preserved by SAtellaVoiceCaptureV2192.
 *
 * KNOWN LIMITATION (DO NOT ASSUME UNIVERSAL COMPATIBILITY):
 * - While capture is enabled, SP is shifted by -256 bytes before blr x16.
 *   Any callee expecting stack-passed arguments (e.g., >8 GP args, >8 FP args,
 *   or composite args spilled to stack) will read this wrapper's frame instead.
 * - Upper 64 bits of Q8-Q15 are caller-saved under AAPCS64 and not preserved.
 * - PAC (paciasp/autiasp) is intentionally omitted here; full PAC/BTI deployment
 *   requires verifying target CPU HWCAP and consistent toolchain flags across the .so.
 */

.text
.p2align 2
.global SAtellaVoiceEntryFixed
.hidden SAtellaVoiceEntryFixed
.hidden SAtellaVoiceCaptureV2192
.hidden g_satellaVoiceOriginal
.hidden g_satellaVoiceCaptureEnabled
.type SAtellaVoiceEntryFixed,%function

SAtellaVoiceEntryFixed:
.cfi_startproc
    hint #38                            // bti jc (NOP on non-BTI cores)

    adrp x16, g_satellaVoiceOriginal
    add  x16, x16, :lo12:g_satellaVoiceOriginal
    ldar x16, [x16]
    cbz  x16, .Lfixed_null_original

    adrp x17, g_satellaVoiceCaptureEnabled
    add  x17, x17, :lo12:g_satellaVoiceCaptureEnabled
    ldar w17, [x17]
    cbz  w17, .Lfixed_bypass

    // Capture enabled: allocate 256-byte frame (16-byte aligned).
    // Frame layout:
    //   [sp,   #0..#15]  x29, x30
    //   [sp,  #16..#31]  x19, x20
    //   [sp,  #32..#159] q0..q7
    //   [sp, #160..#223] x0..x7
    //   [sp, #224..#239] x8, nzcv
    //   [sp, #240..#255] fpsr, fpcr
    stp  x29, x30, [sp, #-256]!
.cfi_def_cfa_offset 256
.cfi_offset 29, -256
.cfi_offset 30, -248
    mov  x29, sp
    stp  x19, x20, [sp, #16]
.cfi_offset 19, -240
.cfi_offset 20, -232

    mov  x19, x8                        // Preserve entry X8 (SRET pointer)
    mov  w20, w2                        // Preserve entry W2 (model id)

    blr  x16                            // Call original (SP shifted by -256!)

    // Re-check atomic gate before paying register-spill cost (does not touch NZCV).
    adrp x16, g_satellaVoiceCaptureEnabled
    add  x16, x16, :lo12:g_satellaVoiceCaptureEnabled
    ldar w16, [x16]
    cbz  w16, .Lfixed_epilogue

    // Save SIMD/FP argument & return registers Q0-Q7 (covers float/double/HFA/128-bit).
    stp  q0, q1, [sp, #32]
    stp  q2, q3, [sp, #64]
    stp  q4, q5, [sp, #96]
    stp  q6, q7, [sp, #128]

    // Save GP registers X0-X8 and condition/FP status flags.
    stp  x0, x1, [sp, #160]
    stp  x2, x3, [sp, #176]
    stp  x4, x5, [sp, #192]
    stp  x6, x7, [sp, #208]
    mrs  x16, nzcv
    stp  x8, x16, [sp, #224]
    mrs  x16, fpsr
    mrs  x17, fpcr
    stp  x16, x17, [sp, #240]

    // Invoke capture callback (must preserve errno).
    mov  w0, w20
    mov  x1, x19
    bl   SAtellaVoiceCaptureV2192

    // Restore FPSR, and FPCR only if modified (avoids pipeline flush when unchanged).
    // Note: cmp clobbers NZCV, which is restored immediately afterward.
    ldp  x16, x17, [sp, #240]
    msr  fpsr, x16
    mrs  x0, fpcr
    cmp  x0, x17
    b.eq .Lfixed_fpcr_ok
    msr  fpcr, x17
.Lfixed_fpcr_ok:

    // Restore X8, NZCV, X0-X7, and Q0-Q7.
    ldp  x8, x16, [sp, #224]
    msr  nzcv, x16
    ldp  x6, x7, [sp, #208]
    ldp  x4, x5, [sp, #192]
    ldp  x2, x3, [sp, #176]
    ldp  x0, x1, [sp, #160]
    ldp  q6, q7, [sp, #128]
    ldp  q4, q5, [sp, #96]
    ldp  q2, q3, [sp, #64]
    ldp  q0, q1, [sp, #32]

.Lfixed_epilogue:
    ldp  x19, x20, [sp, #16]
.cfi_restore 19
.cfi_restore 20
    ldp  x29, x30, [sp], #256
.cfi_def_cfa_offset 0
.cfi_restore 29
.cfi_restore 30
    ret

.Lfixed_bypass:
    br   x16

.Lfixed_null_original:
    brk  #0x1                           // Deterministic fatal trap; no fake return value.
.cfi_endproc
.size SAtellaVoiceEntryFixed, .-SAtellaVoiceEntryFixed

.section .note.GNU-stack,"",%progbits
