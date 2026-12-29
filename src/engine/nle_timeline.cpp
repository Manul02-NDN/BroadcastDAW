/*
 * BroadcastDAW v6.2.0 — NleTimelineEngine Implementation
 * 100% Sovereign MIT C++20. Lock-Free RCU RT playback (rt_alloc == 0, 0 mutexes).
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "engine/nle_timeline.hpp"
#include "disk/wav.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <lanvid/fs_utf8.hpp>
#include <sstream>

namespace daw::nle {

namespace {

constexpr float kHalfPi = 1.57079632679489661923f;
constexpr float kPi     = 3.14159265358979323846f;

inline float db_to_lin(float db) noexcept {
    return std::pow(10.0f, db * 0.05f);
}

void build_level(const float *pcm, size_t frames, size_t stride, std::vector<PeakBin> &out) {
    out.clear();
    if (!pcm || frames == 0 || stride == 0) return;
    const size_t bins = (frames + stride - 1) / stride;
    out.resize(bins);
    for (size_t b = 0; b < bins; ++b) {
        const size_t s0 = b * stride;
        const size_t s1 = std::min(frames, s0 + stride);
        float mn = 1.0f, mx = -1.0f;
        double sq = 0.0;
        for (size_t i = s0; i < s1; ++i) {
            const float v = pcm[i];
            if (v < mn) mn = v;
            if (v > mx) mx = v;
            sq += static_cast<double>(v) * static_cast<double>(v);
        }
        out[b].min_v = mn;
        out[b].max_v = mx;
        out[b].rms_v = static_cast<float>(std::sqrt(sq / static_cast<double>(s1 - s0)));
    }
}

bool extract_num(const std::string &s, size_t from, const std::string &key, uint64_t &out) {
    const std::string pat = "\"" + key + "\":";
    const size_t p = s.find(pat, from);
    if (p == std::string::npos) return false;
    out = std::strtoull(s.c_str() + p + pat.size(), nullptr, 10);
    return true;
}

bool extract_str(const std::string &s, size_t from, const std::string &key, std::string &out) {
    const std::string pat = "\"" + key + "\":\"";
    const size_t p = s.find(pat, from);
    if (p == std::string::npos) return false;
    const size_t e = s.find('"', p + pat.size());
    if (e == std::string::npos) return false;
    out = s.substr(p + pat.size(), e - (p + pat.size()));
    return true;
}

} /* namespace */

/* ============================================================================
 * MipmapPeakCache (.bdpeaks)
 * ========================================================================== */
void MipmapPeakCache::build_from_mono(const float *pcm, size_t frames, uint32_t sr) {
    sample_rate = sr;
    build_level(pcm, frames, 64u, level_64);
    build_level(pcm, frames, 512u, level_512);
    build_level(pcm, frames, 4096u, level_4096);
}

