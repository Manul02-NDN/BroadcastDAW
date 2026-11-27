#include <array>
#include <chrono>
#include <cmath>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/RtAudioSafety.h"
#include "crosslink/CrossLinkEngine.h"

TEST_CASE("CrossLinkEngine ABI check, LAN Discovery, and 8-channel RT-safe AoIP loopback", "[crosslink][integration]") {
    REQUIRE(daw::clink::CrossLinkEngine::checkAbi());
    REQUIRE_FALSE(daw::clink::CrossLinkEngine::sdkVersion().empty());

    daw::clink::CrossLinkEngine cl;
    cl.prepare(48000.0, 128);

    constexpr uint16_t kTestDiscPort = 15241;
    daw::clink::CrossLinkLinkConfig cfg{};
    cfg.nodeName = "BroadcastDAW_TestNode";
    cfg.bindIp = "0.0.0.0";
    cfg.destIp = "127.0.0.1";
    cfg.rxPort = 0;  // ephemeral port to avoid collisions
    cfg.discoveryPort = kTestDiscPort;
    cfg.sampleRate = 48000;
    cfg.numRxChannels = 8;
    cfg.numTxChannels = 8;
    cfg.latencyMs = 10;
    cfg.adaptiveJitter = false;  // Fixed Ethernet mode for deterministic local test
    cfg.enableDiscovery = true;
    cfg.audioCodec = static_cast<int32_t>(daw::clink::CrossLinkCodec::Pcm32F);

    std::string err;
    REQUIRE(cl.startRx(cfg, &err));
    const uint16_t boundPort = cl.stats().rxBoundPort;
    REQUIRE(boundPort > 0);

    // 1. Verify native LAN Discovery discovers our active BroadcastDAW receiver node
    const auto nodes = daw::clink::CrossLinkEngine::discoverNodes(350, kTestDiscPort);
    bool foundSelf = false;
    for (const auto& n : nodes) {
        if (n.name == "BroadcastDAW_TestNode" && n.rxPort == boundPort) {
            foundSelf = true;
            break;
        }
    }
    REQUIRE(foundSelf);

    // 2. Start TX pointing to local RX bound port
    cfg.txDestPort = boundPort;
    REQUIRE(cl.startTx(cfg, &err));

    constexpr uint32_t kCh = 8;
    constexpr uint32_t kBlock = 128;
    std::array<std::vector<float>, kCh> txBufs;
    std::array<std::vector<float>, kCh> rxBufs;
    std::array<const float*, kCh> txPtrs{};
    std::array<float*, kCh> rxPtrs{};

    for (uint32_t c = 0; c < kCh; ++c) {
        txBufs[c].resize(kBlock, 0.0f);
        rxBufs[c].resize(kBlock, 0.0f);
        txPtrs[c] = txBufs[c].data();
        rxPtrs[c] = rxBufs[c].data();
    }

    // 3. Stream RT blocks and confirm ZERO heap allocations on the RT thread + audio received back
    double phase = 0.0;
    constexpr double kInc = 2.0 * 3.14159265358979323846 * 1000.0 / 48000.0;
    float maxRxAbs = 0.0f;

    daw::core::RtAllocTracker::reset();
    for (int iter = 0; iter < 120; ++iter) {
        for (uint32_t i = 0; i < kBlock; ++i) {
            const float s = 0.4f * static_cast<float>(std::sin(phase));
            phase += kInc;
            for (uint32_t c = 0; c < kCh; ++c) {
                txBufs[c][i] = s;
            }
        }

        {
            daw::core::ScopedRtThreadMarker rt;
            cl.writeTxAudioRT(txPtrs.data(), kCh, kBlock);
            cl.readRxAudioRT(rxPtrs.data(), kCh, kBlock);
        }

        for (uint32_t i = 0; i < kBlock; ++i) {
            maxRxAbs = std::max(maxRxAbs, std::fabs(rxBufs[0][i]));
        }

        if (maxRxAbs > 0.1f && cl.stats().rxPackets > 5) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }

    REQUIRE(daw::core::RtAllocTracker::count() == 0);
    const auto st = cl.stats();
    REQUIRE(st.txPackets > 0);
    REQUIRE(st.rxPackets > 0);
    REQUIRE(maxRxAbs > 0.1f);

    // 4. Verify live parameter controls succeed while streaming
    REQUIRE(cl.setLatencyMs(15));
    REQUIRE(cl.setAdaptiveJitter(true));
    REQUIRE(cl.setWifiRedundancy(true, 1500));
    REQUIRE(cl.setAudioCodec(static_cast<int32_t>(daw::clink::CrossLinkCodec::Opus256)));

    cl.stopAll();
    REQUIRE_FALSE(cl.isRxRunning());
    REQUIRE_FALSE(cl.isTxRunning());
}
