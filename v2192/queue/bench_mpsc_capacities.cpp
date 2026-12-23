/*
 * SAtella Voice V219.2 — MPSC Queue Capacity & Latency Benchmark (16/32/64/128)
 */

#include "mpsc_dialogue_queue.h"

#include <algorithm>
#include <assert.h>
#include <atomic>
#include <inttypes.h>
#include <stdio.h>
#include <thread>
#include <vector>

template <size_t Cap>
static void bench_capacity() {
    SatellaMpscQueue<Cap> q;
    constexpr int kRounds = 50;
    constexpr int kThreads = 8;
    constexpr int kPerThread = 5; /* 40 dialogues/round */
    constexpr uint64_t kTotal = kRounds * kThreads * kPerThread;

    std::vector<uint64_t> latencies;
    latencies.reserve(kTotal);

    uint64_t totalAccepted = 0, totalConsumed = 0;
    uint64_t totalFull = 0, totalCont = 0;

    for (int r = 0; r < kRounds; ++r) {
        q.reset();
        std::atomic<int> ready{0};
        std::atomic<bool> go{false};
        std::atomic<bool> done{false};

        std::thread consumer([&]() {
            SatellaDialogueEntry d{};
            while (!done.load(std::memory_order_acquire)) {
                if (q.tryDequeue(&d)) {
                    const uint64_t now = satellaMonotonicNs();
                    if (d.queuedNs && now >= d.queuedNs) {
                        latencies.push_back(now - d.queuedNs);
                    }
                    totalConsumed++;
                } else {
                    std::this_thread::yield();
                }
            }
            while (q.tryDequeue(&d)) {
                const uint64_t now = satellaMonotonicNs();
                if (d.queuedNs && now >= d.queuedNs) {
                    latencies.push_back(now - d.queuedNs);
                }
                totalConsumed++;
            }
        });

        std::vector<std::thread> producers;
        for (int t = 0; t < kThreads; ++t) {
            producers.emplace_back([&, t]() {
                ready.fetch_add(1, std::memory_order_release);
                while (!go.load(std::memory_order_acquire)) {}
                for (int i = 0; i < kPerThread; ++i) {
                    (void)q.tryEnqueue(static_cast<uint32_t>(t * 10 + i), "Ola NPC!", 8);
                }
            });
        }
        while (ready.load(std::memory_order_acquire) < kThreads) {}
        go.store(true, std::memory_order_release);
        for (auto& th : producers) th.join();
        done.store(true, std::memory_order_release);
        consumer.join();

        const auto m = q.snapshotMetrics();
        totalAccepted += m.accepted;
        totalFull += m.droppedFull;
        totalCont += m.droppedContention;
    }

    assert(totalAccepted == totalConsumed);
    assert(totalAccepted + totalFull + totalCont == kTotal);
    std::sort(latencies.begin(), latencies.end());
    auto pct = [&](double p) -> uint64_t {
        if (latencies.empty()) return 0;
        const size_t idx = static_cast<size_t>((latencies.size() - 1) * p);
        return latencies[idx];
    };
    uint64_t sum = 0;
    for (uint64_t v : latencies) sum += v;
    const uint64_t avg = latencies.empty() ? 0 : (sum / latencies.size());
    const uint64_t maxLat = latencies.empty() ? 0 : latencies.back();

    printf("CAP=%3zu mem=%6zuB | acc=%" PRIu64 "/%" PRIu64
           " cons=%" PRIu64 " full=%" PRIu64 " cont=%" PRIu64
           " | avg=%" PRIu64 "ns p95=%" PRIu64 "ns p99=%" PRIu64 "ns max=%" PRIu64 "ns\n",
           Cap, sizeof(SatellaMpscQueue<Cap>), totalAccepted, kTotal,
           totalConsumed, totalFull, totalCont, avg, pct(0.95), pct(0.99), maxLat);
}

int main() {
    puts("=== V219.2 MPSC CAPACITY BENCHMARK (50x40=2000, 8-thread barrier) ===");
    bench_capacity<16>();
    bench_capacity<32>();
    bench_capacity<64>();
    bench_capacity<128>();
    return 0;
}
