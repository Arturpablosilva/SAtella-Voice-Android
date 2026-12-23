/*
 * SAtella Voice V219.2 — Direct Comparison: V218 Mutex-Trylock vs V219.2 MPSC
 *
 * Includes the unmodified V218 baseline headers (read-only) to measure
 * contention drops on identical dense 40-dialogue barrier bursts with
 * NO saturation (queue capacity 16 with concurrent consumer vs capacity 64).
 */

#include "../../capture_queue.h" /* V218 baseline (read-only) */
#include "mpsc_dialogue_queue.h"

#include <assert.h>
#include <atomic>
#include <inttypes.h>
#include <stdio.h>
#include <thread>
#include <vector>

static void run_v218_dense_40(int rounds) {
    uint64_t totalAccepted = 0;
    uint64_t totalDroppedFull = 0;
    uint64_t totalContention = 0;

    for (int r = 0; r < rounds; ++r) {
        /* Reset V218 state between rounds. */
        q.head = 0;
        q.tail = 0;
        q.count = 0;
        q.accepted = 0;
        q.dropped = 0;
        __atomic_store_n(&contentionCount, 0u, __ATOMIC_RELAXED);

        std::atomic<int> ready{0};
        std::atomic<bool> go{false};
        std::atomic<bool> done{false};

        std::thread consumer([&]() {
            Dialogue d{};
            while (!done.load(std::memory_order_acquire)) {
                if (!dequeue(&d)) {
                    std::this_thread::yield();
                }
            }
            while (dequeue(&d)) {}
        });

        constexpr int kThreads = 8;
        constexpr int kPerThread = 5; /* 40 total dialogues */
        std::vector<std::thread> producers;
        for (int t = 0; t < kThreads; ++t) {
            producers.emplace_back([&, t]() {
                ready.fetch_add(1, std::memory_order_release);
                while (!go.load(std::memory_order_acquire)) {}
                for (int i = 0; i < kPerThread; ++i) {
                    enqueue(static_cast<unsigned>(t * 10 + i), "Ola NPC!", 8);
                }
            });
        }
        while (ready.load(std::memory_order_acquire) < kThreads) {}
        go.store(true, std::memory_order_release);
        for (auto& th : producers) th.join();
        done.store(true, std::memory_order_release);
        consumer.join();

        totalAccepted += q.accepted;
        totalDroppedFull += q.dropped;
        totalContention += __atomic_load_n(&contentionCount, __ATOMIC_RELAXED);
    }

    printf("V218 (mutex_trylock, cap=16, %dx40=%d): accepted=%" PRIu64
           " droppedFull=%" PRIu64 " droppedContention=%" PRIu64 "\n",
           rounds, rounds * 40, totalAccepted, totalDroppedFull, totalContention);
}

static void run_v2192_dense_40_cap16(int rounds) {
    SatellaMpscQueue<16> mq;
    uint64_t totalAccepted = 0;
    uint64_t totalDroppedFull = 0;
    uint64_t totalContention = 0;

    for (int r = 0; r < rounds; ++r) {
        mq.reset();
        std::atomic<int> ready{0};
        std::atomic<bool> go{false};
        std::atomic<bool> done{false};

        std::thread consumer([&]() {
            SatellaDialogueEntry d{};
            while (!done.load(std::memory_order_acquire)) {
                if (!mq.tryDequeue(&d)) {
                    std::this_thread::yield();
                }
            }
            while (mq.tryDequeue(&d)) {}
        });

        constexpr int kThreads = 8;
        constexpr int kPerThread = 5;
        std::vector<std::thread> producers;
        for (int t = 0; t < kThreads; ++t) {
            producers.emplace_back([&, t]() {
                ready.fetch_add(1, std::memory_order_release);
                while (!go.load(std::memory_order_acquire)) {}
                for (int i = 0; i < kPerThread; ++i) {
                    (void)mq.tryEnqueue(static_cast<uint32_t>(t * 10 + i), "Ola NPC!", 8);
                }
            });
        }
        while (ready.load(std::memory_order_acquire) < kThreads) {}
        go.store(true, std::memory_order_release);
        for (auto& th : producers) th.join();
        done.store(true, std::memory_order_release);
        consumer.join();

        const auto m = mq.snapshotMetrics();
        totalAccepted += m.accepted;
        totalDroppedFull += m.droppedFull;
        totalContention += m.droppedContention;
    }

    printf("V219.2 (MPSC ring,   cap=16, %dx40=%d): accepted=%" PRIu64
           " droppedFull=%" PRIu64 " droppedContention=%" PRIu64 "\n",
           rounds, rounds * 40, totalAccepted, totalDroppedFull, totalContention);
}

static void run_v2192_dense_40_cap64(int rounds) {
    SatellaMpscQueue<64> mq;
    uint64_t totalAccepted = 0;
    uint64_t totalDroppedFull = 0;
    uint64_t totalContention = 0;

    for (int r = 0; r < rounds; ++r) {
        mq.reset();
        std::atomic<int> ready{0};
        std::atomic<bool> go{false};
        std::atomic<bool> done{false};

        std::thread consumer([&]() {
            SatellaDialogueEntry d{};
            while (!done.load(std::memory_order_acquire)) {
                if (!mq.tryDequeue(&d)) {
                    std::this_thread::yield();
                }
            }
            while (mq.tryDequeue(&d)) {}
        });

        constexpr int kThreads = 8;
        constexpr int kPerThread = 5;
        std::vector<std::thread> producers;
        for (int t = 0; t < kThreads; ++t) {
            producers.emplace_back([&, t]() {
                ready.fetch_add(1, std::memory_order_release);
                while (!go.load(std::memory_order_acquire)) {}
                for (int i = 0; i < kPerThread; ++i) {
                    (void)mq.tryEnqueue(static_cast<uint32_t>(t * 10 + i), "Ola NPC!", 8);
                }
            });
        }
        while (ready.load(std::memory_order_acquire) < kThreads) {}
        go.store(true, std::memory_order_release);
        for (auto& th : producers) th.join();
        done.store(true, std::memory_order_release);
        consumer.join();

        const auto m = mq.snapshotMetrics();
        totalAccepted += m.accepted;
        totalDroppedFull += m.droppedFull;
        totalContention += m.droppedContention;
        assert(m.accepted == 40 && m.consumed == 40);
        assert(m.droppedFull == 0 && m.droppedContention == 0);
    }

    printf("V219.2 (MPSC ring,   cap=64, %dx40=%d): accepted=%" PRIu64
           " droppedFull=%" PRIu64 " droppedContention=%" PRIu64 "\n",
           rounds, rounds * 40, totalAccepted, totalDroppedFull, totalContention);
}

int main() {
    constexpr int kRounds = 50;
    run_v218_dense_40(kRounds);
    run_v2192_dense_40_cap16(kRounds);
    run_v2192_dense_40_cap64(kRounds);
    return 0;
}
