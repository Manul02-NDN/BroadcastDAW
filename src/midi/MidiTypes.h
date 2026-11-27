#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace daw::midi {

enum class MidiSourceOrigin : uint8_t {
    Hardware = 0,
    VirtualPort = 1,
    CrossLinkIp = 2
};

enum class ControlSurfaceProtocol : int {
    CustomLearnOnly = 0,
    MackieControlMCU = 1,
    HUI = 2
};

enum class MidiMessageKind : int {
    ControlChange7Bit = 0,
    ControlChange14Bit = 1,
    PitchBend14Bit = 2,
    NoteToggle = 3,
    NoteMomentary = 4,
    RelativeTwosComp = 5
};

enum class MidiCurve : int {
    Linear = 0,
    Logarithmic = 1,
    BroadcastFaderDb = 2
};

enum class MidiTargetType : int {
    InputFader = 0,
    InputTrim = 1,
    InputPan = 2,
    InputMute = 3,
    InputSolo = 4,
    InputRecArm = 5,
    InputHpf = 6,
    InputPhase = 7,
    SubgroupFader = 8,
    SubgroupMute = 9,
    SubgroupSolo = 10,
    AuxFader = 11,
    AuxMute = 12,
    AuxSolo = 13,
    MasterFader = 14,
    MasterMute = 15,
    MasterDim = 16,
    MonitorLevel = 17,
    MonitorMute = 18,
    MonitorDim = 19,
    MonitorMono = 20,
    PluginParameter = 21,
    TransportRecordToggle = 22,
    TransportDropMarker = 23,
    TransportVsPlayToggle = 24,
    TransportVsStop = 25,
    ClearAllSolos = 26
};

struct MidiTarget {
    MidiTargetType type = MidiTargetType::InputFader;
    int channelIndex = 0;   // Input 0..31, Subgroup 0..3, Aux 0..3
    int slotIndex = 0;      // For PluginParameter: InsertRack slot 0..7
    int paramIndex = 0;     // For PluginParameter: AudioProcessor parameter index
    int rackScope = 0;      // 0=Input, 1=Subgroup, 2=Aux, 3=Master
};

struct MidiMappingEntry {
    int midiChannel = 1;  // 1..16 (0 = Omni)
    int controllerOrNote = 0;
    int lsbController = -1;  // For 14-bit CC pair (typically MSB + 32)
    MidiMessageKind kind = MidiMessageKind::ControlChange7Bit;
    MidiCurve curve = MidiCurve::BroadcastFaderDb;
    float minNorm = 0.0f;
    float maxNorm = 1.0f;
    bool invert = false;
    bool feedbackEnabled = true;
    MidiTarget target{};
    std::string displayName;
};

// Fixed-size POD pushed lock-free into the RT audio thread for sample-accurate plugin MIDI.
struct RoutedMidiEvent {
    uint8_t status = 0;
    uint8_t data1 = 0;
    uint8_t data2 = 0;
    uint8_t port = 0;  // 0..15
    int32_t sampleOffset = 0;
    MidiSourceOrigin origin = MidiSourceOrigin::Hardware;
};

struct MidiActivityLogEntry {
    bool outgoing = false;
    MidiSourceOrigin origin = MidiSourceOrigin::Hardware;
    std::string portName;
    std::string summary;
    uint8_t status = 0;
    uint8_t data1 = 0;
    uint8_t data2 = 0;
};

struct MidiDeviceEntry {
    std::string identifier;
    std::string name;
    bool enabled = false;
};

// ---- Pure 7-bit / 14-bit & Broadcast Fader Math Helpers ----

inline float decode7Bit(uint8_t v) noexcept {
    return std::clamp(static_cast<float>(v & 0x7Fu) / 127.0f, 0.0f, 1.0f);
}

inline uint8_t encode7Bit(float norm) noexcept {
    return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lrint(std::clamp(norm, 0.0f, 1.0f) * 127.0f)), 0, 127));
}

// MIDI Pitch Bend 14-bit: data1 = LSB (7-bit), data2 = MSB (7-bit), range 0..16383
inline float decode14BitPitchBend(uint8_t lsb, uint8_t msb) noexcept {
    const int val = (static_cast<int>(msb & 0x7Fu) << 7) | static_cast<int>(lsb & 0x7Fu);
    return std::clamp(static_cast<float>(val) / 16383.0f, 0.0f, 1.0f);
}

inline void encode14BitPitchBend(float norm, uint8_t& outLsb, uint8_t& outMsb) noexcept {
    const int val = std::clamp(static_cast<int>(std::lrint(std::clamp(norm, 0.0f, 1.0f) * 16383.0f)), 0, 16383);
    outLsb = static_cast<uint8_t>(val & 0x7F);
    outMsb = static_cast<uint8_t>((val >> 7) & 0x7F);
}

inline float decode14BitCC(uint8_t msb, uint8_t lsb) noexcept {
    return decode14BitPitchBend(lsb, msb);
}

inline void encode14BitCC(float norm, uint8_t& outMsb, uint8_t& outLsb) noexcept {
    encode14BitPitchBend(norm, outLsb, outMsb);
}

