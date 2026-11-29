#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <vector>

#include "audio/dsp/ChannelAutoAligner.h"
#include "audio/io/AudioEngine.h"
#include "audio/io/IoPatchbay.h"
#include "audio/mixer/BroadcastMixerGraph.h"
#include "core/PlanarSpscRingBuffer.h"
#include "core/RtAudioSafety.h"
#include "crosslink/CrossLinkEngine.h"
#include "project/ProjectSession.h"
#include "project/SceneManager.h"

namespace {

// Deterministic rich broadband test signal (pseudo-random + multi-tone) ideal for crisp cross-correlation peaks.
std::vector<float> makeRichSignal(int totalSamples) {
    std::vector<float> sig(static_cast<size_t>(totalSamples), 0.0f);
    uint32_t rng = 0x12345678u;
    for (int i = 0; i < totalSamples; ++i) {
        rng = rng * 1664525u + 1013904223u;
        const float noise = (static_cast<float>((rng >> 8) & 0xFFFFu) / 32768.0f - 1.0f) * 0.25f;
        const float tone = 0.20f * std::sin(0.083 * static_cast<double>(i)) +
                           0.15f * std::sin(0.217 * static_cast<double>(i));
        sig[static_cast<size_t>(i)] = noise + tone;
    }
    return sig;
}

}  // namespace

TEST_CASE("128 Simultaneous Channels: Mixer, Patchbay, Direct Outs & 128-bit Mix-Minus (0 RT allocs)",
          "[128ch][mixer][rt]") {
    REQUIRE(daw::audio::kMaxHwChannels == 128);
    REQUIRE(daw::audio::kMaxMixerInputs == 128);

    constexpr int kN = 128;
    daw::audio::BroadcastMixerGraph mixer;
    mixer.prepare(48000.0, kN);
    mixer.setActiveInputCount(128);
    REQUIRE(mixer.activeInputCount() == 128);

    daw::audio::IoPatchbay patchbay;
    // Patch all 128 hardware inputs 1:1 into Mixer Channels 0..127!
    patchbay.autoPatchDiagonalInputs(0, 128, daw::audio::InputSourceType::Hardware, 0, false);

    // Route Master -> HW Out 0/1, MixMinus1 -> HW Out 2/3, Direct Ch 128 -> HW Out 127
    patchbay.routeStereoBusToHardware(daw::audio::OutputBusSource::MasterPgm, 0, 1);
    patchbay.routeStereoBusToHardware(daw::audio::OutputBusSource::MixMinus1, 2, 3);
    patchbay.setHardwareOutputRoute(127, {daw::audio::makeDirectInputSource(127), 0, true});
    const auto& snap = patchbay.acquireSnapshotRT();

    // Exclude Ch 0 (word 0) and Ch 127 (word 1) from Mix-Minus 1 using 128-bit mask!
    mixer.mixMinusParams(0).setExcluded(0, true);
    mixer.mixMinusParams(0).setExcluded(127, true);
    REQUIRE(mixer.mixMinusParams(0).isExcluded(0));
    REQUIRE(mixer.mixMinusParams(0).isExcluded(127));
    REQUIRE(!mixer.mixMinusParams(0).isExcluded(64));

    // Feed small constant signals on Ch 0 (0.10), Ch 64 (0.20), Ch 127 (0.30); rest 0.0
    std::array<std::vector<float>, 128> hwIn;
    std::array<const float*, 128> hwInPtrs{};
    std::array<std::vector<float>, 128> hwOut;
    std::array<float*, 128> hwOutPtrs{};
    for (int ch = 0; ch < 128; ++ch) {
        float val = 0.0f;
        if (ch == 0) val = 0.10f;
        else if (ch == 64) val = 0.20f;
        else if (ch == 127) val = 0.30f;
        hwIn[static_cast<size_t>(ch)].assign(kN, val);
        hwInPtrs[static_cast<size_t>(ch)] = hwIn[static_cast<size_t>(ch)].data();
        hwOut[static_cast<size_t>(ch)].assign(kN, 0.0f);
        hwOutPtrs[static_cast<size_t>(ch)] = hwOut[static_cast<size_t>(ch)].data();
    }

    const uint64_t allocsBefore = daw::core::RtAllocTracker::count();
    for (int b = 0; b < 12; ++b) {
        daw::core::ScopedRtThreadMarker rt;
        mixer.processRT(hwInPtrs.data(), 128, nullptr, 0, nullptr, false,
                        hwOutPtrs.data(), 128, nullptr, 0, kN, snap);
    }
    REQUIRE(daw::core::RtAllocTracker::count() == allocsBefore);

    // Master PGM = 0.10 + 0.20 + 0.30 = 0.60
    REQUIRE(hwOut[0].back() == Catch::Approx(0.60f).margin(0.01f));
    // Direct Ch 128 -> HW Out 127 = 0.30
    REQUIRE(hwOut[127].back() == Catch::Approx(0.30f).margin(0.01f));
    // Mix-Minus 1 excludes Ch 0 (0.10) & Ch 127 (0.30) -> ONLY Ch 64 (0.20) remains!
    REQUIRE(hwOut[2].back() == Catch::Approx(0.20f).margin(0.01f));
}

