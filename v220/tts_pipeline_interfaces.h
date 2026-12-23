#pragma once

/*
 * SAtella Voice V220 — Offline TTS Pipeline Interfaces (Mock-Only)
 *
 * Architecture:
 *   NPC Capture -> MPSC Queue -> Joinable Worker -> TTS Adapter -> Decoder -> Native Playback
 *
 * Historical V20953 components (NOT bundled in this repository):
 *   credential_validator.h, request_guard.cpp, tts_engine.cpp, https_native.cpp,
 *   decoder.cpp, wav_memory.cpp, voice_native.cpp, aml_voice_integrated.cpp
 *
 * Real Gemini network transport is DISABLED by design. No API keys accessed.
 * Request Guard policy is preserved via injectable IRequestGuard interface.
 */

#include "../v2192/queue/mpsc_dialogue_queue.h"

#include <atomic>
#include <stdint.h>
#include <string.h>

enum class SatellaTtsStatus : uint8_t {
    Ok = 0,
    BlockedByGuard = 1,
    SynthFailed = 2,
    DecodeFailed = 3,
    PlaybackFailed = 4,
    Cancelled = 5,
    Deduplicated = 6,
    InvalidInput = 7,
    TransportDisabled = 8,
};

struct SatellaAudioBuffer {
    uint32_t sampleRate;
    uint32_t channels;
    uint32_t sampleCount;
};

struct SatellaTtsAdapters {
    const char* (*resolveVoiceForModel)(uint32_t model, void* user);
    bool (*allowRequest)(uint32_t model, uint32_t textLen, void* user); /* Request Guard hook */
    SatellaTtsStatus (*synthesize)(const char* text, uint32_t len, const char* voice,
                                   uint8_t* outEncoded, size_t maxEncoded, size_t* outSize,
                                   void* user);
    SatellaTtsStatus (*decode)(const uint8_t* encoded, size_t encodedSize,
                               SatellaAudioBuffer* outPcm, void* user);
    SatellaTtsStatus (*play)(const SatellaAudioBuffer* pcm, void* user);
    void* user;
};

struct SatellaV220Stats {
    uint64_t dispatched;
    uint64_t played;
    uint64_t deduplicated;
    uint64_t blockedByGuard;
    uint64_t synthFailures;
    uint64_t decodeFailures;
    uint64_t playbackFailures;
    uint64_t cancelled;
    uint64_t invalid;
    uint64_t backpressureDropped;
};

static inline uint64_t satellaFnv1a64(uint32_t model, const char* text, uint32_t len) {
    uint64_t h = 14695981039346656037ULL;
    h = (h ^ model) * 1099511628211ULL;
    for (uint32_t i = 0; i < len; ++i) {
        h = (h ^ static_cast<unsigned char>(text[i])) * 1099511628211ULL;
    }
    return h;
}

class SatellaV220OfflinePipeline {
public:
    explicit SatellaV220OfflinePipeline(const SatellaTtsAdapters& adapters)
        : adapters_(adapters) {}

    void cancelAll() { cancelled_.store(true, std::memory_order_release); }
    void clearCancel() { cancelled_.store(false, std::memory_order_release); }

    SatellaEnqueueStatus submitDialogue(uint32_t model, const char* text, uint32_t len) {
        const auto rc = queue_.tryEnqueue(model, text, len);
        if (rc == SatellaEnqueueStatus::DroppedFull ||
            rc == SatellaEnqueueStatus::DroppedContention) {
            backpressureDropped_.fetch_add(1u, std::memory_order_relaxed);
        } else if (rc == SatellaEnqueueStatus::Invalid) {
            invalid_.fetch_add(1u, std::memory_order_relaxed);
        }
        return rc;
    }

    /* Processes a single queued dialogue through dedup -> guard -> synth -> decode -> play. */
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
        if (hasLastKey_ && key == lastKey_) {
            deduplicated_.fetch_add(1u, std::memory_order_relaxed);
            return SatellaTtsStatus::Deduplicated;
        }
        hasLastKey_ = true;
        lastKey_ = key;

        if (!adapters_.allowRequest || !adapters_.allowRequest(d.model, d.len, adapters_.user)) {
            blockedByGuard_.fetch_add(1u, std::memory_order_relaxed);
            return SatellaTtsStatus::BlockedByGuard;
        }

        const char* voice = adapters_.resolveVoiceForModel
                                ? adapters_.resolveVoiceForModel(d.model, adapters_.user)
                                : "Charon";
        if (!adapters_.synthesize) {
            return SatellaTtsStatus::TransportDisabled;
        }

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

        SatellaAudioBuffer pcm{};
        const auto dRc = adapters_.decode
                             ? adapters_.decode(encoded, encodedSize, &pcm, adapters_.user)
                             : SatellaTtsStatus::DecodeFailed;
        if (dRc != SatellaTtsStatus::Ok) {
            decodeFailures_.fetch_add(1u, std::memory_order_relaxed);
            return dRc;
        }

        const auto pRc = adapters_.play
                             ? adapters_.play(&pcm, adapters_.user)
                             : SatellaTtsStatus::PlaybackFailed;
        if (pRc != SatellaTtsStatus::Ok) {
            playbackFailures_.fetch_add(1u, std::memory_order_relaxed);
            return pRc;
        }

        played_.fetch_add(1u, std::memory_order_relaxed);
        return SatellaTtsStatus::Ok;
    }

    size_t drainAll() {
        size_t n = 0;
        while (queue_.snapshotMetrics().pendingApprox > 0) {
            (void)stepOne();
            n++;
        }
        return n;
    }

    SatellaV220Stats stats() const {
        return SatellaV220Stats{
            dispatched_.load(std::memory_order_relaxed),
            played_.load(std::memory_order_relaxed),
            deduplicated_.load(std::memory_order_relaxed),
            blockedByGuard_.load(std::memory_order_relaxed),
            synthFailures_.load(std::memory_order_relaxed),
            decodeFailures_.load(std::memory_order_relaxed),
            playbackFailures_.load(std::memory_order_relaxed),
            cancelledCount_.load(std::memory_order_relaxed),
            invalid_.load(std::memory_order_relaxed),
            backpressureDropped_.load(std::memory_order_relaxed),
        };
    }

private:
    SatellaTtsAdapters adapters_{};
    SatellaMpscQueue<64> queue_{};
    std::atomic<bool> cancelled_{false};
    bool hasLastKey_{false};
    uint64_t lastKey_{0};

    std::atomic<uint64_t> dispatched_{0};
    std::atomic<uint64_t> played_{0};
    std::atomic<uint64_t> deduplicated_{0};
    std::atomic<uint64_t> blockedByGuard_{0};
    std::atomic<uint64_t> synthFailures_{0};
    std::atomic<uint64_t> decodeFailures_{0};
    std::atomic<uint64_t> playbackFailures_{0};
    std::atomic<uint64_t> cancelledCount_{0};
    std::atomic<uint64_t> invalid_{0};
    std::atomic<uint64_t> backpressureDropped_{0};
};
