/*
 * SAtella Voice V219.2 — Bounded Per-Thread Shadow Return Stack Runtime
 *
 * Zero dynamic allocation (no malloc/new in hot path or init).
 * Fixed static pool: SATELLA_SRS_MAX_THREADS (64) x SATELLA_SRS_CAPACITY (32).
 * Uses pthread_key_t solely to hold a 1-based slot index and trigger release
 * via destructor on normal thread exit.
 *
 * EXPERIMENTAL ONLY — see v2192/docs/ABI_AUDIT_V218.md for unresolved
 * exception, DWARF unwind, longjmp, thread cancellation, and PAC risks.
 */

#include "abi_contracts.h"

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>

extern "C" {

__attribute__((visibility("hidden")))
uintptr_t g_satellaVoiceOriginal = 0;

__attribute__((visibility("hidden")))
uint32_t g_satellaVoiceCaptureEnabled = 0;

} // extern "C"

namespace {

struct ShadowFrame {
    uintptr_t origLr;
    uintptr_t expectedSp;
    uintptr_t x8Entry;
    uint32_t  model;
    uint32_t  reserved;
};

struct ThreadSlot {
    uint32_t    inUse;       /* atomic 0/1 claim flag */
    uint32_t    depth;       /* owned exclusively by the claiming thread */
    uint32_t    inCapture;   /* re-entrancy guard during capture callback */
    uint32_t    reserved;
    ShadowFrame frames[SATELLA_SRS_CAPACITY];
};

static ThreadSlot g_slots[SATELLA_SRS_MAX_THREADS];

static pthread_once_t g_srsOnce  = PTHREAD_ONCE_INIT;
static pthread_key_t  g_srsKey;
static int            g_srsKeyRc = -1;
static uint32_t       g_srsReady = 0;

/* Relaxed atomic telemetry counters (zero locks). */
static uint64_t g_pushed             = 0;
static uint64_t g_popped             = 0;
static uint64_t g_bypassedDisabled   = 0;
static uint64_t g_bypassedNoInit     = 0;
static uint64_t g_bypassedNoSlot     = 0;
static uint64_t g_bypassedDepthFull  = 0;
static uint64_t g_bypassedInCapture  = 0;
static uint64_t g_bypassedInvalidLr  = 0;
static uint64_t g_orphanDiscarded    = 0;
static uint64_t g_underflows         = 0;

struct ErrnoGuard {
    int saved;
    ErrnoGuard() : saved(errno) {}
    ~ErrnoGuard() { errno = saved; }
};

static void release_slot_memory(ThreadSlot* slot) {
    slot->depth = 0;
    slot->inCapture = 0;
    memset(slot->frames, 0, sizeof(slot->frames));
    __atomic_store_n(&slot->inUse, 0u, __ATOMIC_RELEASE);
}

static void thread_slot_destructor(void* value) {
    const uintptr_t encoded = reinterpret_cast<uintptr_t>(value);
    if (encoded == 0 || encoded > SATELLA_SRS_MAX_THREADS) {
        return;
    }
    release_slot_memory(&g_slots[encoded - 1]);
}

static void create_key_once() {
    g_srsKeyRc = pthread_key_create(&g_srsKey, thread_slot_destructor);
    if (g_srsKeyRc == 0) {
        __atomic_store_n(&g_srsReady, 1u, __ATOMIC_RELEASE);
    }
}

static ThreadSlot* get_thread_slot(bool allocate) {
    if (!__atomic_load_n(&g_srsReady, __ATOMIC_ACQUIRE)) {
        return nullptr;
    }

    const uintptr_t encoded =
        reinterpret_cast<uintptr_t>(pthread_getspecific(g_srsKey));
    if (encoded != 0 && encoded <= SATELLA_SRS_MAX_THREADS) {
        return &g_slots[encoded - 1];
    }

    if (!allocate) {
        return nullptr;
    }

    for (uint32_t i = 0; i < SATELLA_SRS_MAX_THREADS; ++i) {
        uint32_t expected = 0u;
        if (__atomic_compare_exchange_n(
                &g_slots[i].inUse, &expected, 1u, false,
                __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            g_slots[i].depth = 0;
            g_slots[i].inCapture = 0;
            const uintptr_t newEncoded = static_cast<uintptr_t>(i + 1u);
            if (pthread_setspecific(g_srsKey,
                                    reinterpret_cast<const void*>(newEncoded)) != 0) {
                release_slot_memory(&g_slots[i]);
                return nullptr;
            }
            return &g_slots[i];
        }
    }

    return nullptr;
}

static void discard_orphans(ThreadSlot* slot, uintptr_t spRef) {
    /*
     * AArch64 stack grows downward: a deeper (abandoned) frame has expectedSp < spRef.
     * Equal expectedSp is intentionally kept to allow tail-call recursion.
     */
    while (slot->depth > 0 &&
           slot->frames[slot->depth - 1].expectedSp < spRef) {
        slot->depth--;
        memset(&slot->frames[slot->depth], 0, sizeof(ShadowFrame));
        __atomic_add_fetch(&g_orphanDiscarded, 1ULL, __ATOMIC_RELAXED);
    }
}

} // namespace

extern "C" {

__attribute__((visibility("hidden")))
int satella_srs_init(void) {
    ErrnoGuard guard;
    pthread_once(&g_srsOnce, create_key_once);
    return __atomic_load_n(&g_srsReady, __ATOMIC_ACQUIRE) ? 1 : 0;
}

__attribute__((visibility("hidden")))
void satella_srs_reset_for_test(void) {
    ErrnoGuard guard;
    if (__atomic_load_n(&g_srsReady, __ATOMIC_ACQUIRE)) {
        (void)pthread_setspecific(g_srsKey, nullptr);
    }
    for (uint32_t i = 0; i < SATELLA_SRS_MAX_THREADS; ++i) {
        release_slot_memory(&g_slots[i]);
    }
    __atomic_store_n(&g_satellaVoiceCaptureEnabled, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_satellaVoiceOriginal, 0u, __ATOMIC_RELEASE);

    __atomic_store_n(&g_pushed, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_popped, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_bypassedDisabled, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_bypassedNoInit, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_bypassedNoSlot, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_bypassedDepthFull, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_bypassedInCapture, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_bypassedInvalidLr, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_orphanDiscarded, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_underflows, 0ULL, __ATOMIC_RELAXED);
}

__attribute__((visibility("hidden")))
int satella_validate_and_publish_original(uintptr_t candidate) {
    if (candidate == 0 || (candidate & 0x3u) != 0) {
        return 0;
    }
    __atomic_store_n(&g_satellaVoiceOriginal, candidate, __ATOMIC_RELEASE);
    return 1;
}

__attribute__((visibility("hidden")))
int satella_set_capture_enabled(uint32_t enabled) {
    if (enabled != 0) {
        if (__atomic_load_n(&g_satellaVoiceOriginal, __ATOMIC_ACQUIRE) == 0) {
            return 0;
        }
        __atomic_store_n(&g_satellaVoiceCaptureEnabled, 1u, __ATOMIC_RELEASE);
        return 1;
    }
    __atomic_store_n(&g_satellaVoiceCaptureEnabled, 0u, __ATOMIC_RELEASE);
    return 1;
}

__attribute__((visibility("hidden")))
uint32_t satella_srs_push(uintptr_t orig_lr,
                          uintptr_t expected_sp,
                          uint32_t  model,
                          uintptr_t x8_entry) {
    ErrnoGuard guard;

    if (!__atomic_load_n(&g_satellaVoiceCaptureEnabled, __ATOMIC_ACQUIRE)) {
        __atomic_add_fetch(&g_bypassedDisabled, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    if (orig_lr == 0 || expected_sp == 0) {
        __atomic_add_fetch(&g_bypassedInvalidLr, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    if (!__atomic_load_n(&g_srsReady, __ATOMIC_ACQUIRE)) {
        __atomic_add_fetch(&g_bypassedNoInit, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    ThreadSlot* slot = get_thread_slot(true);
    if (!slot) {
        __atomic_add_fetch(&g_bypassedNoSlot, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    if (slot->inCapture) {
        __atomic_add_fetch(&g_bypassedInCapture, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    discard_orphans(slot, expected_sp);

    if (slot->depth >= SATELLA_SRS_CAPACITY) {
        __atomic_add_fetch(&g_bypassedDepthFull, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    ShadowFrame& f = slot->frames[slot->depth++];
    f.origLr     = orig_lr;
    f.expectedSp = expected_sp;
    f.x8Entry    = x8_entry;
    f.model      = model;
    f.reserved   = 0u;

    __atomic_add_fetch(&g_pushed, 1ULL, __ATOMIC_RELAXED);
    return 1u;
}

__attribute__((visibility("hidden")))
uintptr_t satella_srs_pop_and_capture(uintptr_t current_sp) {
    ErrnoGuard guard;

    ThreadSlot* slot = get_thread_slot(false);
    if (!slot) {
        __atomic_add_fetch(&g_underflows, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    discard_orphans(slot, current_sp);

    if (slot->depth == 0) {
        __atomic_add_fetch(&g_underflows, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    ShadowFrame& top = slot->frames[slot->depth - 1];
    if (top.expectedSp != current_sp || top.origLr == 0) {
        __atomic_add_fetch(&g_underflows, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    const ShadowFrame frame = top;
    memset(&top, 0, sizeof(ShadowFrame));
    slot->depth--;
    __atomic_add_fetch(&g_popped, 1ULL, __ATOMIC_RELAXED);

    if (__atomic_load_n(&g_satellaVoiceCaptureEnabled, __ATOMIC_ACQUIRE) &&
        !slot->inCapture) {
        slot->inCapture = 1u;
        SAtellaVoiceCaptureV2192(frame.model, frame.x8Entry);
        slot->inCapture = 0u;
    }

    return frame.origLr;
}

__attribute__((visibility("hidden")))
void satella_srs_get_stats(struct SatellaSrsStats* out) {
    if (!out) {
        return;
    }
    out->pushed               = __atomic_load_n(&g_pushed, __ATOMIC_RELAXED);
    out->popped               = __atomic_load_n(&g_popped, __ATOMIC_RELAXED);
    out->bypassedDisabled     = __atomic_load_n(&g_bypassedDisabled, __ATOMIC_RELAXED);
    out->bypassedNoInit       = __atomic_load_n(&g_bypassedNoInit, __ATOMIC_RELAXED);
    out->bypassedNoThreadSlot = __atomic_load_n(&g_bypassedNoSlot, __ATOMIC_RELAXED);
    out->bypassedDepthFull    = __atomic_load_n(&g_bypassedDepthFull, __ATOMIC_RELAXED);
    out->bypassedInCapture    = __atomic_load_n(&g_bypassedInCapture, __ATOMIC_RELAXED);
    out->bypassedInvalidLr    = __atomic_load_n(&g_bypassedInvalidLr, __ATOMIC_RELAXED);
    out->orphanDiscarded      = __atomic_load_n(&g_orphanDiscarded, __ATOMIC_RELAXED);
    out->underflows           = __atomic_load_n(&g_underflows, __ATOMIC_RELAXED);
}

} // extern "C"
