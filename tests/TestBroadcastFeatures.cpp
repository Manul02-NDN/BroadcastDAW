#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <thread>
#include <vector>

#include "audio/dsp/BroadcastLoudnessMeter.h"
#include "audio/io/AudioEngine.h"
#include "audio/mixer/BroadcastMixerGraph.h"
#include "core/RtAudioSafety.h"
#include "crosslink/CrossLinkEngine.h"
#include "crosslink/CrossLinkMonitorServer.h"
#include "project/ProjectSession.h"
#include "project/SceneManager.h"

namespace {

constexpr double kTwoPi = 6.28318530717958647692;

}  // namespace

TEST_CASE("BroadcastLoudnessMeter: ITU-R BS.1770-4 LUFS, 4x True Peak & Phase Correlation (0 RT allocs)",
          "[broadcast][lufs][rt]") {
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;
    daw::dsp::BroadcastLoudnessMeter meter;
    meter.prepare(kSr);

    // 1. EBU Tech 3341 calibration: stereo 1 kHz sine at -18.0 dBFS peak => -18.0 LUFS!
    const float amp = std::pow(10.0f, -18.0f / 20.0f);
    std::vector<float> bufL(kBlock, 0.0f);
    std::vector<float> bufR(kBlock, 0.0f);

    const uint64_t allocsBefore = daw::core::RtAllocTracker::count();
    double phase = 0.0;
    const double dPhase = kTwoPi * 1000.0 / kSr;
    const int totalBlocks = static_cast<int>((kSr * 4.0) / kBlock);  // 4 seconds (> 3s Short-Term window)

    for (int b = 0; b < totalBlocks; ++b) {
        for (int i = 0; i < kBlock; ++i) {
            const float s = amp * static_cast<float>(std::sin(phase));
            bufL[static_cast<size_t>(i)] = s;
            bufR[static_cast<size_t>(i)] = s;
            phase += dPhase;
        }
        daw::core::ScopedRtThreadMarker rt;
        meter.processStereoRT(bufL.data(), bufR.data(), kBlock);
    }
    REQUIRE(daw::core::RtAllocTracker::count() == allocsBefore);

    const auto snap = meter.snapshot();
    REQUIRE(snap.momentaryLufs == Catch::Approx(-18.0f).margin(0.25f));
    REQUIRE(snap.shortTermLufs == Catch::Approx(-18.0f).margin(0.25f));
    REQUIRE(snap.integratedLufs == Catch::Approx(-18.0f).margin(0.25f));
    REQUIRE(snap.phaseCorrelation == Catch::Approx(1.0f).margin(0.02f));
    REQUIRE(snap.truePeakDbtp == Catch::Approx(-18.0f).margin(0.25f));

    // 2. Inverted stereo -> Phase Correlation = -1.0 (run ~1s for 150ms EMA to settle from +1.0 to -1.0)
    for (int b = 0; b < 180; ++b) {
        for (int i = 0; i < kBlock; ++i) {
            const float s = amp * static_cast<float>(std::sin(phase));
            bufL[static_cast<size_t>(i)] = s;
            bufR[static_cast<size_t>(i)] = -s;
            phase += dPhase;
        }
        daw::core::ScopedRtThreadMarker rt;
        meter.processStereoRT(bufL.data(), bufR.data(), kBlock);
    }
    REQUIRE(meter.snapshot().phaseCorrelation == Catch::Approx(-1.0f).margin(0.05f));

    // 3. 4x True Peak Inter-Sample Overshoot detection:
    //    fs/4 (12 kHz) cosine at 45-degree phase has sample peak = 0.7071 * 1.3 = 0.919 (-0.73 dBFS),
    //    while its true continuous-time peak is 1.3 (+2.28 dBTP > 0 dBTP)!
    meter.reset();
    for (int b = 0; b < 4; ++b) {
        for (int i = 0; i < kBlock; ++i) {
            const int n = b * kBlock + i;
            const float s = 1.3f * static_cast<float>(std::cos(0.78539816339 + n * 1.57079632679));
            bufL[static_cast<size_t>(i)] = s;
            bufR[static_cast<size_t>(i)] = s;
        }
        daw::core::ScopedRtThreadMarker rt;
        meter.processStereoRT(bufL.data(), bufR.data(), kBlock);
    }
    const auto tpSnap = meter.snapshot();
    REQUIRE(tpSnap.maxTruePeakDbtp > 1.5f);  // Clearly catches > 0 dBTP inter-sample peak!
}

