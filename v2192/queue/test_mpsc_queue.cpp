/*
 * SAtella Voice V219.2 — Comprehensive Offline MPSC Queue Test Suite
 *
 * Covers:
 * - Empty queue, FIFO ordering, ring wraparound, UINT64_MAX sequence wraparound
 * - Strict UTF-8 validation, model bounds, max length (2048), embedded NUL
 * - Safe memory reads (SSO short string, long string, invalid/overflow pointers)
 * - Normal load, dense 40-dialogue burst (V219.1 regression scenario),
 *   barrier-synchronized 8-thread collisions, multi-producer high volume,
 *   explicit saturation (separating DroppedFull vs DroppedContention),
 *   metrics snapshotter concurrency, and stalled/interrupted producer safety.
 */

#include "mpsc_dialogue_queue.h"

#include <assert.h>
#include <atomic>
#include <inttypes.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <thread>
#include <vector>

static void test_utf8_and_bounds() {
    SatellaMpscQueue<16> q;
    assert(satellaValidUtf8("Ola CJ", 6));
    const char pt[] = "Olá, você está bem?";
    assert(satellaValidUtf8(pt, sizeof(pt) - 1));
    assert(satellaValidUtf8("\xf0\x9f\x98\x80", 4));

    assert(!satellaValidUtf8("\xc0\xaf", 2));         /* overlong */
    assert(!satellaValidUtf8("\xed\xa0\x80", 3));     /* UTF-16 surrogate */
    assert(!satellaValidUtf8("\xf4\x90\x80\x80", 4)); /* > U+10FFFF */
    assert(!satellaValidUtf8("\xe2\x82", 2));         /* truncated */
    assert(!satellaValidUtf8("\x80", 1));             /* stray continuation */
    assert(!satellaValidUtf8("A\0B", 3));            /* embedded NUL */
    assert(!satellaValidUtf8(nullptr, 1));
    assert(!satellaValidUtf8(pt, 0));

    char big[2049];
    memset(big, 'A', sizeof(big));
    assert(satellaValidUtf8(big, 2048));
    assert(!satellaValidUtf8(big, 2049));

    assert(q.tryEnqueue(0, big, 2048) == SatellaEnqueueStatus::Accepted);
    SatellaDialogueEntry out{};
    assert(q.tryDequeue(&out));
    assert(out.len == 2048 && out.text[2048] == '\0' && out.model == 0);

    assert(q.tryEnqueue(10000, "OK", 2) == SatellaEnqueueStatus::Accepted);
    assert(q.tryDequeue(&out));
    assert(out.model == 10000);

    assert(q.tryEnqueue(10001, "Bad", 3) == SatellaEnqueueStatus::Invalid);
    assert(q.tryEnqueue(1, big, 2049) == SatellaEnqueueStatus::Invalid);
    assert(q.tryEnqueue(1, big, 0) == SatellaEnqueueStatus::Invalid);
    assert(q.tryEnqueue(1, nullptr, 1) == SatellaEnqueueStatus::Invalid);
    assert(q.tryEnqueue(1, "A\0B", 3) == SatellaEnqueueStatus::Invalid);
    assert(q.tryEnqueue(1, "\xc0\xaf", 2) == SatellaEnqueueStatus::Invalid);

    const auto m = q.snapshotMetrics();
    assert(m.accepted == 2);
    assert(m.consumed == 2);
    assert(m.invalid == 6);
    assert(m.droppedFull == 0 && m.droppedContention == 0);
    puts("TEST 1 UTF8 & BOUNDS: OK");
}

