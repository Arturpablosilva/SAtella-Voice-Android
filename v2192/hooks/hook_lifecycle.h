#pragma once

/*
 * SAtella Voice V219.2 — Offline Hook & Joinable Worker Lifecycle Controller
 *
 * Strictly forbids:
 * - GlossHookDelete (never referenced or callable through this interface).
 * - Unloading live hook code or resident trampolines.
 * - Real hook installation while SATELLA_V219_ALLOW_INSTALL == 0.
 *
 * Enforces safe startup sequence:
 *   1. Compile-time & runtime install lock check.
 *   2. Single-shot installation guard (no repeated attempts).
 *   3. Module / target / callsite validation (injected backend; never simulated).
 *   4. Release-ordered publication of validated g_voiceOriginal.
 *   5. Install 3 hooks with captureEnabled == 0; check handle != nullptr AND
 *      previous == expectedTarget (rejects ambiguous/chained hooks safely).
 *      On any partial failure, call disableHook() (NOT delete!) on every
 *      installed handle, leave trampolines resident, keep captureEnabled == 0,
 *      and do NOT start the worker.
 *   6. Start a JOINABLE worker thread (NOT detached!) and wait for workerReady.
 *      If worker start fails, disable hooks via disableHook(), keep capture == 0.
 *   7. Enable captureEnabled = 1 (release) ONLY after 3/3 hooks + workerReady.
 *   8. Controlled shutdown: captureEnabled = 0 -> stopRequested = 1 -> pthread_join
 *      -> drain remaining queued entries -> disableHook() (keep trampolines resident).
 */

#include <atomic>
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>

#ifndef SATELLA_V219_ALLOW_INSTALL
#define SATELLA_V219_ALLOW_INSTALL 0
#endif

#if SATELLA_V219_ALLOW_INSTALL != 0
#error "SATELLA_V219_ALLOW_INSTALL must remain 0 during offline V219.2 development"
#endif

static constexpr size_t SATELLA_HOOK_SITE_COUNT = 3u;

enum class SatellaLifecycleState : uint8_t {
    Uninitialized = 0,
    BlockedByInstallLock = 1,
    AbortedRepeatedAttempt = 2,
    AbortedValidationFailed = 3,
    AbortedInvalidOriginal = 4,
    PartialHooksDisabled = 5,
    WorkerStartFailedDisabled = 6,
    Active = 7,
    Stopped = 8,
};

struct SatellaHookOps {
    /*
     * Backend hook interface — intentionally omits any delete/unload operation.
     */
    bool (*validateEnvironment)(uintptr_t* outTarget,
                                uintptr_t outSites[SATELLA_HOOK_SITE_COUNT],
                                void* user);
    void* (*installBranchBL)(uintptr_t site,
                             void* replacement,
                             void** outPrevious,
                             void* user);
    void (*disableHook)(void* handle, void* user);
    void (*onDrainTick)(void* user); /* called by joinable worker while active & on drain */
    void (*onLog)(const char* msg, void* user);
    void* user;
};

class SatellaHookLifecycle {
public:
    SatellaHookLifecycle() = default;
    ~SatellaHookLifecycle() {
        shutdown();
    }

    SatellaHookLifecycle(const SatellaHookLifecycle&) = delete;
    SatellaHookLifecycle& operator=(const SatellaHookLifecycle&) = delete;

    /*
     * Production entry point: unconditionally blocked while SATELLA_V219_ALLOW_INSTALL == 0.
     */
    SatellaLifecycleState startProduction(const SatellaHookOps& ops) {
        (void)ops;
        captureEnabled_.store(0u, std::memory_order_release);
        state_.store(SatellaLifecycleState::BlockedByInstallLock,
                     std::memory_order_release);
        if (ops.onLog) {
            ops.onLog("V219.2: INSTALACAO BLOQUEADA (SATELLA_V219_ALLOW_INSTALL=0)",
                      ops.user);
        }
        return SatellaLifecycleState::BlockedByInstallLock;
    }

