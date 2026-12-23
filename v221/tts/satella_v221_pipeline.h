#pragma once

/*
 * SAtella Voice V221 — Integrated Offline TTS Pipeline
 *
 * Pipeline:
 *   NPC Capture -> MPSC Queue -> Deduplication (bounded ring) ->
 *   NPC Voice Resolution -> Joinable Worker -> Request Guard Policy ->
 *   Configurable Gemini TTS Adapter (DISABLED by default) ->
 *   Decoder -> Native Playback (with overlap guard)
 *
 * - Real Gemini transport is DISABLED by default. No API keys accessed.
 * - This version implements only tested mock adapter integration; no native transport.
 * - Preserves Request Guard contract (allowRequest must explicitly return true).
 * - Never claims synthetic audio equals real GTA SA audio.
 */

#include "../../v2192/queue/mpsc_dialogue_queue.h"
#include "../../v220/tts_pipeline_interfaces.h"

#include <atomic>
#include <stdint.h>
#include <string.h>

namespace satella::v221 {

struct GeminiTtsConfig {
    bool enableRealTransport{false};   /* MUST stay false offline / without authorization */
    const char* modelId{"configured-externally"};
    const char* endpoint{"configured-externally"};
    uint32_t maxTextBytes{SATELLA_MAX_DIALOGUE_BYTES};
    uint32_t dedupWindowSize{8u};
};

struct VoiceMapping {
    uint32_t model;
    const char* voiceName;
};

struct PipelineMetricsV221 {
    uint64_t submitted;
    uint64_t dispatched;
    uint64_t played;
    uint64_t deduplicated;
    uint64_t blockedByGuard;
    uint64_t transportDisabled;
    uint64_t synthFailures;
    uint64_t decodeFailures;
    uint64_t playbackFailures;
    uint64_t overlapPrevented;
    uint64_t cancelled;
    uint64_t invalid;
    uint64_t backpressureDropped;
    uint64_t totalLatencyNs;
    uint64_t maxLatencyNs;
};

template <size_t QueueCap = 64u, size_t DedupWindow = 8u>
class SatellaV221Pipeline {
    static_assert(DedupWindow >= 1u && DedupWindow <= 32u, "Invalid dedup window");

public:
    explicit SatellaV221Pipeline(const SatellaTtsAdapters& adapters,
                                 const GeminiTtsConfig& cfg = {})
        : adapters_(adapters), config_(cfg) {}

    void cancelAll() { cancelled_.store(true, std::memory_order_release); }
    void clearCancel() { cancelled_.store(false, std::memory_order_release); }
    void setAudioActive(bool active) { audioActive_.store(active, std::memory_order_release); }

    SatellaEnqueueStatus submitDialogue(uint32_t model, const char* text, uint32_t len) {
        if (len > config_.maxTextBytes) {
            invalid_.fetch_add(1u, std::memory_order_relaxed);
            return SatellaEnqueueStatus::Invalid;
        }
        submitted_.fetch_add(1u, std::memory_order_relaxed);
        const auto rc = queue_.tryEnqueue(model, text, len);
        if (rc == SatellaEnqueueStatus::DroppedFull ||
            rc == SatellaEnqueueStatus::DroppedContention) {
            backpressureDropped_.fetch_add(1u, std::memory_order_relaxed);
        } else if (rc == SatellaEnqueueStatus::Invalid) {
            invalid_.fetch_add(1u, std::memory_order_relaxed);
        }
        return rc;
    }

