# SAtella Voice Android

Experimental native dialogue monitor for GTA SA Android ARM64.

Baseline: V2.1.8.
Status: offline development only. Installation blocked.

Validated laboratory results:
- V216: 4/4 stress scenarios, 1200000 calls.
- V217: X8, X0/X1 and SIMD laboratory tests.
- V217: 360000 concurrent function calls.
- Native queue: 17/17 offline tests.
- V218: experimental AArch64 shared library compiled.

Known blockers:
- Actual voice_arm64.S wrapper ABI still needs validation.
- GlossHookDisable restores behavior, not original BL bytes.
- GlossHookDelete caused failures in earlier experiments.
- V218 contains Termux RUNPATH and libc++_shared dependency.
- Actual AML runtime compatibility remains unverified.
- No real GTA hooks or installation approved.

Only authorized source files are included.
External AML and GlossHook dependencies are not bundled.
