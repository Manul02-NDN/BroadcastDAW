#include "midi/MidiControlEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>

#include "audio/mixer/BroadcastMixerGraph.h"
#include "recorder/MultitrackRecorder.h"

namespace daw::midi {

namespace {

uint64_t steadyNowUs() noexcept {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

std::string summarizeMidiBytes(uint8_t st, uint8_t d1, uint8_t d2) {
    char buf[64];
    const uint8_t type = st & 0xF0u;
    const int ch = (st & 0x0Fu) + 1;
    switch (type) {
        case 0x80: std::snprintf(buf, sizeof(buf), "Ch%d NoteOff %u vel=%u", ch, d1, d2); break;
        case 0x90: std::snprintf(buf, sizeof(buf), "Ch%d NoteOn %u vel=%u", ch, d1, d2); break;
        case 0xB0: std::snprintf(buf, sizeof(buf), "Ch%d CC %u val=%u", ch, d1, d2); break;
        case 0xE0: {
            const int pb = (static_cast<int>(d2 & 0x7Fu) << 7) | static_cast<int>(d1 & 0x7Fu);
            std::snprintf(buf, sizeof(buf), "Ch%d PitchBend %d", ch, pb);
            break;
        }
        default:
            std::snprintf(buf, sizeof(buf), "Raw %02X %02X %02X", st, d1, d2);
            break;
    }
    return buf;
}

}  // namespace

MidiControlEngine::MidiControlEngine(daw::audio::BroadcastMixerGraph& mixer,
                                     daw::recorder::MultitrackRecorder& recorder,
                                     daw::clink::CrossLinkEngine& crossLink)
    : mixer_(mixer), recorder_(recorder), crossLink_(crossLink) {
    invalidateFeedbackCache();
}

MidiControlEngine::~MidiControlEngine() {
    shutdown();
}

void MidiControlEngine::initialize(bool createVirtualPorts) {
    crossLink_.setMidiRxCallback([this](const CL_MidiEvent& ev) {
        handleCrossLinkMidiEvent(ev);
    });

#if defined(__APPLE__) || defined(__linux__)
    if (createVirtualPorts) {
        std::lock_guard<std::mutex> lk(devMu_);
        if (!virtualIn_) {
            virtualIn_ = juce::MidiInput::createNewDevice("BroadcastDAW Virtual In", this);
            if (virtualIn_) virtualIn_->start();
        }
        if (!virtualOut_) {
            virtualOut_ = juce::MidiOutput::createNewDevice("BroadcastDAW Virtual Out");
        }
    }
#else
    (void)createVirtualPorts;
#endif
}

void MidiControlEngine::shutdown() {
    crossLink_.setMidiRxCallback(nullptr);
    std::lock_guard<std::mutex> lk(devMu_);
    for (auto& [id, in] : openInputs_) {
        if (in) in->stop();
    }
    openInputs_.clear();
    openOutputs_.clear();
    if (virtualIn_) {
        virtualIn_->stop();
        virtualIn_.reset();
    }
    virtualOut_.reset();
}

std::vector<MidiDeviceEntry> MidiControlEngine::availableInputDevices() const {
    const auto devs = juce::MidiInput::getAvailableDevices();
    std::lock_guard<std::mutex> lk(devMu_);
    std::vector<MidiDeviceEntry> out;
    for (const auto& d : devs) {
        if (d.name == "BroadcastDAW Virtual Out") continue;  // skip our own virtual output loopback
        const std::string id = d.identifier.toStdString();
        out.push_back({id, d.name.toStdString(), openInputs_.find(id) != openInputs_.end()});
    }
    return out;
}

std::vector<MidiDeviceEntry> MidiControlEngine::availableOutputDevices() const {
    const auto devs = juce::MidiOutput::getAvailableDevices();
    std::lock_guard<std::mutex> lk(devMu_);
    std::vector<MidiDeviceEntry> out;
    for (const auto& d : devs) {
        if (d.name == "BroadcastDAW Virtual In") continue;
        const std::string id = d.identifier.toStdString();
        out.push_back({id, d.name.toStdString(), openOutputs_.find(id) != openOutputs_.end()});
    }
    return out;
}

bool MidiControlEngine::setInputDeviceEnabled(const std::string& identifier, bool enabled) {
    std::lock_guard<std::mutex> lk(devMu_);
    if (!enabled) {
        auto it = openInputs_.find(identifier);
        if (it != openInputs_.end()) {
            if (it->second) it->second->stop();
            openInputs_.erase(it);
        }
        return true;
    }
    if (openInputs_.find(identifier) != openInputs_.end()) return true;
    auto dev = juce::MidiInput::openDevice(identifier, this);
    if (!dev) return false;
    dev->start();
    openInputs_[identifier] = std::move(dev);
    return true;
}

bool MidiControlEngine::setOutputDeviceEnabled(const std::string& identifier, bool enabled) {
    std::lock_guard<std::mutex> lk(devMu_);
    if (!enabled) {
        openOutputs_.erase(identifier);
        return true;
    }
    if (openOutputs_.find(identifier) != openOutputs_.end()) return true;
    auto dev = juce::MidiOutput::openDevice(identifier);
    if (!dev) return false;
    openOutputs_[identifier] = std::move(dev);
    invalidateFeedbackCache();
    return true;
}

void MidiControlEngine::setBankOffset(int offset) noexcept {
    const int maxBank = std::max(0, mixer_.activeInputCount() - 8);
    bankOffset_.store(std::clamp(offset, 0, maxBank), std::memory_order_relaxed);
    invalidateFeedbackCache();
}

void MidiControlEngine::invalidateFeedbackCache() {
    std::lock_guard<std::mutex> lk(fbMu_);
    lastMcuFader14_.fill(-1);
    lastMcuMuteLed_.fill(-1);
    lastMcuSoloLed_.fill(-1);
    lastMcuRecLed_.fill(-1);
    lastMcuRecTransportLed_ = -1;
    lastCustomFeedbackVals_.clear();
}

void MidiControlEngine::setOutgoingMidiTap(OutgoingMidiTap tap) {
    std::lock_guard<std::mutex> lk(fbMu_);
    outgoingTap_ = std::move(tap);
}

void MidiControlEngine::armMidiLearn(const MidiTarget& target) {
    std::lock_guard<std::mutex> lk(mapMu_);
    learnTarget_ = target;
    learnArmed_.store(true, std::memory_order_release);
}

void MidiControlEngine::cancelMidiLearn() {
    learnArmed_.store(false, std::memory_order_release);
}

MidiTarget MidiControlEngine::pendingLearnTarget() const {
    std::lock_guard<std::mutex> lk(mapMu_);
    return learnTarget_;
}

void MidiControlEngine::addMapping(const MidiMappingEntry& entry) {
    std::lock_guard<std::mutex> lk(mapMu_);
    MidiMappingEntry copy = entry;
    if (copy.displayName.empty()) copy.displayName = targetToDisplayString(copy.target);
    mappings_.push_back(std::move(copy));
    invalidateFeedbackCache();
}

void MidiControlEngine::removeMapping(size_t index) {
    std::lock_guard<std::mutex> lk(mapMu_);
    if (index < mappings_.size()) {
        mappings_.erase(mappings_.begin() + static_cast<std::ptrdiff_t>(index));
        invalidateFeedbackCache();
    }
}

void MidiControlEngine::clearMappings() {
    std::lock_guard<std::mutex> lk(mapMu_);
    mappings_.clear();
    invalidateFeedbackCache();
}

std::vector<MidiMappingEntry> MidiControlEngine::mappings() const {
    std::lock_guard<std::mutex> lk(mapMu_);
    return mappings_;
}

// ============================================================================
// Incoming MIDI Handlers (CoreMIDI + Virtual Port + CrossLink MIDI 2.0 over IP)
// ============================================================================
void MidiControlEngine::handleIncomingMidiMessage(juce::MidiInput* source, const juce::MidiMessage& message) {
    const bool isVirt = (source != nullptr && virtualIn_ != nullptr && source == virtualIn_.get());
    const std::string name = source ? source->getName().toStdString() : "MIDI In";
    processIncomingMidiMessage(message,
                               isVirt ? MidiSourceOrigin::VirtualPort : MidiSourceOrigin::Hardware,
                               0, 0, name);
}

void MidiControlEngine::handleCrossLinkMidiEvent(const CL_MidiEvent& ev) {
    if (!crossLinkMidiEnabled_.load(std::memory_order_relaxed)) return;
    juce::MidiMessage msg(static_cast<int>(ev.status), static_cast<int>(ev.data1), static_cast<int>(ev.data2));
    processIncomingMidiMessage(msg,
                               MidiSourceOrigin::CrossLinkIp,
                               ev.port,
                               ev.block_offset_frames,
                               "CrossLink P" + std::to_string(ev.port + 1));
}

void MidiControlEngine::processIncomingMidiMessage(const juce::MidiMessage& msg,
                                                   MidiSourceOrigin origin,
                                                   uint8_t port,
                                                   int32_t sampleOffset,
                                                   const std::string& sourceName) {
    totalRxEvents_.fetch_add(1, std::memory_order_relaxed);

    // 1. Handle MIDI Clock (0xF8) & MMC SysEx first
    if (msg.isMidiClock() || msg.isMidiStart() || msg.isMidiStop() || msg.isMidiContinue() || msg.isSysEx()) {
        handleMidiClockAndMmc(msg);
        return;
    }

    const uint8_t* raw = msg.getRawData();
    const int rawSize = msg.getRawDataSize();
    if (!raw || rawSize < 2) return;

    const uint8_t st = raw[0];
    const uint8_t d1 = raw[1];
    const uint8_t d2 = (rawSize >= 3) ? raw[2] : 0;

    pushActivityLog(false, origin, sourceName, st, d1, d2);

    // 2. Forward to RT audio thread for sample-accurate VST3/AU plugin MIDI (lock-free!)
    RoutedMidiEvent rtEv{};
    rtEv.status = st;
    rtEv.data1 = d1;
    rtEv.data2 = d2;
    rtEv.port = port;
    rtEv.sampleOffset = sampleOffset;
    rtEv.origin = origin;
    pluginMidiQueue_.push(rtEv);

    // Optional bridge of local hardware/virtual MIDI out over CrossLink MIDI 2.0
    if (origin != MidiSourceOrigin::CrossLinkIp &&
        forwardLocalToCrossLink_.load(std::memory_order_relaxed) &&
        crossLink_.isTxRunning()) {
        crossLink_.sendMidi(st, d1, d2, port, 0);
    }

    // 3. MIDI Learn capture (highest priority when armed)
    if (learnArmed_.load(std::memory_order_acquire)) {
        if (tryCompleteMidiLearn(msg)) return;
    }

    // 4. Custom MIDI Learn Mappings
    dispatchCustomMappings(msg);

    // 5. Built-in Control Surface Protocol (MCU / HUI)
    const auto proto = protocol();
    if (proto == ControlSurfaceProtocol::MackieControlMCU) {
        dispatchMcuMessage(msg);
    } else if (proto == ControlSurfaceProtocol::HUI) {
        dispatchHuiMessage(msg);
    }
}

void MidiControlEngine::handleMidiClockAndMmc(const juce::MidiMessage& msg) {
    if (msg.isMidiClock()) {
        const uint64_t now = steadyNowUs();
        const uint64_t prev = lastClockTickUs_.exchange(now, std::memory_order_relaxed);
        if (prev > 0 && now > prev) {
            const uint64_t dt = now - prev;
            if (dt >= 4000 && dt <= 250000) {
                // 24 MIDI Clock pulses per quarter note -> BPM = 60e6 / (dt * 24)
                const double instBpm = 60'000'000.0 / (static_cast<double>(dt) * 24.0);
                const double cur = detectedBpm_.load(std::memory_order_relaxed);
                detectedBpm_.store(cur > 1.0 ? (cur * 0.9 + instBpm * 0.1) : instBpm,
                                   std::memory_order_relaxed);
            }
        }
        return;
    }

    if (msg.isMidiStart() || msg.isMidiContinue()) {
        recorder_.playVirtualSoundcheck();
        return;
    }
    if (msg.isMidiStop()) {
        recorder_.pauseVirtualSoundcheck();
        return;
    }

    // MMC SysEx: F0 7F <device_id> 06 <command> F7
    if (msg.isSysEx()) {
        const uint8_t* d = msg.getSysExData();
        const int sz = msg.getSysExDataSize();
        if (d && sz >= 4 && d[0] == 0x7F && d[2] == 0x06) {
            const uint8_t mmcCmd = d[3];
            if (mmcCmd == 0x01) {
                recorder_.stopVirtualSoundcheck();
            } else if (mmcCmd == 0x02 || mmcCmd == 0x03) {
                recorder_.playVirtualSoundcheck();
            } else if (mmcCmd == 0x06) {
                if (!recorder_.isRecording() && onTransportRecordToggle) onTransportRecordToggle();
            } else if (mmcCmd == 0x07) {
                if (recorder_.isRecording()) recorder_.stopRecording();
            }
        }
    }
}

bool MidiControlEngine::tryCompleteMidiLearn(const juce::MidiMessage& msg) {
    if (!msg.isController() && !msg.isPitchWheel() && !(msg.isNoteOn() && msg.getVelocity() > 0)) {
        return false;
    }

    std::lock_guard<std::mutex> lk(mapMu_);
    if (!learnArmed_.exchange(false, std::memory_order_acq_rel)) return false;

    MidiMappingEntry entry{};
    entry.midiChannel = msg.getChannel();
    entry.target = learnTarget_;
    entry.displayName = targetToDisplayString(learnTarget_);
    entry.feedbackEnabled = true;

    const bool isButtonTarget =
        (learnTarget_.type == MidiTargetType::InputMute || learnTarget_.type == MidiTargetType::InputSolo ||
         learnTarget_.type == MidiTargetType::InputRecArm || learnTarget_.type == MidiTargetType::InputHpf ||
         learnTarget_.type == MidiTargetType::InputPhase || learnTarget_.type == MidiTargetType::SubgroupMute ||
         learnTarget_.type == MidiTargetType::SubgroupSolo || learnTarget_.type == MidiTargetType::AuxMute ||
         learnTarget_.type == MidiTargetType::AuxSolo || learnTarget_.type == MidiTargetType::MasterMute ||
         learnTarget_.type == MidiTargetType::MasterDim || learnTarget_.type == MidiTargetType::MonitorMute ||
         learnTarget_.type == MidiTargetType::MonitorDim || learnTarget_.type == MidiTargetType::MonitorMono ||
         learnTarget_.type == MidiTargetType::TransportRecordToggle ||
         learnTarget_.type == MidiTargetType::TransportDropMarker ||
         learnTarget_.type == MidiTargetType::TransportVsPlayToggle ||
         learnTarget_.type == MidiTargetType::TransportVsStop ||
         learnTarget_.type == MidiTargetType::ClearAllSolos);

    if (msg.isPitchWheel()) {
        entry.kind = MidiMessageKind::PitchBend14Bit;
        entry.controllerOrNote = 0;
        entry.curve = MidiCurve::BroadcastFaderDb;
    } else if (msg.isController()) {
        entry.kind = MidiMessageKind::ControlChange7Bit;
        entry.controllerOrNote = msg.getControllerNumber();
        entry.curve = isButtonTarget ? MidiCurve::Linear : MidiCurve::BroadcastFaderDb;
    } else if (msg.isNoteOn()) {
        entry.kind = MidiMessageKind::NoteToggle;
        entry.controllerOrNote = msg.getNoteNumber();
        entry.curve = MidiCurve::Linear;
    }

    mappings_.push_back(std::move(entry));
    invalidateFeedbackCache();
    return true;
}

void MidiControlEngine::dispatchCustomMappings(const juce::MidiMessage& msg) {
    // Update 14-bit CC MSB cache if CC 0..31 arrives
    if (msg.isController()) {
        const int ch = std::clamp(msg.getChannel() - 1, 0, 15);
        const int cc = msg.getControllerNumber();
        if (cc >= 0 && cc < 32) {
            std::lock_guard<std::mutex> lk(mapMu_);
            cc14MsbCache_[static_cast<size_t>(ch)][static_cast<size_t>(cc)] =
                static_cast<uint8_t>(msg.getControllerValue() & 0x7F);
        }
    }

    std::vector<MidiMappingEntry> copy;
    {
        std::lock_guard<std::mutex> lk(mapMu_);
        copy = mappings_;
    }

    const int ch = msg.getChannel();
    const uint8_t* raw = msg.getRawData();
    const uint8_t d1 = raw[1];
    const uint8_t d2 = (msg.getRawDataSize() >= 3) ? raw[2] : 0;

    for (const auto& m : copy) {
        if (m.midiChannel != 0 && m.midiChannel != ch) continue;

        if (m.kind == MidiMessageKind::ControlChange7Bit && msg.isController() &&
            msg.getControllerNumber() == m.controllerOrNote) {
            const float norm = applyMidiCurve(decode7Bit(d2), m.curve, m.minNorm, m.maxNorm, m.invert);
            applyTargetNormalized(m.target, norm, d2 >= 64, d2 >= 64);
        } else if (m.kind == MidiMessageKind::ControlChange14Bit && msg.isController()) {
            const int lsbCc = (m.lsbController >= 0) ? m.lsbController : (m.controllerOrNote + 32);
            if (msg.getControllerNumber() == lsbCc && m.controllerOrNote >= 0 && m.controllerOrNote < 32) {
                uint8_t msb = 0;
                {
                    std::lock_guard<std::mutex> lk(mapMu_);
                    msb = cc14MsbCache_[static_cast<size_t>(std::clamp(ch - 1, 0, 15))]
                                       [static_cast<size_t>(m.controllerOrNote)];
                }
                const float norm = applyMidiCurve(decode14BitCC(msb, d2), m.curve, m.minNorm, m.maxNorm, m.invert);
                applyTargetNormalized(m.target, norm, false, false);
            }
        } else if (m.kind == MidiMessageKind::PitchBend14Bit && msg.isPitchWheel()) {
            const float norm = applyMidiCurve(decode14BitPitchBend(d1, d2), m.curve, m.minNorm, m.maxNorm, m.invert);
            applyTargetNormalized(m.target, norm, false, false);
        } else if (m.kind == MidiMessageKind::RelativeTwosComp && msg.isController() &&
                   msg.getControllerNumber() == m.controllerOrNote) {
            const int delta = decodeRelativeTwosComp(d2);
            const float cur = readTargetNormalized(m.target);
            const float next = std::clamp(cur + static_cast<float>(delta) * (m.invert ? -0.01f : 0.01f),
                                          m.minNorm, m.maxNorm);
            applyTargetNormalized(m.target, next, false, false);
        } else if (m.kind == MidiMessageKind::NoteToggle && msg.isNoteOn() &&
                   msg.getVelocity() > 0 && msg.getNoteNumber() == m.controllerOrNote) {
            applyTargetNormalized(m.target, 1.0f, true, true);
        } else if (m.kind == MidiMessageKind::NoteMomentary &&
                   (msg.isNoteOn() || msg.isNoteOff()) && msg.getNoteNumber() == m.controllerOrNote) {
            const bool pressed = msg.isNoteOn() && msg.getVelocity() > 0;
            applyTargetNormalized(m.target, pressed ? 1.0f : 0.0f, false, pressed);
        }
    }
}

// ============================================================================
// Mackie Control Universal (MCU) Protocol
// ============================================================================
void MidiControlEngine::dispatchMcuMessage(const juce::MidiMessage& msg) {
    const int bank = bankOffset_.load(std::memory_order_relaxed);
    const int maxCh = mixer_.activeInputCount();

    if (msg.isPitchWheel()) {
        const int ch = msg.getChannel();  // 1..8 = strip faders, 9 = Master PGM fader
        const uint8_t* raw = msg.getRawData();
        const float norm = decode14BitPitchBend(raw[1], raw[2]);
        if (ch >= 1 && ch <= 8) {
            const int strip = bank + (ch - 1);
            if (strip < maxCh) {
                mixer_.inputParams(strip).faderDb.store(normToBroadcastFaderDb(norm), std::memory_order_relaxed);
            }
        } else if (ch == 9) {
            mixer_.masterParams().faderDb.store(normToBroadcastFaderDb(norm), std::memory_order_relaxed);
        }
        return;
    }

    if (msg.isController() && msg.getChannel() == 1) {
        const int cc = msg.getControllerNumber();
        if (cc >= 16 && cc <= 23) {
            const int strip = bank + (cc - 16);
            if (strip < maxCh) {
                const int delta = decodeMcuRelativeSignBit(static_cast<uint8_t>(msg.getControllerValue()));
                const float cur = mixer_.inputParams(strip).pan.load(std::memory_order_relaxed);
                mixer_.inputParams(strip).pan.store(std::clamp(cur + static_cast<float>(delta) * 0.05f, -1.0f, 1.0f),
                                                    std::memory_order_relaxed);
            }
        }
        return;
    }

    if (msg.isNoteOn() && msg.getVelocity() > 0 && msg.getChannel() == 1) {
        const int note = msg.getNoteNumber();
        if (note >= 0x00 && note <= 0x07) {
            const int strip = bank + note;
            if (strip < maxCh) {
                const bool cur = recorder_.isTrackArmed(daw::recorder::kRecTrackInputBase + strip);
                recorder_.setTrackArmed(daw::recorder::kRecTrackInputBase + strip, !cur);
            }
        } else if (note >= 0x08 && note <= 0x0F) {
            const int strip = bank + (note - 0x08);
            if (strip < maxCh) {
                const bool cur = mixer_.inputParams(strip).solo.load(std::memory_order_relaxed);
                mixer_.inputParams(strip).solo.store(!cur, std::memory_order_relaxed);
            }
        } else if (note >= 0x10 && note <= 0x17) {
            const int strip = bank + (note - 0x10);
            if (strip < maxCh) {
                const bool cur = mixer_.inputParams(strip).mute.load(std::memory_order_relaxed);
                mixer_.inputParams(strip).mute.store(!cur, std::memory_order_relaxed);
            }
        } else if (note == 0x2E) {
            setBankOffset(bank - 8);
        } else if (note == 0x2F) {
            setBankOffset(bank + 8);
        } else if (note == 0x54) {
            recorder_.dropMarker("MCU Marker");
        } else if (note == 0x5D) {
            recorder_.stopVirtualSoundcheck();
        } else if (note == 0x5E) {
            if (recorder_.virtualSoundcheckStatus().playing) recorder_.pauseVirtualSoundcheck();
            else recorder_.playVirtualSoundcheck();
        } else if (note == 0x5F) {
            if (onTransportRecordToggle) onTransportRecordToggle();
        }
    }
}

// ============================================================================
// HUI Protocol
// ============================================================================
void MidiControlEngine::dispatchHuiMessage(const juce::MidiMessage& msg) {
    if (!msg.isController() || msg.getChannel() != 1) return;

    const int cc = msg.getControllerNumber();
    const uint8_t val = static_cast<uint8_t>(msg.getControllerValue() & 0x7F);
    const int bank = bankOffset_.load(std::memory_order_relaxed);
    const int maxCh = mixer_.activeInputCount();

    if (cc >= 0x00 && cc <= 0x07) {
        huiFaderMsb_[static_cast<size_t>(cc)] = val;
        return;
    }
    if (cc >= 0x20 && cc <= 0x27) {
        const int idx = cc - 0x20;
        const int strip = bank + idx;
        if (strip < maxCh) {
            const float norm = decode14BitCC(huiFaderMsb_[static_cast<size_t>(idx)], val);
            mixer_.inputParams(strip).faderDb.store(normToBroadcastFaderDb(norm), std::memory_order_relaxed);
        }
        return;
    }
    if (cc == 0x0F) {
        huiSelectedZone_ = static_cast<int>(val);
        return;
    }
    if (cc == 0x2F && huiSelectedZone_ >= 0 && huiSelectedZone_ <= 7) {
        const bool pressed = (val & 0x40u) != 0;
        const int port = static_cast<int>(val & 0x07u);
        const int strip = bank + huiSelectedZone_;
        if (pressed && strip < maxCh) {
            if (port == 2) {  // HUI Mute
                const bool cur = mixer_.inputParams(strip).mute.load(std::memory_order_relaxed);
                mixer_.inputParams(strip).mute.store(!cur, std::memory_order_relaxed);
            } else if (port == 3) {  // HUI Solo
                const bool cur = mixer_.inputParams(strip).solo.load(std::memory_order_relaxed);
                mixer_.inputParams(strip).solo.store(!cur, std::memory_order_relaxed);
            } else if (port == 7) {  // HUI Rec Ready
                const bool cur = recorder_.isTrackArmed(daw::recorder::kRecTrackInputBase + strip);
                recorder_.setTrackArmed(daw::recorder::kRecTrackInputBase + strip, !cur);
            }
        }
    }
}

// ============================================================================
// Target Apply & Read (Mixer + Hosted VST3/AU Plugins + Transport)
// ============================================================================
void MidiControlEngine::applyTargetNormalized(const MidiTarget& t, float norm,
                                              bool isToggleEdge, bool isPressed) {
    const float n = std::clamp(norm, 0.0f, 1.0f);
    const int ch = std::clamp(t.channelIndex, 0, daw::audio::kMaxMixerInputs - 1);

    auto toggleOrSet = [&](std::atomic<bool>& flag) {
        if (isToggleEdge) {
            flag.store(!flag.load(std::memory_order_relaxed), std::memory_order_relaxed);
        } else {
            flag.store(isPressed || n >= 0.5f, std::memory_order_relaxed);
        }
    };

    switch (t.type) {
        case MidiTargetType::InputFader:
            mixer_.inputParams(ch).faderDb.store(normToBroadcastFaderDb(n), std::memory_order_relaxed);
            break;
        case MidiTargetType::InputTrim:
            mixer_.inputParams(ch).trimDb.store(-24.0f + n * 48.0f, std::memory_order_relaxed);
            break;
        case MidiTargetType::InputPan:
            mixer_.inputParams(ch).pan.store(-1.0f + n * 2.0f, std::memory_order_relaxed);
            break;
        case MidiTargetType::InputMute:
            toggleOrSet(mixer_.inputParams(ch).mute);
            break;
        case MidiTargetType::InputSolo:
            toggleOrSet(mixer_.inputParams(ch).solo);
            break;
        case MidiTargetType::InputRecArm: {
            const int recIdx = daw::recorder::kRecTrackInputBase + ch;
            const bool next = isToggleEdge ? !recorder_.isTrackArmed(recIdx) : (isPressed || n >= 0.5f);
            recorder_.setTrackArmed(recIdx, next);
            break;
        }
        case MidiTargetType::InputHpf:
            toggleOrSet(mixer_.inputParams(ch).hpfEnabled);
            break;
        case MidiTargetType::InputPhase:
            toggleOrSet(mixer_.inputParams(ch).phaseInvert);
            break;
        case MidiTargetType::SubgroupFader: {
            const int sg = std::clamp(t.channelIndex, 0, daw::audio::kNumSubgroups - 1);
            mixer_.subgroupParams(sg).faderDb.store(normToBroadcastFaderDb(n), std::memory_order_relaxed);
            break;
        }
        case MidiTargetType::SubgroupMute:
            toggleOrSet(mixer_.subgroupParams(std::clamp(t.channelIndex, 0, daw::audio::kNumSubgroups - 1)).mute);
            break;
        case MidiTargetType::SubgroupSolo:
            toggleOrSet(mixer_.subgroupParams(std::clamp(t.channelIndex, 0, daw::audio::kNumSubgroups - 1)).solo);
            break;
        case MidiTargetType::AuxFader: {
            const int a = std::clamp(t.channelIndex, 0, daw::audio::kNumAuxBuses - 1);
            mixer_.auxParams(a).faderDb.store(normToBroadcastFaderDb(n), std::memory_order_relaxed);
            break;
        }
        case MidiTargetType::AuxMute:
            toggleOrSet(mixer_.auxParams(std::clamp(t.channelIndex, 0, daw::audio::kNumAuxBuses - 1)).mute);
            break;
        case MidiTargetType::AuxSolo:
            toggleOrSet(mixer_.auxParams(std::clamp(t.channelIndex, 0, daw::audio::kNumAuxBuses - 1)).solo);
            break;
        case MidiTargetType::MasterFader:
            mixer_.masterParams().faderDb.store(normToBroadcastFaderDb(n), std::memory_order_relaxed);
            break;
        case MidiTargetType::MasterMute:
            toggleOrSet(mixer_.masterParams().mute);
            break;
        case MidiTargetType::MasterDim:
            toggleOrSet(mixer_.masterParams().dim);
            break;
        case MidiTargetType::MonitorLevel:
            mixer_.monitorParams().levelDb.store(normToBroadcastFaderDb(n), std::memory_order_relaxed);
            break;
        case MidiTargetType::MonitorMute:
            toggleOrSet(mixer_.monitorParams().mute);
            break;
        case MidiTargetType::MonitorDim:
            toggleOrSet(mixer_.monitorParams().dim);
            break;
        case MidiTargetType::MonitorMono:
            toggleOrSet(mixer_.monitorParams().monoSum);
            break;
        case MidiTargetType::PluginParameter: {
            daw::plugins::InsertRack* rack = nullptr;
            if (t.rackScope == 0) rack = &mixer_.inputRack(ch);
            else if (t.rackScope == 1) rack = &mixer_.subgroupRack(std::clamp(t.channelIndex, 0, daw::audio::kNumSubgroups - 1));
            else if (t.rackScope == 2) rack = &mixer_.auxRack(std::clamp(t.channelIndex, 0, daw::audio::kNumAuxBuses - 1));
            else if (t.rackScope == 3) rack = &mixer_.masterRack();
            if (rack) {
                if (auto slot = rack->slot(t.slotIndex)) {
                    if (auto* inst = slot->instance()) {
                        const auto& params = inst->getParameters();
                        if (t.paramIndex >= 0 && t.paramIndex < params.size()) {
                            params[t.paramIndex]->setValueNotifyingHost(n);
                        }
                    }
                }
            }
            break;
        }
        case MidiTargetType::TransportRecordToggle:
            if (isToggleEdge || isPressed) {
                if (onTransportRecordToggle) onTransportRecordToggle();
            }
            break;
        case MidiTargetType::TransportDropMarker:
            if (isToggleEdge || isPressed) recorder_.dropMarker("MIDI Marker");
            break;
        case MidiTargetType::TransportVsPlayToggle:
            if (isToggleEdge || isPressed) {
                if (recorder_.virtualSoundcheckStatus().playing) recorder_.pauseVirtualSoundcheck();
                else recorder_.playVirtualSoundcheck();
            }
            break;
        case MidiTargetType::TransportVsStop:
            if (isToggleEdge || isPressed) recorder_.stopVirtualSoundcheck();
            break;
        case MidiTargetType::ClearAllSolos:
            if (isToggleEdge || isPressed) mixer_.clearAllSolos();
            break;
    }
}

float MidiControlEngine::readTargetNormalized(const MidiTarget& t) const {
    const int ch = std::clamp(t.channelIndex, 0, daw::audio::kMaxMixerInputs - 1);
    switch (t.type) {
        case MidiTargetType::InputFader:
            return broadcastFaderDbToNorm(mixer_.inputParams(ch).faderDb.load(std::memory_order_relaxed));
        case MidiTargetType::InputTrim:
            return std::clamp((mixer_.inputParams(ch).trimDb.load(std::memory_order_relaxed) + 24.0f) / 48.0f, 0.0f, 1.0f);
        case MidiTargetType::InputPan:
            return std::clamp((mixer_.inputParams(ch).pan.load(std::memory_order_relaxed) + 1.0f) * 0.5f, 0.0f, 1.0f);
        case MidiTargetType::InputMute:
            return mixer_.inputParams(ch).mute.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        case MidiTargetType::InputSolo:
            return mixer_.inputParams(ch).solo.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        case MidiTargetType::InputRecArm:
            return recorder_.isTrackArmed(daw::recorder::kRecTrackInputBase + ch) ? 1.0f : 0.0f;
        case MidiTargetType::InputHpf:
            return mixer_.inputParams(ch).hpfEnabled.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        case MidiTargetType::InputPhase:
            return mixer_.inputParams(ch).phaseInvert.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        case MidiTargetType::SubgroupFader:
            return broadcastFaderDbToNorm(
                mixer_.subgroupParams(std::clamp(t.channelIndex, 0, daw::audio::kNumSubgroups - 1))
                    .faderDb.load(std::memory_order_relaxed));
        case MidiTargetType::SubgroupMute:
            return mixer_.subgroupParams(std::clamp(t.channelIndex, 0, daw::audio::kNumSubgroups - 1))
                           .mute.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        case MidiTargetType::SubgroupSolo:
            return mixer_.subgroupParams(std::clamp(t.channelIndex, 0, daw::audio::kNumSubgroups - 1))
                           .solo.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        case MidiTargetType::AuxFader:
            return broadcastFaderDbToNorm(
                mixer_.auxParams(std::clamp(t.channelIndex, 0, daw::audio::kNumAuxBuses - 1))
                    .faderDb.load(std::memory_order_relaxed));
        case MidiTargetType::AuxMute:
            return mixer_.auxParams(std::clamp(t.channelIndex, 0, daw::audio::kNumAuxBuses - 1))
                           .mute.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        case MidiTargetType::AuxSolo:
            return mixer_.auxParams(std::clamp(t.channelIndex, 0, daw::audio::kNumAuxBuses - 1))
                           .solo.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        case MidiTargetType::MasterFader:
            return broadcastFaderDbToNorm(mixer_.masterParams().faderDb.load(std::memory_order_relaxed));
        case MidiTargetType::MasterMute:
            return mixer_.masterParams().mute.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        case MidiTargetType::MasterDim:
            return mixer_.masterParams().dim.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        case MidiTargetType::MonitorLevel:
            return broadcastFaderDbToNorm(mixer_.monitorParams().levelDb.load(std::memory_order_relaxed));
        case MidiTargetType::MonitorMute:
            return mixer_.monitorParams().mute.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        case MidiTargetType::MonitorDim:
            return mixer_.monitorParams().dim.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        case MidiTargetType::MonitorMono:
            return mixer_.monitorParams().monoSum.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
        case MidiTargetType::PluginParameter: {
            const daw::plugins::InsertRack* rack = nullptr;
            if (t.rackScope == 0) rack = &mixer_.inputRack(ch);
            else if (t.rackScope == 1) rack = &mixer_.subgroupRack(std::clamp(t.channelIndex, 0, daw::audio::kNumSubgroups - 1));
            else if (t.rackScope == 2) rack = &mixer_.auxRack(std::clamp(t.channelIndex, 0, daw::audio::kNumAuxBuses - 1));
            else if (t.rackScope == 3) rack = &mixer_.masterRack();
            if (rack) {
                if (auto slot = rack->slot(t.slotIndex)) {
                    if (auto* inst = slot->instance()) {
                        const auto& params = inst->getParameters();
                        if (t.paramIndex >= 0 && t.paramIndex < params.size()) {
                            return params[t.paramIndex]->getValue();
                        }
                    }
                }
            }
            return 0.0f;
        }
        case MidiTargetType::TransportRecordToggle:
            return recorder_.isRecording() ? 1.0f : 0.0f;
        case MidiTargetType::TransportVsPlayToggle:
            return recorder_.virtualSoundcheckStatus().playing ? 1.0f : 0.0f;
        default:
            return 0.0f;
    }
}

// ============================================================================
// Bi-Directional MIDI Feedback (Motorized Faders & Illuminated LEDs)
// ============================================================================
void MidiControlEngine::sendFeedbackTick() {
    if (!feedbackEnabled_.load(std::memory_order_relaxed)) return;

    std::vector<std::array<uint8_t, 3>> toSend;
    {
        std::lock_guard<std::mutex> lk(fbMu_);
        const auto proto = protocol();
        const int bank = bankOffset_.load(std::memory_order_relaxed);
        const int maxCh = mixer_.activeInputCount();

        if (proto == ControlSurfaceProtocol::MackieControlMCU) {
            for (int i = 0; i < 8; ++i) {
                const int strip = bank + i;
                if (strip >= maxCh) continue;

                const float fNorm = broadcastFaderDbToNorm(
                    mixer_.inputParams(strip).faderDb.load(std::memory_order_relaxed));
                uint8_t lsb = 0, msb = 0;
                encode14BitPitchBend(fNorm, lsb, msb);
                const int val14 = (static_cast<int>(msb) << 7) | lsb;
                if (lastMcuFader14_[static_cast<size_t>(i)] != val14) {
                    lastMcuFader14_[static_cast<size_t>(i)] = val14;
                    toSend.push_back({static_cast<uint8_t>(0xE0 + i), lsb, msb});
                }

                const int muteVal = mixer_.inputParams(strip).mute.load(std::memory_order_relaxed) ? 127 : 0;
                if (lastMcuMuteLed_[static_cast<size_t>(i)] != muteVal) {
                    lastMcuMuteLed_[static_cast<size_t>(i)] = muteVal;
                    toSend.push_back({0x90, static_cast<uint8_t>(0x10 + i), static_cast<uint8_t>(muteVal)});
                }

                const int soloVal = mixer_.inputParams(strip).solo.load(std::memory_order_relaxed) ? 127 : 0;
                if (lastMcuSoloLed_[static_cast<size_t>(i)] != soloVal) {
                    lastMcuSoloLed_[static_cast<size_t>(i)] = soloVal;
                    toSend.push_back({0x90, static_cast<uint8_t>(0x08 + i), static_cast<uint8_t>(soloVal)});
                }

                const int recVal = recorder_.isTrackArmed(daw::recorder::kRecTrackInputBase + strip) ? 127 : 0;
                if (lastMcuRecLed_[static_cast<size_t>(i)] != recVal) {
                    lastMcuRecLed_[static_cast<size_t>(i)] = recVal;
                    toSend.push_back({0x90, static_cast<uint8_t>(0x00 + i), static_cast<uint8_t>(recVal)});
                }
            }

            // Master PGM motorized fader on MCU Channel 9 (0xE8)
            {
                const float mNorm = broadcastFaderDbToNorm(
                    mixer_.masterParams().faderDb.load(std::memory_order_relaxed));
                uint8_t lsb = 0, msb = 0;
                encode14BitPitchBend(mNorm, lsb, msb);
                const int val14 = (static_cast<int>(msb) << 7) | lsb;
                if (lastMcuFader14_[8] != val14) {
                    lastMcuFader14_[8] = val14;
                    toSend.push_back({0xE8, lsb, msb});
                }
            }

            const int recT = recorder_.isRecording() ? 127 : 0;
            if (lastMcuRecTransportLed_ != recT) {
                lastMcuRecTransportLed_ = recT;
                toSend.push_back({0x90, 0x5F, static_cast<uint8_t>(recT)});
            }
        }

        // Custom MIDI Learn bidirectional feedback
        std::vector<MidiMappingEntry> mapCopy;
        {
            std::lock_guard<std::mutex> mlk(mapMu_);
            mapCopy = mappings_;
        }
        if (lastCustomFeedbackVals_.size() != mapCopy.size()) {
            lastCustomFeedbackVals_.assign(mapCopy.size(), -1);
        }
        for (size_t i = 0; i < mapCopy.size(); ++i) {
            const auto& m = mapCopy[i];
            if (!m.feedbackEnabled) continue;
            const uint8_t chNibble = static_cast<uint8_t>(std::clamp(m.midiChannel - 1, 0, 15));
            const float norm = readTargetNormalized(m.target);

            if (m.kind == MidiMessageKind::ControlChange7Bit) {
                const uint8_t v7 = encode7Bit(norm);
                if (lastCustomFeedbackVals_[i] != static_cast<int>(v7)) {
                    lastCustomFeedbackVals_[i] = static_cast<int>(v7);
                    toSend.push_back({static_cast<uint8_t>(0xB0u | chNibble),
                                      static_cast<uint8_t>(m.controllerOrNote & 0x7F), v7});
                }
            } else if (m.kind == MidiMessageKind::NoteToggle || m.kind == MidiMessageKind::NoteMomentary) {
                const uint8_t v = (norm >= 0.5f) ? 127u : 0u;
                if (lastCustomFeedbackVals_[i] != static_cast<int>(v)) {
                    lastCustomFeedbackVals_[i] = static_cast<int>(v);
                    toSend.push_back({static_cast<uint8_t>(0x90u | chNibble),
                                      static_cast<uint8_t>(m.controllerOrNote & 0x7F), v});
                }
            } else if (m.kind == MidiMessageKind::PitchBend14Bit) {
                uint8_t lsb = 0, msb = 0;
                encode14BitPitchBend(norm, lsb, msb);
                const int v14 = (static_cast<int>(msb) << 7) | lsb;
                if (lastCustomFeedbackVals_[i] != v14) {
                    lastCustomFeedbackVals_[i] = v14;
                    toSend.push_back({static_cast<uint8_t>(0xE0u | chNibble), lsb, msb});
                }
            }
        }
    }

    for (const auto& msg : toSend) {
        sendRawMidiOut(msg[0], msg[1], msg[2], 0);
    }
}

void MidiControlEngine::sendRawMidiOut(uint8_t status, uint8_t d1, uint8_t d2, uint8_t clPort) {
    totalTxEvents_.fetch_add(1, std::memory_order_relaxed);
    const juce::MidiMessage msg(static_cast<int>(status), static_cast<int>(d1), static_cast<int>(d2));

    {
        std::lock_guard<std::mutex> lk(devMu_);
        for (auto& [id, out] : openOutputs_) {
            if (out) out->sendMessageNow(msg);
        }
        if (virtualOut_) {
            virtualOut_->sendMessageNow(msg);
        }
    }

    if (crossLinkMidiEnabled_.load(std::memory_order_relaxed) && crossLink_.isTxRunning()) {
        crossLink_.sendMidi(status, d1, d2, clPort, 0);
    }

    OutgoingMidiTap tap;
    {
        std::lock_guard<std::mutex> lk(fbMu_);
        tap = outgoingTap_;
    }
    if (tap) tap(status, d1, d2);

    pushActivityLog(true, MidiSourceOrigin::Hardware, "Feedback Out", status, d1, d2);
}

// ============================================================================
// RT-Safe Sample-Accurate MIDI Delivery to Hosted Plugins
// ============================================================================
void MidiControlEngine::drainPluginMidiRT(juce::MidiBuffer* channelMidiBuffers,
                                          const std::atomic<int>* channelMidiPortFilters,
                                          int numInputChannels,
                                          int numSamples) noexcept {
    if (!channelMidiBuffers || numInputChannels <= 0 || numSamples <= 0) return;

    for (int ch = 0; ch < numInputChannels; ++ch) {
        channelMidiBuffers[ch].clear();
    }

    RoutedMidiEvent ev{};
    int guard = 0;
    while (guard < 256 && pluginMidiQueue_.pop(ev)) {
        ++guard;
        const int pos = std::clamp(ev.sampleOffset, 0, numSamples - 1);
        const uint8_t bytes[3] = {ev.status, ev.data1, ev.data2};
        const int msgLen = ((ev.status & 0xF0u) == 0xC0u || (ev.status & 0xF0u) == 0xD0u) ? 2 : 3;

        for (int ch = 0; ch < numInputChannels; ++ch) {
            // Filter: -1 = None, 0 = All Ports, 1..16 = Port (port + 1)
            const int filter = channelMidiPortFilters ? channelMidiPortFilters[ch].load(std::memory_order_relaxed) : 0;
            if (filter < 0) continue;
            if (filter == 0 || filter == static_cast<int>(ev.port) + 1) {
                channelMidiBuffers[ch].addEvent(bytes, msgLen, pos);
            }
        }
    }
}

bool MidiControlEngine::isMidiClockActive() const noexcept {
    const uint64_t last = lastClockTickUs_.load(std::memory_order_relaxed);
    return last > 0 && (steadyNowUs() - last) < 1'000'000ull;
}

void MidiControlEngine::pushActivityLog(bool outgoing, MidiSourceOrigin origin, const std::string& portName,
                                        uint8_t status, uint8_t d1, uint8_t d2) {
    std::lock_guard<std::mutex> lk(logMu_);
    activityLog_.push_front({outgoing, origin, portName, summarizeMidiBytes(status, d1, d2), status, d1, d2});
    while (activityLog_.size() > 64) activityLog_.pop_back();
}

std::vector<MidiActivityLogEntry> MidiControlEngine::recentActivity() const {
    std::lock_guard<std::mutex> lk(logMu_);
    return std::vector<MidiActivityLogEntry>(activityLog_.begin(), activityLog_.end());
}

// ============================================================================
// JSON MIDI Mapping Profile Serialization
// ============================================================================
nlohmann::json MidiControlEngine::mappingsToJson() const {
    std::lock_guard<std::mutex> lk(mapMu_);
    nlohmann::json root;
    root["version"] = 1;
    root["protocol"] = protocol_.load(std::memory_order_relaxed);
    root["bankOffset"] = bankOffset_.load(std::memory_order_relaxed);

    auto& arr = root["mappings"];
    arr = nlohmann::json::array();
    for (const auto& m : mappings_) {
        arr.push_back({
            {"midiChannel", m.midiChannel},
            {"controllerOrNote", m.controllerOrNote},
            {"lsbController", m.lsbController},
            {"kind", static_cast<int>(m.kind)},
            {"curve", static_cast<int>(m.curve)},
            {"minNorm", m.minNorm},
            {"maxNorm", m.maxNorm},
            {"invert", m.invert},
            {"feedbackEnabled", m.feedbackEnabled},
            {"displayName", m.displayName},
            {"target", {
                {"type", static_cast<int>(m.target.type)},
                {"channelIndex", m.target.channelIndex},
                {"slotIndex", m.target.slotIndex},
                {"paramIndex", m.target.paramIndex},
                {"rackScope", m.target.rackScope}
            }}
        });
    }
    return root;
}

bool MidiControlEngine::mappingsFromJson(const nlohmann::json& j) {
    if (!j.is_object()) return false;
    std::vector<MidiMappingEntry> loaded;
    if (j.contains("mappings") && j["mappings"].is_array()) {
        for (const auto& item : j["mappings"]) {
            MidiMappingEntry m{};
            m.midiChannel = item.value("midiChannel", 1);
            m.controllerOrNote = item.value("controllerOrNote", 0);
            m.lsbController = item.value("lsbController", -1);
            m.kind = static_cast<MidiMessageKind>(item.value("kind", 0));
            m.curve = static_cast<MidiCurve>(item.value("curve", 2));
            m.minNorm = item.value("minNorm", 0.0f);
            m.maxNorm = item.value("maxNorm", 1.0f);
            m.invert = item.value("invert", false);
            m.feedbackEnabled = item.value("feedbackEnabled", true);
            m.displayName = item.value("displayName", "");
            if (item.contains("target") && item["target"].is_object()) {
                const auto& t = item["target"];
                m.target.type = static_cast<MidiTargetType>(t.value("type", 0));
                m.target.channelIndex = t.value("channelIndex", 0);
                m.target.slotIndex = t.value("slotIndex", 0);
                m.target.paramIndex = t.value("paramIndex", 0);
                m.target.rackScope = t.value("rackScope", 0);
            }
            if (m.displayName.empty()) m.displayName = targetToDisplayString(m.target);
            loaded.push_back(std::move(m));
        }
    }

    {
        std::lock_guard<std::mutex> lk(mapMu_);
        mappings_ = std::move(loaded);
    }
    if (j.contains("protocol")) protocol_.store(j.value("protocol", 1), std::memory_order_relaxed);
    if (j.contains("bankOffset")) setBankOffset(j.value("bankOffset", 0));
    invalidateFeedbackCache();
    return true;
}

bool MidiControlEngine::saveMappingsToFile(const std::string& path) const {
    std::ofstream ofs(path);
    if (!ofs.is_open()) return false;
    ofs << mappingsToJson().dump(2);
    return ofs.good();
}

bool MidiControlEngine::loadMappingsFromFile(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) return false;
    try {
        nlohmann::json j;
        ifs >> j;
        return mappingsFromJson(j);
    } catch (...) {
        return false;
    }
}

}  // namespace daw::midi
