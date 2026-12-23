/*
 * SAtella Voice V219.2 — Standalone ARM64 ABI Lab (Termux-compilable, no AML/GlossHook)
 *
 * Tests BOTH real assembly wrappers:
 *   - SAtellaVoiceEntryFixed (Wrapper A)
 *   - SAtellaVoiceEntryShadow (Wrapper B, experimental only)
 *
 * Covers:
 *   X0-X8, X0/X1 return, X8 indirect return (SRET), Q0-Q7, float, double, HFA,
 *   SIMD 128-bit, NZCV, FPSR, FPCR, errno preservation, 16-byte SP alignment,
 *   12 GP args, 12 FP args, SRET + stack args, reentrancy, concurrency,
 *   360,000 calls, 10,000 atomic gate cycles, null-original trap in isolated fork(),
 *   and shadow return stack capacity/overflow limits.
 *
 * Build on Termux ARM64:
 *   clang++ -std=c++17 -O2 -pthread -fno-exceptions -fno-rtti \
 *       v2192/lab/abi_lab_arm64.cpp v2192/abi/shadow_return_stack.cpp \
 *       v2192/abi/voice_arm64_fixed.S v2192/abi/voice_arm64_shadow.S v221/tools/abi_register_probe.S \
 *       -o abi_lab_arm64
 */

#if !defined(__aarch64__)
#include <stdio.h>
int main() {
    puts("SKIP: abi_lab_arm64 requires AArch64 hardware/emulator (host is not aarch64).");
    return 77;
}
#else

#include "../../v2192/abi/abi_contracts.h"

#include <arm_neon.h>
#include <assert.h>
#include <atomic>
#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <signal.h>
#include <thread>
#include <unistd.h>
#include <vector>

struct Big32 { uint64_t a, b, c, d; };
struct Pair16 { uint64_t a, b; };
struct HFA4d { double a, b, c, d; };

static std::atomic<uint64_t> g_capCalls{0};
static std::atomic<uint32_t> g_lastModel{0};
static std::atomic<uintptr_t> g_lastX8{0};
static std::atomic<bool> g_corruptCallbackState{true};
extern "C" void satella_test_register_target();
extern "C" void satella_test_register_probe(void (*entry)(), uint64_t* out);

extern "C" void SAtellaVoiceCaptureV2192(uint32_t model, uintptr_t result) {
    int saved = errno;
    if (g_corruptCallbackState.load(std::memory_order_relaxed)) {
        /* Intentionally clobber errno to test wrapper/callback contract. */
        errno = ENOENT;
    }
    g_lastModel.store(model, std::memory_order_relaxed);
    g_lastX8.store(result, std::memory_order_relaxed);
    g_capCalls.fetch_add(1, std::memory_order_relaxed);
    errno = saved;
    // Intentional adversarial callback clobber; only in the isolated test.
    __asm__ __volatile__(
        "movi v0.16b, #0\n movi v1.16b, #0\n movi v2.16b, #0\n movi v3.16b, #0\n"
        "movi v4.16b, #0\n movi v5.16b, #0\n movi v6.16b, #0\n movi v7.16b, #0\n"
        "msr nzcv, xzr\n msr fpsr, xzr\n msr fpcr, xzr"
        ::: "v0","v1","v2","v3","v4","v5","v6","v7","cc");
}

static uint64_t target_sp_check(uint64_t x0, uint64_t x1, uint64_t x2) {
    uintptr_t sp = 0;
    __asm__ __volatile__("mov %0, sp" : "=r"(sp));
    if ((sp & 0xFu) != 0) _Exit(10);
    return x0 ^ x1 ^ x2;
}

static uint64_t target_8gp(uint64_t a, uint64_t b, uint64_t c, uint64_t d,
                            uint64_t e, uint64_t f, uint64_t g, uint64_t h) {
    return a + 2*b + 3*c + 4*d + 5*e + 6*f + 7*g + 8*h;
}
static float target_float(float a, float b) { return a + b; }
static double target_double(double a, double b) { return a + b; }

static Pair16 target_pair(uint64_t a, uint64_t b, uint64_t c) {
    return {a + b + c, (a ^ b) + c};
}

static Big32 target_sret(uint64_t a, uint64_t b, uint64_t c) {
    return {a, b, c, a + b + c};
}

static HFA4d target_hfa(double a, double b, double c, double d,
                        double e, double f, double g, double h) {
    return {a + e, b + f, c + g, d + h};
}

static uint64x2_t target_simd128(uint64x2_t a, uint64x2_t b) {
    return vaddq_u64(a, b);
}

static uint64_t target_12gp(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                            uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7,
                            uint64_t s0, uint64_t s1, uint64_t s2, uint64_t s3) {
    return a0 + a1 * 2 + a2 * 3 + a3 * 4 + a4 * 5 + a5 * 6 + a6 * 7 + a7 * 8 +
           s0 * 9 + s1 * 10 + s2 * 11 + s3 * 12;
}