bool MipmapPeakCache::save_bdpeaks(const std::string &path) const {
    std::ofstream ofs = lanvid::fs::open_ofstream_utf8(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    const char magic[8] = { 'B', 'D', 'P', 'E', 'A', 'K', 'S', '1' };
    ofs.write(magic, 8);
    const uint32_t hdr[4] = {
        sample_rate,
        static_cast<uint32_t>(level_64.size()),
        static_cast<uint32_t>(level_512.size()),
        static_cast<uint32_t>(level_4096.size())
    };
    ofs.write(reinterpret_cast<const char *>(hdr), sizeof(hdr));
    if (!level_64.empty())   ofs.write(reinterpret_cast<const char *>(level_64.data()),   static_cast<std::streamsize>(level_64.size() * sizeof(PeakBin)));
    if (!level_512.empty())  ofs.write(reinterpret_cast<const char *>(level_512.data()),  static_cast<std::streamsize>(level_512.size() * sizeof(PeakBin)));
    if (!level_4096.empty()) ofs.write(reinterpret_cast<const char *>(level_4096.data()), static_cast<std::streamsize>(level_4096.size() * sizeof(PeakBin)));
    return ofs.good();
}

bool MipmapPeakCache::load_bdpeaks(const std::string &path) {
    std::ifstream ifs = lanvid::fs::open_ifstream_utf8(path, std::ios::binary);
    if (!ifs) return false;
    char magic[8]{};
    ifs.read(magic, 8);
    if (std::memcmp(magic, "BDPEAKS1", 8) != 0) return false;
    uint32_t hdr[4]{};
    ifs.read(reinterpret_cast<char *>(hdr), sizeof(hdr));
    sample_rate = hdr[0];
    level_64.resize(hdr[1]);
    level_512.resize(hdr[2]);
    level_4096.resize(hdr[3]);
    if (!level_64.empty())   ifs.read(reinterpret_cast<char *>(level_64.data()),   static_cast<std::streamsize>(level_64.size() * sizeof(PeakBin)));
    if (!level_512.empty())  ifs.read(reinterpret_cast<char *>(level_512.data()),  static_cast<std::streamsize>(level_512.size() * sizeof(PeakBin)));
    if (!level_4096.empty()) ifs.read(reinterpret_cast<char *>(level_4096.data()), static_cast<std::streamsize>(level_4096.size() * sizeof(PeakBin)));
    return ifs.good();
}

/* ============================================================================
 * NleTimelineEngine
 * ========================================================================== */
NleTimelineEngine::NleTimelineEngine(uint32_t sample_rate) : sr_(sample_rate >= 8000u ? sample_rate : 48000u) {}

void NleTimelineEngine::push_undo() {
    if (undo_stack_.size() >= kNleMaxUndo) {
        undo_stack_.erase(undo_stack_.begin());
    }
    undo_stack_.push_back(Snapshot{ audio_clips_, midi_clips_ });
    redo_stack_.clear();
}

uint64_t NleTimelineEngine::add_audio_clip(AudioClip clip) {
    if (on_air()) return 0u;
    push_undo();
    if (clip.id == 0u) clip.id = next_id_++;
    if (clip.length_smp == 0u && clip.pcm_l) clip.length_smp = clip.pcm_l->size();
    audio_clips_.push_back(std::move(clip));
    publish_rt_snapshot();
    return audio_clips_.back().id;
}

uint64_t NleTimelineEngine::add_midi_clip(MidiClip clip) {
    if (on_air()) return 0u;
    push_undo();
    if (clip.id == 0u) clip.id = next_id_++;
    midi_clips_.push_back(std::move(clip));
    publish_rt_snapshot();
    return midi_clips_.back().id;
}

uint64_t NleTimelineEngine::spot_to_bwf_timecode(uint32_t track_index, const std::string &wav_path) {
    if (on_air()) return 0u;
    daw::disk::WavReader r;
    if (!r.open(wav_path)) return 0u;

    const uint64_t total = r.frames();
    auto buf_l = std::make_shared<std::vector<float>>(static_cast<size_t>(total), 0.0f);
    auto buf_r = std::make_shared<std::vector<float>>(static_cast<size_t>(total), 0.0f);

    std::vector<int32_t> ch0(4096u), ch1(4096u);
    int32_t *ptrs[2] = { ch0.data(), (r.channels() > 1u) ? ch1.data() : nullptr };
    uint64_t off = 0u;
    constexpr float kInv24 = 1.0f / 8388608.0f;
    while (off < total) {
        const uint32_t todo = static_cast<uint32_t>(std::min<uint64_t>(4096u, total - off));
        const uint32_t got = r.read_multi(ptrs, todo);
        if (got == 0u) break;
        for (uint32_t i = 0u; i < got; ++i) {
            const float vl = static_cast<float>(ch0[i]) * kInv24;
            const float vr = (r.channels() > 1u) ? (static_cast<float>(ch1[i]) * kInv24) : vl;
            (*buf_l)[static_cast<size_t>(off + i)] = vl;
            (*buf_r)[static_cast<size_t>(off + i)] = vr;
        }
        off += got;
    }

    AudioClip clip{};
    clip.track_index        = track_index;
    clip.name               = wav_path;
    clip.source_path        = wav_path;
    clip.timeline_start_smp = r.time_reference(); /* Spot directly to BWF bext::TimeReference! */
    clip.length_smp         = total;
    clip.pcm_l              = std::move(buf_l);
    clip.pcm_r              = std::move(buf_r);
    return add_audio_clip(std::move(clip));
}

bool NleTimelineEngine::split_at(uint32_t track_index, uint64_t split_smp) {
    if (on_air()) return false;
    for (size_t i = 0; i < audio_clips_.size(); ++i) {
        auto &c = audio_clips_[i];
        if (c.track_index != track_index) continue;
        if (split_smp > c.timeline_start_smp && split_smp < c.timeline_start_smp + c.length_smp) {
            push_undo();
            auto &orig = audio_clips_[i];
            const uint64_t left_len = split_smp - orig.timeline_start_smp;
            AudioClip right = orig;
            right.id                 = next_id_++;
            right.timeline_start_smp = split_smp;
            right.source_offset_smp  = orig.source_offset_smp + left_len;
            right.length_smp         = orig.length_smp - left_len;
            right.fade_in_smp        = std::min<uint64_t>(right.length_smp / 2u, 64u);
            orig.length_smp          = left_len;
            orig.fade_out_smp        = std::min<uint64_t>(orig.length_smp / 2u, 64u);
            audio_clips_.push_back(std::move(right));
            publish_rt_snapshot();
            return true;
        }
    }
    return false;
}

bool NleTimelineEngine::trim_start(uint64_t clip_id, int64_t delta_smp) {
    if (on_air()) return false;
    for (auto &c : audio_clips_) {
        if (c.id != clip_id) continue;
        if (delta_smp > 0 && static_cast<uint64_t>(delta_smp) >= c.length_smp) return false;
        if (delta_smp < 0 && static_cast<uint64_t>(-delta_smp) > c.timeline_start_smp) return false;
        push_undo();
        if (delta_smp >= 0) {
            const uint64_t d = static_cast<uint64_t>(delta_smp);
            c.timeline_start_smp += d;
            c.source_offset_smp  += d;
            c.length_smp         -= d;
        } else {
            const uint64_t d = static_cast<uint64_t>(-delta_smp);
            const uint64_t shift = std::min(d, c.source_offset_smp);
            c.timeline_start_smp -= shift;
            c.source_offset_smp  -= shift;
            c.length_smp         += shift;
        }
        publish_rt_snapshot();
        return true;
    }
    return false;
}

bool NleTimelineEngine::trim_end(uint64_t clip_id, int64_t delta_smp) {
    if (on_air()) return false;
    for (auto &c : audio_clips_) {
        if (c.id != clip_id) continue;
        const int64_t new_len = static_cast<int64_t>(c.length_smp) + delta_smp;
        if (new_len <= 0) return false;
        push_undo();
        c.length_smp = static_cast<uint64_t>(new_len);
        publish_rt_snapshot();
        return true;
    }
    return false;
}

bool NleTimelineEngine::move_clip(uint64_t clip_id, uint64_t new_start_smp) {
    if (on_air()) return false;
    for (auto &c : audio_clips_) {
        if (c.id != clip_id) continue;
        push_undo();
        c.timeline_start_smp = new_start_smp;
        publish_rt_snapshot();
        return true;
    }
    return false;
}

bool NleTimelineEngine::slip_clip(uint64_t clip_id, int64_t delta_offset_smp) {
    if (on_air()) return false;
    for (auto &c : audio_clips_) {
        if (c.id != clip_id) continue;
        const int64_t next = static_cast<int64_t>(c.source_offset_smp) + delta_offset_smp;
        if (next < 0) return false;
        push_undo();
        c.source_offset_smp = static_cast<uint64_t>(next);
        publish_rt_snapshot();
        return true;
    }
    return false;
}

uint64_t NleTimelineEngine::duplicate_clip(uint64_t clip_id) {
    if (on_air()) return 0u;
    for (const auto &c : audio_clips_) {
        if (c.id != clip_id) continue;
        AudioClip dup = c;
        dup.id = next_id_++;
        dup.timeline_start_smp = c.timeline_start_smp + c.length_smp;
        return add_audio_clip(std::move(dup));
    }
    return 0u;
}

bool NleTimelineEngine::delete_clip(uint64_t clip_id, RippleMode ripple) {
    if (on_air()) return false;
    for (size_t i = 0; i < audio_clips_.size(); ++i) {
        if (audio_clips_[i].id != clip_id) continue;
        push_undo();
        const uint32_t trk = audio_clips_[i].track_index;
        const uint64_t st  = audio_clips_[i].timeline_start_smp;
        const uint64_t len = audio_clips_[i].length_smp;
        audio_clips_.erase(audio_clips_.begin() + static_cast<std::ptrdiff_t>(i));
        if (ripple != RippleMode::Off) {
            for (auto &other : audio_clips_) {
                if (ripple == RippleMode::SingleTrack && other.track_index != trk) continue;
                if (other.timeline_start_smp >= st + len) {
                    other.timeline_start_smp -= len;
                }
            }
            if (ripple == RippleMode::AllTracks) {
                for (auto &mc : midi_clips_) {
                    if (mc.timeline_start_smp >= st + len) mc.timeline_start_smp -= len;
                }
            }
        }
        publish_rt_snapshot();
        return true;
    }
    return false;
}

uint64_t NleTimelineEngine::snap_to_grid(uint64_t smp, SnapMode mode) const noexcept {
    if (mode == SnapMode::Off) return smp;
    if (mode == SnapMode::BarsBeats) {
        const double spb = (60.0 / static_cast<double>(bpm_)) * static_cast<double>(sr_);
        return static_cast<uint64_t>(std::llround(std::round(static_cast<double>(smp) / spb) * spb));
    }
    if (mode == SnapMode::Timecode25) {
        const uint64_t frame_smp = std::max<uint64_t>(1u, sr_ / 25u);
        return ((smp + frame_smp / 2u) / frame_smp) * frame_smp;
    }
    if (mode == SnapMode::Locators) {
        uint64_t best = smp;
        uint64_t best_dist = UINT64_MAX;
        for (uint64_t loc : locators_) {
            const uint64_t d = (smp > loc) ? (smp - loc) : (loc - smp);
            if (d < best_dist) { best_dist = d; best = loc; }
        }
        return best;
    }
    return smp;
}

bool NleTimelineEngine::undo() {
    if (on_air() || undo_stack_.empty()) return false;
    redo_stack_.push_back(Snapshot{ audio_clips_, midi_clips_ });
    Snapshot prev = std::move(undo_stack_.back());
    undo_stack_.pop_back();
    audio_clips_ = std::move(prev.audio);
    midi_clips_  = std::move(prev.midi);
    publish_rt_snapshot();
    return true;
}

bool NleTimelineEngine::redo() {
    if (on_air() || redo_stack_.empty()) return false;
    undo_stack_.push_back(Snapshot{ audio_clips_, midi_clips_ });
    Snapshot next = std::move(redo_stack_.back());
    redo_stack_.pop_back();
    audio_clips_ = std::move(next.audio);
    midi_clips_  = std::move(next.midi);
    publish_rt_snapshot();
    return true;
}

uint64_t NleTimelineEngine::timeline_end_smp() const noexcept {
    uint64_t end = 0u;
    for (const auto &c : audio_clips_) end = std::max(end, c.timeline_start_smp + c.length_smp);
    for (const auto &m : midi_clips_)  end = std::max(end, m.timeline_start_smp + m.length_smp);
    return end;
}

void NleTimelineEngine::publish_rt_snapshot() {
    const uint32_t cur  = active_rt_slot_.load(std::memory_order_acquire);
    const uint32_t next = cur ^ 1u;
    rt_slots_[next].audio = audio_clips_;
    rt_slots_[next].midi  = midi_clips_;
    active_rt_slot_.store(next, std::memory_order_release);
}

float NleTimelineEngine::eval_fade(uint64_t pos, uint64_t len, FadeCurve curve, bool fade_in) noexcept {
    if (len == 0u || pos >= len) return fade_in ? 1.0f : 0.0f;
    float t = static_cast<float>(pos) / static_cast<float>(len);
    if (!fade_in) t = 1.0f - t;
    switch (curve) {
    case FadeCurve::Linear:           return t;
    case FadeCurve::EqualPowerCosine: return std::sin(t * kHalfPi);
    case FadeCurve::SCurve:           return 0.5f - 0.5f * std::cos(t * kPi);
    }
    return t;
}

void NleTimelineEngine::render_track_rt(uint32_t track_index, uint64_t playhead_smp,
                                        float *out_l, float *out_r, uint32_t frames) const noexcept {
    if (!out_l || !out_r || frames == 0u) return;
    std::memset(out_l, 0, frames * sizeof(float));
    std::memset(out_r, 0, frames * sizeof(float));

    const uint32_t slot = active_rt_slot_.load(std::memory_order_acquire);
    const auto &clips = rt_slots_[slot].audio;
    const uint64_t blk_end = playhead_smp + frames;

    /* Find overlapping clip pairs on this track for automatic Equal-Power Crossfade */
    for (size_t idx = 0; idx < clips.size(); ++idx) {
        const auto &c = clips[idx];
        if (c.track_index != track_index || c.mute || !c.pcm_l) continue;
        const uint64_t c_start = c.timeline_start_smp;
        const uint64_t c_end   = c_start + c.length_smp;
        if (c_end <= playhead_smp || c_start >= blk_end) continue;

        const float gain = db_to_lin(std::clamp(c.clip_gain_db, -60.0f, 24.0f)) * (c.phase_invert ? -1.0f : 1.0f);
        const size_t src_sz_l = c.pcm_l->size();
        const size_t src_sz_r = c.pcm_r ? c.pcm_r->size() : 0u;
        const float *src_l = c.pcm_l->data();
        const float *src_r = c.pcm_r ? c.pcm_r->data() : src_l;

        /* Detect overlap with an adjacent clip on the same track for automatic Equal-Power Crossfade */
        uint64_t xfade_in_start  = c_start, xfade_in_len  = 0u;
        uint64_t xfade_out_start = c_end,   xfade_out_len = 0u;
        for (size_t j = 0; j < clips.size(); ++j) {
            if (j == idx) continue;
            const auto &o = clips[j];
            if (o.track_index != track_index || o.mute) continue;
            const uint64_t o_start = o.timeline_start_smp;
            const uint64_t o_end   = o_start + o.length_smp;
            if (o_start < c_start && o_end > c_start && o_end < c_end) {
                xfade_in_start = c_start;
                xfade_in_len   = std::max(xfade_in_len, o_end - c_start);
            }
            if (o_start > c_start && o_start < c_end && o_end > c_end) {
                xfade_out_start = std::min(xfade_out_start, o_start);
                xfade_out_len   = c_end - xfade_out_start;
            }
        }

        const uint64_t s0 = std::max(playhead_smp, c_start);
        const uint64_t s1 = std::min(blk_end, c_end);
        for (uint64_t s = s0; s < s1; ++s) {
            const uint64_t rel = s - c_start;
            const uint64_t src_pos = c.source_offset_smp + rel;
            if (src_pos >= src_sz_l) break;

            float env = 1.0f;
            /* Automatic equal-power crossfade takes precedence over manual fade in overlap zone */
            if (xfade_in_len > 0u && s >= xfade_in_start && s < xfade_in_start + xfade_in_len) {
                const float t = static_cast<float>(s - xfade_in_start) / static_cast<float>(xfade_in_len);
                env *= std::sin(t * kHalfPi);
            } else if (c.fade_in_smp > 0u && rel < c.fade_in_smp) {
                env *= eval_fade(rel, c.fade_in_smp, c.fade_in_curve, true);
            }

            if (xfade_out_len > 0u && s >= xfade_out_start && s < c_end) {
                const float t = static_cast<float>(s - xfade_out_start) / static_cast<float>(xfade_out_len);
                env *= std::cos(t * kHalfPi);
            } else if (c.fade_out_smp > 0u && rel + c.fade_out_smp > c.length_smp) {
                const uint64_t fpos = rel - (c.length_smp - c.fade_out_smp);
                env *= eval_fade(fpos, c.fade_out_smp, c.fade_out_curve, false);
            }

            const uint32_t oi = static_cast<uint32_t>(s - playhead_smp);
            out_l[oi] += src_l[src_pos] * gain * env;
            out_r[oi] += ((src_pos < src_sz_r) ? src_r[src_pos] : src_l[src_pos]) * gain * env;
        }
    }
}

std::string NleTimelineEngine::serialize_clips_json() const {
    std::ostringstream oss;
    oss << "{\"nle_clips\":[";
    for (size_t i = 0; i < audio_clips_.size(); ++i) {
        const auto &c = audio_clips_[i];
        if (i > 0) oss << ",";
        oss << "{\"id\":" << c.id
            << ",\"trk\":" << c.track_index
            << ",\"name\":\"" << c.name << "\""
            << ",\"start\":" << c.timeline_start_smp
            << ",\"len\":" << c.length_smp
            << ",\"off\":" << c.source_offset_smp
            << ",\"fi\":" << c.fade_in_smp
            << ",\"fo\":" << c.fade_out_smp << "}";
    }
    oss << "],\"midi_clips\":" << midi_clips_.size() << "}";
    return oss.str();
}

bool NleTimelineEngine::deserialize_clips_json(const std::string &json) {
    if (json.find("\"nle_clips\":[") == std::string::npos) return false;
    std::vector<AudioClip> parsed;
    size_t pos = json.find("\"nle_clips\":[");
    while ((pos = json.find("{\"id\":", pos)) != std::string::npos) {
        AudioClip c{};
        uint64_t v = 0u;
        if (extract_num(json, pos, "id", v)) c.id = v;
        if (extract_num(json, pos, "trk", v)) c.track_index = static_cast<uint32_t>(v);
        extract_str(json, pos, "name", c.name);
        if (extract_num(json, pos, "start", v)) c.timeline_start_smp = v;
        if (extract_num(json, pos, "len", v)) c.length_smp = v;
        if (extract_num(json, pos, "off", v)) c.source_offset_smp = v;
        if (extract_num(json, pos, "fi", v)) c.fade_in_smp = v;
        if (extract_num(json, pos, "fo", v)) c.fade_out_smp = v;
        parsed.push_back(std::move(c));
        pos += 6;
    }
    audio_clips_ = std::move(parsed);
    publish_rt_snapshot();
    return true;
}

} /* namespace daw::nle */
