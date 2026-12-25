/*
 * BroadcastDAW v4.7.0 — Zero-Latency Broadcast Cue Player Implementation
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#include "engine/cue_player.hpp"
#include "disk/wav.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace daw::show {

/* ===================== MidiCueQueue (Lock-Free SPSC) ===================== */

bool MidiCueQueue::push_rt(const MidiCueEvent &ev) noexcept {
    const uint32_t h = head_.load(std::memory_order_relaxed);
    const uint32_t next = (h + 1u) & (kMidiCueQueueSize - 1u);
    if (next == tail_.load(std::memory_order_acquire)) return false; /* full */
    ring_[h] = ev;
    head_.store(next, std::memory_order_release);
    return true;
}

bool MidiCueQueue::pop(MidiCueEvent &out) noexcept {
    const uint32_t t = tail_.load(std::memory_order_relaxed);
    if (t == head_.load(std::memory_order_acquire)) return false;
    out = ring_[t];
    tail_.store((t + 1u) & (kMidiCueQueueSize - 1u), std::memory_order_release);
    return true;
}

void MidiCueQueue::clear() noexcept {
    tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release);
}

uint32_t MidiCueQueue::size_approx() const noexcept {
    const uint32_t h = head_.load(std::memory_order_acquire);
    const uint32_t t = tail_.load(std::memory_order_acquire);
    return (h - t) & (kMidiCueQueueSize - 1u);
}

/* ===================== CuePlayer ===================== */

CuePlayer::CuePlayer() {
    for (uint32_t s = 0u; s < kCueSlots; ++s) {
        rt_cfg_idx_[s].store(0u, std::memory_order_relaxed);
        active_buf_[s].store(nullptr, std::memory_order_relaxed);
        play_gen_[s].store(0u, std::memory_order_relaxed);
        stop_gen_[s].store(0u, std::memory_order_relaxed);
        playing_flag_[s].store(false, std::memory_order_relaxed);
        ui_cfg_[s].name = "Cue " + std::to_string(s + 1u);
    }
    prepare(48000u, 512u);
}

void CuePlayer::prepare(uint32_t sample_rate, uint32_t max_block_frames) {
    sr_ = (sample_rate >= 8000u) ? sample_rate : 48000u;
    max_block_ = (max_block_frames >= 16u) ? max_block_frames : 512u;
    reset();
}

void CuePlayer::reset() noexcept {
    for (uint32_t s = 0u; s < kCueSlots; ++s) {
        voices_[s] = RtVoice{};
        voices_[s].play_gen_seen = play_gen_[s].load(std::memory_order_relaxed);
        voices_[s].stop_gen_seen = stop_gen_[s].load(std::memory_order_relaxed);
        playing_flag_[s].store(false, std::memory_order_relaxed);
    }
    midi_q_.clear();
}

float CuePlayer::db_to_lin(float db) noexcept {
    if (db <= -119.5f) return 0.0f;
    return std::pow(10.0f, db * 0.05f);
}

bool CuePlayer::load_ram_buffer(uint32_t slot, const float *l, const float *r, uint32_t frames, uint32_t src_rate) {
    if (slot >= kCueSlots || l == nullptr || frames == 0u || src_rate == 0u) return false;
    auto buf = std::make_unique<CueAudioBuffer>();
    buf->sample_rate = sr_;

    if (src_rate == sr_) {
        buf->frames = frames;
        buf->left.assign(l, l + frames);
        if (r != nullptr) buf->right.assign(r, r + frames);
        else buf->right = buf->left;
    } else {
        /* Linear off-thread resampling to session sample rate (48/96 kHz) */
        const double ratio = static_cast<double>(src_rate) / static_cast<double>(sr_);
        const uint32_t out_n = std::max(1u, static_cast<uint32_t>(std::llround(static_cast<double>(frames) / ratio)));
        buf->frames = out_n;
        buf->left.resize(out_n);
        buf->right.resize(out_n);
        for (uint32_t i = 0u; i < out_n; ++i) {
            const double src_pos = static_cast<double>(i) * ratio;
            const uint32_t i0 = std::min(frames - 1u, static_cast<uint32_t>(src_pos));
            const uint32_t i1 = std::min(frames - 1u, i0 + 1u);
            const float frac = static_cast<float>(src_pos - static_cast<double>(i0));
            buf->left[i] = l[i0] + (l[i1] - l[i0]) * frac;
            const float r0 = (r != nullptr) ? r[i0] : l[i0];
            const float r1 = (r != nullptr) ? r[i1] : l[i1];
            buf->right[i] = r0 + (r1 - r0) * frac;
        }
    }

    const CueAudioBuffer *raw = buf.get();
    active_buf_[slot].store(raw, std::memory_order_release);
    owned_buf_[slot] = std::move(buf);
    return true;
}