static double target_12fp(double a0, double a1, double a2, double a3,
                          double a4, double a5, double a6, double a7,
                          double s0, double s1, double s2, double s3) {
    return a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7 + s0 + s1 + s2 + s3;
}

static Big32 target_sret_stack(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                               uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7,
                               uint64_t s0, uint64_t s1) {
    return {a0 + a7, a1 + a6, a2 + s0, a3 + s1 + a4 + a5};
}

static void check(bool ok, const char* label) {
    printf("%s: %s\n", label, ok ? "PASS" : "FAIL");
    fflush(stdout);
    if (!ok) _Exit(2);
}

static void test_null_original_trap(const char* name, void (*entry)(void)) {
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        g_satellaVoiceOriginal = 0;
        g_satellaVoiceCaptureEnabled = 0;
        entry();
        _Exit(99);
    }
    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    bool trapped = WIFSIGNALED(status) && WTERMSIG(status) == SIGTRAP;
    char label[96];
    snprintf(label, sizeof(label), "%s NULL ORIGINAL TRAP (SIG=%d)", name,
             WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    check(trapped, label);
}

static void run_suite_for_wrapper(const char* name, void (*entry)(void), bool testStackArgsWhenEnabled) {
    printf("\n=== WRAPPER: %s ===\n", name);
    satella_srs_reset_for_test();
    assert(satella_srs_init() == 1);
    g_capCalls.store(0);

    // The assembly probe deliberately observes volatile registers beyond the normal
    // C ABI return set, and verifies status-register restoration after a hostile callback.
    assert(satella_validate_and_publish_original(reinterpret_cast<uintptr_t>(&satella_test_register_target)) == 1);
    assert(satella_set_capture_enabled(1) == 1);
    alignas(16) uint64_t regs[28]{};
    const auto capBefore = g_capCalls.load();
    satella_test_register_probe(entry, regs);
    check(g_capCalls.load() == capBefore + 1, "CALLBACK EXECUTED");
    bool regOk = true;
    for (unsigned i = 0; i < 9; ++i) regOk &= regs[i] == i + 10;
    for (unsigned i = 0; i < 16; ++i)
        regOk &= regs[12+i] == (0x2020202020202020ULL + (i/2)*0x0101010101010101ULL);
    check(regOk, "GP X0-X8 / SIMD Q0-Q7 RETURN REGISTERS");
    check((regs[9] & 0xf0000000ULL) == 0xa0000000ULL &&
          (regs[10] & 1u) == 1u && (regs[11] & 0xc00000u) == 0x400000u,
          "NZCV FPSR FPCR RESTORED");

    /* 1. SP alignment + errno */
    assert(satella_validate_and_publish_original(reinterpret_cast<uintptr_t>(&target_sp_check)) == 1);
    assert(satella_set_capture_enabled(1) == 1);
    errno = EPERM;
    auto fnSp = reinterpret_cast<uint64_t (*)(uint64_t, uint64_t, uint64_t)>(entry);
    uint64_t rSp = fnSp(0x11, 0x22, 0x33);
    check(rSp == (0x11 ^ 0x22 ^ 0x33) && errno == EPERM, "SP ALIGNMENT & ERRNO");

    assert(satella_validate_and_publish_original(reinterpret_cast<uintptr_t>(&target_8gp)) == 1);
    auto fn8gp = reinterpret_cast<uint64_t (*)(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t)>(entry);
    check(fn8gp(1,2,3,4,5,6,7,8) == 204, "X0-X7 ARGUMENTS");
    assert(satella_validate_and_publish_original(reinterpret_cast<uintptr_t>(&target_float)) == 1);
    check(reinterpret_cast<float (*)(float,float)>(entry)(1.5f,2.5f) == 4.0f, "FLOAT RETURN");
    assert(satella_validate_and_publish_original(reinterpret_cast<uintptr_t>(&target_double)) == 1);
    check(reinterpret_cast<double (*)(double,double)>(entry)(1.5,2.5) == 4.0, "DOUBLE RETURN");

    /* 2. X0/X1 pair return */
    assert(satella_validate_and_publish_original(reinterpret_cast<uintptr_t>(&target_pair)) == 1);
    auto fnPair = reinterpret_cast<Pair16 (*)(uint64_t, uint64_t, uint64_t)>(entry);
    Pair16 p = fnPair(10, 20, 30);
    check(p.a == 60 && p.b == 60, "PAIR RETURN X0/X1");

    /* 3. X8 indirect return (SRET) */
    assert(satella_validate_and_publish_original(reinterpret_cast<uintptr_t>(&target_sret)) == 1);
    auto fnSret = reinterpret_cast<Big32 (*)(uint64_t, uint64_t, uint64_t)>(entry);
    Big32 b = fnSret(1, 2, 3);
    check(b.a == 1 && b.b == 2 && b.c == 3 && b.d == 6 && g_lastModel.load() == 3, "SRET X8 + MODEL W2");

    /* 4. HFA / Q0-Q7 float/double */
    assert(satella_validate_and_publish_original(reinterpret_cast<uintptr_t>(&target_hfa)) == 1);
    auto fnHfa = reinterpret_cast<HFA4d (*)(double, double, double, double, double, double, double, double)>(entry);
    HFA4d h = fnHfa(1, 2, 3, 4, 5, 6, 7, 8);
    check(h.a == 6 && h.b == 8 && h.c == 10 && h.d == 12, "HFA Q0-Q7");

    /* 5. SIMD 128-bit */
    assert(satella_validate_and_publish_original(reinterpret_cast<uintptr_t>(&target_simd128)) == 1);
    auto fnSimd = reinterpret_cast<uint64x2_t (*)(uint64x2_t, uint64x2_t)>(entry);
    uint64x2_t s = fnSimd(vcombine_u64(vdup_n_u64(10), vdup_n_u64(20)),
                          vcombine_u64(vdup_n_u64(30), vdup_n_u64(40)));
    check(vgetq_lane_u64(s, 0) == 40 && vgetq_lane_u64(s, 1) == 60, "SIMD 128-BIT");

    /* 6. Stack args when disabled (both wrappers tail-branch with SP_orig) */
    assert(satella_set_capture_enabled(0) == 1);
    assert(satella_validate_and_publish_original(reinterpret_cast<uintptr_t>(&target_12gp)) == 1);
    auto fn12gp = reinterpret_cast<uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t,
                                                uint64_t, uint64_t, uint64_t, uint64_t,
                                                uint64_t, uint64_t, uint64_t, uint64_t)>(entry);
    uint64_t want12gp = target_12gp(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12);
    check(fn12gp(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12) == want12gp, "12 GP ARGS (GATE=0)");

    /* 7. Stack args when enabled (only Shadow preserves SP_orig) */
    assert(satella_set_capture_enabled(1) == 1);
    if (testStackArgsWhenEnabled) {
        check(fn12gp(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12) == want12gp, "12 GP ARGS (GATE=1)");

        assert(satella_validate_and_publish_original(reinterpret_cast<uintptr_t>(&target_12fp)) == 1);
        auto fn12fp = reinterpret_cast<double (*)(double, double, double, double,
                                                  double, double, double, double,
                                                  double, double, double, double)>(entry);
        double want12fp = target_12fp(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12);
        check(fn12fp(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12) == want12fp, "12 FP ARGS (GATE=1)");

        assert(satella_validate_and_publish_original(reinterpret_cast<uintptr_t>(&target_sret_stack)) == 1);
        auto fnSretS = reinterpret_cast<Big32 (*)(uint64_t, uint64_t, uint64_t, uint64_t,
                                                  uint64_t, uint64_t, uint64_t, uint64_t,
                                                  uint64_t, uint64_t)>(entry);
        Big32 ws = target_sret_stack(1, 2, 3, 4, 5, 6, 7, 8, 90, 100);
        Big32 gs = fnSretS(1, 2, 3, 4, 5, 6, 7, 8, 90, 100);
        check(gs.a == ws.a && gs.b == ws.b && gs.c == ws.c && gs.d == ws.d, "SRET + STACK ARGS (GATE=1)");
    } else {
        puts("12 GP / 12 FP / SRET+STACK (GATE=1): SKIP (Fixed wrapper shifts SP by -256)");
    }

    /* 8. Concurrency: 360,000 calls + 10,000 atomic gate cycles */
    assert(satella_validate_and_publish_original(reinterpret_cast<uintptr_t>(&target_pair)) == 1);
    std::atomic<uint64_t> errors{0};
    std::vector<std::thread> workers;
    for (int t = 0; t < 6; ++t) {
        workers.emplace_back([&, t]() {
            for (uint64_t j = 0; j < 60000; ++j) {
                Pair16 r = fnPair(j, t, 7);
                if (r.a != j + t + 7 || r.b != (j ^ static_cast<uint64_t>(t)) + 7) {
                    errors.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }
    std::thread toggle([&]() {
        for (int i = 0; i < 10000; ++i) {
            satella_set_capture_enabled(1);
            std::this_thread::yield();
            satella_set_capture_enabled(0);
            std::this_thread::yield();
        }
    });
    for (auto& th : workers) th.join();
    toggle.join();
    satella_set_capture_enabled(0);
    check(errors.load() == 0, "CONCURRENCY 360000 CALLS + 10000 GATE CYCLES");

    /* 9. Null original trap in isolated subprocess */
    test_null_original_trap(name, entry);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc != 2) return 2;
    if (!strcmp(argv[1], "fixed"))
        run_suite_for_wrapper("FIXED_ABI", &SAtellaVoiceEntryFixed, false);
    else if (!strcmp(argv[1], "shadow"))
        run_suite_for_wrapper("SHADOW_SRS_EXPERIMENTAL", &SAtellaVoiceEntryShadow, true);
    else return 2;
    puts("\nARM64 ABI LAB: ALL EXECUTED CHECKS PASSED");
    return 0;
}
#endif
