/*
 * SAtella Voice V219.2 — Offline Unit Tests for Hook Lifecycle & Bounded Logger
 *
 * Uses strictly mock callbacks — NO real GlossHook, NO real AML, NO real GTA paths.
 */

#include "bounded_logger.h"
#include "hook_lifecycle.h"

#include <assert.h>
#include <atomic>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <thread>
#include <vector>

struct MockEnv {
    bool validateOk = true;
    uintptr_t target = 0x100000ULL;
    uintptr_t sites[3] = {0x100100ULL, 0x100200ULL, 0x100300ULL};
    int failAtHook = -1;       /* 0..2 returns nullptr */
    int nullPrevAtHook = -1;   /* 0..2 returns handle != nullptr with previous == nullptr */
    int mismatchPrevAt = -1;   /* 0..2 returns previous != target (chaining hazard) */

    int installs = 0;
    int disables = 0;
    uintptr_t disabledHandles[3]{};
    std::atomic<int> drainTicks{0};
    int logs = 0;
};

static bool mock_validate(uintptr_t* outTarget, uintptr_t outSites[3], void* user) {
    auto* e = static_cast<MockEnv*>(user);
    if (!e->validateOk) return false;
    *outTarget = e->target;
    for (int i = 0; i < 3; ++i) outSites[i] = e->sites[i];
    return true;
}

static void* mock_install(uintptr_t site, void*, void** outPrevious, void* user) {
    auto* e = static_cast<MockEnv*>(user);
    const int idx = e->installs++;
    if (idx == e->failAtHook) {
        *outPrevious = nullptr;
        return nullptr;
    }
    if (idx == e->nullPrevAtHook) {
        *outPrevious = nullptr;
        return reinterpret_cast<void*>(site + 0x10);
    }
    if (idx == e->mismatchPrevAt) {
        *outPrevious = reinterpret_cast<void*>(e->target + 0x1000);
        return reinterpret_cast<void*>(site + 0x10);
    }
    *outPrevious = reinterpret_cast<void*>(e->target);
    return reinterpret_cast<void*>(site + 0x10);
}

static void mock_disable(void* handle, void* user) {
    auto* e = static_cast<MockEnv*>(user);
    if (e->disables < 3) {
        e->disabledHandles[e->disables] = reinterpret_cast<uintptr_t>(handle);
    }
    e->disables++;
}

static void mock_drain(void* user) {
    auto* e = static_cast<MockEnv*>(user);
    e->drainTicks.fetch_add(1, std::memory_order_relaxed);
}

static void mock_log(const char*, void* user) {
    auto* e = static_cast<MockEnv*>(user);
    e->logs++;
}

static SatellaHookOps make_ops(MockEnv& env) {
    return SatellaHookOps{
        &mock_validate,
        &mock_install,
        &mock_disable,
        &mock_drain,
        &mock_log,
        &env,
    };
}

static void dummy_replacement() {}

struct SinkState {
    uint64_t calls = 0;
    uint64_t bytes = 0;
    bool failWrite = false;
};

static bool mock_sink(const char*, size_t len, void* user) {
    auto* s = static_cast<SinkState*>(user);
    if (s->failWrite) return false;
    s->calls++;
    s->bytes += len;
    return true;
}

