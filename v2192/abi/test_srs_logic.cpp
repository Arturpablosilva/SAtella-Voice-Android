/*
 * SAtella Voice V219.2 — Host Logic Test for shadow_return_stack.cpp
 *
 * NOTE: This validates ONLY the C++ state machine of the bounded shadow return
 *       stack on the host architecture (e.g., x86_64). It does NOT execute
 *       voice_arm64_fixed.S or voice_arm64_shadow.S and MUST NOT be reported
 *       as an ARM64 ABI or GTA runtime validation.
 */

#include "abi_contracts.h"

#include <assert.h>
#include <atomic>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdint.h>
#include <vector>

static std::atomic<uint64_t> g_captureCalls{0};
static std::atomic<uint32_t> g_lastModel{0};
static std::atomic<uintptr_t> g_lastX8{0};
static std::atomic<bool> g_reenterOnCapture{false};
static std::atomic<uint32_t> g_reenterBypassed{0};

extern "C" void SAtellaVoiceCaptureV2192(uint32_t model, uintptr_t result) {
    /* Deliberately mutate errno to verify ErrnoGuard in SRS runtime. */
    errno = ENOENT;
    g_lastModel.store(model, std::memory_order_relaxed);
    g_lastX8.store(result, std::memory_order_relaxed);
    g_captureCalls.fetch_add(1, std::memory_order_relaxed);

    if (g_reenterOnCapture.load(std::memory_order_relaxed)) {
        if (satella_srs_push(0xDEAD0000ULL, 0x7FFF0010ULL, 999, 0xBEEF) == 0u) {
            g_reenterBypassed.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

struct WorkerArgs {
    uint32_t id;
    uint32_t iterations;
};

static void* worker_fn(void* arg) {
    const auto* w = static_cast<const WorkerArgs*>(arg);
    const uintptr_t baseSp = 0x70000000ULL + (static_cast<uintptr_t>(w->id) << 16);

    for (uint32_t i = 0; i < w->iterations; ++i) {
        const uintptr_t lr = 0x40000000ULL + (static_cast<uintptr_t>(w->id) << 16) + (i * 4u);
        const uintptr_t sp = baseSp - 0x100u;
        const uint32_t model = (w->id * 100u + i) % 10000u;
        const uintptr_t x8 = 0x50000000ULL + i;

        assert(satella_srs_push(lr, sp, model, x8) == 1u);
        const uintptr_t got = satella_srs_pop_and_capture(sp);
        assert(got == lr);
    }
    return nullptr;
}

static void* hold_slot_fn(void* arg) {
    auto* barrier = static_cast<std::atomic<int>*>(arg);
    const uintptr_t lr = 0x41000000ULL;
    const uintptr_t sp = 0x71000000ULL;
    const uint32_t rc = satella_srs_push(lr, sp, 1, 0x1000);
    if (rc == 1u) {
        barrier->fetch_add(1, std::memory_order_release);
        while (barrier->load(std::memory_order_acquire) >= 0) {
            sched_yield();
        }
        assert(satella_srs_pop_and_capture(sp) == lr);
    } else {
        /* Signal overflow bypass observed. */
        barrier->fetch_add(1000, std::memory_order_release);
    }
    return nullptr;
}

int main() {
    SatellaSrsStats st{};

    /* 1. Null and unaligned original rejection; gate stays locked. */
    satella_srs_reset_for_test();
    assert(satella_validate_and_publish_original(0) == 0);
    assert(satella_validate_and_publish_original(0x1002u) == 0);
    assert(satella_set_capture_enabled(1) == 0);
    assert(g_satellaVoiceOriginal == 0);
    assert(g_satellaVoiceCaptureEnabled == 0);
    assert(satella_validate_and_publish_original(0x10000u) == 1);
    assert(satella_set_capture_enabled(1) == 1);
    puts("TEST 1 VALIDATION & INSTALL GATE: OK");

    /* 2. Bypass before init. */
    assert(satella_srs_push(0x4000u, 0x8000u, 7, 0x9000u) == 0u);
    satella_srs_get_stats(&st);
    assert(st.bypassedNoInit == 1);
    assert(satella_srs_init() == 1);
    puts("TEST 2 BYPASS BEFORE INIT: OK");

    /* 3. Bypass when disabled. */
    assert(satella_set_capture_enabled(0) == 1);
    errno = EAGAIN;
    assert(satella_srs_push(0x4000u, 0x8000u, 7, 0x9000u) == 0u);
    assert(errno == EAGAIN);
    satella_srs_get_stats(&st);
    assert(st.bypassedDisabled == 1);
    assert(satella_set_capture_enabled(1) == 1);
    puts("TEST 3 BYPASS DISABLED & ERRNO: OK");

    /* 4. Basic LIFO, invalid LR/SP bypass, and errno preservation across callback. */
    assert(satella_srs_push(0, 0x8000u, 1, 2) == 0u);
    assert(satella_srs_push(0x4000u, 0, 1, 2) == 0u);
    errno = EPERM;
    assert(satella_srs_push(0x4004u, 0x8000u, 42, 0xABCDu) == 1u);
    assert(errno == EPERM);
    assert(satella_srs_pop_and_capture(0x8000u) == 0x4004u);
    assert(errno == EPERM);
    assert(g_lastModel.load() == 42u);
    assert(g_lastX8.load() == 0xABCDu);
    assert(g_captureCalls.load() == 1u);
    puts("TEST 4 LIFO, INVALID LR/SP & ERRNO: OK");

    /* 5. Re-entrancy and capacity overflow bypass. */
    for (uint32_t i = 0; i < SATELLA_SRS_CAPACITY; ++i) {
        const uintptr_t sp = 0x90000ULL - (static_cast<uintptr_t>(i) * 0x40ULL);
        assert(satella_srs_push(0x50000ULL + i * 4u, sp, i, 0x60000ULL + i) == 1u);
    }
    /* Capacity reached -> clean bypass. */
    assert(satella_srs_push(0x5FFFFULL, 0x80000ULL, 999, 0) == 0u);
    satella_srs_get_stats(&st);
    assert(st.bypassedDepthFull == 1);
    for (int i = static_cast<int>(SATELLA_SRS_CAPACITY) - 1; i >= 0; --i) {
        const uintptr_t sp = 0x90000ULL - (static_cast<uintptr_t>(i) * 0x40ULL);
        assert(satella_srs_pop_and_capture(sp) == 0x50000ULL + static_cast<uintptr_t>(i) * 4u);
    }
    puts("TEST 5 REENTRANCY & CAPACITY OVERFLOW: OK");

    /* 6. Tail-call recursion (equal expected_sp preserved). */
    assert(satella_srs_push(0x60004ULL, 0xA0000ULL, 10, 1) == 1u);
    assert(satella_srs_push(0x60008ULL, 0xA0000ULL, 11, 2) == 1u);
    assert(satella_srs_pop_and_capture(0xA0000ULL) == 0x60008ULL);
    assert(satella_srs_pop_and_capture(0xA0000ULL) == 0x60004ULL);
    puts("TEST 6 EQUAL-SP TAIL RECURSION: OK");

    /* 7. Orphan frame discard (simulating unwind/longjmp to shallower frame). */
    assert(satella_srs_push(0x70004ULL, 0xB0000ULL, 20, 0) == 1u);
    assert(satella_srs_push(0x70008ULL, 0xAFF00ULL, 21, 0) == 1u); /* orphaned */
    assert(satella_srs_push(0x7000CULL, 0xAFE00ULL, 22, 0) == 1u); /* orphaned */
    assert(satella_srs_pop_and_capture(0xB0000ULL) == 0x70004ULL);
    satella_srs_get_stats(&st);
    assert(st.orphanDiscarded == 2);
    /* Underflow returns 0 (caller asm traps brk #0x2). */
    assert(satella_srs_pop_and_capture(0xB0000ULL) == 0u);
    satella_srs_get_stats(&st);
    assert(st.underflows == 1);
    puts("TEST 7 ORPHAN DISCARD & UNDERFLOW: OK");

    /* 8. Re-entrant call from inside capture callback is bypassed. */
    g_reenterOnCapture.store(true);
    g_reenterBypassed.store(0);
    assert(satella_srs_push(0x80004ULL, 0xC0000ULL, 30, 0) == 1u);
    assert(satella_srs_pop_and_capture(0xC0000ULL) == 0x80004ULL);
    g_reenterOnCapture.store(false);
    assert(g_reenterBypassed.load() == 1u);
    puts("TEST 8 CAPTURE REENTRY GUARD: OK");

    /* 9. Disable gate between push and pop still restores orig_lr without capture. */
    const uint64_t beforeCap = g_captureCalls.load();
    assert(satella_srs_push(0x90004ULL, 0xD0000ULL, 31, 0) == 1u);
    assert(satella_set_capture_enabled(0) == 1);
    assert(satella_srs_pop_and_capture(0xD0000ULL) == 0x90004ULL);
    assert(g_captureCalls.load() == beforeCap);
    assert(satella_set_capture_enabled(1) == 1);
    puts("TEST 9 DISABLE BETWEEN PUSH/POP: OK");

    /* 10. Multi-threaded concurrency + thread-exit slot recycling. */
    {
        const uint32_t kThreads = 8;
        pthread_t threads[kThreads];
        WorkerArgs args[kThreads];
        for (uint32_t t = 0; t < kThreads; ++t) {
            args[t] = {t, 2000};
            assert(pthread_create(&threads[t], nullptr, worker_fn, &args[t]) == 0);
        }
        for (uint32_t t = 0; t < kThreads; ++t) {
            assert(pthread_join(threads[t], nullptr) == 0);
        }
    }
    puts("TEST 10 CONCURRENCY (8x2000): OK");

    /* 11. Thread-pool saturation bypass (64 active + 1 extra). */
    satella_srs_reset_for_test();
    assert(satella_validate_and_publish_original(0x10000u) == 1);
    assert(satella_set_capture_enabled(1) == 1);
    {
        std::atomic<int> barrier{0};
        std::vector<pthread_t> holders(SATELLA_SRS_MAX_THREADS);
        for (uint32_t i = 0; i < SATELLA_SRS_MAX_THREADS; ++i) {
            assert(pthread_create(&holders[i], nullptr, hold_slot_fn, &barrier) == 0);
        }
        while (barrier.load(std::memory_order_acquire) < static_cast<int>(SATELLA_SRS_MAX_THREADS)) {
            sched_yield();
        }
        pthread_t extra;
        assert(pthread_create(&extra, nullptr, hold_slot_fn, &barrier) == 0);
        assert(pthread_join(extra, nullptr) == 0);
        assert(barrier.load(std::memory_order_acquire) >= 1000 + static_cast<int>(SATELLA_SRS_MAX_THREADS));
        barrier.store(-1, std::memory_order_release);
        for (auto& th : holders) {
            assert(pthread_join(th, nullptr) == 0);
        }
    }
    satella_srs_get_stats(&st);
    assert(st.bypassedNoThreadSlot == 1);
    assert(st.pushed == SATELLA_SRS_MAX_THREADS);
    assert(st.popped == SATELLA_SRS_MAX_THREADS);
    puts("TEST 11 THREAD POOL SATURATION BYPASS: OK");

    puts("SRS HOST LOGIC TESTS: 11/11 (HOST ONLY, NOT ARM64 ABI)");
    return 0;
}
