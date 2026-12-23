/*
 * SAtella Voice V220 — Offline TTS Pipeline Unit Tests (Mocks Only, No Gemini Calls)
 */

#include "tts_pipeline_interfaces.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct MockTtsState {
    bool allowGuard = true;
    SatellaTtsStatus synthRc = SatellaTtsStatus::Ok;
    SatellaTtsStatus decodeRc = SatellaTtsStatus::Ok;
    SatellaTtsStatus playRc = SatellaTtsStatus::Ok;
    const char* lastVoice = nullptr;
    int playCalls = 0;
};

static const char* mock_voice(uint32_t model, void*) {
    return (model % 2u == 0u) ? "Charon" : "Puck";
}

static bool mock_guard(uint32_t, uint32_t len, void* user) {
    auto* s = static_cast<MockTtsState*>(user);
    return s->allowGuard && len <= 2048u;
}

static SatellaTtsStatus mock_synth(const char*, uint32_t, const char* voice,
                                   uint8_t* out, size_t maxOut, size_t* outSz, void* user) {
    auto* s = static_cast<MockTtsState*>(user);
    s->lastVoice = voice;
    if (s->synthRc != SatellaTtsStatus::Ok) return s->synthRc;
    if (maxOut < 4) return SatellaTtsStatus::SynthFailed;
    out[0] = 'O'; out[1] = 'G'; out[2] = 'G'; out[3] = 0;
    *outSz = 4;
    return SatellaTtsStatus::Ok;
}

static SatellaTtsStatus mock_decode(const uint8_t*, size_t sz, SatellaAudioBuffer* pcm, void* user) {
    auto* s = static_cast<MockTtsState*>(user);
    if (s->decodeRc != SatellaTtsStatus::Ok) return s->decodeRc;
    if (sz == 0) return SatellaTtsStatus::DecodeFailed;
    *pcm = {24000u, 1u, 1024u};
    return SatellaTtsStatus::Ok;
}

static SatellaTtsStatus mock_play(const SatellaAudioBuffer* pcm, void* user) {
    auto* s = static_cast<MockTtsState*>(user);
    if (s->playRc != SatellaTtsStatus::Ok) return s->playRc;
    if (pcm->sampleRate != 24000u) return SatellaTtsStatus::PlaybackFailed;
    s->playCalls++;
    return SatellaTtsStatus::Ok;
}

static SatellaTtsAdapters make_adapters(MockTtsState& st) {
    return SatellaTtsAdapters{&mock_voice, &mock_guard, &mock_synth, &mock_decode, &mock_play, &st};
}

int main() {
    MockTtsState mock;
    SatellaV220OfflinePipeline pipe(make_adapters(mock));

    /* 1. Happy path + NPC/voice mapping */
    assert(pipe.submitDialogue(10, "Ola CJ!", 7) == SatellaEnqueueStatus::Accepted);
    assert(pipe.stepOne() == SatellaTtsStatus::Ok);
    assert(strcmp(mock.lastVoice, "Charon") == 0);
    assert(mock.playCalls == 1);
    puts("TEST 1 DISPATCH & VOICE ASSOCIATION: OK");

    /* 2. Deduplication */
    assert(pipe.submitDialogue(10, "Ola CJ!", 7) == SatellaEnqueueStatus::Accepted);
    assert(pipe.stepOne() == SatellaTtsStatus::Deduplicated);
    assert(mock.playCalls == 1);
    puts("TEST 2 DEDUPLICATION: OK");

    /* 3. Request Guard block */
    mock.allowGuard = false;
    assert(pipe.submitDialogue(11, "Outro texto", 11) == SatellaEnqueueStatus::Accepted);
    assert(pipe.stepOne() == SatellaTtsStatus::BlockedByGuard);
    mock.allowGuard = true;
    puts("TEST 3 REQUEST GUARD BLOCK: OK");

    /* 4. Synth / Decode / Playback failure paths */
    mock.synthRc = SatellaTtsStatus::SynthFailed;
    assert(pipe.submitDialogue(12, "Falha synth", 11) == SatellaEnqueueStatus::Accepted);
    assert(pipe.stepOne() == SatellaTtsStatus::SynthFailed);
    mock.synthRc = SatellaTtsStatus::Ok;

    mock.decodeRc = SatellaTtsStatus::DecodeFailed;
    assert(pipe.submitDialogue(13, "Falha decode", 12) == SatellaEnqueueStatus::Accepted);
    assert(pipe.stepOne() == SatellaTtsStatus::DecodeFailed);
    mock.decodeRc = SatellaTtsStatus::Ok;

    mock.playRc = SatellaTtsStatus::PlaybackFailed;
    assert(pipe.submitDialogue(14, "Falha play", 10) == SatellaEnqueueStatus::Accepted);
    assert(pipe.stepOne() == SatellaTtsStatus::PlaybackFailed);
    mock.playRc = SatellaTtsStatus::Ok;
    puts("TEST 4 SYNTH/DECODE/PLAYBACK FAILURES: OK");

    /* 5. Cancellation */
    assert(pipe.submitDialogue(15, "Cancelar", 8) == SatellaEnqueueStatus::Accepted);
    pipe.cancelAll();
    assert(pipe.stepOne() == SatellaTtsStatus::Cancelled);
    pipe.clearCancel();
    puts("TEST 5 CANCELLATION: OK");

    /* 6. Text limits & invalid UTF-8 */
    assert(pipe.submitDialogue(16, "\xc0\xaf", 2) == SatellaEnqueueStatus::Invalid);
    assert(pipe.submitDialogue(16, "A", 2049) == SatellaEnqueueStatus::Invalid);
    puts("TEST 6 TEXT LIMITS & UTF8: OK");

    /* 7. Backpressure (fill 64 + 1 drop) + drain */
    for (uint32_t i = 0; i < 64; ++i) {
        char buf[32];
        const int n = snprintf(buf, sizeof(buf), "Linha %u", i);
        assert(pipe.submitDialogue(20 + i, buf, static_cast<uint32_t>(n)) ==
               SatellaEnqueueStatus::Accepted);
    }
    assert(pipe.submitDialogue(99, "Overflow", 8) == SatellaEnqueueStatus::DroppedFull);
    assert(pipe.drainAll() == 64);

    const auto st = pipe.stats();
    assert(st.backpressureDropped == 1);
    assert(st.invalid == 2);
    assert(st.deduplicated == 1);
    assert(st.blockedByGuard == 1);
    assert(st.synthFailures == 1);
    assert(st.decodeFailures == 1);
    assert(st.playbackFailures == 1);
    assert(st.cancelled == 1);
    assert(st.played == 65);
    puts("TEST 7 BACKPRESSURE & DRAIN: OK");

    puts("V220 OFFLINE TTS PIPELINE TESTS: 7/7 OK (MOCK ONLY, NO GEMINI)");
    return 0;
}
