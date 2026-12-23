#pragma once

/*
 * SAtella Voice V219.2 — Bounded MPSC Dialogue Queue (Vyukov Sequence Ring)
 *
 * Design goals:
 * - Zero dynamic allocation on the capture/enqueue/dequeue paths.
 * - Zero mutexes (eliminates V218/V219.1 pthread_mutex_trylock false drops
 *   caused by producer/consumer/metrics lock collisions when queue is NOT full).
 * - Bounded producer retry budget (kMaxSpinAttempts) — no unbounded waiting.
 * - Strict UTF-8 and model-range validation BEFORE touching any atomic slot.
 * - Wraparound-safe 64-bit sequence arithmetic: static_cast<int64_t>(seq - pos)
 *   avoids signed integer overflow UB across UINT64_MAX -> 0.
 * - Cache-line aligned slots (64 B) to minimize false sharing.
 *
 * HONEST CONCURRENCY CLASSIFICATION (DO NOT MISLABEL AS STRICTLY LOCK-FREE):
 * - This bounded ring buffer is NOT strictly lock-free with respect to a
 *   permanently stalled/preempted producer. If a producer wins the tail CAS
 *   and is halted before storing (sequence = pos + 1), the single consumer
 *   cannot advance past that slot (head-of-line blocking) and subsequent
 *   producers will observe DroppedFull once (tail - head) reaches Capacity.
 * - Other producers continue writing concurrently to independent slots until
 *   the ring fills, and NO half-written slot is ever exposed to the consumer.
 * - Bounded retry budget prevents producers from spinning indefinitely.
 */

#include "safe_memory_read.h"
#include "utf8_validator_v2192.h"

#include <atomic>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifndef SATELLA_MAX_MODEL_ID
#define SATELLA_MAX_MODEL_ID 10000u
#endif

static inline void satellaCpuRelax() {
#if defined(__aarch64__)
    __asm__ __volatile__("yield" ::: "memory");
#elif defined(__x86_64__) || defined(_M_X64)
    __asm__ __volatile__("pause" ::: "memory");
#endif
}

enum class SatellaEnqueueStatus : uint8_t {
    Accepted = 0,
    DroppedFull = 1,
    DroppedContention = 2,
    Invalid = 3,
    ReadFailed = 4,
};

struct SatellaDialogueEntry {
    uint64_t queuedNs;
    uint32_t model;
    uint32_t len;
    char text[SATELLA_MAX_DIALOGUE_BYTES + 1u];
};

struct SatellaQueueMetrics {
    uint64_t accepted;
    uint64_t consumed;
    uint64_t droppedFull;
    uint64_t droppedContention;
    uint64_t invalid;
    uint64_t readFailures;
    uint64_t totalBytes;
    uint64_t totalLatencyNs;
    uint64_t avgLatencyNs;
    uint64_t maxLatencyNs;
    uint64_t pendingApprox;
};

template <size_t Capacity = 64u, uint32_t MaxSpinAttempts = 64u>
class SatellaMpscQueue {
    static_assert(Capacity >= 2u, "Capacity must be >= 2");
    static_assert((Capacity & (Capacity - 1u)) == 0u,
                  "Capacity must be a power of two");
    static_assert(MaxSpinAttempts >= 1u, "MaxSpinAttempts must be >= 1");

public:
    static constexpr size_t kCapacity = Capacity;
    static constexpr uint64_t kMask = static_cast<uint64_t>(Capacity - 1u);

    SatellaMpscQueue() { reset(0u); }

    /*
     * Single-threaded reset only (must not run concurrently with producers/consumer).
     * `startSeq` allows deterministic UINT64_MAX wraparound tests.
     */
    void reset(uint64_t startSeq = 0u) {
        tail_.store(startSeq, std::memory_order_relaxed);
        head_.store(startSeq, std::memory_order_relaxed);
        for (size_t i = 0; i < Capacity; ++i) {
            const uint64_t seq = startSeq + static_cast<uint64_t>(i);
            slots_[seq & kMask].sequence.store(seq, std::memory_order_relaxed);
            memset(&slots_[i].entry, 0, sizeof(SatellaDialogueEntry));
        }
        accepted_.store(0u, std::memory_order_relaxed);
        consumed_.store(0u, std::memory_order_relaxed);
        droppedFull_.store(0u, std::memory_order_relaxed);
        droppedContention_.store(0u, std::memory_order_relaxed);
        invalid_.store(0u, std::memory_order_relaxed);
        readFailures_.store(0u, std::memory_order_relaxed);
        totalBytes_.store(0u, std::memory_order_relaxed);
        totalLatencyNs_.store(0u, std::memory_order_relaxed);
        maxLatencyNs_.store(0u, std::memory_order_relaxed);
    }

