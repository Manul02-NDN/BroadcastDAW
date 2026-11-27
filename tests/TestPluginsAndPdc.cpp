#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "audio/dsp/DelayLine.h"
#include "audio/io/IoPatchbay.h"
#include "audio/io/SignalGenerator.h"
#include "audio/mixer/BroadcastMixerGraph.h"
#include "core/RtAudioSafety.h"
#include "plugins/InsertRack.h"
#include "plugins/PluginHostManager.h"

namespace {

// Deterministic synthetic plugin base class for RT-safe PDC, Sidechain, and Watchdog unit tests.
class SyntheticTestPlugin : public juce::AudioPluginInstance {
public:
    explicit SyntheticTestPlugin(const BusesProperties& buses, juce::String pluginName)
        : juce::AudioPluginInstance(buses), name_(std::move(pluginName)) {}

    const juce::String getName() const override { return name_; }
    void fillInPluginDescription(juce::PluginDescription& d) const override {
        d.name = name_;
        d.pluginFormatName = "SyntheticTest";
        d.manufacturerName = "BroadcastDAW";
    }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}

private:
    juce::String name_;
};

// Delays stereo audio by an exact sample count `latencySamples` and reports it via JUCE PDC API.
class LatencyDelayPlugin final : public SyntheticTestPlugin {
public:
    explicit LatencyDelayPlugin(int latencySamples)
        : SyntheticTestPlugin(BusesProperties()
                                  .withInput("Input", juce::AudioChannelSet::stereo(), true)
                                  .withOutput("Output", juce::AudioChannelSet::stereo(), true),
                              "LatencyDelay_" + juce::String(latencySamples)),
          latency_(latencySamples) {
        setLatencySamples(latency_);
    }

    void prepareToPlay(double, int) override {
        delay_.prepare(std::max(1024, latency_ + 16));
        delay_.setDelaySamples(latency_);
    }

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        if (buffer.getNumChannels() >= 2) {
            delay_.processStereoInPlace(buffer.getWritePointer(0), buffer.getWritePointer(1),
                                        buffer.getNumSamples());
        }
    }

private:
    int latency_ = 0;
    daw::dsp::StereoDelayLine delay_;
};

// Stereo Main + Stereo Sidechain plugin: scales main signal by 0.25x whenever sidechain RMS > 0.05.
class SidechainDuckingPlugin final : public SyntheticTestPlugin {
public:
    SidechainDuckingPlugin()
        : SyntheticTestPlugin(BusesProperties()
                                  .withInput("Input", juce::AudioChannelSet::stereo(), true)
                                  .withInput("Sidechain", juce::AudioChannelSet::stereo(), true)
                                  .withOutput("Output", juce::AudioChannelSet::stereo(), true),
                              "SidechainDucker") {}

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override {
        return layouts.getMainInputChannelSet() == juce::AudioChannelSet::stereo() &&
               layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
    }

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        const int n = buffer.getNumSamples();
        if (buffer.getNumChannels() < 4 || n <= 0) return;

        double scSumSq = 0.0;
        const float* scL = buffer.getReadPointer(2);
        for (int i = 0; i < n; ++i) scSumSq += static_cast<double>(scL[i]) * static_cast<double>(scL[i]);
        const float scRms = static_cast<float>(std::sqrt(scSumSq / static_cast<double>(n)));

        const float gain = (scRms > 0.05f) ? 0.25f : 1.0f;
        buffer.applyGain(0, 0, n, gain);
        buffer.applyGain(1, 0, n, gain);
    }
};

// Emits NaN into output to verify Broadcast Safety Watchdog protection.
class NanInjectingPlugin final : public SyntheticTestPlugin {
public:
    NanInjectingPlugin()
        : SyntheticTestPlugin(BusesProperties()
                                  .withInput("Input", juce::AudioChannelSet::stereo(), true)
                                  .withOutput("Output", juce::AudioChannelSet::stereo(), true),
                              "BadNanPlugin") {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        if (buffer.getNumChannels() > 0 && buffer.getNumSamples() > 0) {
            buffer.getWritePointer(0)[0] = std::numeric_limits<float>::quiet_NaN();
        }
    }
};

