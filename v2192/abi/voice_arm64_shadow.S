/*
 * SAtella Voice V219.2 — Wrapper B: Shadow Return Stack (EXPERIMENTAL ONLY)
 *
 * Independent reconstruction continuing from V218 (32b03eb).
 * DO NOT USE IN PRODUCTION while unwind/exception/longjmp/PAC risks remain unresolved.
 *
 * Design:
 * - BTI landing pad (hint #38 = bti jc) at entry; (hint #34 = bti c) at return stub.
 * - Acquire loads (ldar) of g_satellaVoiceOriginal and g_satellaVoiceCaptureEnabled.
 * - Null original traps deterministically via brk #0x1 (never invents return values).
 * - When disabled: pure tail-branch (br x16) with original SP, LR, X0-X8, Q0-Q7, NZCV.
 * - When enabled: uses a temporary 256-byte frame below SP (AAPCS64 has no red zone)
 *   only to invoke satella_srs_push(orig_lr, expected_sp, model, x8_entry).
 *   Then restores ALL registers (X0-X8, Q0-Q7, NZCV, FPSR, FPCR, X29) and exact SP_orig:
 *   - If push returned 0 (bypass: disabled/full/uninit/re-entrant): keeps orig_lr and br x16.
 *   - If push returned 1: sets x30 = SAtellaVoiceShadowReturn and tail-branches br x16.
 *   The original function executes with exact original SP and all stack arguments intact.
 * - When the original returns, SAtellaVoiceShadowReturn saves return state in a temporary
 *   256-byte frame, calls satella_srs_pop_and_capture(current_sp), places orig_lr into the
 *   saved X30 slot, restores all registers + SP_orig, and executes ret to the real caller.
 * - If satella_srs_pop_and_capture returns 0 (corrupted/empty shadow stack), traps brk #0x2.
 * - Never reads or modifies platform register X18 (Android ShadowCallStack).
 *
 * UNRESOLVED RISKS (BLOCKING PRODUCTION USE):
 * - C++ exceptions / DWARF unwinding through SAtellaVoiceShadowReturn cannot recover orig_lr
 *   because no wrapper frame exists on SP while the original executes.
 * - longjmp / thread cancellation / pthread_exit can leave orphaned slots (mitigated only
 *   partially by expected_sp matching on push/pop).
 * - Redirecting X30 interacts with hardware RAS prediction and debuggers/tombstones.
 * - Full PAC compatibility across arbitrary callees is unverified.
 */

.text
.p2align 2
.global SAtellaVoiceEntryShadow
.hidden SAtellaVoiceEntryShadow
.global SAtellaVoiceShadowReturn
.hidden SAtellaVoiceShadowReturn
.hidden satella_srs_push
.hidden satella_srs_pop_and_capture
.hidden g_satellaVoiceOriginal
.hidden g_satellaVoiceCaptureEnabled
.type SAtellaVoiceEntryShadow,%function

