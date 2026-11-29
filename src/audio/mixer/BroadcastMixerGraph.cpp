#include "audio/mixer/BroadcastMixerGraph.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/RtAudioSafety.h"
#include "crosslink/CrossLinkMonitorServer.h"
#include "midi/MidiControlEngine.h"

namespace daw::audio {

BroadcastMixerGraph::BroadcastMixerGraph() {
    for (int i = 0; i < kMaxMixerInputs; ++i) {
        if (i < 4) {
            inputNames_[static_cast<size_t>(i)] = "Mic " + std::to_string(i + 1);
        } else if (i < 8) {
            inputNames_[static_cast<size_t>(i)] = "Line " + std::to_string(i - 3);
        } else if (i < 16) {
            inputNames_[static_cast<size_t>(i)] = "CL In " + std::to_string(i - 7);
        } else {
            inputNames_[static_cast<size_t>(i)] = "Ch " + std::to_string(i + 1);
        }
    }

    subgroupNames_[0] = "GRP Mics";
    subgroupNames_[1] = "GRP Music";
    subgroupNames_[2] = "GRP Guests";
    subgroupNames_[3] = "GRP SFX";

    auxNames_[0] = "AUX FX 1";
    auxNames_[1] = "AUX FX 2";
    auxNames_[2] = "AUX Mix-1";
    auxNames_[3] = "AUX Mix-2";

    mixMinusNames_[0] = "Mix-Minus 1 (N-1)";
    mixMinusNames_[1] = "Mix-Minus 2 (N-1)";

    prepare(48000.0, 2048);
}

void BroadcastMixerGraph::prepare(double sampleRate, int maxBlockSize) {
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    maxBlockSize_ = std::max(256, maxBlockSize);

    for (auto& d : inputDsp_) {
        d.hpf.prepare(sampleRate_);
        d.trimGain.prepare(sampleRate_, 5.0f);
        d.trimGain.snap(1.0f);
        d.faderGainL.prepare(sampleRate_, 5.0f);
        d.faderGainL.snap(1.0f);
        d.faderGainR.prepare(sampleRate_, 5.0f);
        d.faderGainR.snap(1.0f);
    }

    for (auto& d : subgroupDsp_) {
        d.gainL.prepare(sampleRate_, 5.0f);
        d.gainL.snap(1.0f);
        d.gainR.prepare(sampleRate_, 5.0f);
        d.gainR.snap(1.0f);
    }

    for (auto& d : auxDsp_) {
        d.gainL.prepare(sampleRate_, 5.0f);
        d.gainL.snap(1.0f);
        d.gainR.prepare(sampleRate_, 5.0f);
        d.gainR.snap(1.0f);
    }

    for (auto& s : mixMinusGainSmoothers_) {
        s.prepare(sampleRate_, 5.0f);
        s.snap(1.0f);
    }
    talkbackGainSmoother_.prepare(sampleRate_, 5.0f);
    talkbackGainSmoother_.snap(0.0f);
    masterGainSmoother_.prepare(sampleRate_, 5.0f);
    masterGainSmoother_.snap(1.0f);
    monitorGainSmoother_.prepare(sampleRate_, 5.0f);
    monitorGainSmoother_.snap(1.0f);

    // Prepare Insert Racks & PDC Delay Lines
    for (auto& r : inputRacks_) r.prepare(sampleRate_, maxBlockSize_);
    for (auto& r : subgroupRacks_) r.prepare(sampleRate_, maxBlockSize_);
    for (auto& r : auxRacks_) r.prepare(sampleRate_, maxBlockSize_);
    masterRack_.prepare(sampleRate_, maxBlockSize_);

    for (auto& d : inputPdcDelay_) d.prepare(16384);
    for (auto& d : inputAlignDelay_) d.prepare(daw::dsp::ChannelAutoAligner::kMaxAlignDelaySamples);
    for (auto& d : subgroupPdcDelay_) d.prepare(16384);
    for (auto& d : auxPdcDelay_) d.prepare(16384);
    directMasterPdcDelay_.prepare(16384);
    autoAligner_.prepare(sampleRate_);

    for (auto& mb : channelMidiBufs_) mb.ensureSize(2048);
    for (auto& f : inputMidiPortFilters_) f.store(0, std::memory_order_relaxed);

    for (auto& b : sidechainInputBufs_) b.allocate(maxBlockSize_);
    for (auto& b : directOutBufs_) b.allocate(maxBlockSize_);
    for (auto& b : subgroupBufs_) b.allocate(maxBlockSize_);
    for (auto& b : auxBufs_) b.allocate(maxBlockSize_);
    for (auto& b : mixMinusBufs_) b.allocate(maxBlockSize_);
    talkbackScratch_.assign(static_cast<size_t>(maxBlockSize_), 0.0f);
    directMasterSumBuf_.allocate(maxBlockSize_);
    masterBuf_.allocate(maxBlockSize_);
    monitorBuf_.allocate(maxBlockSize_);
    soloBusBuf_.allocate(maxBlockSize_);
    chPreFaderBuf_.allocate(maxBlockSize_);

    for (auto& m : inputMeters_) m.reset();
    for (auto& m : subgroupMeters_) m.reset();
    for (auto& m : auxMeters_) m.reset();
    for (auto& m : mixMinusMeters_) m.reset();
    masterMeter_.reset();
    monitorMeter_.reset();
    masterLoudnessMeter_.prepare(sampleRate_);
}

void BroadcastMixerGraph::reclaimRetiredPlugins(bool forceImmediate) {
    for (auto& r : inputRacks_) r.reclaimRetiredSlots(forceImmediate);
    for (auto& r : subgroupRacks_) r.reclaimRetiredSlots(forceImmediate);
    for (auto& r : auxRacks_) r.reclaimRetiredSlots(forceImmediate);
    masterRack_.reclaimRetiredSlots(forceImmediate);
}

void BroadcastMixerGraph::clearAllPlugins() {
    for (auto& r : inputRacks_) r.clearAll();
    for (auto& r : subgroupRacks_) r.clearAll();
    for (auto& r : auxRacks_) r.clearAll();
    masterRack_.clearAll();
    reclaimRetiredPlugins(true);
}

void BroadcastMixerGraph::setActiveInputCount(int count) noexcept {
    activeInputCount_.store(std::clamp(count, 1, kMaxMixerInputs), std::memory_order_relaxed);
}

void BroadcastMixerGraph::setInputName(int ch, const std::string& name) {
    if (ch < 0 || ch >= kMaxMixerInputs) return;
    std::lock_guard<std::mutex> lk(nameMu_);
    inputNames_[static_cast<size_t>(ch)] = name;
}

std::string BroadcastMixerGraph::inputName(int ch) const {
    if (ch < 0 || ch >= kMaxMixerInputs) return {};
    std::lock_guard<std::mutex> lk(nameMu_);
    return inputNames_[static_cast<size_t>(ch)];
}

void BroadcastMixerGraph::setSubgroupName(int sg, const std::string& name) {
    if (sg < 0 || sg >= kNumSubgroups) return;
    std::lock_guard<std::mutex> lk(nameMu_);
    subgroupNames_[static_cast<size_t>(sg)] = name;
}

std::string BroadcastMixerGraph::subgroupName(int sg) const {
    if (sg < 0 || sg >= kNumSubgroups) return {};
    std::lock_guard<std::mutex> lk(nameMu_);
    return subgroupNames_[static_cast<size_t>(sg)];
}

void BroadcastMixerGraph::setAuxName(int aux, const std::string& name) {
    if (aux < 0 || aux >= kNumAuxBuses) return;
    std::lock_guard<std::mutex> lk(nameMu_);
    auxNames_[static_cast<size_t>(aux)] = name;
}

std::string BroadcastMixerGraph::auxName(int aux) const {
    if (aux < 0 || aux >= kNumAuxBuses) return {};
    std::lock_guard<std::mutex> lk(nameMu_);
    return auxNames_[static_cast<size_t>(aux)];
}

void BroadcastMixerGraph::setMixMinusName(int mm, const std::string& name) {
    if (mm < 0 || mm >= kNumMixMinusBuses) return;
    std::lock_guard<std::mutex> lk(nameMu_);
    mixMinusNames_[static_cast<size_t>(mm)] = name;
}

std::string BroadcastMixerGraph::mixMinusName(int mm) const {
    if (mm < 0 || mm >= kNumMixMinusBuses) return {};
    std::lock_guard<std::mutex> lk(nameMu_);
    return mixMinusNames_[static_cast<size_t>(mm)];
}

void BroadcastMixerGraph::clearAllSolos() noexcept {
    for (auto& p : inputParams_) p.solo.store(false, std::memory_order_relaxed);
    for (auto& p : subgroupParams_) p.solo.store(false, std::memory_order_relaxed);
    for (auto& p : auxParams_) p.solo.store(false, std::memory_order_relaxed);
    anySoloActive_.store(false, std::memory_order_relaxed);
}

void BroadcastMixerGraph::clearAllClips() noexcept {
    for (auto& m : inputMeters_) m.clearClip();
    for (auto& m : subgroupMeters_) m.clearClip();
    for (auto& m : auxMeters_) m.clearClip();
    for (auto& m : mixMinusMeters_) m.clearClip();
    masterMeter_.clearClip();
    monitorMeter_.clearClip();
}

void BroadcastMixerGraph::applyAutoAlignResults(
    const std::vector<daw::dsp::ChannelAlignMeasurement>& results,
    bool applyPolarity) noexcept {
    for (const auto& m : results) {
        if (!m.synced || m.channel < 0 || m.channel >= kMaxMixerInputs) continue;
        auto& p = inputParams_[static_cast<size_t>(m.channel)];
        p.alignDelaySamples.store(
            std::clamp(m.appliedDelaySamples, 0, daw::dsp::ChannelAutoAligner::kMaxAlignDelaySamples),
            std::memory_order_relaxed);
        if (applyPolarity) {
            p.phaseInvert.store(m.polarityInverted, std::memory_order_relaxed);
        }
    }
}

void BroadcastMixerGraph::resetAllAlignmentDelays() noexcept {
    for (auto& p : inputParams_) {
        p.alignDelaySamples.store(0, std::memory_order_relaxed);
    }
}

void BroadcastMixerGraph::lookupSidechainRT(void* ctx, daw::plugins::SidechainSourceType type, int index,
                                            const float*& outL, const float*& outR) noexcept {
    outL = nullptr;
    outR = nullptr;
    auto* self = static_cast<const BroadcastMixerGraph*>(ctx);
    if (!self) return;

    switch (type) {
        case daw::plugins::SidechainSourceType::InputChannel:
            if (index >= 0 && index < kMaxMixerInputs) {
                const auto& b = self->sidechainInputBufs_[static_cast<size_t>(index)];
                outL = b.left.data();
                outR = b.right.data();
            }
            break;
        case daw::plugins::SidechainSourceType::Subgroup:
            if (index >= 0 && index < kNumSubgroups) {
                const auto& b = self->subgroupBufs_[static_cast<size_t>(index)];
                outL = b.left.data();
                outR = b.right.data();
            }
            break;
        case daw::plugins::SidechainSourceType::AuxBus:
            if (index >= 0 && index < kNumAuxBuses) {
                const auto& b = self->auxBufs_[static_cast<size_t>(index)];
                outL = b.left.data();
                outR = b.right.data();
            }
            break;
        case daw::plugins::SidechainSourceType::None:
        default:
            break;
    }
}

const float* BroadcastMixerGraph::resolveBusPointerRT(OutputBusSource src, uint8_t leg) const noexcept {
    const bool right = (leg != 0);
    switch (src) {
        case OutputBusSource::MasterPgm:
            return right ? masterBuf_.right.data() : masterBuf_.left.data();
        case OutputBusSource::MonitorCue:
            return right ? monitorBuf_.right.data() : monitorBuf_.left.data();
        case OutputBusSource::Subgroup1:
            return right ? subgroupBufs_[0].right.data() : subgroupBufs_[0].left.data();
        case OutputBusSource::Subgroup2:
            return right ? subgroupBufs_[1].right.data() : subgroupBufs_[1].left.data();
        case OutputBusSource::Subgroup3:
            return right ? subgroupBufs_[2].right.data() : subgroupBufs_[2].left.data();
        case OutputBusSource::Subgroup4:
            return right ? subgroupBufs_[3].right.data() : subgroupBufs_[3].left.data();
        case OutputBusSource::Aux1:
            return right ? auxBufs_[0].right.data() : auxBufs_[0].left.data();
        case OutputBusSource::Aux2:
            return right ? auxBufs_[1].right.data() : auxBufs_[1].left.data();
        case OutputBusSource::Aux3:
            return right ? auxBufs_[2].right.data() : auxBufs_[2].left.data();
        case OutputBusSource::Aux4:
            return right ? auxBufs_[3].right.data() : auxBufs_[3].left.data();
        case OutputBusSource::MixMinus1:
            return right ? mixMinusBufs_[0].right.data() : mixMinusBufs_[0].left.data();
        case OutputBusSource::MixMinus2:
            return right ? mixMinusBufs_[1].right.data() : mixMinusBufs_[1].left.data();
        default:
            if (isDirectInputSource(src)) {
                const int idx = directInputIndex(src);
                if (idx >= 0 && idx < kMaxMixerInputs) {
                    const auto& buf = directOutBufs_[static_cast<size_t>(idx)];
                    return right ? buf.right.data() : buf.left.data();
                }
            }
            return nullptr;
    }
}

uint32_t BroadcastMixerGraph::processRT(const float* const* hwInputs, int numHwInputs,
                                        const float* const* clRxInputs, int numClRxInputs,
                                        const float* testSignal,
                                        bool routeTestSignalToMaster,
                                        float* const* hwOutputs, int numHwOutputs,
                                        float* const* clTxOutputs, int numClTxOutputs,
                                        int numSamples,
                                        const PatchSnapshot& patch) noexcept {
    if (numSamples <= 0) return 0;
    const int n = std::min(numSamples, maxBlockSize_);
    uint32_t badSamples = 0;

    const bool pdcOn = pdcEnabled_.load(std::memory_order_relaxed);
    const bool lowLatMode = lowLatencyMode_.load(std::memory_order_relaxed);
    const float lowLatThreshMs = lowLatencyThresholdMs_.load(std::memory_order_relaxed);
    auto* rec = recorder_.load(std::memory_order_acquire);
    const bool isRecording = (rec != nullptr && rec->isRecordingRT());

    const daw::plugins::SidechainBusProvider scProvider{this, &BroadcastMixerGraph::lookupSidechainRT};

    // 1. Clear bus accumulators
    for (auto& b : subgroupBufs_) b.clear(n);
    for (auto& b : auxBufs_) b.clear(n);
    for (auto& b : mixMinusBufs_) b.clear(n);
    directMasterSumBuf_.clear(n);
    masterBuf_.clear(n);
    monitorBuf_.clear(n);
    soloBusBuf_.clear(n);

    const int numInputs = activeInputCount_.load(std::memory_order_relaxed);
    const auto soloMode = static_cast<SoloMode>(monitorParams_.soloMode.load(std::memory_order_relaxed));
    bool anySolo = false;

    // Drain sample-accurate MIDI into per-channel pre-allocated MidiBuffers (zero RT allocations)
    if (auto* midi = midiEngine_.load(std::memory_order_acquire)) {
        midi->drainPluginMidiRT(channelMidiBufs_.data(), inputMidiPortFilters_.data(), numInputs, n);
    }

    // 2. Pre-pass: Capture clean input signals into sidechain buffers & compute input-stage PDC ceiling
    std::array<int, kMaxMixerInputs> inputLatencies{};
    int maxInputLatency = 0;

    for (int ch = 0; ch < numInputs; ++ch) {
        const size_t idx = static_cast<size_t>(ch);
        const auto& ip = patch.mixerInputs[idx];

        const float* srcL = nullptr;
        const float* srcR = nullptr;

        if (ip.sourceType == InputSourceType::Hardware && hwInputs != nullptr) {
            if (ip.leftChannel >= 0 && ip.leftChannel < numHwInputs &&
                patch.hwInputEnabled[static_cast<size_t>(ip.leftChannel)] != 0) {
                srcL = hwInputs[ip.leftChannel];
            }
            if (ip.stereo && ip.rightChannel >= 0 && ip.rightChannel < numHwInputs &&
                patch.hwInputEnabled[static_cast<size_t>(ip.rightChannel)] != 0) {
                srcR = hwInputs[ip.rightChannel];
            }
        } else if (ip.sourceType == InputSourceType::CrossLinkRx && clRxInputs != nullptr) {
            if (ip.leftChannel >= 0 && ip.leftChannel < numClRxInputs) {
                srcL = clRxInputs[ip.leftChannel];
            }
            if (ip.stereo && ip.rightChannel >= 0 && ip.rightChannel < numClRxInputs) {
                srcR = clRxInputs[ip.rightChannel];
            }
        } else if (ip.sourceType == InputSourceType::TestGenerator && testSignal != nullptr) {
            srcL = testSignal;
            if (ip.stereo) srcR = testSignal;
        }

        float* scL = sidechainInputBufs_[idx].left.data();
        float* scR = sidechainInputBufs_[idx].right.data();
        const bool fromVirtualSoundcheck = (rec != nullptr && rec->readVirtualSoundcheckRT(ch, scL, scR, n));
        if (!fromVirtualSoundcheck) {
            if (srcL) {
                std::memcpy(scL, srcL, static_cast<size_t>(n) * sizeof(float));
            } else {
                std::memset(scL, 0, static_cast<size_t>(n) * sizeof(float));
            }
            if (ip.stereo) {
                if (srcR) {
                    std::memcpy(scR, srcR, static_cast<size_t>(n) * sizeof(float));
                } else {
                    std::memset(scR, 0, static_cast<size_t>(n) * sizeof(float));
                }
            } else {
                std::memcpy(scR, scL, static_cast<size_t>(n) * sizeof(float));
            }
        }

        const int lat = inputRacks_[idx].effectiveLatencySamplesRT(sampleRate_, lowLatMode, lowLatThreshMs);
        inputLatencies[idx] = lat;
        if (lat > maxInputLatency) maxInputLatency = lat;
    }

    if (rec != nullptr) {
        rec->advanceVirtualSoundcheckRT(n);
    }

    // 2b. Prepare broadcast Talkback feed (tapped directly from clean input pre-fader; NEVER routed to Master PGM!)
    const bool tbActive = talkbackParams_.active.load(std::memory_order_relaxed);
    const uint8_t tbDestMask = talkbackParams_.destMask.load(std::memory_order_relaxed);
    const int tbSrcCh = std::clamp(talkbackParams_.sourceInputCh.load(std::memory_order_relaxed), 0, kMaxMixerInputs - 1);
    const float tbTargetGain = tbActive ? daw::core::dbToLinear(talkbackParams_.gainDb.load(std::memory_order_relaxed)) : 0.0f;
    talkbackGainSmoother_.setTarget(tbTargetGain);
    {
        const float* tbL = sidechainInputBufs_[static_cast<size_t>(tbSrcCh)].left.data();
        const float* tbR = sidechainInputBufs_[static_cast<size_t>(tbSrcCh)].right.data();
        float* dst = talkbackScratch_.data();
        for (int i = 0; i < n; ++i) {
            const float g = talkbackGainSmoother_.next();
            dst[i] = 0.5f * (tbL[i] + tbR[i]) * g;
        }
    }

    // 3. Process Input Channels (Trim -> Phase -> HPF -> Insert Rack -> Input PDC -> Fader/Pan -> Buses)
    for (int ch = 0; ch < numInputs; ++ch) {
        const size_t idx = static_cast<size_t>(ch);
        const auto& ip = patch.mixerInputs[idx];
        auto& params = inputParams_[idx];
        auto& dsp = inputDsp_[idx];
        auto& outBuf = directOutBufs_[idx];

        float* preL = chPreFaderBuf_.left.data();
        float* preR = chPreFaderBuf_.right.data();
        std::memcpy(preL, sidechainInputBufs_[idx].left.data(), static_cast<size_t>(n) * sizeof(float));
        std::memcpy(preR, sidechainInputBufs_[idx].right.data(), static_cast<size_t>(n) * sizeof(float));

        // Input Trim & Phase Invert
        const float trimLin = daw::core::dbToLinear(params.trimDb.load(std::memory_order_relaxed)) *
                              (params.phaseInvert.load(std::memory_order_relaxed) ? -1.0f : 1.0f);
        dsp.trimGain.setTarget(trimLin);
        for (int i = 0; i < n; ++i) {
            const float g = dsp.trimGain.next();
            preL[i] *= g;
            preR[i] *= g;
        }

        // High-Pass Filter
        if (params.hpfEnabled.load(std::memory_order_relaxed)) {
            dsp.hpf.setCutoffHz(params.hpfFreqHz.load(std::memory_order_relaxed));
            dsp.hpf.processStereo(preL, preR, n);
        }

        // Multitrack Record Tap 1: Pre-FX (Raw input after Trim/Phase/HPF, before plugins)
        if (isRecording) {
            rec->pushTrackAudioRT(daw::recorder::kRecTrackInputBase + ch,
                                  daw::recorder::RecordTapPoint::PreFx, preL, preR, n);
        }

        // Third-Party Insert Rack (VST3 / AU) with sample-accurate MIDI delivery
        badSamples += inputRacks_[idx].processRT(preL, preR, n, &scProvider, sampleRate_,
                                                 lowLatMode, lowLatThreshMs,
                                                 &channelMidiBufs_[idx]);
        badSamples += daw::core::sanitizeAudioBuffer(preL, n);
        badSamples += daw::core::sanitizeAudioBuffer(preR, n);

        // Input-Stage PDC Alignment (aligns ALL input channels to common time plane `maxInputLatency`)
        const int inDelayComp = pdcOn ? std::max(0, maxInputLatency - inputLatencies[idx]) : 0;
        inputPdcDelay_[idx].setDelaySamples(inDelayComp);
        inputPdcDelay_[idx].processStereoInPlace(preL, preR, n);

        // Lock-free capture point for ChannelAutoAligner (pre-align & polarity-neutral so repeated runs are absolute)
        if (autoAligner_.isCapturingRT()) {
            const bool inv = params.phaseInvert.load(std::memory_order_relaxed);
            autoAligner_.captureBlockRT(ch, preL, preR, inv, n);
        }

        // Per-Channel Time/Phase Alignment Delay (Auto-Sync or manual acoustic offset trim)
        const int alignDelay = params.alignDelaySamples.load(std::memory_order_relaxed);
        inputAlignDelay_[idx].setDelaySamples(alignDelay);
        inputAlignDelay_[idx].processStereoInPlace(preL, preR, n);

        // Multitrack Record Tap 2: Post-FX / Pre-Fader (with inserts printed, independent of fader rides)
        if (isRecording) {
            rec->pushTrackAudioRT(daw::recorder::kRecTrackInputBase + ch,
                                  daw::recorder::RecordTapPoint::PostFxPreFader, preL, preR, n);
        }

        // Pre-Fader Aux Sends
        for (int a = 0; a < kNumAuxBuses; ++a) {
            if (params.auxPreFader[static_cast<size_t>(a)].load(std::memory_order_relaxed)) {
                const float sendLin = daw::core::dbToLinear(
                    params.auxSendDb[static_cast<size_t>(a)].load(std::memory_order_relaxed));
                if (sendLin > 1e-6f) {
                    float* auxL = auxBufs_[static_cast<size_t>(a)].left.data();
                    float* auxR = auxBufs_[static_cast<size_t>(a)].right.data();
                    for (int i = 0; i < n; ++i) {
                        auxL[i] += preL[i] * sendLin;
                        auxR[i] += preR[i] * sendLin;
                    }
                }
            }
        }

        // Fader, Pan & Mute
        const bool muted = params.mute.load(std::memory_order_relaxed);
        const float faderLin = muted ? 0.0f : daw::core::dbToLinear(params.faderDb.load(std::memory_order_relaxed));
        float panL = 1.0f, panR = 1.0f;
        if (ip.stereo) {
            const float p = std::clamp(params.pan.load(std::memory_order_relaxed), -1.0f, 1.0f);
            panL = (p > 0.0f) ? (1.0f - p) : 1.0f;
            panR = (p < 0.0f) ? (1.0f + p) : 1.0f;
        } else {
            daw::dsp::computePanGains(params.pan.load(std::memory_order_relaxed), panL, panR);
            panL *= 1.41421356f;
            panR *= 1.41421356f;
        }
        dsp.faderGainL.setTarget(faderLin * panL);
        dsp.faderGainR.setTarget(faderLin * panR);

        float* postL = outBuf.left.data();
        float* postR = outBuf.right.data();
        for (int i = 0; i < n; ++i) {
            postL[i] = preL[i] * dsp.faderGainL.next();
            postR[i] = preR[i] * dsp.faderGainR.next();
        }

        inputMeters_[idx].pushBlock(postL, postR, n);

        // Multitrack Record Tap 3: Post-Fader (exact mixed stem)
        if (isRecording) {
            rec->pushTrackAudioRT(daw::recorder::kRecTrackInputBase + ch,
                                  daw::recorder::RecordTapPoint::PostFader, postL, postR, n);
        }

        // Broadcast Solo (PFL / AFL) -> routes ONLY to Monitor/Cue bus
        if (params.solo.load(std::memory_order_relaxed)) {
            anySolo = true;
            const float* tapL = (soloMode == SoloMode::PFL) ? preL : postL;
            const float* tapR = (soloMode == SoloMode::PFL) ? preR : postR;
            float* sL = soloBusBuf_.left.data();
            float* sR = soloBusBuf_.right.data();
            for (int i = 0; i < n; ++i) {
                sL[i] += tapL[i];
                sR[i] += tapR[i];
            }
        }

        // Post-Fader Aux Sends
        if (!muted) {
            for (int a = 0; a < kNumAuxBuses; ++a) {
                if (!params.auxPreFader[static_cast<size_t>(a)].load(std::memory_order_relaxed)) {
                    const float sendLin = daw::core::dbToLinear(
                        params.auxSendDb[static_cast<size_t>(a)].load(std::memory_order_relaxed));
                    if (sendLin > 1e-6f) {
                        float* auxL = auxBufs_[static_cast<size_t>(a)].left.data();
                        float* auxR = auxBufs_[static_cast<size_t>(a)].right.data();
                        for (int i = 0; i < n; ++i) {
                            auxL[i] += postL[i] * sendLin;
                            auxR[i] += postR[i] * sendLin;
                        }
                    }
                }
            }
        }

        // Subgroup Assignments
        const uint8_t sgMask = params.subgroupMask.load(std::memory_order_relaxed);
        for (int sg = 0; sg < kNumSubgroups; ++sg) {
            if ((sgMask & (1u << sg)) != 0) {
                float* gL = subgroupBufs_[static_cast<size_t>(sg)].left.data();
                float* gR = subgroupBufs_[static_cast<size_t>(sg)].right.data();
                for (int i = 0; i < n; ++i) {
                    gL[i] += postL[i];
                    gR[i] += postR[i];
                }
            }
        }

        // Direct-to-Master Sum (will be PDC-aligned with Subgroups & Auxes before summing into Master PGM)
        if (params.routeToMaster.load(std::memory_order_relaxed)) {
            float* dmL = directMasterSumBuf_.left.data();
            float* dmR = directMasterSumBuf_.right.data();
            for (int i = 0; i < n; ++i) {
                dmL[i] += postL[i];
                dmR[i] += postR[i];
            }
        }
    }

    if (autoAligner_.isCapturingRT()) {
        autoAligner_.advanceCaptureRT(n);
    }

    // 4. Compute Bus-Stage PDC Ceiling across all Subgroups & Aux Buses
    std::array<int, kNumSubgroups> sgLatencies{};
    std::array<int, kNumAuxBuses> auxLatencies{};
    int maxBusLatency = 0;

    for (int sg = 0; sg < kNumSubgroups; ++sg) {
        const int lat = subgroupRacks_[static_cast<size_t>(sg)].effectiveLatencySamplesRT(
            sampleRate_, lowLatMode, lowLatThreshMs);
        sgLatencies[static_cast<size_t>(sg)] = lat;
        if (lat > maxBusLatency) maxBusLatency = lat;
    }
    for (int a = 0; a < kNumAuxBuses; ++a) {
        const int lat = auxRacks_[static_cast<size_t>(a)].effectiveLatencySamplesRT(
            sampleRate_, lowLatMode, lowLatThreshMs);
        auxLatencies[static_cast<size_t>(a)] = lat;
        if (lat > maxBusLatency) maxBusLatency = lat;
    }

    // 5. Process Subgroups (Insert Rack -> Bus PDC -> Fader/Pan -> Master PGM)
    for (int sg = 0; sg < kNumSubgroups; ++sg) {
        const size_t idx = static_cast<size_t>(sg);
        auto& params = subgroupParams_[idx];
        auto& dsp = subgroupDsp_[idx];
        auto& buf = subgroupBufs_[idx];

        badSamples += subgroupRacks_[idx].processRT(buf.left.data(), buf.right.data(), n,
                                                    &scProvider, sampleRate_, lowLatMode, lowLatThreshMs);

        const int sgComp = pdcOn ? std::max(0, maxBusLatency - sgLatencies[idx]) : 0;
        subgroupPdcDelay_[idx].setDelaySamples(sgComp);
        subgroupPdcDelay_[idx].processStereoInPlace(buf.left.data(), buf.right.data(), n);

        const bool muted = params.mute.load(std::memory_order_relaxed);
        const float faderLin = muted ? 0.0f : daw::core::dbToLinear(params.faderDb.load(std::memory_order_relaxed));
        const float p = std::clamp(params.pan.load(std::memory_order_relaxed), -1.0f, 1.0f);
        dsp.gainL.setTarget(faderLin * (p > 0.0f ? 1.0f - p : 1.0f));
        dsp.gainR.setTarget(faderLin * (p < 0.0f ? 1.0f + p : 1.0f));

        if (params.solo.load(std::memory_order_relaxed) && soloMode == SoloMode::PFL) {
            anySolo = true;
            for (int i = 0; i < n; ++i) {
                soloBusBuf_.left[static_cast<size_t>(i)] += buf.left[static_cast<size_t>(i)];
                soloBusBuf_.right[static_cast<size_t>(i)] += buf.right[static_cast<size_t>(i)];
            }
        }

        for (int i = 0; i < n; ++i) {
            buf.left[static_cast<size_t>(i)] *= dsp.gainL.next();
            buf.right[static_cast<size_t>(i)] *= dsp.gainR.next();
        }

        subgroupMeters_[idx].pushBlock(buf.left.data(), buf.right.data(), n);
        if (isRecording) {
            rec->pushTrackAudioRT(daw::recorder::kRecTrackSubgroupBase + sg,
                                  daw::recorder::RecordTapPoint::PostFader,
                                  buf.left.data(), buf.right.data(), n);
        }

        if (params.solo.load(std::memory_order_relaxed) && soloMode == SoloMode::AFL) {
            anySolo = true;
            for (int i = 0; i < n; ++i) {
                soloBusBuf_.left[static_cast<size_t>(i)] += buf.left[static_cast<size_t>(i)];
                soloBusBuf_.right[static_cast<size_t>(i)] += buf.right[static_cast<size_t>(i)];
            }
        }

        if (params.routeToMaster.load(std::memory_order_relaxed)) {
            for (int i = 0; i < n; ++i) {
                masterBuf_.left[static_cast<size_t>(i)] += buf.left[static_cast<size_t>(i)];
                masterBuf_.right[static_cast<size_t>(i)] += buf.right[static_cast<size_t>(i)];
            }
        }
    }

    // 6. Process Aux Buses (Insert Rack -> Bus PDC -> Fader -> Master PGM)
    for (int a = 0; a < kNumAuxBuses; ++a) {
        const size_t idx = static_cast<size_t>(a);
        auto& params = auxParams_[idx];
        auto& dsp = auxDsp_[idx];
        auto& buf = auxBufs_[idx];

        badSamples += auxRacks_[idx].processRT(buf.left.data(), buf.right.data(), n,
                                               &scProvider, sampleRate_, lowLatMode, lowLatThreshMs);

        const int auxComp = pdcOn ? std::max(0, maxBusLatency - auxLatencies[idx]) : 0;
        auxPdcDelay_[idx].setDelaySamples(auxComp);
        auxPdcDelay_[idx].processStereoInPlace(buf.left.data(), buf.right.data(), n);

        const bool muted = params.mute.load(std::memory_order_relaxed);
        const float faderLin = muted ? 0.0f : daw::core::dbToLinear(params.faderDb.load(std::memory_order_relaxed));
        dsp.gainL.setTarget(faderLin);
        dsp.gainR.setTarget(faderLin);

        if (params.solo.load(std::memory_order_relaxed) && soloMode == SoloMode::PFL) {
            anySolo = true;
            for (int i = 0; i < n; ++i) {
                soloBusBuf_.left[static_cast<size_t>(i)] += buf.left[static_cast<size_t>(i)];
                soloBusBuf_.right[static_cast<size_t>(i)] += buf.right[static_cast<size_t>(i)];
            }
        }

        for (int i = 0; i < n; ++i) {
            buf.left[static_cast<size_t>(i)] *= dsp.gainL.next();
            buf.right[static_cast<size_t>(i)] *= dsp.gainR.next();
        }

        auxMeters_[idx].pushBlock(buf.left.data(), buf.right.data(), n);
        if (isRecording) {
            rec->pushTrackAudioRT(daw::recorder::kRecTrackAuxBase + a,
                                  daw::recorder::RecordTapPoint::PostFader,
                                  buf.left.data(), buf.right.data(), n);
        }

        if (params.solo.load(std::memory_order_relaxed) && soloMode == SoloMode::AFL) {
            anySolo = true;
            for (int i = 0; i < n; ++i) {
                soloBusBuf_.left[static_cast<size_t>(i)] += buf.left[static_cast<size_t>(i)];
                soloBusBuf_.right[static_cast<size_t>(i)] += buf.right[static_cast<size_t>(i)];
            }
        }

        if (params.routeToMaster.load(std::memory_order_relaxed)) {
            for (int i = 0; i < n; ++i) {
                masterBuf_.left[static_cast<size_t>(i)] += buf.left[static_cast<size_t>(i)];
                masterBuf_.right[static_cast<size_t>(i)] += buf.right[static_cast<size_t>(i)];
            }
        }

        // Inject Talkback into Aux 3 / Aux 4 AFTER Master summing so Talkback NEVER leaks to PGM!
        if ((a == 2 && (tbDestMask & kTalkbackDestAux3) != 0) ||
            (a == 3 && (tbDestMask & kTalkbackDestAux4) != 0)) {
            for (int i = 0; i < n; ++i) {
                const float tb = talkbackScratch_[static_cast<size_t>(i)];
                buf.left[static_cast<size_t>(i)] += tb;
                buf.right[static_cast<size_t>(i)] += tb;
            }
        }
    }

    // 6b. Dedicated Broadcast Mix-Minus (N-1) Buses (sum all active post-fader inputs EXCEPT 128-ch excluded mask + Talkback)
    for (int mm = 0; mm < kNumMixMinusBuses; ++mm) {
        const size_t idx = static_cast<size_t>(mm);
        auto& params = mixMinusParams_[idx];
        auto& buf = mixMinusBufs_[idx];

        const uint64_t exclLo = params.excludeMask.loadWord(0);
        const uint64_t exclHi = params.excludeMask.loadWord(1);
        for (int ch = 0; ch < numInputs; ++ch) {
            const uint64_t word = (ch < 64) ? exclLo : exclHi;
            if ((word & (1ull << (ch & 63))) != 0) continue;
            const auto& inOut = directOutBufs_[static_cast<size_t>(ch)];
            for (int i = 0; i < n; ++i) {
                buf.left[static_cast<size_t>(i)] += inOut.left[static_cast<size_t>(i)];
                buf.right[static_cast<size_t>(i)] += inOut.right[static_cast<size_t>(i)];
            }
        }

        const bool muted = params.mute.load(std::memory_order_relaxed);
        const float targetLin = muted ? 0.0f : daw::core::dbToLinear(params.faderDb.load(std::memory_order_relaxed));
        mixMinusGainSmoothers_[idx].setTarget(targetLin);
        for (int i = 0; i < n; ++i) {
            const float g = mixMinusGainSmoothers_[idx].next();
            buf.left[static_cast<size_t>(i)] *= g;
            buf.right[static_cast<size_t>(i)] *= g;
        }

        const uint8_t mmTbBit = (mm == 0) ? kTalkbackDestMixMinus1 : kTalkbackDestMixMinus2;
        if ((tbDestMask & mmTbBit) != 0) {
            for (int i = 0; i < n; ++i) {
                const float tb = talkbackScratch_[static_cast<size_t>(i)];
                buf.left[static_cast<size_t>(i)] += tb;
                buf.right[static_cast<size_t>(i)] += tb;
            }
        }

        badSamples += daw::core::sanitizeAudioBuffer(buf.left.data(), n);
        badSamples += daw::core::sanitizeAudioBuffer(buf.right.data(), n);
        daw::core::applySafetyCeiling(buf.left.data(), n);
        daw::core::applySafetyCeiling(buf.right.data(), n);
        mixMinusMeters_[idx].pushBlock(buf.left.data(), buf.right.data(), n);
    }

    // 7. Align Direct-to-Master Sum to `maxBusLatency` and sum into Master PGM
    directMasterPdcDelay_.setDelaySamples(pdcOn ? maxBusLatency : 0);
    directMasterPdcDelay_.processStereoInPlace(directMasterSumBuf_.left.data(),
                                               directMasterSumBuf_.right.data(), n);
    for (int i = 0; i < n; ++i) {
        masterBuf_.left[static_cast<size_t>(i)] += directMasterSumBuf_.left[static_cast<size_t>(i)];
        masterBuf_.right[static_cast<size_t>(i)] += directMasterSumBuf_.right[static_cast<size_t>(i)];
    }

    anySoloActive_.store(anySolo, std::memory_order_relaxed);

    // Optional Direct Test Signal injection into Master PGM
    if (routeTestSignalToMaster && testSignal != nullptr) {
        for (int i = 0; i < n; ++i) {
            masterBuf_.left[static_cast<size_t>(i)] += testSignal[i];
            masterBuf_.right[static_cast<size_t>(i)] += testSignal[i];
        }
    }

    // 8. Master Broadcast PGM Bus (Mastering Insert Rack -> Fader/Dim/Mute -> Safety Limiter)
    {
        badSamples += masterRack_.processRT(masterBuf_.left.data(), masterBuf_.right.data(), n,
                                            &scProvider, sampleRate_, lowLatMode, lowLatThreshMs);
        const int masterLat = masterRack_.effectiveLatencySamplesRT(sampleRate_, lowLatMode, lowLatThreshMs);
        const int totalLat = (pdcOn ? (maxInputLatency + maxBusLatency) : 0) + masterLat;
        totalPdcLatencySamples_.store(totalLat, std::memory_order_relaxed);

        const bool mMute = masterParams_.mute.load(std::memory_order_relaxed);
        const bool mDim = masterParams_.dim.load(std::memory_order_relaxed);
        float mGain = mMute ? 0.0f : daw::core::dbToLinear(masterParams_.faderDb.load(std::memory_order_relaxed));
        if (mDim) mGain *= 0.1f;
        masterGainSmoother_.setTarget(mGain);

        for (int i = 0; i < n; ++i) {
            const float g = masterGainSmoother_.next();
            masterBuf_.left[static_cast<size_t>(i)] *= g;
            masterBuf_.right[static_cast<size_t>(i)] *= g;
        }

        badSamples += daw::core::sanitizeAudioBuffer(masterBuf_.left.data(), n);
        badSamples += daw::core::sanitizeAudioBuffer(masterBuf_.right.data(), n);

        if (masterParams_.safetyLimiterEnabled.load(std::memory_order_relaxed)) {
            daw::core::applySafetyCeiling(masterBuf_.left.data(), n);
            daw::core::applySafetyCeiling(masterBuf_.right.data(), n);
        }

        masterMeter_.pushBlock(masterBuf_.left.data(), masterBuf_.right.data(), n);
        masterLoudnessMeter_.processStereoRT(masterBuf_.left.data(), masterBuf_.right.data(), n);
        if (isRecording) {
            rec->pushTrackAudioRT(daw::recorder::kRecTrackMasterIndex,
                                  daw::recorder::RecordTapPoint::PostFader,
                                  masterBuf_.left.data(), masterBuf_.right.data(), n);
            rec->advanceRecordedFramesRT(n);
        }
    }

    // 9. Control Room / Monitor (Cue) Bus (with automatic Talkback Dim + Talkback Cue injection)
    {
        const float* monSrcL = nullptr;
        const float* monSrcR = nullptr;
        if (anySolo) {
            monSrcL = soloBusBuf_.left.data();
            monSrcR = soloBusBuf_.right.data();
        } else {
            const auto monSrc = static_cast<OutputBusSource>(
                monitorParams_.monitorSource.load(std::memory_order_relaxed));
            monSrcL = resolveBusPointerRT(monSrc, 0);
            monSrcR = resolveBusPointerRT(monSrc, 1);
        }

        const bool monMute = monitorParams_.mute.load(std::memory_order_relaxed);
        const bool monDim = monitorParams_.dim.load(std::memory_order_relaxed) ||
                            (tbActive && talkbackParams_.autoDimMonitor.load(std::memory_order_relaxed));
        const bool monMono = monitorParams_.monoSum.load(std::memory_order_relaxed);
        float monGain = monMute ? 0.0f : daw::core::dbToLinear(monitorParams_.levelDb.load(std::memory_order_relaxed));
        if (monDim) monGain *= 0.1f;
        monitorGainSmoother_.setTarget(monGain);

        const bool injectTbToMonitor = (tbDestMask & kTalkbackDestMonitor) != 0;
        for (int i = 0; i < n; ++i) {
            const float g = monitorGainSmoother_.next();
            float l = monSrcL ? monSrcL[i] : 0.0f;
            float r = monSrcR ? monSrcR[i] : l;
            if (monMono) {
                const float mid = 0.5f * (l + r);
                l = mid;
                r = mid;
            }
            const float tb = injectTbToMonitor ? talkbackScratch_[static_cast<size_t>(i)] : 0.0f;
            monitorBuf_.left[static_cast<size_t>(i)] = l * g + tb;
            monitorBuf_.right[static_cast<size_t>(i)] = r * g + tb;
        }
        daw::core::applySafetyCeiling(monitorBuf_.left.data(), n);
        daw::core::applySafetyCeiling(monitorBuf_.right.data(), n);
        monitorMeter_.pushBlock(monitorBuf_.left.data(), monitorBuf_.right.data(), n);
    }

    // 9b. CrossLink Personal Monitor Bus Server feed (lock-free planar push for smartphone IEM clients)
    if (auto* monSrv = monitorServer_.load(std::memory_order_acquire);
        monSrv != nullptr && monSrv->isRunning()) {
        int tapCount = 0;
        for (int ch = 0; ch < numInputs && tapCount < kMaxCrossLinkIoChannels; ++ch) {
            monitorTapPtrs_[static_cast<size_t>(tapCount++)] = directOutBufs_[static_cast<size_t>(ch)].left.data();
        }
        if (tapCount + 2 <= kMaxCrossLinkIoChannels) {
            monitorTapPtrs_[static_cast<size_t>(tapCount++)] = masterBuf_.left.data();
            monitorTapPtrs_[static_cast<size_t>(tapCount++)] = masterBuf_.right.data();
        }
        monSrv->pushMixerAudioRT(monitorTapPtrs_.data(),
                                 static_cast<uint32_t>(tapCount),
                                 static_cast<uint32_t>(n));
    }

    // 10. Unified 1-to-Many Output Matrix -> Hardware Outputs
    if (hwOutputs != nullptr && numHwOutputs > 0) {
        const int maxHw = std::min(numHwOutputs, kMaxHwChannels);
        for (int ch = 0; ch < maxHw; ++ch) {
            float* dst = hwOutputs[ch];
            if (!dst) continue;
            const auto& route = patch.hwOutputs[static_cast<size_t>(ch)];
            const bool portEnabled = (patch.hwOutputEnabled[static_cast<size_t>(ch)] != 0);
            const float* src = (portEnabled && route.enabled)
                                   ? resolveBusPointerRT(route.bus, route.leg)
                                   : nullptr;
            if (src) {
                std::memcpy(dst, src, static_cast<size_t>(n) * sizeof(float));
            } else {
                std::memset(dst, 0, static_cast<size_t>(n) * sizeof(float));
            }
        }
    }

    // 11. Unified 1-to-Many Output Matrix -> CrossLink AoIP TX Outputs
    if (clTxOutputs != nullptr && numClTxOutputs > 0) {
        const int maxCl = std::min(numClTxOutputs, kMaxCrossLinkIoChannels);
        for (int ch = 0; ch < maxCl; ++ch) {
            float* dst = clTxOutputs[ch];
            if (!dst) continue;
            const auto& route = patch.clTxOutputs[static_cast<size_t>(ch)];
            const float* src = route.enabled ? resolveBusPointerRT(route.bus, route.leg) : nullptr;
            if (src) {
                std::memcpy(dst, src, static_cast<size_t>(n) * sizeof(float));
            } else {
                std::memset(dst, 0, static_cast<size_t>(n) * sizeof(float));
            }
        }
    }

    return badSamples;
}

}  // namespace daw::audio