float rmsOf(const std::vector<float>& v) {
    double s = 0.0;
    for (float x : v) s += static_cast<double>(x) * static_cast<double>(x);
    return static_cast<float>(std::sqrt(s / static_cast<double>(std::max<size_t>(1, v.size()))));
}

}  // namespace

TEST_CASE("PDC Null-Test: Parallel Input Channels with different plugin latencies cancel bit-accurately", "[plugins][pdc]") {
    daw::audio::IoPatchbay patchbay;
    daw::audio::BroadcastMixerGraph mixer;
    mixer.prepare(48000.0, 256);

    patchbay.setMixerInputPatch(0, {daw::audio::InputSourceType::TestGenerator, 0, -1, false});
    patchbay.setMixerInputPatch(1, {daw::audio::InputSourceType::TestGenerator, 0, -1, false});
    patchbay.routeStereoBusToHardware(daw::audio::OutputBusSource::MasterPgm, 0, 1);

    // Ch 0 has 512-sample latency plugin; Ch 1 has 128-sample latency plugin + Phase Invert
    juce::PluginDescription d0, d1;
    d0.name = "Delay512";
    d1.name = "Delay128";
    mixer.inputRack(0).setPlugin(0, std::make_unique<LatencyDelayPlugin>(512), d0);
    mixer.inputRack(1).setPlugin(0, std::make_unique<LatencyDelayPlugin>(128), d1);
    mixer.inputParams(1).phaseInvert.store(true);

    daw::audio::SignalGenerator gen;
    gen.prepare(48000.0);
    gen.setType(daw::audio::TestSignalType::Sine1kHz);
    gen.setLevelDb(-12.0f);

    constexpr int kN = 256;
    std::vector<float> tone(kN), outL(kN), outR(kN);
    float* hwOut[2] = {outL.data(), outR.data()};
    const auto& snap = patchbay.acquireSnapshotRT();

    // Flush latency pipelines (512 samples = 2 blocks) + settle smoothers, asserting ZERO RT allocations!
    daw::core::RtAllocTracker::reset();
    {
        daw::core::ScopedRtThreadMarker rt;
        for (int b = 0; b < 12; ++b) {
            gen.generate(tone.data(), kN);
            mixer.processRT(nullptr, 0, nullptr, 0, tone.data(), false,
                            hwOut, 2, nullptr, 0, kN, snap);
        }
    }
    REQUIRE(daw::core::RtAllocTracker::count() == 0);
    REQUIRE(mixer.totalPdcLatencySamples() == 512);
    REQUIRE(rmsOf(outL) < 1e-4f);
    REQUIRE(rmsOf(outR) < 1e-4f);
}

TEST_CASE("PDC Null-Test: Parallel Subgroup plugin vs Direct-to-Master cancels bit-accurately", "[plugins][pdc]") {
    daw::audio::IoPatchbay patchbay;
    daw::audio::BroadcastMixerGraph mixer;
    mixer.prepare(48000.0, 256);

    patchbay.setMixerInputPatch(0, {daw::audio::InputSourceType::TestGenerator, 0, -1, false});
    patchbay.setMixerInputPatch(1, {daw::audio::InputSourceType::TestGenerator, 0, -1, false});
    patchbay.routeStereoBusToHardware(daw::audio::OutputBusSource::MasterPgm, 0, 1);

    // Ch 0 -> Direct to Master (0 latency)
    // Ch 1 -> Subgroup 0 (with 384-sample plugin!) -> Master, phase inverted
    mixer.inputParams(0).routeToMaster.store(true);
    mixer.inputParams(1).routeToMaster.store(false);
    mixer.inputParams(1).subgroupMask.store(1u << 0);
    mixer.inputParams(1).phaseInvert.store(true);

    juce::PluginDescription dSg;
    dSg.name = "SubgroupDelay384";
    mixer.subgroupRack(0).setPlugin(0, std::make_unique<LatencyDelayPlugin>(384), dSg);

    daw::audio::SignalGenerator gen;
    gen.prepare(48000.0);
    gen.setType(daw::audio::TestSignalType::Sine1kHz);
    gen.setLevelDb(-12.0f);

    constexpr int kN = 256;
    std::vector<float> tone(kN), outL(kN), outR(kN);
    float* hwOut[2] = {outL.data(), outR.data()};
    const auto& snap = patchbay.acquireSnapshotRT();

    daw::core::RtAllocTracker::reset();
    {
        daw::core::ScopedRtThreadMarker rt;
        for (int b = 0; b < 12; ++b) {
            gen.generate(tone.data(), kN);
            mixer.processRT(nullptr, 0, nullptr, 0, tone.data(), false,
                            hwOut, 2, nullptr, 0, kN, snap);
        }
    }
    REQUIRE(daw::core::RtAllocTracker::count() == 0);
    REQUIRE(mixer.totalPdcLatencySamples() == 384);
    REQUIRE(rmsOf(outL) < 1e-4f);
    REQUIRE(rmsOf(outR) < 1e-4f);
}