SAtellaVoiceEntryShadow:
.cfi_startproc
    hint #38                            // bti jc (NOP on non-BTI cores)

    adrp x16, g_satellaVoiceOriginal
    add  x16, x16, :lo12:g_satellaVoiceOriginal
    ldar x16, [x16]
    cbz  x16, .Lsrs_null_original

    adrp x17, g_satellaVoiceCaptureEnabled
    add  x17, x17, :lo12:g_satellaVoiceCaptureEnabled
    ldar w17, [x17]
    cbz  w17, .Lsrs_direct_bypass

    // Temporary 256-byte prologue frame (restored to exact SP_orig before br x16).
    // Layout:
    //   [sp,   #0..#15]  x29, x30 (caller FP, orig_lr)
    //   [sp,  #16..#143] q0..q7
    //   [sp, #144..#207] x0..x7
    //   [sp, #208..#223] x8, nzcv
    //   [sp, #224..#239] fpsr, fpcr
    //   [sp, #240..#255] push status (w0), padding
    stp  x29, x30, [sp, #-256]!
.cfi_def_cfa_offset 256
.cfi_offset 29, -256
.cfi_offset 30, -248
    mov  x29, sp

    stp  q0, q1, [sp, #16]
    stp  q2, q3, [sp, #48]
    stp  q4, q5, [sp, #80]
    stp  q6, q7, [sp, #112]
    stp  x0, x1, [sp, #144]
    stp  x2, x3, [sp, #160]
    stp  x4, x5, [sp, #176]
    stp  x6, x7, [sp, #192]
    mrs  x16, nzcv
    stp  x8, x16, [sp, #208]
    mrs  x16, fpsr
    mrs  x17, fpcr
    stp  x16, x17, [sp, #224]

    // uint32_t satella_srs_push(orig_lr, expected_sp, model, x8_entry)
    ldr  x0, [sp, #8]                   // orig_lr
    add  x1, sp, #256                   // expected_sp == SP_orig
    ldr  w2, [sp, #160]                 // model (entry w2)
    ldr  x3, [sp, #208]                 // x8_entry (entry x8 / SRET)
    bl   satella_srs_push
    str  w0, [sp, #240]                 // 1 = pushed, 0 = bypass

    // Restore FPSR, FPCR (only if changed), NZCV, X0-X8, Q0-Q7.
    ldp  x16, x17, [sp, #224]
    msr  fpsr, x16
    mrs  x0, fpcr
    cmp  x0, x17
    b.eq .Lsrs_entry_fpcr_ok
    msr  fpcr, x17
.Lsrs_entry_fpcr_ok:
    ldp  x8, x16, [sp, #208]
    msr  nzcv, x16
    ldp  x6, x7, [sp, #192]
    ldp  x4, x5, [sp, #176]
    ldp  x2, x3, [sp, #160]
    ldp  x0, x1, [sp, #144]
    ldp  q6, q7, [sp, #112]
    ldp  q4, q5, [sp, #80]
    ldp  q2, q3, [sp, #48]
    ldp  q0, q1, [sp, #16]

    // Reload push status and original target without modifying NZCV or arg registers.
    ldr  w17, [sp, #240]
    adrp x16, g_satellaVoiceOriginal
    add  x16, x16, :lo12:g_satellaVoiceOriginal
    ldar x16, [x16]
    cbnz x16, .Lsrs_orig_ok
    brk  #0x1                           // Deterministic fatal trap (frame still intact for backtrace).
.Lsrs_orig_ok:

    // Restore caller FP, orig_lr, and EXACT original SP (stack args untouched!).
    ldp  x29, x30, [sp], #256
.cfi_def_cfa_offset 0
.cfi_restore 29
.cfi_restore 30

    cbz  w17, .Lsrs_tail_branch         // Bypass: keep orig_lr untouched

    // Redirect return through shadow return stub (does not modify NZCV or SP).
    adrp x30, SAtellaVoiceShadowReturn
    add  x30, x30, :lo12:SAtellaVoiceShadowReturn

.Lsrs_tail_branch:
    br   x16

.Lsrs_direct_bypass:
    br   x16

.Lsrs_null_original:
    brk  #0x1                           // Deterministic fatal trap; no fake return value.
.cfi_endproc
.size SAtellaVoiceEntryShadow, .-SAtellaVoiceEntryShadow

.p2align 2
.type SAtellaVoiceShadowReturn,%function
SAtellaVoiceShadowReturn:
.cfi_startproc
    // Real caller LR is held in the per-thread shadow stack, not in X30 or on SP.
.cfi_undefined 30
    hint #34                            // bti c (NOP on non-BTI cores)

    stp  x29, x30, [sp, #-256]!
.cfi_def_cfa_offset 256
.cfi_offset 29, -256
    mov  x29, sp

    stp  q0, q1, [sp, #16]
    stp  q2, q3, [sp, #48]
    stp  q4, q5, [sp, #80]
    stp  q6, q7, [sp, #112]
    stp  x0, x1, [sp, #144]
    stp  x2, x3, [sp, #160]
    stp  x4, x5, [sp, #176]
    stp  x6, x7, [sp, #192]
    mrs  x16, nzcv
    stp  x8, x16, [sp, #208]
    mrs  x16, fpsr
    mrs  x17, fpcr
    stp  x16, x17, [sp, #224]

    // uintptr_t satella_srs_pop_and_capture(current_sp)
    add  x0, sp, #256                   // current_sp == SP_orig
    bl   satella_srs_pop_and_capture
    cbnz x0, .Lsrs_ret_lr_ok
    brk  #0x2                           // Shadow stack underflow/mismatch trap (CFA still 256, r30 undefined).
.Lsrs_ret_lr_ok:
    str  x0, [sp, #8]                   // Store recovered orig_lr into saved x30 slot
.cfi_offset 30, -248

    // Restore FPSR, FPCR (only if changed), NZCV, X0-X8, Q0-Q7.
    ldp  x16, x17, [sp, #224]
    msr  fpsr, x16
    mrs  x0, fpcr
    cmp  x0, x17
    b.eq .Lsrs_ret_fpcr_ok
    msr  fpcr, x17
.Lsrs_ret_fpcr_ok:
    ldp  x8, x16, [sp, #208]
    msr  nzcv, x16
    ldp  x6, x7, [sp, #192]
    ldp  x4, x5, [sp, #176]
    ldp  x2, x3, [sp, #160]
    ldp  x0, x1, [sp, #144]
    ldp  q6, q7, [sp, #112]
    ldp  q4, q5, [sp, #80]
    ldp  q2, q3, [sp, #48]
    ldp  q0, q1, [sp, #16]

    // Restore caller FP, recovered orig_lr, and exact SP_orig, then return to caller.
    ldp  x29, x30, [sp], #256
.cfi_def_cfa_offset 0
.cfi_restore 29
.cfi_restore 30
    ret
.cfi_endproc
.size SAtellaVoiceShadowReturn, .-SAtellaVoiceShadowReturn

.section .note.GNU-stack,"",%progbits