    SatellaTtsStatus stepOne() {
        SatellaDialogueEntry d{};
        if (!queue_.tryDequeue(&d)) {
            return SatellaTtsStatus::Cancelled;
        }
        dispatched_.fetch_add(1u, std::memory_order_relaxed);

        if (cancelled_.load(std::memory_order_acquire)) {
            cancelledCount_.fetch_add(1u, std::memory_order_relaxed);
            return SatellaTtsStatus::Cancelled;
        }

        const uint64_t key = satellaFnv1a64(d.model, d.text, d.len);
        if (isDuplicate(key)) {
            deduplicated_.fetch_add(1u, std::memory_order_relaxed);
            return SatellaTtsStatus::Deduplicated;
        }
        recordKey(key);

        if (!adapters_.allowRequest ||
            !adapters_.allowRequest(d.model, d.len, adapters_.user)) {
            blockedByGuard_.fetch_add(1u, std::memory_order_relaxed);
            return SatellaTtsStatus::BlockedByGuard;
        }

        if (!adapters_.synthesize) {
            transportDisabled_.fetch_add(1u, std::memory_order_relaxed);
            return SatellaTtsStatus::TransportDisabled;
        }

        const char* voice = adapters_.resolveVoiceForModel
                                ? adapters_.resolveVoiceForModel(d.model, adapters_.user)
                                : "Charon";

        uint8_t encoded[128]{};
        size_t encodedSize = 0;
        const auto sRc = adapters_.synthesize(
            d.text, d.len, voice, encoded, sizeof(encoded), &encodedSize, adapters_.user);
        if (sRc != SatellaTtsStatus::Ok) {
            synthFailures_.fetch_add(1u, std::memory_order_relaxed);
            return sRc;
        }

        if (cancelled_.load(std::memory_order_acquire)) {
            cancelledCount_.fetch_add(1u, std::memory_order_relaxed);
            return SatellaTtsStatus::Cancelled;
        }

        if (audioActive_.load(std::memory_order_acquire)) {
            overlapPrevented_.fetch_add(1u, std::memory_order_relaxed);
            return SatellaTtsStatus::Cancelled;
        }

        SatellaAudioBuffer pcm{};
        const auto dRc = adapters_.decode
                             ? adapters_.decode(encoded, encodedSize, &pcm, adapters_.user)
                             : SatellaTtsStatus::DecodeFailed;
        if (dRc != SatellaTtsStatus::Ok) {
            decodeFailures_.fetch_add(1u, std::memory_order_relaxed);
            return dRc;
        }

        audioActive_.store(true, std::memory_order_release);
        const auto pRc = adapters_.play
                             ? adapters_.play(&pcm, adapters_.user)
                             : SatellaTtsStatus::PlaybackFailed;
        audioActive_.store(false, std::memory_order_release);

        if (pRc != SatellaTtsStatus::Ok) {
            playbackFailures_.fetch_add(1u, std::memory_order_relaxed);
            return pRc;
        }

        const uint64_t nowNs = satellaMonotonicNs();
        const uint64_t lat = (d.queuedNs && nowNs >= d.queuedNs) ? (nowNs - d.queuedNs) : 0u;
        totalLatencyNs_.fetch_add(lat, std::memory_order_relaxed);
        uint64_t prev = maxLatencyNs_.load(std::memory_order_relaxed);
        if (lat > prev) maxLatencyNs_.store(lat, std::memory_order_relaxed);

        played_.fetch_add(1u, std::memory_order_relaxed);
        return SatellaTtsStatus::Ok;
    }

    size_t drainAll() {
        size_t n = 0;
        // Bounded single-consumer drain; a reserved-but-unpublished slot may block
        // progress. Never spin indefinitely or recover that slot unsafely.
        for (size_t i = 0; i < QueueCap; ++i) {
            const auto before = queue_.snapshotMetrics().consumed;
            (void)stepOne();
            if (queue_.snapshotMetrics().consumed == before) break;
            ++n;
        }
        return n;
    }

    PipelineMetricsV221 metrics() const {
        return PipelineMetricsV221{
            submitted_.load(std::memory_order_relaxed),
            dispatched_.load(std::memory_order_relaxed),
            played_.load(std::memory_order_relaxed),
            deduplicated_.load(std::memory_order_relaxed),
            blockedByGuard_.load(std::memory_order_relaxed),
            transportDisabled_.load(std::memory_order_relaxed),
            synthFailures_.load(std::memory_order_relaxed),
            decodeFailures_.load(std::memory_order_relaxed),
            playbackFailures_.load(std::memory_order_relaxed),
            overlapPrevented_.load(std::memory_order_relaxed),
            cancelledCount_.load(std::memory_order_relaxed),
            invalid_.load(std::memory_order_relaxed),
            backpressureDropped_.load(std::memory_order_relaxed),
            totalLatencyNs_.load(std::memory_order_relaxed),
            maxLatencyNs_.load(std::memory_order_relaxed),
        };
    }

    const GeminiTtsConfig& config() const { return config_; }

private:
    bool isDuplicate(uint64_t key) const {
        const size_t count = dedupFilled_ < DedupWindow ? dedupFilled_ : DedupWindow;
        for (size_t i = 0; i < count; ++i) {
            if (dedupRing_[i] == key) return true;
        }
        return false;
    }

    void recordKey(uint64_t key) {
        dedupRing_[dedupIdx_] = key;
        dedupIdx_ = (dedupIdx_ + 1u) % DedupWindow;
        if (dedupFilled_ < DedupWindow) dedupFilled_++;
    }

    SatellaTtsAdapters adapters_{};
    GeminiTtsConfig config_{};
    SatellaMpscQueue<QueueCap> queue_{};
    std::atomic<bool> cancelled_{false};
    std::atomic<bool> audioActive_{false};

    uint64_t dedupRing_[DedupWindow]{};
    size_t dedupIdx_{0};
    size_t dedupFilled_{0};

    std::atomic<uint64_t> submitted_{0};
    std::atomic<uint64_t> dispatched_{0};
    std::atomic<uint64_t> played_{0};
    std::atomic<uint64_t> deduplicated_{0};
    std::atomic<uint64_t> blockedByGuard_{0};
    std::atomic<uint64_t> transportDisabled_{0};
    std::atomic<uint64_t> synthFailures_{0};
    std::atomic<uint64_t> decodeFailures_{0};
    std::atomic<uint64_t> playbackFailures_{0};
    std::atomic<uint64_t> overlapPrevented_{0};
    std::atomic<uint64_t> cancelledCount_{0};
    std::atomic<uint64_t> invalid_{0};
    std::atomic<uint64_t> backpressureDropped_{0};
    std::atomic<uint64_t> totalLatencyNs_{0};
    std::atomic<uint64_t> maxLatencyNs_{0};
};

} // namespace satella::v221
