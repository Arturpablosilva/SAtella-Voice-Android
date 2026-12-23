.text
.p2align 2
.global satella_test_register_target
.type satella_test_register_target,%function
satella_test_register_target:
    hint #34
    mov x0, #10
    mov x1, #11
    mov x2, #12
    mov x3, #13
    mov x4, #14
    mov x5, #15
    mov x6, #16
    mov x7, #17
    mov x8, #18
    movi v0.16b, #0x20
    movi v1.16b, #0x21
    movi v2.16b, #0x22
    movi v3.16b, #0x23
    movi v4.16b, #0x24
    movi v5.16b, #0x25
    movi v6.16b, #0x26
    movi v7.16b, #0x27
    mov x16, #0xa0000000
    msr nzcv, x16
    mov x16, #1
    msr fpsr, x16
    mov x16, #0x400000
    msr fpcr, x16
    ret
.size satella_test_register_target, .-satella_test_register_target

// void probe(entry, uint64_t out[28]); record caller-visible state without
// executing any flag-changing instructions after the call, then restore FP state.
.p2align 2
.global satella_test_register_probe
.type satella_test_register_probe,%function
satella_test_register_probe:
    hint #34
    stp x29, x30, [sp, #-48]!
    stp x19, x20, [sp,#16]
    stp x21, x22, [sp,#32]
    mov x29, sp
    mov x19, x1
    mov x20, x0
    mrs x21, fpsr
    mrs x22, fpcr
    mov x8, #0
    mov x2, #0
    blr x20
    stp x0,x1,[x19,#0]
    stp x2,x3,[x19,#16]
    stp x4,x5,[x19,#32]
    stp x6,x7,[x19,#48]
    str x8,[x19,#64]
    mrs x16,nzcv
    str x16,[x19,#72]
    mrs x16,fpsr
    str x16,[x19,#80]
    mrs x16,fpcr
    str x16,[x19,#88]
    stp q0,q1,[x19,#96]
    stp q2,q3,[x19,#128]
    stp q4,q5,[x19,#160]
    stp q6,q7,[x19,#192]
    msr fpsr,x21
    msr fpcr,x22
    ldp x21,x22,[sp,#32]
    ldp x19,x20,[sp,#16]
    ldp x29,x30,[sp],#48
    ret
.size satella_test_register_probe, .-satella_test_register_probe

.section .note.GNU-stack,"",%progbits
