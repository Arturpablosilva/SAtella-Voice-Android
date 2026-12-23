#include "../hooks/aml_glosshook_v221.h"
#include "satella_v221_pipeline.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct MockCtx {
    bool allowGuard{true};
    bool failSynth{false};
    bool failDecode{false};
    bool failPlay{false};
    int synthCalls{0};
    int playCalls{0};
    const char* lastVoice{nullptr};
};

static const char* mockVoice(uint32_t model, void*) {
    return (model % 2u == 0u) ? "Charon" : "Puck";
}

static bool mockGuard(uint32_t, uint32_t, void* user) {
    return static_cast<MockCtx*>(user)->allowGuard;
}

static SatellaTtsStatus mockSynth(const char*, uint32_t len, const char* voice,
                                  uint8_t* out, size_t maxOut, size_t* outSize,
                                  void* user) {
    auto* ctx = static_cast<MockCtx*>(user);
    ctx->synthCalls++;
    ctx->lastVoice = voice;
    if (ctx->failSynth || maxOut < 4u) return SatellaTtsStatus::SynthFailed;
    out[0] = static_cast<uint8_t>(len & 0xffu);
    *outSize = 1u;
    return SatellaTtsStatus::Ok;
}

static SatellaTtsStatus mockDecode(const uint8_t*, size_t,
                                   SatellaAudioBuffer* outPcm, void* user) {
    if (static_cast<MockCtx*>(user)->failDecode) return SatellaTtsStatus::DecodeFailed;
    outPcm->sampleRate = 24000u;
    outPcm->channels = 1u;
    outPcm->sampleCount = 240u;
    return SatellaTtsStatus::Ok;
}

static SatellaTtsStatus mockPlay(const SatellaAudioBuffer*, void* user) {
    auto* ctx = static_cast<MockCtx*>(user);
    ctx->playCalls++;
    return ctx->failPlay ? SatellaTtsStatus::PlaybackFailed : SatellaTtsStatus::Ok;
}

int main() {
    /* 1. Historical BL target verification + install lock */
    const auto pf = satella::v221::runStaticPreflightDisabled();
    assert(pf.branchTargetsMatch);
    assert(!pf.allowInstall);
    assert(!pf.canPatch());

    /* 2. Normal dispatch + NPC voice consistency + dedup window */
    MockCtx ctx{};
    SatellaTtsAdapters adapters{mockVoice, mockGuard, mockSynth, mockDecode, mockPlay, &ctx};
    satella::v221::SatellaV221Pipeline<64, 8> p(adapters);
    assert(!p.config().enableRealTransport);

    assert(p.submitDialogue(10, "Bom dia!", 8) == SatellaEnqueueStatus::Accepted);
    assert(p.stepOne() == SatellaTtsStatus::Ok);
    assert(strcmp(ctx.lastVoice, "Charon") == 0);

    assert(p.submitDialogue(11, "E ai?", 5) == SatellaEnqueueStatus::Accepted);
    assert(p.stepOne() == SatellaTtsStatus::Ok);
    assert(strcmp(ctx.lastVoice, "Puck") == 0);

    /* Non-consecutive duplicate caught by bounded ring window */
    assert(p.submitDialogue(10, "Bom dia!", 8) == SatellaEnqueueStatus::Accepted);
    assert(p.stepOne() == SatellaTtsStatus::Deduplicated);

    /* 3. Request Guard block */
    ctx.allowGuard = false;
    assert(p.submitDialogue(12, "Bloqueado", 9) == SatellaEnqueueStatus::Accepted);
    assert(p.stepOne() == SatellaTtsStatus::BlockedByGuard);
    ctx.allowGuard = true;

    /* 4. Audio overlap prevention */
    p.setAudioActive(true);
    assert(p.submitDialogue(14, "Sobreposicao", 12) == SatellaEnqueueStatus::Accepted);
    assert(p.stepOne() == SatellaTtsStatus::Cancelled);
    p.setAudioActive(false);

    /* 5. Backpressure (64 accepted + 1 DroppedFull) */
    for (uint32_t i = 0; i < 64; ++i) {
        assert(p.submitDialogue(100 + i, "ok", 2) == SatellaEnqueueStatus::Accepted);
    }
    assert(p.submitDialogue(200, "full", 4) == SatellaEnqueueStatus::DroppedFull);
    assert(p.drainAll() == 64u);

    /* 6. Transport disabled when synthesize == nullptr */
    SatellaTtsAdapters disabledAdapters{mockVoice, mockGuard, nullptr, nullptr, nullptr, &ctx};
    satella::v221::SatellaV221Pipeline<16, 4> pd(disabledAdapters);
    assert(pd.submitDialogue(1, "sem transporte", 14) == SatellaEnqueueStatus::Accepted);
    assert(pd.stepOne() == SatellaTtsStatus::TransportDisabled);

    // Failure paths via mock adapters only, with distinct keys.
    ctx.failSynth = true;
    assert(p.submitDialogue(300, "synth", 5) == SatellaEnqueueStatus::Accepted);
    assert(p.stepOne() == SatellaTtsStatus::SynthFailed);
    ctx.failSynth = false;
    ctx.failDecode = true;
    assert(p.submitDialogue(301, "decode", 6) == SatellaEnqueueStatus::Accepted);
    assert(p.stepOne() == SatellaTtsStatus::DecodeFailed);
    ctx.failDecode = false;
    ctx.failPlay = true;
    assert(p.submitDialogue(302, "play", 4) == SatellaEnqueueStatus::Accepted);
    assert(p.stepOne() == SatellaTtsStatus::PlaybackFailed);
    ctx.failPlay = false;
    const int calls = ctx.synthCalls;
    p.cancelAll();
    assert(p.submitDialogue(303, "cancel", 6) == SatellaEnqueueStatus::Accepted);
    assert(p.stepOne() == SatellaTtsStatus::Cancelled);
    assert(ctx.synthCalls == calls);
    p.clearCancel();
    const auto m = p.metrics();
    assert(m.synthFailures == 1 && m.decodeFailures == 1 && m.playbackFailures == 1);
    assert(m.cancelled == 1);
    assert(m.deduplicated == 1u);
    assert(m.blockedByGuard == 1u);
    assert(m.overlapPrevented == 1u);
    assert(m.backpressureDropped == 1u);

    printf("V221_PIPELINE_TEST: PASS (played=%llu dedup=%llu guard=%llu overlap=%llu drop=%llu)\n",
           static_cast<unsigned long long>(m.played),
           static_cast<unsigned long long>(m.deduplicated),
           static_cast<unsigned long long>(m.blockedByGuard),
           static_cast<unsigned long long>(m.overlapPrevented),
           static_cast<unsigned long long>(m.backpressureDropped));
    return 0;
}