static void test_safe_memory_read(bool skipRealRead) {
    SatellaMpscQueue<16> q;
    char out[SATELLA_MAX_DIALOGUE_BYTES]{};
    uint32_t n = 0;

    /* Invalid / overflow pointers */
    assert(!satellaSafeRead(0, out, 4));
    assert(!satellaSafeRead(1, out, 4));
    assert(!satellaSafeRead(UINTPTR_MAX, out, 4));
    assert(!satellaSafeRead(UINTPTR_MAX - 2u, out, 4));
    assert(!satellaSafeRead(reinterpret_cast<uintptr_t>(out), nullptr, 4));
    assert(!satellaSafeRead(reinterpret_cast<uintptr_t>(out), out, 0));

    // Deterministic EINTR and short-read failure; never fake a completed read.
    int attempts = 0;
    errno = EDOM;
    assert(satellaSafeReadWith(reinterpret_cast<uintptr_t>(out), out, 4,
        [&](const iovec*, const iovec*) -> ssize_t {
            if (++attempts <= 2) { errno = EINTR; return -1; }
            return 4;
        }));
    assert(attempts == 3 && errno == EDOM);
    attempts = 0;
    assert(!satellaSafeReadWith(reinterpret_cast<uintptr_t>(out), out, 4,
        [&](const iovec*, const iovec*) -> ssize_t {
            ++attempts; errno = EINTR; return -1;
        }));
    assert(attempts == 4 && errno == EDOM);
    assert(!satellaSafeReadWith(reinterpret_cast<uintptr_t>(out), out, 4,
        [](const iovec*, const iovec*) -> ssize_t { return 2; }));
    puts("EINTR & PARTIAL READ (injected syscall): OK");

    if (skipRealRead) { puts("REAL SELF MEMORY READ: SKIP (syscall denied by host)"); return; }

    /* Short SSO string */
    SatellaStdStringObj sso{};
    unsigned char* p = reinterpret_cast<unsigned char*>(&sso);
    p[0] = static_cast<unsigned char>(5u << 1);
    memcpy(p + 1, "OlaCJ", 5);
    assert(satellaReadText(reinterpret_cast<uintptr_t>(&sso), out, n));
    assert(n == 5 && memcmp(out, "OlaCJ", 5) == 0);
    assert(q.tryEnqueueFromObj(7, reinterpret_cast<uintptr_t>(&sso)) ==
           SatellaEnqueueStatus::Accepted);

    /* SSO length > 22 rejected */
    p[0] = static_cast<unsigned char>(23u << 1);
    assert(!satellaReadText(reinterpret_cast<uintptr_t>(&sso), out, n));

    /* Long string */
    const char msg[] = "Resposta longa de dialogo NPC no teste offline";
    SatellaStdStringObj lng{65ULL, sizeof(msg) - 1, reinterpret_cast<uintptr_t>(msg)};
    assert(satellaReadText(reinterpret_cast<uintptr_t>(&lng), out, n));
    assert(n == sizeof(msg) - 1 && memcmp(out, msg, n) == 0);
    assert(q.tryEnqueueFromObj(8, reinterpret_cast<uintptr_t>(&lng)) ==
           SatellaEnqueueStatus::Accepted);

    /* Long string invalid cases */
    lng.len = 99999;
    assert(!satellaReadText(reinterpret_cast<uintptr_t>(&lng), out, n));
    lng.len = 65; /* len >= allocCap (64) */
    assert(!satellaReadText(reinterpret_cast<uintptr_t>(&lng), out, n));
    lng.len = 5;
    lng.ptr = 0;
    assert(!satellaReadText(reinterpret_cast<uintptr_t>(&lng), out, n));
    assert(q.tryEnqueueFromObj(9, 1) == SatellaEnqueueStatus::ReadFailed);

    /* Embedded NUL inside long string */
    const char badNul[] = {'O', 'i', '\0', '!'};
    SatellaStdStringObj nulObj{17ULL, 4ULL, reinterpret_cast<uintptr_t>(badNul)};
    assert(!satellaReadText(reinterpret_cast<uintptr_t>(&nulObj), out, n));

    const auto m = q.snapshotMetrics();
    assert(m.accepted == 2 && m.readFailures == 1);
    puts("TEST 2 SAFE MEMORY READ: OK");
}

static void test_fifo_wraparound_and_latency() {
    SatellaMpscQueue<16> q;
    SatellaDialogueEntry d{};
    assert(!q.tryDequeue(&d));

    /* Test exact UINT64_MAX -> 0 sequence wraparound. */
    q.reset(UINT64_MAX - 5u);
    for (uint32_t round = 0; round < 6; ++round) {
        for (uint32_t i = 0; i < 12; ++i) {
            const uint64_t t0 = 1000ULL + (round * 100ULL + i);
            assert(q.tryEnqueue(round * 100u + i, "NPC", 3, t0) ==
                   SatellaEnqueueStatus::Accepted);
        }
        for (uint32_t i = 0; i < 12; ++i) {
            const uint64_t t1 = 1500ULL + (round * 100ULL + i * 2ULL);
            assert(q.tryDequeue(&d, t1));
            assert(d.model == round * 100u + i);
            assert(d.len == 3 && memcmp(d.text, "NPC", 3) == 0);
        }
    }
    assert(!q.tryDequeue(&d));
    const auto m = q.snapshotMetrics();
    assert(m.accepted == 72 && m.consumed == 72);
    assert(m.droppedFull == 0 && m.droppedContention == 0);
    assert(m.totalBytes == 72 * 3);
    assert(m.maxLatencyNs == 511ULL);
    assert(m.avgLatencyNs > 0);
    assert(m.pendingApprox == 0);
    puts("TEST 3 FIFO, UINT64_MAX WRAPAROUND & LATENCY: OK");
}