    /*
     * Multi-producer enqueue. Never blocks on a mutex; bounded retry count.
     */
    SatellaEnqueueStatus tryEnqueue(uint32_t model,
                                    const char* text,
                                    uint32_t len,
                                    uint64_t nowNsOverride = 0u) {
        if (model > SATELLA_MAX_MODEL_ID || !satellaValidUtf8(text, len)) {
            invalid_.fetch_add(1u, std::memory_order_relaxed);
            return SatellaEnqueueStatus::Invalid;
        }

        uint64_t pos = tail_.load(std::memory_order_relaxed);

        for (uint32_t attempt = 0; attempt < MaxSpinAttempts; ++attempt) {
            Slot& slot = slots_[pos & kMask];
            const uint64_t seq = slot.sequence.load(std::memory_order_acquire);
            /* Unsigned subtraction before cast prevents signed overflow UB on wraparound. */
            const int64_t diff = static_cast<int64_t>(seq - pos);

            if (diff == 0) {
                if (tail_.compare_exchange_weak(
                        pos, pos + 1u,
                        std::memory_order_acq_rel,
                        std::memory_order_relaxed)) {
                    slot.entry.queuedNs =
                        nowNsOverride ? nowNsOverride : satellaMonotonicNs();
                    slot.entry.model = model;
                    slot.entry.len = len;
                    memcpy(slot.entry.text, text, len);
                    slot.entry.text[len] = '\0';

                    slot.sequence.store(pos + 1u, std::memory_order_release);
                    accepted_.fetch_add(1u, std::memory_order_relaxed);
                    return SatellaEnqueueStatus::Accepted;
                }
                /* CAS lost to another producer; `pos` was refreshed by compare_exchange_weak. */
                satellaCpuRelax();
            } else if (diff < 0) {
                droppedFull_.fetch_add(1u, std::memory_order_relaxed);
                return SatellaEnqueueStatus::DroppedFull;
            } else {
                /* Slot already reused/ahead — reload tail_ and retry within budget. */
                pos = tail_.load(std::memory_order_relaxed);
                satellaCpuRelax();
            }
        }

        droppedContention_.fetch_add(1u, std::memory_order_relaxed);
        return SatellaEnqueueStatus::DroppedContention;
    }

    /*
     * Convenience wrapper combining safe self-process memory read + validation + enqueue.
     */
    SatellaEnqueueStatus tryEnqueueFromObj(uint32_t model, uintptr_t objPtr) {
        char buf[SATELLA_MAX_DIALOGUE_BYTES];
        uint32_t n = 0;
        if (!satellaReadText(objPtr, buf, n)) {
            readFailures_.fetch_add(1u, std::memory_order_relaxed);
            return SatellaEnqueueStatus::ReadFailed;
        }
        return tryEnqueue(model, buf, n);
    }

    /*
     * Single-consumer dequeue (must be called by at most one consumer thread).
     */
    bool tryDequeue(SatellaDialogueEntry* out, uint64_t nowNsOverride = 0u) {
        if (!out) {
            return false;
        }

        const uint64_t pos = head_.load(std::memory_order_relaxed);
        Slot& slot = slots_[pos & kMask];
        const uint64_t seq = slot.sequence.load(std::memory_order_acquire);
        const int64_t diff = static_cast<int64_t>(seq - (pos + 1u));

        if (diff != 0) {
            return false;
        }

        *out = slot.entry;
        memset(&slot.entry, 0, sizeof(SatellaDialogueEntry));

        slot.sequence.store(pos + static_cast<uint64_t>(Capacity),
                            std::memory_order_release);
        head_.store(pos + 1u, std::memory_order_release);

        const uint64_t nowNs =
            nowNsOverride ? nowNsOverride : satellaMonotonicNs();
        const uint64_t latency =
            (out->queuedNs && nowNs >= out->queuedNs) ? (nowNs - out->queuedNs) : 0u;

        totalBytes_.fetch_add(out->len, std::memory_order_relaxed);
        totalLatencyNs_.fetch_add(latency, std::memory_order_relaxed);

        uint64_t prevMax = maxLatencyNs_.load(std::memory_order_relaxed);
        if (latency > prevMax) {
            maxLatencyNs_.store(latency, std::memory_order_relaxed);
        }

        consumed_.fetch_add(1u, std::memory_order_relaxed);
        return true;
    }