TEST_CASE("ChannelAutoAligner: Exact Multi-Channel Time & Polarity Auto-Sync across 128 Ch (0 RT allocs)",
          "[autosync][align][rt]") {
    constexpr int kBlock = 128;
    constexpr int kCaptureNeeded = daw::dsp::ChannelAutoAligner::kCaptureFrames;
    constexpr int kTotalSim = kCaptureNeeded + 2048;

    daw::audio::BroadcastMixerGraph mixer;
    mixer.prepare(48000.0, kBlock);
    mixer.setActiveInputCount(128);

    daw::audio::IoPatchbay patchbay;
    patchbay.autoPatchDiagonalInputs(0, 128, daw::audio::InputSourceType::Hardware, 0, false);
    patchbay.setHardwareOutputRoute(0, {daw::audio::makeDirectInputSource(0), 0, true});
    patchbay.setHardwareOutputRoute(1, {daw::audio::makeDirectInputSource(1), 0, true});
    patchbay.setHardwareOutputRoute(2, {daw::audio::makeDirectInputSource(2), 0, true});
    patchbay.setHardwareOutputRoute(3, {daw::audio::makeDirectInputSource(127), 0, true});
    const auto& snap = patchbay.acquireSnapshotRT();

    // Base rich broadband signal + delayed/inverted channel variants:
    //   Ch 0   (Ref):  lag =   0 smp, polarity = +1
    //   Ch 1:          lag = +37 smp, polarity = +1
    //   Ch 2:          lag = +120 smp, polarity = -1 (inverted phase!)
    //   Ch 127 (128th):lag = +15 smp, polarity = +1
    const auto baseSig = makeRichSignal(kTotalSim + 256);

    std::array<std::vector<float>, 128> hwIn;
    std::array<const float*, 128> hwInPtrs{};
    std::array<std::vector<float>, 4> hwOut;
    std::array<float*, 4> hwOutPtrs{};
    for (int ch = 0; ch < 128; ++ch) {
        hwIn[static_cast<size_t>(ch)].assign(kBlock, 0.0f);
        hwInPtrs[static_cast<size_t>(ch)] = hwIn[static_cast<size_t>(ch)].data();
    }
    for (int o = 0; o < 4; ++o) {
        hwOut[static_cast<size_t>(o)].assign(kBlock, 0.0f);
        hwOutPtrs[static_cast<size_t>(o)] = hwOut[static_cast<size_t>(o)].data();
    }

    auto fillBlock = [&](int samplePos) {
        for (int i = 0; i < kBlock; ++i) {
            const int t = samplePos + i + 200;  // Safe offset > max lag
            hwIn[0][static_cast<size_t>(i)]   =  baseSig[static_cast<size_t>(t)];
            hwIn[1][static_cast<size_t>(i)]   =  baseSig[static_cast<size_t>(t - 37)];
            hwIn[2][static_cast<size_t>(i)]   = -baseSig[static_cast<size_t>(t - 120)];
            hwIn[127][static_cast<size_t>(i)] =  baseSig[static_cast<size_t>(t - 15)];
        }
    };

    // Start capture for Reference Ch 0 and Targets {1, 2, 127}
    REQUIRE(mixer.autoAligner().beginCapture(0, {1, 2, 127}, 1200));

    const uint64_t allocsBefore = daw::core::RtAllocTracker::count();
    int cursor = 0;
    while (mixer.autoAligner().state() == daw::dsp::ChannelAutoAligner::CaptureState::Capturing) {
        fillBlock(cursor);
        cursor += kBlock;
        daw::core::ScopedRtThreadMarker rt;
        mixer.processRT(hwInPtrs.data(), 128, nullptr, 0, nullptr, false,
                        hwOutPtrs.data(), 4, nullptr, 0, kBlock, snap);
    }
    REQUIRE(daw::core::RtAllocTracker::count() == allocsBefore);
    REQUIRE(mixer.autoAligner().state() == daw::dsp::ChannelAutoAligner::CaptureState::Ready);

    std::vector<daw::dsp::ChannelAlignMeasurement> results;
    std::string summary;
    REQUIRE(mixer.autoAligner().analyze(true, results, &summary));
    REQUIRE(results.size() == 4);

    // Verify exact detected lags, polarity inversion, and causal non-negative compensation delays!
    REQUIRE(results[0].channel == 0);
    REQUIRE(results[0].appliedDelaySamples == 120);  // Group max lag = 120

    REQUIRE(results[1].channel == 1);
    REQUIRE(results[1].synced == true);
    REQUIRE(results[1].measuredLagSamples == 37);
    REQUIRE(results[1].appliedDelaySamples == 83);   // 120 - 37 = 83
    REQUIRE(results[1].polarityInverted == false);
    REQUIRE(results[1].correlation > 0.98f);

    REQUIRE(results[2].channel == 2);
    REQUIRE(results[2].synced == true);
    REQUIRE(results[2].measuredLagSamples == 120);
    REQUIRE(results[2].appliedDelaySamples == 0);    // Latest channel -> 0 extra delay
    REQUIRE(results[2].polarityInverted == true);    // Caught inverted polarity!
    REQUIRE(results[2].correlation > 0.98f);

    REQUIRE(results[3].channel == 127);
    REQUIRE(results[3].synced == true);
    REQUIRE(results[3].measuredLagSamples == 15);
    REQUIRE(results[3].appliedDelaySamples == 105);  // 120 - 15 = 105
    REQUIRE(results[3].polarityInverted == false);
    REQUIRE(results[3].correlation > 0.98f);

    // Apply calculated alignment delays & polarity fix, run settling blocks (~64 ms for 5 ms polarity smoother to converge),
    // and verify sample-exact phase alignment!
    mixer.applyAutoAlignResults(results, true);
    for (int b = 0; b < 24; ++b) {
        fillBlock(cursor);
        cursor += kBlock;
        daw::core::ScopedRtThreadMarker rt;
        mixer.processRT(hwInPtrs.data(), 128, nullptr, 0, nullptr, false,
                        hwOutPtrs.data(), 4, nullptr, 0, kBlock, snap);
    }
    REQUIRE(daw::core::RtAllocTracker::count() == allocsBefore);

    // All 4 direct outputs should now match sample-for-sample and in-phase!
    for (int i = 0; i < kBlock; ++i) {
        REQUIRE(hwOut[1][static_cast<size_t>(i)] == Catch::Approx(hwOut[0][static_cast<size_t>(i)]).margin(1e-4f));
        REQUIRE(hwOut[2][static_cast<size_t>(i)] == Catch::Approx(hwOut[0][static_cast<size_t>(i)]).margin(1e-4f));
        REQUIRE(hwOut[3][static_cast<size_t>(i)] == Catch::Approx(hwOut[0][static_cast<size_t>(i)]).margin(1e-4f));
    }
}