TEST_CASE("BroadcastMixerGraph: Mix-Minus (N-1) Exclusion & Talkback Isolation (Zero PGM Leakage)",
          "[broadcast][mixminus][talkback][rt]") {
    constexpr int kN = 128;
    daw::audio::BroadcastMixerGraph mixer;
    mixer.prepare(48000.0, kN);
    mixer.setActiveInputCount(4);

    daw::audio::IoPatchbay patchbay;
    // Patch Ch 0 -> HW In 0, Ch 1 -> HW In 1, Ch 2 (Director Talkback) -> HW In 2
    for (int ch = 0; ch < 3; ++ch) {
        daw::audio::InputPatchEntry ip{};
        ip.sourceType = daw::audio::InputSourceType::Hardware;
        ip.leftChannel = static_cast<int16_t>(ch);
        ip.stereo = false;
        patchbay.setMixerInputPatch(ch, ip);
    }
    patchbay.setMixerInputPatch(3, daw::audio::InputPatchEntry{});

    // Route Master -> HW 0/1, MixMinus1 -> HW 2/3, MonitorCue -> HW 4/5
    patchbay.routeStereoBusToHardware(daw::audio::OutputBusSource::MasterPgm, 0, 1);
    patchbay.routeStereoBusToHardware(daw::audio::OutputBusSource::MixMinus1, 2, 3);
    patchbay.routeStereoBusToHardware(daw::audio::OutputBusSource::MonitorCue, 4, 5);
    const auto& snap = patchbay.acquireSnapshotRT();

    // Director Talkback mic on Ch 2 MUST NOT route to Master PGM!
    mixer.inputParams(2).routeToMaster.store(false);
    mixer.inputParams(2).mute.store(true);

    // Exclude Ch 0 (Remote Guest) from Mix-Minus 1 (N-1)
    mixer.mixMinusParams(0).excludeInputMask.store(1u << 0);

    std::vector<float> in0(kN, 0.25f), in1(kN, 0.40f), in2(kN, 0.15f);
    const float* hwInPtrs[3] = {in0.data(), in1.data(), in2.data()};

    std::array<std::vector<float>, 6> hwOut;
    float* hwOutPtrs[6]{};
    for (int i = 0; i < 6; ++i) {
        hwOut[static_cast<size_t>(i)].assign(kN, 0.0f);
        hwOutPtrs[i] = hwOut[static_cast<size_t>(i)].data();
    }

    const uint64_t allocsBefore = daw::core::RtAllocTracker::count();

    // Run 12 blocks with Talkback OFF so smoothers settle completely
    for (int b = 0; b < 12; ++b) {
        daw::core::ScopedRtThreadMarker rt;
        mixer.processRT(hwInPtrs, 3, nullptr, 0, nullptr, false, hwOutPtrs, 6, nullptr, 0, kN, snap);
    }
    REQUIRE(daw::core::RtAllocTracker::count() == allocsBefore);

    // Master = Ch 0 (0.25) + Ch 1 (0.40) = 0.65
    REQUIRE(hwOut[0].back() == Catch::Approx(0.65f).margin(0.01f));
    // Mix-Minus 1 = Ch 1 ONLY (0.40), because Ch 0 is excluded and Ch 2 is muted
    REQUIRE(hwOut[2].back() == Catch::Approx(0.40f).margin(0.01f));
    // Monitor/Cue = Master (0.65)
    REQUIRE(hwOut[4].back() == Catch::Approx(0.65f).margin(0.01f));

    // Engage Director Talkback from Ch 2 -> MonitorCue + MixMinus1 with Auto-Dim (-20 dB = 0.1x)
    auto& tb = mixer.talkbackParams();
    tb.sourceInputCh.store(2);
    tb.gainDb.store(0.0f);
    tb.destMask.store(static_cast<uint8_t>(daw::audio::kTalkbackDestMonitor | daw::audio::kTalkbackDestMixMinus1));
    tb.autoDimMonitor.store(true);
    tb.active.store(true);

    for (int b = 0; b < 16; ++b) {
        daw::core::ScopedRtThreadMarker rt;
        mixer.processRT(hwInPtrs, 3, nullptr, 0, nullptr, false, hwOutPtrs, 6, nullptr, 0, kN, snap);
    }
    REQUIRE(daw::core::RtAllocTracker::count() == allocsBefore);

    // Master PGM MUST remain strictly 0.65 (zero Talkback leakage!)
    REQUIRE(hwOut[0].back() == Catch::Approx(0.65f).margin(0.01f));
    // Mix-Minus 1 = Ch 1 (0.40) + Talkback (0.15) = 0.55
    REQUIRE(hwOut[2].back() == Catch::Approx(0.55f).margin(0.015f));
    // Monitor/Cue = Master * 0.1 (auto-dim -20 dB -> 0.065) + Talkback (0.15) = 0.215
    REQUIRE(hwOut[4].back() == Catch::Approx(0.215f).margin(0.015f));
}

