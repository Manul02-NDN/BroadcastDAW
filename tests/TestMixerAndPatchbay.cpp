#include <array>
#include <cmath>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "audio/io/IoPatchbay.h"
#include "audio/io/SignalGenerator.h"
#include "audio/mixer/BroadcastMixerGraph.h"
#include "core/RtAudioSafety.h"

namespace {

float rmsOf(const std::vector<float>& v) {
    double sum = 0.0;
    for (float s : v) sum += static_cast<double>(s) * static_cast<double>(s);
    return static_cast<float>(std::sqrt(sum / static_cast<double>(std::max<size_t>(1, v.size()))));
}

}  // namespace

TEST_CASE("Broadcast PFL/AFL Solo never interrupts Master PGM", "[mixer][broadcast]") {
    daw::audio::IoPatchbay patchbay;
    daw::audio::BroadcastMixerGraph mixer;
    mixer.prepare(48000.0, 512);

    // Ch 0 = HW In 0 (muted fader -96 dB, SOLO ON)
    // Ch 1 = HW In 1 (unity 0 dB, NOT soloed)
    patchbay.setMixerInputPatch(0, {daw::audio::InputSourceType::Hardware, 0, -1, false});
    patchbay.setMixerInputPatch(1, {daw::audio::InputSourceType::Hardware, 1, -1, false});

    // 1-to-Many outputs:
    //   HW 0-1 = Master PGM, HW 2-3 = Monitor Cue
    //   CL TX 0-1 = Master PGM, CL TX 4 = Direct Ch 1
    patchbay.routeStereoBusToHardware(daw::audio::OutputBusSource::MasterPgm, 0, 1);
    patchbay.routeStereoBusToHardware(daw::audio::OutputBusSource::MonitorCue, 2, 3);
    patchbay.routeStereoBusToCrossLinkTx(daw::audio::OutputBusSource::MasterPgm, 0, 1);
    patchbay.setCrossLinkTxRoute(4, {daw::audio::makeDirectInputSource(1), 0, true});

    mixer.inputParams(0).faderDb.store(-96.0f);
    mixer.inputParams(0).solo.store(true);
    mixer.inputParams(1).faderDb.store(0.0f);
    mixer.inputParams(1).solo.store(false);
    mixer.monitorParams().soloMode.store(static_cast<int>(daw::audio::SoloMode::PFL));

    constexpr int kN = 512;
    std::vector<float> in0(kN, 0.25f);  // DC 0.25 on Ch 0
    std::vector<float> in1(kN, 0.50f);  // DC 0.50 on Ch 1
    const float* hwIn[2] = {in0.data(), in1.data()};

    std::array<std::vector<float>, 4> hwOutBuf;
    std::array<float*, 4> hwOutPtr{};
    for (int i = 0; i < 4; ++i) {
        hwOutBuf[static_cast<size_t>(i)].assign(kN, 0.0f);
        hwOutPtr[static_cast<size_t>(i)] = hwOutBuf[static_cast<size_t>(i)].data();
    }

    std::array<std::vector<float>, 8> clTxBuf;
    std::array<float*, 8> clTxPtr{};
    for (int i = 0; i < 8; ++i) {
        clTxBuf[static_cast<size_t>(i)].assign(kN, 0.0f);
        clTxPtr[static_cast<size_t>(i)] = clTxBuf[static_cast<size_t>(i)].data();
    }

    const auto& snap = patchbay.acquireSnapshotRT();

    // Warm smoothers & assert ZERO RT allocations inside processRT
    daw::core::RtAllocTracker::reset();
    {
        daw::core::ScopedRtThreadMarker rt;
        for (int b = 0; b < 8; ++b) {
            mixer.processRT(hwIn, 2, nullptr, 0, nullptr, false,
                            hwOutPtr.data(), 4, clTxPtr.data(), 8, kN, snap);
        }
    }
    REQUIRE(daw::core::RtAllocTracker::count() == 0);
    REQUIRE(mixer.isAnySoloActive());

    // Master PGM (HW 0-1 AND CL TX 0-1) MUST contain Ch 1 (0.50), completely unaffected by Ch 0 PFL Solo!
    REQUIRE(hwOutBuf[0].back() == Catch::Approx(0.50f).margin(0.02f));
    REQUIRE(hwOutBuf[1].back() == Catch::Approx(0.50f).margin(0.02f));
    REQUIRE(clTxBuf[0].back() == Catch::Approx(0.50f).margin(0.02f));
    REQUIRE(clTxBuf[1].back() == Catch::Approx(0.50f).margin(0.02f));
    REQUIRE(clTxBuf[4].back() == Catch::Approx(0.50f).margin(0.02f));

    // Monitor/Cue (HW 2-3) in PFL mode MUST hear Ch 0 pre-fader (0.25) even though Ch 0 fader is -96 dB!
    REQUIRE(hwOutBuf[2].back() == Catch::Approx(0.25f).margin(0.02f));
    REQUIRE(hwOutBuf[3].back() == Catch::Approx(0.25f).margin(0.02f));

    // Switch Monitor to AFL: Ch 0 fader is -96 dB -> Monitor becomes silent while PGM stays 0.50!
    mixer.monitorParams().soloMode.store(static_cast<int>(daw::audio::SoloMode::AFL));
    for (int b = 0; b < 4; ++b) {
        mixer.processRT(hwIn, 2, nullptr, 0, nullptr, false,
                        hwOutPtr.data(), 4, clTxPtr.data(), 8, kN, snap);
    }
    REQUIRE(hwOutBuf[0].back() == Catch::Approx(0.50f).margin(0.02f));
    REQUIRE(std::fabs(hwOutBuf[2].back()) < 0.001f);
}

