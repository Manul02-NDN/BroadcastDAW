#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "audio/io/IoPatchbay.h"
#include "audio/mixer/BroadcastMixerGraph.h"
#include "core/RtAudioSafety.h"
#include "crosslink/CrossLinkEngine.h"
#include "midi/MidiControlEngine.h"
#include "midi/MidiTypes.h"
#include "recorder/MultitrackRecorder.h"

namespace {

class TestHostedParam final : public juce::AudioPluginInstance::HostedParameter {
public:
    float getValue() const override { return val_.load(std::memory_order_relaxed); }
    void setValue(float newValue) override { val_.store(newValue, std::memory_order_relaxed); }
    float getDefaultValue() const override { return 0.5f; }
    juce::String getName(int) const override { return "Gain"; }
    juce::String getLabel() const override { return {}; }
    juce::String getParameterID() const override { return "gain"; }
    float getValueForText(const juce::String& t) const override { return t.getFloatValue(); }

private:
    std::atomic<float> val_{0.5f};
};

// Synthetic MIDI-aware plugin with a host-automatable parameter (verifies both MIDI Learn -> plugin param
// AND sample-accurate MIDI delivery inside BroadcastMixerGraph::processRT).
class MidiAwareTestPlugin final : public juce::AudioPluginInstance {
public:
    MidiAwareTestPlugin()
        : juce::AudioPluginInstance(BusesProperties()
                                        .withInput("Input", juce::AudioChannelSet::stereo(), true)
                                        .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
        auto p = std::make_unique<TestHostedParam>();
        gainParam_ = p.get();
        addHostedParameter(std::move(p));
    }

    const juce::String getName() const override { return "MidiAwareTestPlugin"; }
    void fillInPluginDescription(juce::PluginDescription& d) const override {
        d.name = "MidiAwareTestPlugin";
        d.pluginFormatName = "SyntheticTest";
    }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer& midi) override {
        for (const auto meta : midi) {
            const auto msg = meta.getMessage();
            if (msg.isNoteOn() && msg.getNoteNumber() == 60) {
                receivedNote60Count.fetch_add(1, std::memory_order_relaxed);
                lastSampleOffset.store(meta.samplePosition, std::memory_order_relaxed);
            }
        }
    }

    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return true; }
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

    std::atomic<int> receivedNote60Count{0};
    std::atomic<int> lastSampleOffset{-1};
    TestHostedParam* gainParam_ = nullptr;
};

}  // namespace

TEST_CASE("MIDI 7-bit, 14-bit PitchBend/CC, Relative Encoder, and Broadcast Fader dB curves", "[midi][math]") {
    // 14-bit Pitch Bend round-trip
    uint8_t lsb = 0, msb = 0;
    daw::midi::encode14BitPitchBend(0.75f, lsb, msb);
    REQUIRE(daw::midi::decode14BitPitchBend(lsb, msb) == Catch::Approx(0.75f).margin(0.0002f));

    // 14-bit CC round-trip
    uint8_t ccMsb = 0, ccLsb = 0;
    daw::midi::encode14BitCC(0.3333f, ccMsb, ccLsb);
    REQUIRE(daw::midi::decode14BitCC(ccMsb, ccLsb) == Catch::Approx(0.3333f).margin(0.0002f));

    // Broadcast console fader taper (0.75 == 0.0 dB unity, 1.0 == +12 dB, 0.0 == -96 dB)
    REQUIRE(daw::midi::normToBroadcastFaderDb(0.0f) == Catch::Approx(-96.0f));
    REQUIRE(daw::midi::normToBroadcastFaderDb(0.75f) == Catch::Approx(0.0f).margin(0.01f));
    REQUIRE(daw::midi::normToBroadcastFaderDb(1.0f) == Catch::Approx(12.0f).margin(0.01f));

    for (float db : {-60.0f, -24.0f, -6.0f, 0.0f, 6.0f, 12.0f}) {
        const float norm = daw::midi::broadcastFaderDbToNorm(db);
        REQUIRE(daw::midi::normToBroadcastFaderDb(norm) == Catch::Approx(db).margin(0.05f));
    }

    // Relative encoders
    REQUIRE(daw::midi::decodeRelativeTwosComp(1) == 1);
    REQUIRE(daw::midi::decodeRelativeTwosComp(127) == -1);
    REQUIRE(daw::midi::decodeMcuRelativeSignBit(3) == 3);
    REQUIRE(daw::midi::decodeMcuRelativeSignBit(67) == -3);
}