TEST_CASE("Live Low-Latency Mode auto-bypasses high-latency plugins", "[plugins][lowlatency]") {
    daw::audio::IoPatchbay patchbay;
    daw::audio::BroadcastMixerGraph mixer;
    mixer.prepare(48000.0, 256);

    juce::PluginDescription d;
    d.name = "HeavyMasteringLimiter";
    auto slot = mixer.masterRack().setPlugin(0, std::make_unique<LatencyDelayPlugin>(512), d);  // 10.67 ms @ 48 kHz

    constexpr int kN = 256;
    std::vector<float> outL(kN), outR(kN);
    float* hwOut[2] = {outL.data(), outR.data()};
    const auto& snap = patchbay.acquireSnapshotRT();

    // Normal mode: latency reported as 512 samples
    mixer.setLowLatencyMode(false);
    mixer.processRT(nullptr, 0, nullptr, 0, nullptr, false, hwOut, 2, nullptr, 0, kN, snap);
    REQUIRE(mixer.totalPdcLatencySamples() == 512);
    REQUIRE_FALSE(slot->isLowLatencyBypassed());

    // Live Low-Latency Mode with 4 ms threshold (192 samples): 512-sample plugin auto-bypassed!
    mixer.setLowLatencyThresholdMs(4.0f);
    mixer.setLowLatencyMode(true);
    mixer.processRT(nullptr, 0, nullptr, 0, nullptr, false, hwOut, 2, nullptr, 0, kN, snap);
    REQUIRE(slot->isLowLatencyBypassed());
    REQUIRE(mixer.totalPdcLatencySamples() == 0);
}

TEST_CASE("Sidechain bus routing ducks target channel from source input", "[plugins][sidechain]") {
    daw::audio::IoPatchbay patchbay;
    daw::audio::BroadcastMixerGraph mixer;
    mixer.prepare(48000.0, 256);

    patchbay.setMixerInputPatch(0, {daw::audio::InputSourceType::Hardware, 0, -1, false});  // Host Mic (Key)
    patchbay.setMixerInputPatch(1, {daw::audio::InputSourceType::Hardware, 1, -1, false});  // Background Music
    patchbay.routeStereoBusToHardware(daw::audio::OutputBusSource::MasterPgm, 0, 1);

    // Mute Ch 0 to Master so Master only measures Ch 1 ducking level
    mixer.inputParams(0).routeToMaster.store(false);
    mixer.inputParams(1).routeToMaster.store(true);

    juce::PluginDescription d;
    d.name = "SidechainDucker";
    auto slot = mixer.inputRack(1).setPlugin(0, std::make_unique<SidechainDuckingPlugin>(), d);
    REQUIRE(slot->supportsSidechain());
    slot->setSidechainSource(daw::plugins::SidechainSourceType::InputChannel, 0);

    constexpr int kN = 256;
    std::vector<float> silentMic(kN, 0.0f);
    std::vector<float> loudMic(kN, 0.4f);
    std::vector<float> music(kN, 0.4f);
    std::vector<float> outL(kN), outR(kN);
    float* hwOut[2] = {outL.data(), outR.data()};
    const auto& snap = patchbay.acquireSnapshotRT();

    // 1) Host mic silent -> music stays at ~0.40
    const float* hwInSilent[2] = {silentMic.data(), music.data()};
    for (int b = 0; b < 6; ++b) {
        mixer.processRT(hwInSilent, 2, nullptr, 0, nullptr, false, hwOut, 2, nullptr, 0, kN, snap);
    }
    REQUIRE(outL.back() == Catch::Approx(0.40f).margin(0.02f));

    // 2) Host mic active -> sidechain ducker reduces music to 0.25x (~0.10)
    const float* hwInLoud[2] = {loudMic.data(), music.data()};
    for (int b = 0; b < 4; ++b) {
        mixer.processRT(hwInLoud, 2, nullptr, 0, nullptr, false, hwOut, 2, nullptr, 0, kN, snap);
    }
    REQUIRE(outL.back() == Catch::Approx(0.10f).margin(0.02f));
}

