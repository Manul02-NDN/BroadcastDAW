#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <crosslink/crosslink_types.h>

namespace daw::clink {

constexpr uint32_t kMaxCrossLinkChannels = CL_AUDIO_MAX_CHANNELS;  // 64

enum class CrossLinkCodec : int32_t {
    Pcm32F    = 0,
    Pcm24     = 1,
    Pcm16     = 2,
    Opus256   = 3,
    Opus192   = 4,
    Opus128   = 5,
    Opus96    = 6,
    Opus64    = 7,
    ImaAdpcm  = 8
};

struct CrossLinkLinkConfig {
    std::string nodeName = "BroadcastDAW";
    std::string bindIp = "0.0.0.0";
    std::string secondaryBindIp;
    std::string destIp = "127.0.0.1";

    uint16_t rxPort = 5004;
    uint16_t txDestPort = 5004;
    uint16_t discoveryPort = 5021;

    int32_t sampleRate = 48000;      // 48000 or 96000
    int32_t numRxChannels = 16;      // 1..64
    int32_t numTxChannels = 16;      // 1..64
    uint32_t latencyMs = 10;         // 2..2000 ms
    bool adaptiveJitter = true;      // true=Adaptive (Wi-Fi), false=Fixed (Ethernet)
    bool enableDiscovery = true;

    int32_t audioCodec = static_cast<int32_t>(CrossLinkCodec::Pcm32F);
    int32_t audioBitrateKbps = 0;    // 0 = Lossless/codec profile
    bool wifiRedundancy = false;
    uint32_t wifiStaggerUs = 1500;
};

struct CrossLinkDiscoveredNode {
    std::string ip;
    std::string name;
    std::string hostname;
    std::string audioDriver;
    std::string os;
    uint16_t rxPort = 0;
    uint16_t txPort = 0;
    uint16_t channels = 0;
    bool duplex = false;
    bool driverConnected = false;
    uint32_t rttMs = 0;
};

struct CrossLinkNetInterface {
    std::string id;
    std::string systemName;
    std::string friendlyName;
    std::string ipv4Address;
    std::string subnetMask;
    std::string macAddress;
    uint8_t type = CL_NET_IFACE_OTHER;
    bool isUp = false;
    uint32_t linkSpeedMbps = 0;
};

struct CrossLinkLinkStats {
    bool rxRunning = false;
    bool txRunning = false;
    uint16_t rxBoundPort = 0;
    uint16_t txBoundPort = 0;

    bool clockSynced = false;
    uint32_t rttUs = 0;
    double clockSkewPpm = 0.0;
    double effectiveLatencyMs = 0.0;
    uint32_t effectiveTargetMs = 0;
    bool adaptiveJitter = true;

    double rxKbps = 0.0;
    double txKbps = 0.0;
    uint64_t rxPackets = 0;
    uint64_t txPackets = 0;
    uint64_t rxLostPackets = 0;
    uint64_t rxFecRecovered = 0;
    uint64_t rxNackRecovered = 0;
    uint64_t txFecPackets = 0;
    uint64_t txRetransmits = 0;
    uint64_t failoverPackets = 0;
    uint64_t secondaryBytes = 0;

    uint32_t rxRingFillFrames = 0;
    uint32_t txRingFillFrames = 0;
    uint64_t rxBridgeUnderruns = 0;
    uint64_t rxBridgeOverruns = 0;
    uint64_t txBridgeUnderruns = 0;
    uint64_t txBridgeOverruns = 0;

    // Fractional Clock-Drift Auto-Sync (ASRC) telemetry
    bool driftAutoSyncEnabled = true;
    double driftSyncRatio = 1.0;
    double driftSyncPpm = 0.0;

    // CrossLink MIDI 2.0 over IP telemetry
    uint64_t midiTxEvents = 0;
    uint64_t midiRxEvents = 0;
    uint32_t activeMidiNotes = 0;
    uint64_t streamEpochResets = 0;
    bool midiOnlyMode = false;
    CL_MidiDejitterStats midiDejitter{};
};

}  // namespace daw::clink