TEST_CASE("CrossLinkEngine Fractional Clock-Drift Auto-Sync ASRC (0 RT allocs)",
          "[autosync][crosslink][asrc][rt]") {
    daw::clink::CrossLinkEngine cl;
    cl.prepare(48000.0, 128);
    cl.setDriftAutoSyncEnabled(true);

    daw::core::PlanarSpscRingBuffer testRing;
    testRing.prepare(2, 8192);

    // Pre-fill ring to target (512 frames)
    constexpr uint32_t kTarget = 512;
    std::vector<float> preL(kTarget, 0.0f), preR(kTarget, 0.0f);
    for (uint32_t i = 0; i < kTarget; ++i) {
        preL[i] = std::sin(0.05f * static_cast<float>(i));
        preR[i] = preL[i];
    }
    const float* prePtrs[2] = {preL.data(), preR.data()};
    testRing.writePlanar(prePtrs, 2, kTarget);

    // Simulate a remote transmitter running +500 ppm faster (128.064 frames produced per 128 frames consumed)
    std::vector<float> inL(132, 0.0f), inR(132, 0.0f);
    std::vector<float> outL(128, 0.0f), outR(128, 0.0f);
    float* outPtrs[2] = {outL.data(), outR.data()};
    const float* inPtrs[2] = {inL.data(), inR.data()};

    double producerAccum = 0.0;
    uint64_t sampleIndex = kTarget;

    const uint64_t allocsBefore = daw::core::RtAllocTracker::count();
    for (int blk = 0; blk < 400; ++blk) {
        producerAccum += 128.0 * 1.0005;  // +500 ppm faster source clock
        const uint32_t produceNow = static_cast<uint32_t>(std::floor(producerAccum));
        producerAccum -= static_cast<double>(produceNow);

        for (uint32_t i = 0; i < produceNow; ++i) {
            const float s = std::sin(0.05f * static_cast<float>(sampleIndex++));
            inL[i] = s;
            inR[i] = s;
        }
        testRing.writePlanar(inPtrs, 2, produceNow);

        daw::core::ScopedRtThreadMarker rt;
        cl.readRingWithDriftSyncRT(testRing, outPtrs, 2, 128, kTarget);
    }
    REQUIRE(daw::core::RtAllocTracker::count() == allocsBefore);

    // ASRC must track the +500 ppm positive drift with ZERO underruns and ZERO overruns!
    REQUIRE(testRing.underruns() == 0);
    REQUIRE(testRing.overruns() == 0);
    REQUIRE(cl.driftSyncRatio() > 1.0001);
    REQUIRE(testRing.availableToRead() < 1200u);
}