int main() {
    /* 1. Production entry point unconditionally blocked by SATELLA_V219_ALLOW_INSTALL=0. */
    {
        MockEnv env;
        SatellaHookLifecycle lc;
        assert(lc.startProduction(make_ops(env)) ==
               SatellaLifecycleState::BlockedByInstallLock);
        assert(lc.captureEnabled() == 0);
        assert(env.installs == 0);
        assert(lc.publishedOriginal() == 0);
        puts("TEST 1 PRODUCTION LOCK BLOCKED: OK");
    }

    /* 2. Validation failure / null original / unaligned original abort before any hook. */
    {
        MockEnv env;
        env.validateOk = false;
        SatellaHookLifecycle lc;
        assert(lc.startMockForTest(make_ops(env), reinterpret_cast<void*>(&dummy_replacement)) ==
               SatellaLifecycleState::AbortedValidationFailed);
        assert(env.installs == 0 && lc.captureEnabled() == 0);

        MockEnv envNull;
        envNull.target = 0;
        SatellaHookLifecycle lc2;
        assert(lc2.startMockForTest(make_ops(envNull), reinterpret_cast<void*>(&dummy_replacement)) ==
               SatellaLifecycleState::AbortedInvalidOriginal);
        assert(envNull.installs == 0 && lc2.publishedOriginal() == 0);

        MockEnv envUnaligned;
        envUnaligned.target = 0x100002ULL;
        SatellaHookLifecycle lc3;
        assert(lc3.startMockForTest(make_ops(envUnaligned), reinterpret_cast<void*>(&dummy_replacement)) ==
               SatellaLifecycleState::AbortedInvalidOriginal);
        assert(envUnaligned.installs == 0 && lc3.publishedOriginal() == 0);
        puts("TEST 2 VALIDATION & ORIGINAL CHECKS: OK");
    }

    /* 3. Partial hook failure (fail at index 2 -> 2 installed, both disabled in reverse, no worker). */
    {
        MockEnv env;
        env.failAtHook = 2;
        SatellaHookLifecycle lc;
        assert(lc.startMockForTest(make_ops(env), reinterpret_cast<void*>(&dummy_replacement)) ==
               SatellaLifecycleState::PartialHooksDisabled);
        assert(lc.installedCount() == 2);
        assert(lc.disabledCount() == 2);
        assert(env.disables == 2);
        assert(env.disabledHandles[0] == env.sites[1] + 0x10);
        assert(env.disabledHandles[1] == env.sites[0] + 0x10);
        assert(lc.captureEnabled() == 0);
        assert(env.drainTicks.load() == 0); /* worker never started */
        puts("TEST 3 PARTIAL HOOK FAILURE (REVERSE DISABLE): OK");
    }

    /* 4. Handle non-null with previous == nullptr (must disable handle, never leak active). */
    {
        MockEnv env;
        env.nullPrevAtHook = 1;
        SatellaHookLifecycle lc;
        assert(lc.startMockForTest(make_ops(env), reinterpret_cast<void*>(&dummy_replacement)) ==
               SatellaLifecycleState::PartialHooksDisabled);
        assert(lc.installedCount() == 2);
        assert(lc.disabledCount() == 2);
        assert(lc.captureEnabled() == 0);
        puts("TEST 4 NULL PREVIOUS TRAMPOLINE DISABLED: OK");
    }

    /* 5. Previous != expected target (hook-chaining mismatch detected and disabled). */
    {
        MockEnv env;
        env.mismatchPrevAt = 0;
        SatellaHookLifecycle lc;
        assert(lc.startMockForTest(make_ops(env), reinterpret_cast<void*>(&dummy_replacement)) ==
               SatellaLifecycleState::PartialHooksDisabled);
        assert(lc.installedCount() == 1);
        assert(lc.disabledCount() == 1);
        assert(lc.captureEnabled() == 0);
        puts("TEST 5 PREVIOUS MISMATCH (CHAINING GUARD): OK");
    }

    /* 6. Happy path mock: 3/3 hooks -> joinable worker ready -> gate enabled -> repeated blocked -> clean shutdown. */
    {
        MockEnv env;
        SatellaHookLifecycle lc;
        assert(lc.startMockForTest(make_ops(env), reinterpret_cast<void*>(&dummy_replacement)) ==
               SatellaLifecycleState::Active);
        assert(lc.captureEnabled() == 1);
        assert(lc.publishedOriginal() == env.target);
        assert(lc.installedCount() == 3);
        assert(lc.disabledCount() == 0);

        /* Repeated start rejected without re-patching. */
        assert(lc.startMockForTest(make_ops(env), reinterpret_cast<void*>(&dummy_replacement)) ==
               SatellaLifecycleState::AbortedRepeatedAttempt);
        assert(env.installs == 3);

        usleep(5000);
        lc.shutdown();
        assert(lc.state() == SatellaLifecycleState::Stopped);
        assert(lc.captureEnabled() == 0);
        assert(lc.disabledCount() == 3);
        assert(env.drainTicks.load() >= 1);
        puts("TEST 6 JOINABLE WORKER HAPPY PATH & SHUTDOWN: OK");
    }

    /* 7. Bounded logger caps, write errors, and concurrent safety. */
    {
        SinkState sink;
        SatellaBoundedLogger logger(50u, 3u, nullptr, &mock_sink, &sink);
        assert(logger.logLine("0123456789")); /* 11 bytes */
        assert(logger.logLine("abcdefghij")); /* 11 bytes */
        assert(logger.logLine("klmnopqrst")); /* 11 bytes */
        assert(!logger.logLine("overflow"));  /* hits maxEntries=3 */
        auto st = logger.stats();
        assert(st.writtenEntries == 3 && st.writtenBytes == 33 && st.droppedCap == 1 && st.writeErrors == 0);

        SinkState byteSink;
        SatellaBoundedLogger byteLogger(20u, 100u, nullptr, &mock_sink, &byteSink);
        assert(byteLogger.logLine("1234567890")); /* 11 bytes */
        assert(!byteLogger.logLine("1234567890")); /* would be 22 > 20 */
        st = byteLogger.stats();
        assert(st.writtenEntries == 1 && st.droppedCap == 1);

        SinkState errSink;
        errSink.failWrite = true;
        SatellaBoundedLogger errLogger(1024u, 10u, nullptr, &mock_sink, &errSink);
        assert(!errLogger.logLine("fail"));
        st = errLogger.stats();
        assert(st.writtenEntries == 0 && st.writeErrors == 1);

        /* Multi-threaded cap enforcement */
        SinkState mtSink;
        SatellaBoundedLogger mtLogger(4096u, 50u, nullptr, &mock_sink, &mtSink);
        std::vector<std::thread> ths;
        for (int i = 0; i < 8; ++i) {
            ths.emplace_back([&]() {
                for (int j = 0; j < 20; ++j) {
                    (void)mtLogger.logLine("META=OK");
                }
            });
        }
        for (auto& t : ths) t.join();
        st = mtLogger.stats();
        assert(st.writtenEntries == 50 && st.droppedCap == 110 && st.writeErrors == 0);
        puts("TEST 7 BOUNDED LOGGER CAPS, ERRORS & CONCURRENCY: OK");
    }

    puts("V219.2 HOOK LIFECYCLE & LOGGER TESTS: 7/7 OK (MOCK ONLY, NO REAL HOOKS)");
    return 0;
}