TEST_CASE("Universal MIDI Learn (Mixer + Hosted Plugin Parameter) and JSON Profile round-trip", "[midi][learn]") {
    daw::audio::BroadcastMixerGraph mixer;
    daw::recorder::MultitrackRecorder recorder;
    daw::clink::CrossLinkEngine crossLink;
    daw::midi::MidiControlEngine midi(mixer, recorder, crossLink);
    midi.setProtocol(daw::midi::ControlSurfaceProtocol::CustomLearnOnly);

    // 1. Learn Input Ch 2 Fader -> CC 7 on Ch 1
    daw::midi::MidiTarget ch2Fader{daw::midi::MidiTargetType::InputFader, 2, 0, 0, 0};
    midi.armMidiLearn(ch2Fader);
    REQUIRE(midi.isMidiLearning());
    midi.processIncomingMidiMessage(juce::MidiMessage::controllerEvent(1, 7, 64),
                                    daw::midi::MidiSourceOrigin::Hardware, 0, 0, "TestCtrl");
    REQUIRE_FALSE(midi.isMidiLearning());
    REQUIRE(midi.mappings().size() == 1);

    // Drive CC 7 to 127 (+12 dB)
    midi.processIncomingMidiMessage(juce::MidiMessage::controllerEvent(1, 7, 127),
                                    daw::midi::MidiSourceOrigin::Hardware, 0, 0, "TestCtrl");
    REQUIRE(mixer.inputParams(2).faderDb.load() == Catch::Approx(12.0f).margin(0.2f));

    // 2. Learn Hosted VST3/AU Plugin Parameter -> CC 21 on Ch 1
    auto testPlug = std::make_unique<MidiAwareTestPlugin>();
    auto* rawPlug = testPlug.get();
    juce::PluginDescription pd;
    pd.name = "MidiAwareTestPlugin";
    mixer.inputRack(0).setPlugin(0, std::move(testPlug), pd);

    daw::midi::MidiTarget plugTarget{daw::midi::MidiTargetType::PluginParameter, 0, 0, 0, 0};
    midi.armMidiLearn(plugTarget);
    midi.processIncomingMidiMessage(juce::MidiMessage::controllerEvent(1, 21, 100),
                                    daw::midi::MidiSourceOrigin::Hardware, 0, 0, "TestCtrl");
    midi.processIncomingMidiMessage(juce::MidiMessage::controllerEvent(1, 21, 127),
                                    daw::midi::MidiSourceOrigin::Hardware, 0, 0, "TestCtrl");
    REQUIRE(rawPlug->gainParam_->getValue() == Catch::Approx(1.0f).margin(0.02f));

    // 3. JSON round-trip
    const auto j = midi.mappingsToJson();
    midi.clearMappings();
    REQUIRE(midi.mappings().empty());
    REQUIRE(midi.mappingsFromJson(j));
    REQUIRE(midi.mappings().size() == 2);
}

TEST_CASE("Mackie Control (MCU) & HUI control + Bi-Directional Motorized Fader & LED Feedback", "[midi][mcu][feedback]") {
    daw::audio::BroadcastMixerGraph mixer;
    daw::recorder::MultitrackRecorder recorder;
    daw::clink::CrossLinkEngine crossLink;
    daw::midi::MidiControlEngine midi(mixer, recorder, crossLink);
    midi.setProtocol(daw::midi::ControlSurfaceProtocol::MackieControlMCU);
    midi.setFeedbackEnabled(true);

    // Capture outgoing MIDI feedback without physical hardware
    std::vector<std::array<uint8_t, 3>> sent;
    midi.setOutgoingMidiTap([&](uint8_t st, uint8_t d1, uint8_t d2) {
        sent.push_back({st, d1, d2});
    });

    // MCU Pitch Bend Ch 1 -> Input Ch 0 Fader (14-bit max = +12 dB)
    midi.processIncomingMidiMessage(juce::MidiMessage::pitchWheel(1, 16383),
                                    daw::midi::MidiSourceOrigin::Hardware, 0, 0, "X-Touch");
    REQUIRE(mixer.inputParams(0).faderDb.load() == Catch::Approx(12.0f).margin(0.05f));

    // MCU Pitch Bend Ch 9 -> Master PGM Fader (0 = -96 dB)
    midi.processIncomingMidiMessage(juce::MidiMessage::pitchWheel(9, 0),
                                    daw::midi::MidiSourceOrigin::Hardware, 0, 0, "X-Touch");
    REQUIRE(mixer.masterParams().faderDb.load() == Catch::Approx(-96.0f).margin(0.1f));

    // MCU Note 0x10 -> Mute Ch 0, Note 0x08 -> Solo Ch 0, Note 0x00 -> Rec Arm Ch 0
    midi.processIncomingMidiMessage(juce::MidiMessage::noteOn(1, 0x10, uint8_t(127)),
                                    daw::midi::MidiSourceOrigin::Hardware, 0, 0, "X-Touch");
    midi.processIncomingMidiMessage(juce::MidiMessage::noteOn(1, 0x08, uint8_t(127)),
                                    daw::midi::MidiSourceOrigin::Hardware, 0, 0, "X-Touch");
    midi.processIncomingMidiMessage(juce::MidiMessage::noteOn(1, 0x00, uint8_t(127)),
                                    daw::midi::MidiSourceOrigin::Hardware, 0, 0, "X-Touch");
    REQUIRE(mixer.inputParams(0).mute.load());
    REQUIRE(mixer.inputParams(0).solo.load());
    REQUIRE(recorder.isTrackArmed(0));

    // Bi-Directional Feedback emits motorized faders & LEDs on first tick, and 0 duplicates on second unchanged tick!
    sent.clear();
    midi.sendFeedbackTick();
    REQUIRE_FALSE(sent.empty());

    bool sawCh0FaderMax = false;
    bool sawCh0MuteLed = false;
    for (const auto& m : sent) {
        if (m[0] == 0xE0 && m[1] == 0x7F && m[2] == 0x7F) sawCh0FaderMax = true;
        if (m[0] == 0x90 && m[1] == 0x10 && m[2] == 127) sawCh0MuteLed = true;
    }
    REQUIRE(sawCh0FaderMax);
    REQUIRE(sawCh0MuteLed);

    sent.clear();
    midi.sendFeedbackTick();  // Unchanged state -> zero redundant MIDI traffic!
    REQUIRE(sent.empty());

    // MCU Bank Right (+8) -> Note 0x10 now toggles Ch 8 Mute
    midi.processIncomingMidiMessage(juce::MidiMessage::noteOn(1, 0x2F, uint8_t(127)),
                                    daw::midi::MidiSourceOrigin::Hardware, 0, 0, "X-Touch");
    REQUIRE(midi.bankOffset() == 8);
    midi.processIncomingMidiMessage(juce::MidiMessage::noteOn(1, 0x10, uint8_t(127)),
                                    daw::midi::MidiSourceOrigin::Hardware, 0, 0, "X-Touch");
    REQUIRE(mixer.inputParams(8).mute.load());
}