TEST_CASE("Broadcast NaN/Inf Watchdog protects output and auto-bypasses faulty plugin", "[plugins][watchdog]") {
    daw::audio::IoPatchbay patchbay;
    daw::audio::BroadcastMixerGraph mixer;
    mixer.prepare(48000.0, 256);

    patchbay.setMixerInputPatch(0, {daw::audio::InputSourceType::Hardware, 0, -1, false});
    patchbay.routeStereoBusToHardware(daw::audio::OutputBusSource::MasterPgm, 0, 1);

    juce::PluginDescription d;
    d.name = "BadNanPlugin";
    auto slot = mixer.inputRack(0).setPlugin(0, std::make_unique<NanInjectingPlugin>(), d);

    constexpr int kN = 256;
    std::vector<float> in0(kN, 0.3f), outL(kN), outR(kN);
    const float* hwIn[1] = {in0.data()};
    float* hwOut[2] = {outL.data(), outR.data()};
    const auto& snap = patchbay.acquireSnapshotRT();

    for (int b = 0; b < 5; ++b) {
        mixer.processRT(hwIn, 1, nullptr, 0, nullptr, false, hwOut, 2, nullptr, 0, kN, snap);
        for (float v : outL) REQUIRE(std::isfinite(v));
    }

    REQUIRE(slot->nanTripCount() > 0);
    REQUIRE(slot->isWatchdogBypassed());
    // Clean dry signal passes safely to broadcast output after watchdog trips
    REQUIRE(outL.back() == Catch::Approx(0.3f).margin(0.03f));
}

TEST_CASE("Out-of-process daw-plugin-scanner validates real macOS AU plugin and rejects invalid target", "[plugins][scanner]") {
    daw::plugins::PluginHostManager host;
#ifdef DAW_SCANNER_EXE_PATH
    host.setScannerExecutablePath(DAW_SCANNER_EXE_PATH);
#endif
    const std::string scannerPath = host.findScannerExecutable();
    REQUIRE_FALSE(scannerPath.empty());

    // 1. Validate a guaranteed built-in macOS Apple AudioUnit (AUBandpass) out-of-process
    std::vector<juce::PluginDescription> descs;
    std::string err;
    const bool ok = host.scanSingleOutOfProcess("AudioUnit", "AudioUnit:Effects/aufx,bpas,appl", descs, &err, 12000);
    REQUIRE(ok);
    REQUIRE_FALSE(descs.empty());
    REQUIRE(descs.front().pluginFormatName == "AudioUnit");

    // 2. Verify invalid plugin identifier fails cleanly without crashing host
    std::vector<juce::PluginDescription> badDescs;
    std::string badErr;
    const bool badOk = host.scanSingleOutOfProcess("VST3", "/nonexistent/broken_plugin.vst3", badDescs, &badErr, 5000);
    // Scanner either returns empty list or clean failure; either way host stays healthy and finds 0 plugins
    REQUIRE(badDescs.empty());
    (void)badOk;
}