    void recordReadFailure() {
        readFailures_.fetch_add(1u, std::memory_order_relaxed);
    }

    /*
     * Wait-free approximate snapshot (never locks producers or consumer).
     */
    SatellaQueueMetrics snapshotMetrics() const {
        SatellaQueueMetrics m{};
        m.accepted = accepted_.load(std::memory_order_relaxed);
        m.consumed = consumed_.load(std::memory_order_relaxed);
        m.droppedFull = droppedFull_.load(std::memory_order_relaxed);
        m.droppedContention = droppedContention_.load(std::memory_order_relaxed);
        m.invalid = invalid_.load(std::memory_order_relaxed);
        m.readFailures = readFailures_.load(std::memory_order_relaxed);
        m.totalBytes = totalBytes_.load(std::memory_order_relaxed);
        m.totalLatencyNs = totalLatencyNs_.load(std::memory_order_relaxed);
        m.maxLatencyNs = maxLatencyNs_.load(std::memory_order_relaxed);
        m.avgLatencyNs = m.consumed ? (m.totalLatencyNs / m.consumed) : 0u;

        const uint64_t t = tail_.load(std::memory_order_acquire);
        const uint64_t h = head_.load(std::memory_order_acquire);
        const int64_t signedDiff = static_cast<int64_t>(t - h);
        m.pendingApprox = (signedDiff <= 0)
                              ? 0u
                              : (static_cast<uint64_t>(signedDiff) <= Capacity
                                     ? static_cast<uint64_t>(signedDiff)
                                     : Capacity);
        return m;
    }

    /*
     * Test-only white-box helper: reserves a slot via tail CAS WITHOUT publishing
     * sequence, simulating a producer preempted mid-write. Must be paired with
     * publishReservedForTest() before shutdown/drain.
     */
    bool reserveWithoutPublishForTest(uint64_t& outPos) {
        uint64_t pos = tail_.load(std::memory_order_relaxed);
        Slot& slot = slots_[pos & kMask];
        const uint64_t seq = slot.sequence.load(std::memory_order_acquire);
        if (static_cast<int64_t>(seq - pos) != 0) {
            return false;
        }
        if (!tail_.compare_exchange_strong(
                pos, pos + 1u,
                std::memory_order_acq_rel, std::memory_order_relaxed)) {
            return false;
        }
        outPos = pos;
        return true;
    }

    void publishReservedForTest(uint64_t pos, uint32_t model,
                                const char* text, uint32_t len) {
        Slot& slot = slots_[pos & kMask];
        slot.entry.queuedNs = satellaMonotonicNs();
        slot.entry.model = model;
        slot.entry.len = len;
        memcpy(slot.entry.text, text, len);
        slot.entry.text[len] = '\0';
        slot.sequence.store(pos + 1u, std::memory_order_release);
        accepted_.fetch_add(1u, std::memory_order_relaxed);
    }

private:
    struct alignas(64) Slot {
        std::atomic<uint64_t> sequence;
        SatellaDialogueEntry entry;
    };

    alignas(64) std::atomic<uint64_t> tail_{0};
    alignas(64) std::atomic<uint64_t> head_{0};

    alignas(64) std::atomic<uint64_t> accepted_{0};
    std::atomic<uint64_t> consumed_{0};
    std::atomic<uint64_t> droppedFull_{0};
    std::atomic<uint64_t> droppedContention_{0};
    std::atomic<uint64_t> invalid_{0};
    std::atomic<uint64_t> readFailures_{0};
    std::atomic<uint64_t> totalBytes_{0};
    std::atomic<uint64_t> totalLatencyNs_{0};
    std::atomic<uint64_t> maxLatencyNs_{0};

    Slot slots_[Capacity];
};