bool CuePlayer::load_wav_file(uint32_t slot, const std::string &wav_path) {
    if (slot >= kCueSlots || wav_path.empty()) return false;
    disk::WavReader wr;
    if (!wr.open(wav_path)) return false;
    const uint32_t total = static_cast<uint32_t>(std::min<uint64_t>(wr.frames(), 48000ull * 300ull)); /* cap 5 min in RAM */
    if (total == 0u) return false;

    const uint16_t ch = wr.channels();
    std::vector<int32_t> c0(total), c1(total);
    std::vector<int32_t *> ptrs(ch, nullptr);
    ptrs[0] = c0.data();
    if (ch >= 2u) ptrs[1] = c1.data();
    const uint32_t got = wr.read_multi(ptrs.data(), total);
    wr.close();
    if (got == 0u) return false;

    constexpr float kScale24 = 1.0f / 8388608.0f;
    std::vector<float> fl(got), fr(got);
    for (uint32_t i = 0u; i < got; ++i) {
        fl[i] = static_cast<float>(c0[i]) * kScale24;
        fr[i] = (ch >= 2u) ? (static_cast<float>(c1[i]) * kScale24) : fl[i];
    }
    ui_cfg_[slot].source_path = wav_path;
    return load_ram_buffer(slot, fl.data(), fr.data(), got, wr.sample_rate());
}

void CuePlayer::set_slot_config(uint32_t slot, const CueSlotConfig &cfg) {
    if (slot >= kCueSlots) return;
    ui_cfg_[slot] = cfg;
    const uint32_t next = 1u - rt_cfg_idx_[slot].load(std::memory_order_acquire);
    RtConfig &rc = rt_cfg_[slot][next];
    rc.gain_lin         = db_to_lin(std::clamp(cfg.gain_db, -60.0f, 12.0f));
    rc.in_frame         = cfg.in_frame;
    rc.out_frame        = cfg.out_frame;
    rc.fade_in_samples  = static_cast<uint32_t>(std::max(0.0f, cfg.fade_in_ms) * 0.001f * static_cast<float>(sr_));
    rc.fade_out_samples = std::max(1u, static_cast<uint32_t>(std::max(1.0f, cfg.fade_out_ms) * 0.001f * static_cast<float>(sr_)));
    rc.mode             = cfg.mode;
    rc.exclusive_group  = cfg.exclusive_group;
    rc.dest_kind        = cfg.dest_kind;
    rc.dest_index       = cfg.dest_index;
    rc.midi_on_start    = cfg.midi_on_start;
    rc.midi_on_stop     = cfg.midi_on_stop;
    rt_cfg_idx_[slot].store(next, std::memory_order_release);
}

CueSlotConfig CuePlayer::slot_config(uint32_t slot) const {
    return (slot < kCueSlots) ? ui_cfg_[slot] : CueSlotConfig{};
}

bool CuePlayer::slot_loaded(uint32_t slot) const noexcept {
    return (slot < kCueSlots) && (active_buf_[slot].load(std::memory_order_acquire) != nullptr);
}

void CuePlayer::play_cue(uint32_t slot) noexcept {
    if (slot < kCueSlots) play_gen_[slot].fetch_add(1u, std::memory_order_release);
}

void CuePlayer::stop_cue(uint32_t slot) noexcept {
    if (slot < kCueSlots) stop_gen_[slot].fetch_add(1u, std::memory_order_release);
}

void CuePlayer::stop_all() noexcept {
    for (uint32_t s = 0u; s < kCueSlots; ++s) stop_gen_[s].fetch_add(1u, std::memory_order_release);
}

bool CuePlayer::is_playing(uint32_t slot) const noexcept {
    return (slot < kCueSlots) ? playing_flag_[slot].load(std::memory_order_relaxed) : false;
}

void CuePlayer::emit_midi_rt(uint32_t slot, bool is_stop, const MidiCueSpec &spec) noexcept {
    if (spec.type == MidiCueType::None) return;
    MidiCueEvent ev{};
    ev.cue_slot = slot;
    ev.is_stop  = is_stop;
    ev.spec     = spec;
    const uint8_t ch = spec.channel & 0x0Fu;
    switch (spec.type) {
    case MidiCueType::NoteOnOff:
        ev.bytes[0] = static_cast<uint8_t>((is_stop ? 0x80u : 0x90u) | ch);
        ev.bytes[1] = spec.data1 & 0x7Fu;
        ev.bytes[2] = is_stop ? 0u : (spec.data2 & 0x7Fu);
        ev.byte_len = 3u;
        break;
    case MidiCueType::ControlChange:
        ev.bytes[0] = static_cast<uint8_t>(0xB0u | ch);
        ev.bytes[1] = spec.data1 & 0x7Fu;
        ev.bytes[2] = spec.data2 & 0x7Fu;
        ev.byte_len = 3u;
        break;
    case MidiCueType::ProgramChange:
        ev.bytes[0] = static_cast<uint8_t>(0xC0u | ch);
        ev.bytes[1] = spec.data1 & 0x7Fu;
        ev.byte_len = 2u;
        break;
    case MidiCueType::MscGo:
        /* Compact MSC GO frame: F0 7F 7F 02 7F 01 (device all, GO) */
        ev.bytes[0] = 0xF0u; ev.bytes[1] = 0x7Fu; ev.bytes[2] = 0x7Fu;
        ev.bytes[3] = 0x02u; ev.bytes[4] = spec.data1 & 0x7Fu; ev.bytes[5] = 0xF7u;
        ev.byte_len = 6u;
        break;
    default:
        return;
    }
    (void)midi_q_.push_rt(ev);
}