TEST_CASE("Phase invert cancels identical channel sum and Subgroup routing works", "[mixer][dsp]") {
    daw::audio::IoPatchbay patchbay;
    daw::audio::BroadcastMixerGraph mixer;
    mixer.prepare(48000.0, 256);

    patchbay.setMixerInputPatch(0, {daw::audio::InputSourceType::TestGenerator, 0, -1, false});
    patchbay.setMixerInputPatch(1, {daw::audio::InputSourceType::TestGenerator, 0, -1, false});
    patchbay.routeStereoBusToHardware(daw::audio::OutputBusSource::Subgroup1, 0, 1);

    // Route both inputs ONLY to Subgroup 1, invert phase on Ch 1
    mixer.inputParams(0).routeToMaster.store(false);
    mixer.inputParams(1).routeToMaster.store(false);
    mixer.inputParams(0).subgroupMask.store(1u << 0);
    mixer.inputParams(1).subgroupMask.store(1u << 0);
    mixer.inputParams(1).phaseInvert.store(true);

    daw::audio::SignalGenerator gen;
    gen.prepare(48000.0);
    gen.setType(daw::audio::TestSignalType::Sine1kHz);
    gen.setLevelDb(-12.0f);

    constexpr int kN = 256;
    std::vector<float> tone(kN), outL(kN), outR(kN);
    float* hwOut[2] = {outL.data(), outR.data()};
    const auto& snap = patchbay.acquireSnapshotRT();

    for (int b = 0; b < 10; ++b) {
        gen.generate(tone.data(), kN);
        mixer.processRT(nullptr, 0, nullptr, 0, tone.data(), false,
                        hwOut, 2, nullptr, 0, kN, snap);
    }

    // Identical signals with opposite polarity cancel completely
    REQUIRE(rmsOf(outL) < 1e-4f);
    REQUIRE(rmsOf(outR) < 1e-4f);
}

TEST_CASE("IoPatchbay JSON profile serialization round-trips accurately", "[io][profile]") {
    daw::audio::IoPatchbay src;
    src.setMixerInputPatch(3, {daw::audio::InputSourceType::CrossLinkRx, 10, 11, true});
    src.setCrossLinkTxRoute(6, {daw::audio::OutputBusSource::Subgroup3, 1, true});
    src.setHardwareInputAlias(0, "Host Mic SM7B");
    src.setHardwareInputEnabled(5, false);

    const auto json = src.toJson();

    daw::audio::IoPatchbay dst;
    REQUIRE(dst.fromJson(json));

    const auto in3 = dst.getMixerInputPatch(3);
    REQUIRE(in3.sourceType == daw::audio::InputSourceType::CrossLinkRx);
    REQUIRE(in3.stereo == true);
    REQUIRE(in3.leftChannel == 10);
    REQUIRE(in3.rightChannel == 11);

    const auto tx6 = dst.getCrossLinkTxRoute(6);
    REQUIRE(tx6.bus == daw::audio::OutputBusSource::Subgroup3);
    REQUIRE(tx6.leg == 1);
    REQUIRE(tx6.enabled == true);

    REQUIRE(dst.hardwareInputAlias(0) == "Host Mic SM7B");
    REQUIRE(dst.isHardwareInputEnabled(5) == false);
}