TEST_CASE("128-Channel Scene Recall Safe, Device Auto-Sync & ProjectSession Round-Trip",
          "[128ch][autosync][project]") {
    daw::audio::AudioEngine engine;
    daw::project::SceneManager scenes;

    engine.mixer().setActiveInputCount(128);
    engine.mixer().setInputName(127, "StageBox_Ch128");
    engine.mixer().inputParams(127).faderDb.store(-2.5f);
    engine.mixer().inputParams(127).alignDelaySamples.store(240);
    engine.mixer().mixMinusParams(1).setExcluded(127, true);
    engine.crossLink().setDriftAutoSyncEnabled(false);

    // Capture scene and protect Ch 128 via Recall Safe
    scenes.captureScene("Full128", engine.mixer());
    daw::project::SceneRecallSafe safe;
    safe.inputSafe[127] = true;
    scenes.setRecallSafe(safe);

    // Mutate Ch 128 & verify Recall Safe protects it
    engine.mixer().inputParams(127).faderDb.store(-12.0f);
    REQUIRE(scenes.recallScene(0, engine.mixer(), nullptr));
    REQUIRE(engine.mixer().inputParams(127).faderDb.load() == Catch::Approx(-12.0f));

    // Full JSON round-trip with 128-channel state & alignment delay
    const auto json = daw::project::ProjectSession::serialize(engine, scenes);

    engine.mixer().setActiveInputCount(16);
    engine.mixer().inputParams(127).alignDelaySamples.store(0);
    engine.mixer().mixMinusParams(1).excludeMask.clear();
    engine.crossLink().setDriftAutoSyncEnabled(true);
    scenes.clear();

    REQUIRE(daw::project::ProjectSession::deserialize(json, engine, scenes));
    REQUIRE(engine.mixer().activeInputCount() == 128);
    REQUIRE(engine.mixer().inputName(127) == "StageBox_Ch128");
    REQUIRE(engine.mixer().inputParams(127).alignDelaySamples.load() == 240);
    REQUIRE(engine.mixer().mixMinusParams(1).isExcluded(127) == true);
    REQUIRE(engine.crossLink().isDriftAutoSyncEnabled() == false);
    REQUIRE(scenes.recallSafe().inputSafe[127] == true);

    // Device Auto-Sync smoke check (works cleanly even in headless test environment)
    const auto rep = engine.syncIoWithDevices(true, true, true, false);
    REQUIRE(rep.mixerChannelsSet >= 16);
    REQUIRE(!rep.summary.empty());
}