// Relative encoder 2's complement (1..63 = +1..+63, 65..127 = -63..-1)
inline int decodeRelativeTwosComp(uint8_t raw) noexcept {
    const int v = raw & 0x7F;
    if (v == 0) return 0;
    if (v < 64) return v;
    return v - 128;
}

// MCU V-Pot relative sign-bit encoding (1..63 = CW +1..+63, 65..127 = CCW -1..-63)
inline int decodeMcuRelativeSignBit(uint8_t raw) noexcept {
    const int v = raw & 0x7F;
    if (v == 0 || v == 64) return 0;
    return (v < 64) ? v : -(v - 64);
}

// Broadcast console fader taper: 0.0 -> -96 dB (mute), ~0.75 -> 0.0 dB (unity), 1.0 -> +12 dB
inline float normToBroadcastFaderDb(float norm) noexcept {
    const float x = std::clamp(norm, 0.0f, 1.0f);
    if (x <= 0.002f) return -96.0f;
    // Piecewise broadcast taper (0.75 == 0.0 dB unity, matching SSL / MCU console scales)
    if (x >= 0.75f) {
        return ((x - 0.75f) / 0.25f) * 12.0f;
    }
    // Smooth logarithmic rolloff from 0 dB down to -60 dB at x=0.05 and -96 dB at 0
    const float t = x / 0.75f;  // 0..1
    return -96.0f + 96.0f * std::pow(t, 0.36f);
}

inline float broadcastFaderDbToNorm(float db) noexcept {
    if (!std::isfinite(db) || db <= -95.5f) return 0.0f;
    if (db >= 12.0f) return 1.0f;
    if (db >= 0.0f) {
        return 0.75f + (db / 12.0f) * 0.25f;
    }
    const float u = std::clamp((db + 96.0f) / 96.0f, 0.0f, 1.0f);
    return 0.75f * std::pow(u, 1.0f / 0.36f);
}

inline float applyMidiCurve(float rawNorm, MidiCurve curve, float minNorm, float maxNorm, bool invert) noexcept {
    float x = std::clamp(rawNorm, 0.0f, 1.0f);
    if (invert) x = 1.0f - x;
    if (curve == MidiCurve::Logarithmic) {
        x = x * x;
    }
    return minNorm + x * (maxNorm - minNorm);
}

inline std::string targetToDisplayString(const MidiTarget& t) {
    switch (t.type) {
        case MidiTargetType::InputFader:            return "Ch " + std::to_string(t.channelIndex + 1) + " Fader";
        case MidiTargetType::InputTrim:             return "Ch " + std::to_string(t.channelIndex + 1) + " Trim";
        case MidiTargetType::InputPan:              return "Ch " + std::to_string(t.channelIndex + 1) + " Pan";
        case MidiTargetType::InputMute:             return "Ch " + std::to_string(t.channelIndex + 1) + " Mute";
        case MidiTargetType::InputSolo:             return "Ch " + std::to_string(t.channelIndex + 1) + " Solo";
        case MidiTargetType::InputRecArm:           return "Ch " + std::to_string(t.channelIndex + 1) + " Rec Arm";
        case MidiTargetType::InputHpf:              return "Ch " + std::to_string(t.channelIndex + 1) + " HPF";
        case MidiTargetType::InputPhase:            return "Ch " + std::to_string(t.channelIndex + 1) + " Phase";
        case MidiTargetType::SubgroupFader:         return "Subgroup " + std::to_string(t.channelIndex + 1) + " Fader";
        case MidiTargetType::SubgroupMute:          return "Subgroup " + std::to_string(t.channelIndex + 1) + " Mute";
        case MidiTargetType::SubgroupSolo:          return "Subgroup " + std::to_string(t.channelIndex + 1) + " Solo";
        case MidiTargetType::AuxFader:              return "Aux " + std::to_string(t.channelIndex + 1) + " Fader";
        case MidiTargetType::AuxMute:               return "Aux " + std::to_string(t.channelIndex + 1) + " Mute";
        case MidiTargetType::AuxSolo:               return "Aux " + std::to_string(t.channelIndex + 1) + " Solo";
        case MidiTargetType::MasterFader:           return "Master PGM Fader";
        case MidiTargetType::MasterMute:            return "Master PGM Mute";
        case MidiTargetType::MasterDim:             return "Master PGM Dim";
        case MidiTargetType::MonitorLevel:          return "Monitor / Cue Level";
        case MidiTargetType::MonitorMute:           return "Monitor / Cue Mute";
        case MidiTargetType::MonitorDim:            return "Monitor / Cue Dim";
        case MidiTargetType::MonitorMono:           return "Monitor / Cue Mono";
        case MidiTargetType::PluginParameter:
            return "Plugin [Ch " + std::to_string(t.channelIndex + 1) + " S" + std::to_string(t.slotIndex + 1) +
                   " P" + std::to_string(t.paramIndex) + "]";
        case MidiTargetType::TransportRecordToggle: return "Transport: Record Toggle";
        case MidiTargetType::TransportDropMarker:   return "Transport: Drop Cue Marker";
        case MidiTargetType::TransportVsPlayToggle: return "Transport: VS Play/Pause";
        case MidiTargetType::TransportVsStop:       return "Transport: VS Stop";
        case MidiTargetType::ClearAllSolos:         return "Broadcast: Clear All Solos";
    }
    return "Unknown";
}

}  // namespace daw::midi