void CuePlayer::process_rt(CueProcessOutputs &out, uint32_t frames) noexcept {
    const uint32_t n = std::min(frames, max_block_);

    /* Pass 1: detect new play/stop triggers & enforce StopOthers / Exclusive Group */
    for (uint32_t s = 0u; s < kCueSlots; ++s) {
        RtVoice &v = voices_[s];
        const RtConfig &rc = rt_cfg_[s][rt_cfg_idx_[s].load(std::memory_order_acquire)];
        const uint32_t pg = play_gen_[s].load(std::memory_order_acquire);
        const uint32_t sg = stop_gen_[s].load(std::memory_order_acquire);

        if (pg != v.play_gen_seen) {
            v.play_gen_seen = pg;
            const CueAudioBuffer *buf = active_buf_[s].load(std::memory_order_acquire);
            if (buf != nullptr && buf->frames > 0u) {
                /* Exclusive Group or StopOthers stops sibling voices smoothly */
                if (rc.mode == CueTriggerMode::StopOthers || rc.exclusive_group > 0u) {
                    for (uint32_t o = 0u; o < kCueSlots; ++o) {
                        if (o == s || !voices_[o].active) continue;
                        const RtConfig &orc = rt_cfg_[o][rt_cfg_idx_[o].load(std::memory_order_acquire)];
                        if (rc.mode == CueTriggerMode::StopOthers ||
                            (rc.exclusive_group > 0u && orc.exclusive_group == rc.exclusive_group)) {
                            if (!voices_[o].stopping) {
                                voices_[o].stopping = true;
                                voices_[o].fade_out_pos = 0u;
                                emit_midi_rt(o, true, orc.midi_on_stop);
                            }
                        }
                    }
                }
                v.active = true;
                v.stopping = false;
                v.pos = std::min(rc.in_frame, buf->frames - 1u);
                v.fade_in_pos = 0u;
                v.fade_out_pos = 0u;
                emit_midi_rt(s, false, rc.midi_on_start);
            }
        }

        if (sg != v.stop_gen_seen) {
            v.stop_gen_seen = sg;
            if (v.active && !v.stopping) {
                v.stopping = true;
                v.fade_out_pos = 0u;
                emit_midi_rt(s, true, rc.midi_on_stop);
            }
        }
    }

    /* Pass 2: render active voices with 0 allocations */
    for (uint32_t s = 0u; s < kCueSlots; ++s) {
        RtVoice &v = voices_[s];
        if (!v.active) {
            playing_flag_[s].store(false, std::memory_order_relaxed);
            continue;
        }
        const CueAudioBuffer *buf = active_buf_[s].load(std::memory_order_acquire);
        if (buf == nullptr || buf->frames == 0u) {
            v.active = false;
            playing_flag_[s].store(false, std::memory_order_relaxed);
            continue;
        }

        const RtConfig &rc = rt_cfg_[s][rt_cfg_idx_[s].load(std::memory_order_acquire)];
        const uint32_t start_f = std::min(rc.in_frame, buf->frames - 1u);
        const uint32_t end_f = (rc.out_frame > start_f && rc.out_frame <= buf->frames) ? rc.out_frame : buf->frames;

        float *dst_l = (rc.dest_kind == CueDestKind::CuePfl) ? out.pfl_l : out.main_l;
        float *dst_r = (rc.dest_kind == CueDestKind::CuePfl) ? out.pfl_r : out.main_r;

        for (uint32_t i = 0u; i < n; ++i) {
            if (!v.active) break;

            float env = rc.gain_lin;
            if (rc.fade_in_samples > 0u && v.fade_in_pos < rc.fade_in_samples) {
                env *= static_cast<float>(v.fade_in_pos) / static_cast<float>(rc.fade_in_samples);
                ++v.fade_in_pos;
            }
            if (v.stopping) {
                const float rem = 1.0f - (static_cast<float>(v.fade_out_pos) / static_cast<float>(rc.fade_out_samples));
                env *= std::max(0.0f, rem);
                ++v.fade_out_pos;
                if (v.fade_out_pos >= rc.fade_out_samples) {
                    v.active = false;
                    break;
                }
            }

            const float sl = buf->left[v.pos] * env;
            const float sr = buf->right[v.pos] * env;
            if (dst_l != nullptr) dst_l[i] += sl;
            if (dst_r != nullptr) dst_r[i] += sr;

            ++v.pos;
            if (v.pos >= end_f) {
                if (rc.mode == CueTriggerMode::Loop && !v.stopping) {
                    v.pos = start_f;
                } else {
                    v.active = false;
                    if (!v.stopping) emit_midi_rt(s, true, rc.midi_on_stop);
                    break;
                }
            }
        }
        playing_flag_[s].store(v.active, std::memory_order_relaxed);
    }
}

} /* namespace daw::show */