TEST_CASE("CrossLinkMonitorServer <-> cl_monitor_client_* Live Loopback (0 RT allocs)",
          "[broadcast][crosslink][monitor][rt]") {
    daw::clink::CrossLinkMonitorServer srv;
    daw::clink::MonitorServerConfig cfg;
    cfg.bindPort = 0;  // Ephemeral UDP port
    cfg.sampleRate = 48000;
    cfg.numChannels = 8;
    cfg.multichannelFlow = true;
    cfg.flowChannels = 2;

    std::string err;
    REQUIRE(srv.start(cfg, &err));
    const uint16_t port = srv.boundPort();
    REQUIRE(port > 0);

    srv.setChannelName(0, "Host Mic");
    srv.setChannelName(1, "Guest 1");

    ClMonitorClientHandle* cli = cl_monitor_client_create(48000);
    REQUIRE(cli != nullptr);
    REQUIRE(cl_monitor_client_connect(cli, "127.0.0.1", port, "Singer_IEM", 192, 20) == CL_OK);

    constexpr int kFrames = 128;
    std::array<std::vector<float>, 8> planes;
    std::array<const float*, 8> ptrs{};
    for (int ch = 0; ch < 8; ++ch) {
        planes[static_cast<size_t>(ch)].assign(kFrames, 0.2f * static_cast<float>(ch + 1) / 8.0f);
        ptrs[static_cast<size_t>(ch)] = planes[static_cast<size_t>(ch)].data();
    }

    const uint64_t allocsBefore = daw::core::RtAllocTracker::count();
    std::vector<float> stereoOut(kFrames * 2, 0.0f);
    bool clientConnected = false;

    for (int iter = 0; iter < 40; ++iter) {
        {
            daw::core::ScopedRtThreadMarker rt;
            srv.pushMixerAudioRT(ptrs.data(), 8, kFrames);
        }
        cl_monitor_client_poll(cli);
        if (iter % 10 == 0) cl_monitor_client_keepalive(cli);
        cl_monitor_client_pop_stereo(cli, stereoOut.data(), kFrames);

        auto clients = srv.connectedClients();
        if (!clients.empty() && clients[0].connected) {
            clientConnected = true;
            if (clients[0].packetsTx > 0) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    REQUIRE(daw::core::RtAllocTracker::count() == allocsBefore);
    REQUIRE(clientConnected);

    auto clients = srv.connectedClients();
    REQUIRE(!clients.empty());
    REQUIRE(clients[0].name == "Singer_IEM");

    // Verify server-side mute control
    srv.setClientMute(clients[0].slot, true);
    auto mutedClients = srv.connectedClients();
    REQUIRE(!mutedClients.empty());
    REQUIRE(mutedClients[0].muted == true);

    cl_monitor_client_disconnect(cli);
    cl_monitor_client_destroy(cli);
    srv.stop();
}

TEST_CASE("CrossLinkEngine Bidirectional ControlSync Loopback", "[broadcast][crosslink][controlsync]") {
    daw::clink::CrossLinkEngine rxEngine;
    daw::clink::CrossLinkEngine txEngine;
    rxEngine.prepare(48000.0, 128);
    txEngine.prepare(48000.0, 128);

    std::atomic<bool> gotSync{false};
    std::atomic<int> gotPreset{-1};
    std::atomic<int> gotMasterCb{0};
    rxEngine.setControlSyncCallback([&](const CL_ControlSyncState& st) {
        gotPreset.store(static_cast<int>(st.active_preset_id), std::memory_order_relaxed);
        gotMasterCb.store(static_cast<int>(st.master_gain_cb), std::memory_order_relaxed);
        gotSync.store(true, std::memory_order_release);
    });

    daw::clink::CrossLinkLinkConfig rxCfg;
    rxCfg.bindIp = "127.0.0.1";
    rxCfg.rxPort = 0;  // Ephemeral port
    rxCfg.numRxChannels = 2;
    rxCfg.enableDiscovery = false;
    REQUIRE(rxEngine.startRx(rxCfg));

    const uint16_t rxPort = rxEngine.stats().rxBoundPort;
    REQUIRE(rxPort > 0);

    daw::clink::CrossLinkLinkConfig txCfg;
    txCfg.bindIp = "127.0.0.1";
    txCfg.destIp = "127.0.0.1";
    txCfg.txDestPort = rxPort;
    txCfg.numTxChannels = 2;
    txCfg.enableDiscovery = false;
    REQUIRE(txEngine.startTx(txCfg));

    CL_ControlSyncState cs{};
    cs.revision = 42;
    cs.origin_id = 0x42444157u;
    cs.audio_channels = 2;
    cs.target_buffer_ms = 10;
    cs.active_preset_id = 3;
    cs.master_gain_cb = -60;  // -6.0 dB

    for (int i = 0; i < 25 && !gotSync.load(std::memory_order_acquire); ++i) {
        cs.revision = static_cast<uint64_t>(42 + i);
        REQUIRE(txEngine.sendControlSync(cs));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    REQUIRE(gotSync.load(std::memory_order_acquire));
    REQUIRE(gotPreset.load(std::memory_order_relaxed) == 3);
    REQUIRE(gotMasterCb.load(std::memory_order_relaxed) == -60);

    txEngine.stopAll();
    rxEngine.stopAll();
}

TEST_CASE("SceneManager Recall Safe & Full ProjectSession Save/Load Round-Trip",
          "[broadcast][scenes][project]") {
    daw::audio::AudioEngine engine;
    daw::project::SceneManager scenes;

    // 1. Setup distinctive broadcast state
    engine.mixer().setInputName(0, "Host_Main");
    engine.mixer().setInputName(1, "Guest_Remote");
    engine.mixer().inputParams(0).faderDb.store(-3.0f);
    engine.mixer().inputParams(1).faderDb.store(-6.0f);
    engine.mixer().inputParams(1).mute.store(false);
    engine.mixer().masterParams().faderDb.store(-1.5f);
    engine.mixer().mixMinusParams(0).excludeInputMask.store(1u << 1);  // Guest N-1
    engine.mixer().talkbackParams().sourceInputCh.store(3);
    engine.mixer().talkbackParams().gainDb.store(2.5f);
    engine.mixer().setLowLatencyMode(true);
    engine.mixer().setLowLatencyThresholdMs(3.5f);

    // Capture Scene 0: "Intro"
    const int s0 = scenes.captureScene("Intro", engine.mixer());
    REQUIRE(s0 == 0);

    // Mutate mixer & Capture Scene 1: "Interview"
    engine.mixer().inputParams(0).faderDb.store(1.5f);
    engine.mixer().inputParams(1).faderDb.store(0.0f);
    engine.mixer().inputParams(1).mute.store(true);
    engine.mixer().masterParams().faderDb.store(-4.0f);
    const int s1 = scenes.captureScene("Interview", engine.mixer());
    REQUIRE(s1 == 1);

    // Enable Recall Safe on Ch 0 & Master, then recall Scene 0
    daw::project::SceneRecallSafe safe;
    safe.inputSafe[0] = true;
    safe.masterSafe = true;
    scenes.setRecallSafe(safe);

    REQUIRE(scenes.recallScene(0, engine.mixer(), nullptr));
    // Ch 0 and Master MUST stay protected at Scene 1 values!
    REQUIRE(engine.mixer().inputParams(0).faderDb.load() == Catch::Approx(1.5f));
    REQUIRE(engine.mixer().masterParams().faderDb.load() == Catch::Approx(-4.0f));
    // Ch 1 (not safe) MUST recall back to Scene 0 values!
    REQUIRE(engine.mixer().inputParams(1).faderDb.load() == Catch::Approx(-6.0f));
    REQUIRE(engine.mixer().inputParams(1).mute.load() == false);

    // Configure Patchbay, Recorder, and MIDI mappings before project save
    engine.patchbay().routeStereoBusToHardware(daw::audio::OutputBusSource::MixMinus1, 6, 7);
    engine.recorder().setTrackArmed(1, true);
    engine.recorder().setTrackTapPoint(1, daw::recorder::RecordTapPoint::PostFxPreFader);

    daw::midi::MidiMappingEntry mapEntry;
    mapEntry.kind = daw::midi::MidiMessageKind::ControlChange7Bit;
    mapEntry.midiChannel = 2;
    mapEntry.controllerOrNote = 74;
    mapEntry.target.type = daw::midi::MidiTargetType::InputFader;
    mapEntry.target.channelIndex = 1;
    engine.midi().clearMappings();
    engine.midi().addMapping(mapEntry);
    engine.midi().setProtocol(daw::midi::ControlSurfaceProtocol::HUI);

    // 2. Save complete project to temporary file
    const auto tempFile = std::filesystem::temp_directory_path() / "broadcastdaw_test_session.bdaw.json";
    std::string err;
    REQUIRE(daw::project::ProjectSession::saveToFile(tempFile.string(), engine, scenes, &err));

    // 3. Wipe / scramble engine & scenes completely
    engine.mixer().setInputName(0, "SCRAMBLED");
    engine.mixer().inputParams(0).faderDb.store(-40.0f);
    engine.mixer().inputParams(1).faderDb.store(-40.0f);
    engine.mixer().mixMinusParams(0).excludeInputMask.store(0);
    engine.mixer().setLowLatencyMode(false);
    engine.patchbay().resetToDefaults();
    engine.recorder().setTrackArmed(1, false);
    engine.midi().clearMappings();
    engine.midi().setProtocol(daw::midi::ControlSurfaceProtocol::MackieControlMCU);
    scenes.clear();
    scenes.setRecallSafe(daw::project::SceneRecallSafe{});

    // 4. Reload project and verify 100% lossless restoration
    REQUIRE(daw::project::ProjectSession::loadFromFile(tempFile.string(), engine, scenes, &err));

    REQUIRE(engine.mixer().inputName(0) == "Host_Main");
    REQUIRE(engine.mixer().inputName(1) == "Guest_Remote");
    REQUIRE(engine.mixer().inputParams(0).faderDb.load() == Catch::Approx(1.5f));
    REQUIRE(engine.mixer().inputParams(1).faderDb.load() == Catch::Approx(-6.0f));
    REQUIRE(engine.mixer().masterParams().faderDb.load() == Catch::Approx(-4.0f));
    REQUIRE(engine.mixer().mixMinusParams(0).excludeInputMask.load() == (1u << 1));
    REQUIRE(engine.mixer().talkbackParams().sourceInputCh.load() == 3);
    REQUIRE(engine.mixer().talkbackParams().gainDb.load() == Catch::Approx(2.5f));
    REQUIRE(engine.mixer().isLowLatencyMode() == true);
    REQUIRE(engine.mixer().lowLatencyThresholdMs() == Catch::Approx(3.5f));

    const auto hw6 = engine.patchbay().getHardwareOutputRoute(6);
    REQUIRE(hw6.bus == daw::audio::OutputBusSource::MixMinus1);
    REQUIRE(hw6.leg == 0);

    REQUIRE(engine.recorder().isTrackArmed(1) == true);
    REQUIRE(engine.recorder().trackTapPoint(1) == daw::recorder::RecordTapPoint::PostFxPreFader);

    REQUIRE(engine.midi().protocol() == daw::midi::ControlSurfaceProtocol::HUI);
    REQUIRE(engine.midi().mappings().size() == 1);
    REQUIRE(engine.midi().mappings()[0].controllerOrNote == 74);

    REQUIRE(scenes.sceneCount() == 2);
    REQUIRE(scenes.sceneName(0) == "Intro");
    REQUIRE(scenes.sceneName(1) == "Interview");
    REQUIRE(scenes.recallSafe().inputSafe[0] == true);
    REQUIRE(scenes.recallSafe().masterSafe == true);

    std::error_code ec;
    std::filesystem::remove(tempFile, ec);
}