static void test_dense_40_and_synchronized_collisions() {
    /* V219.1 regression scenario: 40 dialogues across 8 threads, zero consumer yet, Cap 64. */
    SatellaMpscQueue<64> q;
    constexpr int kThreads = 8;
    constexpr int kPerThread = 5;
    std::atomic<int> ready{0};
    std::atomic<bool> go{false};

    std::vector<std::thread> producers;
    for (int t = 0; t < kThreads; ++t) {
        producers.emplace_back([&, t]() {
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) {
                satellaCpuRelax();
            }
            for (int i = 0; i < kPerThread; ++i) {
                char msg[32];
                const int len = snprintf(msg, sizeof(msg), "NPC_%d_%d", t, i);
                const auto rc = q.tryEnqueue(static_cast<uint32_t>(t * 10 + i),
                                             msg, static_cast<uint32_t>(len));
                assert(rc == SatellaEnqueueStatus::Accepted);
            }
        });
    }

    while (ready.load(std::memory_order_acquire) < kThreads) {
        satellaCpuRelax();
    }
    go.store(true, std::memory_order_release);

    for (auto& th : producers) {
        th.join();
    }

    SatellaDialogueEntry d{};
    uint64_t seen[kThreads * 10]{};
    uint64_t count = 0;
    while (q.tryDequeue(&d)) {
        assert(d.model < kThreads * 10);
        seen[d.model]++;
        count++;
    }
    assert(count == 40);
    for (int t = 0; t < kThreads; ++t) {
        for (int i = 0; i < kPerThread; ++i) {
            assert(seen[t * 10 + i] == 1);
        }
    }

    const auto m = q.snapshotMetrics();
    assert(m.accepted == 40 && m.consumed == 40);
    assert(m.droppedFull == 0 && m.droppedContention == 0);
    puts("TEST 4 DENSE 40 DIALOGUES (8-THREAD BARRIER): OK (0/40 LOST)");
}

static void test_normal_and_high_volume_mpsc() {
    SatellaMpscQueue<64> q;
    constexpr int kProducers = 4;
    constexpr int kPerProducer = 1000;
    constexpr uint64_t kTotal = kProducers * kPerProducer;

    std::atomic<bool> done{false};
    std::atomic<uint64_t> snapshots{0};
    std::atomic<uint64_t> consumed{0};
    std::atomic<uint64_t> localDroppedFull{0};
    std::atomic<uint64_t> localDroppedCont{0};

    std::thread consumer([&]() {
        SatellaDialogueEntry d{};
        while (!done.load(std::memory_order_acquire) || q.snapshotMetrics().pendingApprox > 0) {
            if (q.tryDequeue(&d)) {
                assert(d.len == 5 && memcmp(d.text, "Fala!", 5) == 0);
                consumed.fetch_add(1, std::memory_order_relaxed);
            } else {
                std::this_thread::yield();
            }
        }
        while (q.tryDequeue(&d)) {
            assert(d.len == 5 && memcmp(d.text, "Fala!", 5) == 0);
            consumed.fetch_add(1, std::memory_order_relaxed);
        }
    });

    std::thread monitor([&]() {
        while (!done.load(std::memory_order_acquire)) {
            (void)q.snapshotMetrics();
            snapshots.fetch_add(1, std::memory_order_relaxed);
            std::this_thread::yield();
        }
    });

    std::vector<std::thread> producers;
    for (int p = 0; p < kProducers; ++p) {
        producers.emplace_back([&, p]() {
            for (int i = 0; i < kPerProducer; ++i) {
                for (;;) {
                    const auto rc = q.tryEnqueue(static_cast<uint32_t>(p * 1000 + i),
                                                 "Fala!", 5);
                    if (rc == SatellaEnqueueStatus::Accepted) {
                        break;
                    }
                    if (rc == SatellaEnqueueStatus::DroppedFull) {
                        localDroppedFull.fetch_add(1, std::memory_order_relaxed);
                    } else if (rc == SatellaEnqueueStatus::DroppedContention) {
                        localDroppedCont.fetch_add(1, std::memory_order_relaxed);
                    } else {
                        assert(false);
                    }
                    std::this_thread::yield();
                }
            }
        });
    }

    for (auto& th : producers) {
        th.join();
    }
    done.store(true, std::memory_order_release);
    consumer.join();
    monitor.join();

    const auto m = q.snapshotMetrics();
    assert(m.accepted == kTotal);
    assert(m.consumed == kTotal);
    assert(consumed.load() == kTotal);
    assert(m.droppedContention == 0);
    assert(m.droppedFull == localDroppedFull.load());
    assert(m.droppedContention == localDroppedCont.load());
    printf("TEST 5 HIGH VOLUME MPSC (4x1000 + MONITOR): OK "
           "(accepted=%" PRIu64 " consumed=%" PRIu64
           " droppedFullRetry=%" PRIu64 " droppedCont=%" PRIu64
           " snapshots=%" PRIu64 ")\n",
           m.accepted, m.consumed, m.droppedFull, m.droppedContention,
           snapshots.load());
}

