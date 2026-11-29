#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <juce_audio_formats/juce_audio_formats.h>

#include "audio/io/IoPatchbay.h"
#include "audio/mixer/BroadcastMixerGraph.h"
#include "core/RtAudioSafety.h"
#include "recorder/BwfRf64Writer.h"
#include "recorder/MultitrackRecorder.h"

namespace {

namespace fs = std::filesystem;

// Simple 0.5x (-6 dB) synthetic gain plugin to distinguish Pre-FX vs Post-FX recording taps cleanly.
class HalfGainPlugin final : public juce::AudioPluginInstance {
public:
    HalfGainPlugin()
        : juce::AudioPluginInstance(BusesProperties()
                                        .withInput("Input", juce::AudioChannelSet::stereo(), true)
                                        .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {}

    const juce::String getName() const override { return "HalfGain"; }
    void fillInPluginDescription(juce::PluginDescription& d) const override {
        d.name = "HalfGain";
        d.pluginFormatName = "SyntheticTest";
    }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        buffer.applyGain(0.5f);
    }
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
};

fs::path makeTempTestDir(const std::string& tag) {
    const auto p = fs::temp_directory_path() / ("broadcastdaw_test_" + tag + "_" +
                                                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(p);
    return p;
}

}  // namespace

TEST_CASE("BwfRf64Writer 24-bit PCM and 32-bit Float cross-verified by BwfRf64Reader & JUCE WavAudioFormat",
          "[recorder][bwf]") {
    const auto dir = makeTempTestDir("bwf_roundtrip");

    for (auto depth : {daw::recorder::RecordBitDepth::Pcm24, daw::recorder::RecordBitDepth::Float32}) {
        const std::string path = (dir / (depth == daw::recorder::RecordBitDepth::Float32 ? "f32.wav" : "pcm24.wav")).string();

        daw::recorder::BwfMetadata meta;
        meta.description = "Broadcast Unit Test";
        meta.originationDate = "2026-11-27";
        meta.originationTime = "05:15:00";

        daw::recorder::BwfRf64Writer writer;
        REQUIRE(writer.open(path, 48000, 2, depth, meta));

        constexpr uint32_t kN = 2048;
        std::vector<float> srcL(kN), srcR(kN);
        for (uint32_t i = 0; i < kN; ++i) {
            srcL[i] = 0.6f * std::sin(2.0f * 3.14159265f * 440.0f * float(i) / 48000.0f);
            srcR[i] = -0.35f * std::cos(2.0f * 3.14159265f * 880.0f * float(i) / 48000.0f);
        }
        REQUIRE(writer.writePlanar(srcL.data(), srcR.data(), kN));
        REQUIRE(writer.close({{500, "Intro", "2026-11-27T05:15:00"}, {1500, "Main", "2026-11-27T05:15:01"}}));

        // 1. Verify with our own streaming BwfRf64Reader
        daw::recorder::BwfRf64Reader reader;
        REQUIRE(reader.open(path));
        REQUIRE_FALSE(reader.isRf64());
        REQUIRE(reader.sampleRate() == 48000);
        REQUIRE(reader.numChannels() == 2);
        REQUIRE(reader.totalFrames() == kN);

        std::vector<float> gotL(kN), gotR(kN);
        REQUIRE(reader.readPlanar(gotL.data(), gotR.data(), kN) == kN);
        for (uint32_t i = 0; i < kN; ++i) {
            REQUIRE(gotL[i] == Catch::Approx(srcL[i]).margin(1e-5f));
            REQUIRE(gotR[i] == Catch::Approx(srcR[i]).margin(1e-5f));
        }

        // 2. Cross-verify standard WAV compatibility using JUCE's WavAudioFormat
        juce::WavAudioFormat wavFmt;
        std::unique_ptr<juce::AudioFormatReader> juceReader(
            wavFmt.createReaderFor(juce::File(path).createInputStream().release(), true));
        REQUIRE(juceReader != nullptr);
        REQUIRE(juceReader->sampleRate == Catch::Approx(48000.0));
        REQUIRE(juceReader->numChannels == 2);
        REQUIRE(juceReader->lengthInSamples == kN);
    }

    fs::remove_all(dir);
}

TEST_CASE("BwfRf64Writer promotes seamlessly in-place to EBU RF64 when crossing threshold", "[recorder][rf64]") {
    const auto dir = makeTempTestDir("rf64_promote");
    const std::string path = (dir / "big_broadcast.wav").string();

    daw::recorder::BwfRf64Writer writer;
    // Lower threshold to 16 KB to test exact EBU Tech 3306 in-place RIFF->RF64 & JUNK->ds64 promotion fast
    writer.setRf64ThresholdBytes(16384);
    REQUIRE(writer.open(path, 48000, 2, daw::recorder::RecordBitDepth::Float32));

    constexpr uint32_t kTotalFrames = 4096;  // 4096 * 2ch * 4B = 32768 bytes (> 16 KB threshold)
    std::vector<float> srcL(kTotalFrames), srcR(kTotalFrames);
    for (uint32_t i = 0; i < kTotalFrames; ++i) {
        srcL[i] = 0.5f * std::sin(float(i) * 0.05f);
        srcR[i] = -0.25f * std::sin(float(i) * 0.03f);
    }

    REQUIRE(writer.writePlanar(srcL.data(), srcR.data(), kTotalFrames));
    REQUIRE(writer.flushHeader(false));
    REQUIRE(writer.isRf64Promoted());
    REQUIRE(writer.close());

    // Inspect raw header magic: "RF64" + 0xFFFFFFFF + "WAVE" + "ds64"
    std::ifstream ifs(path, std::ios::binary);
    char hdr[16]{};
    ifs.read(hdr, sizeof(hdr));
    REQUIRE(std::memcmp(hdr + 0, "RF64", 4) == 0);
    REQUIRE(std::memcmp(hdr + 8, "WAVE", 4) == 0);
    REQUIRE(std::memcmp(hdr + 12, "ds64", 4) == 0);

    // Read back with BwfRf64Reader AND JUCE WavAudioFormat
    daw::recorder::BwfRf64Reader reader;
    REQUIRE(reader.open(path));
    REQUIRE(reader.isRf64());
    REQUIRE(reader.totalFrames() == kTotalFrames);
    std::vector<float> gotL(kTotalFrames), gotR(kTotalFrames);
    REQUIRE(reader.readPlanar(gotL.data(), gotR.data(), kTotalFrames) == kTotalFrames);
    REQUIRE(gotL[1234] == Catch::Approx(srcL[1234]).margin(1e-6f));
    REQUIRE(gotR[3456] == Catch::Approx(srcR[3456]).margin(1e-6f));

    juce::WavAudioFormat wavFmt;
    std::unique_ptr<juce::AudioFormatReader> juceReader(
        wavFmt.createReaderFor(juce::File(path).createInputStream().release(), true));
    REQUIRE(juceReader != nullptr);
    REQUIRE(juceReader->lengthInSamples == kTotalFrames);

    fs::remove_all(dir);
}

TEST_CASE("Crash-Safe periodic header flush yields playable WAV even without clean close()", "[recorder][crashsafe]") {
    const auto dir = makeTempTestDir("crash_safe");
    const std::string path = (dir / "unclosed_crash.wav").string();

    daw::recorder::BwfRf64Writer writer;
    REQUIRE(writer.open(path, 48000, 1, daw::recorder::RecordBitDepth::Float32));

    constexpr uint32_t kFrames = 1024;
    std::vector<float> tone(kFrames, 0.42f);
    REQUIRE(writer.writePlanar(tone.data(), nullptr, kFrames));
    REQUIRE(writer.flushHeader(false));

    // Read the still-open file BEFORE close() — simulates abrupt power loss / SIGKILL recovery!
    daw::recorder::BwfRf64Reader reader;
    REQUIRE(reader.open(path));
    REQUIRE(reader.totalFrames() == kFrames);
    std::vector<float> out(kFrames, 0.0f);
    REQUIRE(reader.readPlanar(out.data(), nullptr, kFrames) == kFrames);
    REQUIRE(out[512] == Catch::Approx(0.42f).margin(1e-6f));

    writer.close();
    fs::remove_all(dir);
}

TEST_CASE("MultitrackRecorder Pre-FX / Post-FX / Post-Fader taps, Cue Markers, and Virtual Soundcheck",
          "[recorder][virtualsoundcheck]") {
    const auto baseDir = makeTempTestDir("mt_vs");

    daw::audio::IoPatchbay patchbay;
    daw::audio::BroadcastMixerGraph mixer;
    daw::recorder::MultitrackRecorder recorder;
    mixer.prepare(48000.0, 256);
    mixer.setRecorder(&recorder);

    // Feed identical 0.80 constant signal into Input Ch 0, 1, 2
    for (int ch = 0; ch < 3; ++ch) {
        patchbay.setMixerInputPatch(ch, {daw::audio::InputSourceType::Hardware, 0, -1, false});
        juce::PluginDescription d;
        d.name = "HalfGain";
        mixer.inputRack(ch).setPlugin(0, std::make_unique<HalfGainPlugin>(), d);  // 0.5x (-6 dB)
        mixer.inputParams(ch).faderDb.store(-12.0412f);  // ~0.25x fader
        recorder.setTrackArmed(ch, true);
        recorder.setTrackStereo(ch, false);
        recorder.setTrackName(ch, "TapTrack_" + std::to_string(ch));
    }
    recorder.setTrackTapPoint(0, daw::recorder::RecordTapPoint::PreFx);          // Expect ~0.80
    recorder.setTrackTapPoint(1, daw::recorder::RecordTapPoint::PostFxPreFader); // Expect ~0.40
    recorder.setTrackTapPoint(2, daw::recorder::RecordTapPoint::PostFader);      // Expect ~0.10
    recorder.setTrackArmed(daw::recorder::kRecTrackMasterIndex, true);

    daw::recorder::RecordingSessionConfig cfg;
    cfg.baseDirectory = baseDir.string();
    cfg.sessionName = "TapAndVS";
    cfg.sampleRate = 48000;
    cfg.bitDepth = daw::recorder::RecordBitDepth::Float32;
    cfg.headerFlushIntervalMs = 200;

    std::string err;
    REQUIRE(recorder.startRecording(cfg, &err));

    constexpr int kN = 256;
    std::vector<float> hwIn0(kN, 0.80f);
    const float* hwIn[1] = {hwIn0.data()};
    std::vector<float> outL(kN), outR(kN);
    float* hwOut[2] = {outL.data(), outR.data()};
    const auto& snap = patchbay.acquireSnapshotRT();

    // Warm smoothers & stream 24 blocks (~128 ms), asserting ZERO RT heap allocations!
    daw::core::RtAllocTracker::reset();
    for (int b = 0; b < 24; ++b) {
        if (b == 8) recorder.dropMarker("Segment_A");
        if (b == 16) recorder.dropMarker("Segment_B");
        {
            daw::core::ScopedRtThreadMarker rt;
            mixer.processRT(hwIn, 1, nullptr, 0, nullptr, false, hwOut, 2, nullptr, 0, kN, snap);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(daw::core::RtAllocTracker::count() == 0);

    recorder.stopRecording();
    const std::string sessionDir = recorder.lastRecordedSessionDir();
    REQUIRE_FALSE(sessionDir.empty());
    REQUIRE(fs::exists(fs::path(sessionDir) / "session_manifest.json"));
    REQUIRE(fs::exists(fs::path(sessionDir) / "markers.csv"));

    // Verify exact amplitudes of all 3 tap points (skip first 1024 samples of smoother ramp)
    auto readTailSample = [&](const std::string& rel) -> float {
        daw::recorder::BwfRf64Reader r;
        REQUIRE(r.open((fs::path(sessionDir) / rel).string()));
        REQUIRE(r.totalFrames() >= 24 * kN);
        std::vector<float> buf(static_cast<size_t>(r.totalFrames()), 0.0f);
        REQUIRE(r.readPlanar(buf.data(), nullptr, static_cast<uint32_t>(buf.size())) == buf.size());
        return buf.back();
    };

    REQUIRE(readTailSample("Audio/001_TapTrack_0.wav") == Catch::Approx(0.80f).margin(0.02f));  // Pre-FX
    REQUIRE(readTailSample("Audio/002_TapTrack_1.wav") == Catch::Approx(0.40f).margin(0.02f));  // Post-FX Pre-Fader
    REQUIRE(readTailSample("Audio/003_TapTrack_2.wav") == Catch::Approx(0.10f).margin(0.02f));  // Post-Fader

    // ---- Virtual Soundcheck Playback Test ----
    // Load the recorded session, clear plugins, route Ch 0 (VS Playback) vs Ch 1 (LIVE override)
    mixer.clearAllPlugins();
    mixer.inputParams(0).faderDb.store(0.0f);
    mixer.inputParams(1).faderDb.store(0.0f);
    mixer.inputParams(2).mute.store(true);

    patchbay.setMixerInputPatch(0, {daw::audio::InputSourceType::Hardware, 0, -1, false});
    patchbay.setMixerInputPatch(1, {daw::audio::InputSourceType::Hardware, 0, -1, false});
    patchbay.setHardwareOutputRoute(0, {daw::audio::makeDirectInputSource(0), 0, true});
    patchbay.setHardwareOutputRoute(1, {daw::audio::makeDirectInputSource(1), 0, true});
    const auto& vsSnap = patchbay.acquireSnapshotRT();

    REQUIRE(recorder.loadVirtualSoundcheckSession(sessionDir, &err));
    recorder.setVirtualSoundcheckEnabled(true);
    recorder.setInputVirtualSoundcheckEnabled(0, true);   // Ch 0 plays recorded ~0.80 from disk
    recorder.setInputVirtualSoundcheckEnabled(1, false);  // Ch 1 stays LIVE (receives 0.15 live input)
    recorder.playVirtualSoundcheck();

    // Wait briefly for disk reader prefill
    std::this_thread::sleep_for(std::chrono::milliseconds(30));

    std::vector<float> liveMic(kN, 0.15f);
    const float* liveIn[1] = {liveMic.data()};

    daw::core::RtAllocTracker::reset();
    {
        daw::core::ScopedRtThreadMarker rt;
        for (int b = 0; b < 10; ++b) {
            mixer.processRT(liveIn, 1, nullptr, 0, nullptr, false, hwOut, 2, nullptr, 0, kN, vsSnap);
        }
    }
    REQUIRE(daw::core::RtAllocTracker::count() == 0);

    // Ch 0 outputs recorded Virtual Soundcheck audio (~0.80), Ch 1 outputs LIVE hardware audio (~0.15)!
    REQUIRE(outL.back() == Catch::Approx(0.80f).margin(0.03f));
    REQUIRE(outR.back() == Catch::Approx(0.15f).margin(0.03f));

    recorder.unloadVirtualSoundcheck();
    fs::remove_all(baseDir);
}