    /*
     * Offline mock-only lifecycle runner for exercising state transitions,
     * partial hook failures, original-pointer publication, and joinable worker drain.
     * MUST NOT be wired to real GlossHook/AML backends.
     */
    SatellaLifecycleState startMockForTest(const SatellaHookOps& ops,
                                           void* replacementStub) {
        if (installAttempted_.exchange(1u, std::memory_order_acq_rel) != 0u) {
            log(ops, "ABORT: INSTALACAO REPETIDA");
            return SatellaLifecycleState::AbortedRepeatedAttempt;
        }

        ops_ = ops;
        captureEnabled_.store(0u, std::memory_order_release);
        stopRequested_.store(0u, std::memory_order_release);
        workerReady_.store(0u, std::memory_order_release);

        if (!ops_.validateEnvironment || !ops_.installBranchBL ||
            !ops_.disableHook || !replacementStub) {
            log(ops_, "ABORT: BACKEND INCOMPLETO");
            return setState(SatellaLifecycleState::AbortedValidationFailed);
        }

        uintptr_t target = 0;
        uintptr_t sites[SATELLA_HOOK_SITE_COUNT]{};
        if (!ops_.validateEnvironment(&target, sites, ops_.user)) {
            log(ops_, "ABORT: VALIDACAO DO AMBIENTE FALHOU");
            return setState(SatellaLifecycleState::AbortedValidationFailed);
        }

        if (target == 0 || (target & 0x3u) != 0u) {
            log(ops_, "ABORT: PONTEIRO ORIGINAL INVALIDO");
            return setState(SatellaLifecycleState::AbortedInvalidOriginal);
        }

        for (size_t i = 0; i < SATELLA_HOOK_SITE_COUNT; ++i) {
            if (sites[i] == 0 || (sites[i] & 0x3u) != 0u) {
                log(ops_, "ABORT: CALLSITE INVALIDO");
                return setState(SatellaLifecycleState::AbortedValidationFailed);
            }
        }

        /* Publish validated original pointer BEFORE patching any BL site. */
        publishedOriginal_.store(target, std::memory_order_release);

        installedCount_ = 0;
        bool allValid = true;
        for (size_t i = 0; i < SATELLA_HOOK_SITE_COUNT; ++i) {
            void* previous = nullptr;
            void* handle = ops_.installBranchBL(
                sites[i], replacementStub, &previous, ops_.user);

            if (!handle) {
                allValid = false;
                break;
            }

            /* Record handle immediately so we can disable it on any subsequent failure. */
            handles_[installedCount_++] = handle;

            if (!previous ||
                reinterpret_cast<uintptr_t>(previous) != target) {
                /* Either missing trampoline or another mod already chained this site. */
                allValid = false;
                break;
            }
        }

        if (!allValid || installedCount_ != SATELLA_HOOK_SITE_COUNT) {
            captureEnabled_.store(0u, std::memory_order_release);
            disableInstalledHooks();
            log(ops_, "CAPTURE DESATIVADA: HOOK PARCIAL (DISABLE SEM DELETE, TRAMPOLINS RESIDENTES)");
            return setState(SatellaLifecycleState::PartialHooksDisabled);
        }

        /* Start JOINABLE worker thread (NOT detached!). */
        if (pthread_create(&worker_, nullptr, &SatellaHookLifecycle::workerEntry, this) != 0) {
            captureEnabled_.store(0u, std::memory_order_release);
            disableInstalledHooks();
            log(ops_, "ABORT: WORKER JOINABLE FALHOU (HOOKS DESATIVADOS SEM DELETE)");
            return setState(SatellaLifecycleState::WorkerStartFailedDisabled);
        }
        workerCreated_ = true;

        /* Wait for worker to signal readiness before opening the atomic capture gate. */
        while (workerReady_.load(std::memory_order_acquire) == 0u) {
            usleep(100);
        }

        captureEnabled_.store(1u, std::memory_order_release);
        log(ops_, "MOCK ACTIVE: 3/3 HOOKS VALIDADOS + WORKER JOINABLE PRONTO");
        return setState(SatellaLifecycleState::Active);
    }

    void shutdown() {
        captureEnabled_.store(0u, std::memory_order_release);
        stopRequested_.store(1u, std::memory_order_release);

        if (workerCreated_) {
            (void)pthread_join(worker_, nullptr);
            workerCreated_ = false;
        }

        disableInstalledHooks();

        if (state_.load(std::memory_order_acquire) == SatellaLifecycleState::Active) {
            setState(SatellaLifecycleState::Stopped);
        }
    }

    SatellaLifecycleState state() const {
        return state_.load(std::memory_order_acquire);
    }

    uint32_t captureEnabled() const {
        return captureEnabled_.load(std::memory_order_acquire);
    }

    uintptr_t publishedOriginal() const {
        return publishedOriginal_.load(std::memory_order_acquire);
    }

    size_t installedCount() const { return installedCount_; }
    size_t disabledCount() const { return disabledCount_; }

private:
    static void* workerEntry(void* arg) {
        auto* self = static_cast<SatellaHookLifecycle*>(arg);
        self->workerReady_.store(1u, std::memory_order_release);

        while (self->stopRequested_.load(std::memory_order_acquire) == 0u) {
            if (self->ops_.onDrainTick) {
                self->ops_.onDrainTick(self->ops_.user);
            }
            usleep(1000);
        }

        /* Final drain pass before exit (guaranteed to finish before pthread_join returns). */
        if (self->ops_.onDrainTick) {
            self->ops_.onDrainTick(self->ops_.user);
        }
        return nullptr;
    }

    void disableInstalledHooks() {
        if (!ops_.disableHook) {
            return;
        }
        /* Disable in reverse order of installation; NEVER delete or unload trampolines. */
        while (disabledCount_ < installedCount_) {
            const size_t idx = installedCount_ - 1u - disabledCount_;
            if (handles_[idx]) {
                ops_.disableHook(handles_[idx], ops_.user);
            }
            disabledCount_++;
        }
    }

    SatellaLifecycleState setState(SatellaLifecycleState s) {
        state_.store(s, std::memory_order_release);
        return s;
    }

    static void log(const SatellaHookOps& ops, const char* msg) {
        if (ops.onLog) {
            ops.onLog(msg, ops.user);
        }
    }

    SatellaHookOps ops_{};
    std::atomic<SatellaLifecycleState> state_{SatellaLifecycleState::Uninitialized};
    std::atomic<uint32_t> installAttempted_{0};
    std::atomic<uint32_t> captureEnabled_{0};
    std::atomic<uint32_t> stopRequested_{0};
    std::atomic<uint32_t> workerReady_{0};
    std::atomic<uintptr_t> publishedOriginal_{0};

    void* handles_[SATELLA_HOOK_SITE_COUNT]{};
    size_t installedCount_{0};
    size_t disabledCount_{0};

    pthread_t worker_{};
    bool workerCreated_{false};
};