static void test_explicit_saturation() {
    SatellaMpscQueue<16> q;
    for (uint32_t i = 0; i < 16; ++i) {
        assert(q.tryEnqueue(i, "S", 1) == SatellaEnqueueStatus::Accepted);
    }
    for (uint32_t i = 0; i < 10; ++i) {
        assert(q.tryEnqueue(100 + i, "X", 1) == SatellaEnqueueStatus::DroppedFull);
    }
    const auto m = q.snapshotMetrics();
    assert(m.accepted == 16);
    assert(m.droppedFull == 10);
    assert(m.droppedContention == 0);
    assert(m.pendingApprox == 16);
    puts("TEST 6 EXPLICIT SATURATION (FULL VS CONTENTION): OK");
}

static void test_stalled_producer_behavior() {
    SatellaMpscQueue<4> q;
    uint64_t stalledPos = 0;
    assert(q.reserveWithoutPublishForTest(stalledPos));
    assert(stalledPos == 0);

    /* Other producers continue into slots 1, 2, 3 concurrently without blocking. */
    assert(q.tryEnqueue(10, "B", 1) == SatellaEnqueueStatus::Accepted);
    assert(q.tryEnqueue(20, "C", 1) == SatellaEnqueueStatus::Accepted);
    assert(q.tryEnqueue(30, "D", 1) == SatellaEnqueueStatus::Accepted);

    /* Ring is physically full (slot 0 held by stalled producer) -> DroppedFull (no overwrite). */
    assert(q.tryEnqueue(40, "E", 1) == SatellaEnqueueStatus::DroppedFull);

    /* Consumer CANNOT read past unpublished slot 0 (head-of-line blocking, zero torn reads). */
    SatellaDialogueEntry d{};
    assert(!q.tryDequeue(&d));

    /* Stalled producer resumes and publishes slot 0 -> all 4 items drain in exact FIFO order. */
    q.publishReservedForTest(stalledPos, 0, "A", 1);
    const uint32_t expectedModels[4] = {0, 10, 20, 30};
    const char expectedChars[4] = {'A', 'B', 'C', 'D'};
    for (int i = 0; i < 4; ++i) {
        assert(q.tryDequeue(&d));
        assert(d.model == expectedModels[i]);
        assert(d.len == 1 && d.text[0] == expectedChars[i]);
    }
    assert(!q.tryDequeue(&d));
    const auto m = q.snapshotMetrics();
    assert(m.accepted == 4 && m.consumed == 4 && m.droppedFull == 1);
    puts("TEST 7 STALLED PRODUCER (NO TORN READ, HEAD-OF-LINE DOCUMENTED): OK");
}

int main(int argc, char** argv) {
    const bool skipRealRead = argc == 2 && strcmp(argv[1], "--skip-self-read") == 0;
    if (argc > 1 && !skipRealRead) return 2;
    test_utf8_and_bounds();
    test_safe_memory_read(skipRealRead);
    test_fifo_wraparound_and_latency();
    test_dense_40_and_synchronized_collisions();
    test_normal_and_high_volume_mpsc();
    test_explicit_saturation();
    test_stalled_producer_behavior();
    puts(skipRealRead ? "V219.2 MPSC: 6/7 COMPLETE; SAFE READ GROUP PARTIAL (EINTR INJECTED PASS, REAL READ SKIP)"
                      : "V219.2 MPSC QUEUE TESTS: 7/7 OK");
    return 0;
}
