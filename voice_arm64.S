.text
.p2align 2
.global SAtellaVoiceEntry
.hidden SAtellaVoiceEntry
.hidden SAtellaVoiceCapture
.hidden g_voiceOriginal
.type SAtellaVoiceEntry,%function

SAtellaVoiceEntry:
.cfi_startproc
    stp x29,x30,[sp,#-64]!
.cfi_def_cfa_offset 64
.cfi_offset 29,-64
.cfi_offset 30,-56
    mov x29,sp
    stp x19,x20,[sp,#16]
.cfi_offset 19,-48
.cfi_offset 20,-40

    mov x19,x8
    mov w20,w2

    adrp x16,g_voiceOriginal
    ldr x16,[x16,:lo12:g_voiceOriginal]
    blr x16

    stp x0,x1,[sp,#32]
    mov w0,w20
    mov x1,x19
    bl SAtellaVoiceCapture

    ldp x0,x1,[sp,#32]
    ldp x19,x20,[sp,#16]
.cfi_restore 19
.cfi_restore 20
    ldp x29,x30,[sp],#64
.cfi_def_cfa_offset 0
.cfi_restore 29
.cfi_restore 30
    ret
.cfi_endproc
.size SAtellaVoiceEntry,.-SAtellaVoiceEntry
.section .note.GNU-stack,"",%progbits