TEST_CASE("CrossLink MIDI 2.0 over IP loopback delivers sample-accurate MIDI to hosted plugin (0 RT allocs)",
          "[midi][crosslink][plugins]") {
    daw::audio::IoPatchbay patchbay;
    daw::audio::BroadcastMixerGraph mixer;
    daw::recorder::MultitrackRecorder recorder;
    daw::clink::CrossLinkEngine crossLink;
    daw::midi::MidiControlEngine midi(mixer, recorder, crossLink);

    mixer.prepare(48000.0, 256);
    mixer.setMidiEngine(&midi);
    mixer.setInputMidiPortFilter(0, 0);  // Accept all MIDI ports on Ch 0
    midi.initialize(false);              // No OS virtual ports needed for headless CI test
    midi.setCrossLinkMidiBridgeEnabled(true);

    auto plug = std::make_unique<MidiAwareTestPlugin>();
    auto* rawPlug = plug.get();
    juce::PluginDescription pd;
    pd.name = "MidiAwareTestPlugin";
    mixer.inputRack(0).setPlugin(0, std::move(plug), pd);

    // Start local CrossLink RX + TX loopback
    daw::clink::CrossLinkLinkConfig cfg{};
    cfg.nodeName = "MidiLoopbackNode";
    cfg.rxPort = 0;
    cfg.discoveryPort = 15261;
    cfg.numRxChannels = 2;
    cfg.numTxChannels = 2;
    cfg.latencyMs = 10;
    cfg.adaptiveJitter = false;
    cfg.enableDiscovery = false;

    std::string err;
    REQUIRE(crossLink.startRx(cfg, &err));
    cfg.destIp = "127.0.0.1";
    cfg.txDestPort = crossLink.stats().rxBoundPort;
    REQUIRE(crossLink.startTx(cfg, &err));
    REQUIRE(crossLink.setMidiOnlyMode(true));

    // Send MIDI 2.0 NoteOn 60 over CrossLink UDP
    REQUIRE(crossLink.sendMidi(0x90, 60, 100, 0, 0));

    constexpr int kN = 256;
    std::vector<float> outL(kN), outR(kN);
    float* hwOut[2] = {outL.data(), outR.data()};
    const auto& snap = patchbay.acquireSnapshotRT();

    // Pump RT blocks and assert ZERO heap allocations while draining CrossLink MIDI2 into plugin!
    daw::core::RtAllocTracker::reset();
    for (int iter = 0; iter < 60; ++iter) {
        {
            daw::core::ScopedRtThreadMarker rt;
            mixer.processRT(nullptr, 0, nullptr, 0, nullptr, false, hwOut, 2, nullptr, 0, kN, snap);
        }
        if (rawPlug->receivedNote60Count.load() > 0) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    REQUIRE(daw::core::RtAllocTracker::count() == 0);
    REQUIRE(rawPlug->receivedNote60Count.load() >= 1);
    REQUIRE(rawPlug->lastSampleOffset.load() >= 0);
    REQUIRE(rawPlug->lastSampleOffset.load() < kN);

    crossLink.stopAll();
    midi.shutdown();
}
