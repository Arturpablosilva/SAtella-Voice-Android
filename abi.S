
.text
.macro SITE name,target
.global \name
.global \name\()_branch
.hidden \target
.type \name,%function
.p2align 2
\name:
    stp x29,x30,[sp,#-16]!
    mov x29,sp
\name\()_branch:
    bl \target
    ldp x29,x30,[sp],#16
    ret
.size \name,.-\name
.endm

SITE struct_site,struct_target
SITE simd_site,simd_target
SITE pair_site,pair_target

.section .note.GNU-stack,"",%progbits
