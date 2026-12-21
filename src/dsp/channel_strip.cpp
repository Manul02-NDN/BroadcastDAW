#include "channel_strip.hpp"

#include "core/daw_core.hpp"

#include <algorithm>
#include <cmath>

namespace daw::dsp {

namespace {
constexpr double kPi = 3.14159265358979323846;
float coef(double fs, double ms) { return static_cast<float>(1.0 - std::exp(-1.0 / (fs * ms * 0.001))); }
}

void StripParams::reset() {
    trim_db = 0.0f; phase = false;
    gate_on = false; gate_thresh_db = -50.0f;
    eq_on = false; eq_low_db = 0.0f; eq_mid_db = 0.0f; eq_mid_hz = 1000.0f; eq_high_db = 0.0f;
    comp_on = false; comp_thresh_db = -18.0f; comp_ratio = 4.0f; comp_makeup_db = 0.0f;
    lim_on = false; lim_ceiling_db = -1.0f;
    fader_db = 0.0f; pan = 0.0f; mute = false; solo = false;
}

/* RBJ Audio EQ Cookbook forms */
void Biquad::low_shelf(double fs, double f0, double db) {
    const double A = std::pow(10.0, db / 40.0), w = 2.0 * kPi * f0 / fs, c = std::cos(w), s = std::sin(w);
    const double al = s / 2.0 * std::sqrt(2.0), sa = 2.0 * std::sqrt(A) * al;
    const double a0 = (A + 1) + (A - 1) * c + sa;
    b0 = static_cast<float>(A * ((A + 1) - (A - 1) * c + sa) / a0);
    b1 = static_cast<float>(2 * A * ((A - 1) - (A + 1) * c) / a0);
    b2 = static_cast<float>(A * ((A + 1) - (A - 1) * c - sa) / a0);
    a1 = static_cast<float>(-2 * ((A - 1) + (A + 1) * c) / a0);
    a2 = static_cast<float>(((A + 1) + (A - 1) * c - sa) / a0);
}
void Biquad::high_shelf(double fs, double f0, double db) {
    const double A = std::pow(10.0, db / 40.0), w = 2.0 * kPi * f0 / fs, c = std::cos(w), s = std::sin(w);
    const double al = s / 2.0 * std::sqrt(2.0), sa = 2.0 * std::sqrt(A) * al;
    const double a0 = (A + 1) - (A - 1) * c + sa;
    b0 = static_cast<float>(A * ((A + 1) + (A - 1) * c + sa) / a0);
    b1 = static_cast<float>(-2 * A * ((A - 1) + (A + 1) * c) / a0);
    b2 = static_cast<float>(A * ((A + 1) + (A - 1) * c - sa) / a0);
    a1 = static_cast<float>(2 * ((A - 1) - (A + 1) * c) / a0);
    a2 = static_cast<float>(((A + 1) - (A - 1) * c - sa) / a0);
}
void Biquad::peak(double fs, double f0, double db, double q) {
    const double A = std::pow(10.0, db / 40.0), w = 2.0 * kPi * f0 / fs, c = std::cos(w), al = std::sin(w) / (2.0 * q);
    const double a0 = 1 + al / A;
    b0 = static_cast<float>((1 + al * A) / a0);
    b1 = static_cast<float>(-2 * c / a0);
    b2 = static_cast<float>((1 - al * A) / a0);
    a1 = static_cast<float>(-2 * c / a0);
    a2 = static_cast<float>((1 - al / A) / a0);
}

void pan_gains(float pan, float &l, float &r) {
    const float p = std::clamp(pan, -1.0f, 1.0f);
    const float a = (p + 1.0f) * 0.25f * static_cast<float>(kPi);
    l = std::cos(a);
    r = std::sin(a);
}

void ChannelStrip::prepare(double sample_rate) {
    fs_ = sample_rate > 0.0 ? sample_rate : 48000.0;
    smooth_a_ = coef(fs_, 5.0);
    gate_att_ = coef(fs_, 1.0);
    gate_rel_ = coef(fs_, 100.0);
    comp_att_ = coef(fs_, 5.0);
    comp_rel_ = coef(fs_, 120.0);
    lim_rel_ = coef(fs_, 50.0);
    for (float &c : eq_cache_) c = 1e9f;
    reset_state();
}

void ChannelStrip::reset_state() {
    gate_env_ = 0.0f; gate_g_ = 1.0f;
    lo_.z1 = lo_.z2 = mid_.z1 = mid_.z2 = hi_.z1 = hi_.z2 = 0.0f;
    comp_env_db_ = -120.0f;
    lim_g_ = 1.0f;
}

void ChannelStrip::process(const StripParams &p, float *x, uint32_t n, float &pan_l, float &pan_r) {
    process_pre(p, x, n);
    apply_fader(x, n, p.mute.load(std::memory_order_relaxed) ? 0.0f : db_to_gain(p.fader_db.load(std::memory_order_relaxed)));
    pan_gains(p.pan.load(std::memory_order_relaxed), pan_l, pan_r);
}

void ChannelStrip::process_pre(const StripParams &p, float *x, uint32_t n) {
    const float trim_t = db_to_gain(p.trim_db.load(std::memory_order_relaxed));
    const bool phase = p.phase.load(std::memory_order_relaxed);

    /* trim + phase */
    {
        float g = trim_g_;
        const float sgn = phase ? -1.0f : 1.0f;
        for (uint32_t i = 0; i < n; ++i) {
            g += (trim_t - g) * smooth_a_;
            x[i] *= g * sgn;
        }
        trim_g_ = std::fabs(g - trim_t) <= 5e-5f * trim_t + 1e-8f ? trim_t : g; /* float smoothing stalls ~2^-24/smooth_a short of target */
    }
    /* gate: peak envelope, 1 ms attack / 100 ms release, -80 dB range, 3 dB hysteresis */
    gate_gr_db_ = 0.0f;
    if (p.gate_on.load(std::memory_order_relaxed)) {
        const float open_t = db_to_gain(p.gate_thresh_db.load(std::memory_order_relaxed));
        const float close_t = open_t * 0.7079f;
        float env = gate_env_, g = gate_g_, gmin = 1.0f;
        for (uint32_t i = 0; i < n; ++i) {
            const float a = std::fabs(x[i]);
            env = a > env ? a : env + (a - env) * gate_rel_;
            const float target = env >= open_t ? 1.0f : (env < close_t ? 1e-4f : g);
            g += (target - g) * (target > g ? gate_att_ : gate_rel_);
            x[i] *= g;
            gmin = std::min(gmin, g);
        }
        gate_env_ = env;
        gate_g_ = g;
        gate_gr_db_ = gain_to_db(gmin);
    }
    /* EQ */
    if (p.eq_on.load(std::memory_order_relaxed)) {
        const float lo = p.eq_low_db.load(std::memory_order_relaxed), md = p.eq_mid_db.load(std::memory_order_relaxed),
                    mf = p.eq_mid_hz.load(std::memory_order_relaxed), hi = p.eq_high_db.load(std::memory_order_relaxed);
        if (lo != eq_cache_[0]) { lo_.low_shelf(fs_, 100.0, lo); eq_cache_[0] = lo; }
        if (md != eq_cache_[1] || mf != eq_cache_[2]) { mid_.peak(fs_, std::clamp<double>(mf, 20.0, fs_ * 0.45), md, 1.0); eq_cache_[1] = md; eq_cache_[2] = mf; }
        if (hi != eq_cache_[3]) { hi_.high_shelf(fs_, std::min(8000.0, fs_ * 0.4), hi); eq_cache_[3] = hi; }
        for (uint32_t i = 0; i < n; ++i) x[i] = hi_.run(mid_.run(lo_.run(x[i])));
    }
    /* compressor: feed-forward, peak detector in dB, hard knee */
    comp_gr_db_ = 0.0f;
    if (p.comp_on.load(std::memory_order_relaxed)) {
        const float th = p.comp_thresh_db.load(std::memory_order_relaxed);
        const float ratio = std::max(1.0f, p.comp_ratio.load(std::memory_order_relaxed));
        const float mk = db_to_gain(p.comp_makeup_db.load(std::memory_order_relaxed));
        float env = comp_env_db_, grmin = 0.0f;
        for (uint32_t i = 0; i < n; ++i) {
            const float lv = gain_to_db(std::fabs(x[i]));
            env += (lv - env) * (lv > env ? comp_att_ : comp_rel_);
            const float over = env - th;
            const float gr = over > 0.0f ? -over * (1.0f - 1.0f / ratio) : 0.0f;
            x[i] *= db_to_gain(gr) * mk;
            grmin = std::min(grmin, gr);
        }
        comp_env_db_ = env;
        comp_gr_db_ = grmin;
    }
    /* limiter: zero-latency peak limiter (instant attack, 50 ms release) + ceiling clamp */
    lim_gr_db_ = 0.0f;
    if (p.lim_on.load(std::memory_order_relaxed)) {
        const float ceil = db_to_gain(p.lim_ceiling_db.load(std::memory_order_relaxed));
        float g = lim_g_, gmin = 1.0f;
        for (uint32_t i = 0; i < n; ++i) {
            const float a = std::fabs(x[i]);
            const float need = a * g > ceil ? ceil / a : 1.0f;
            if (need < g) g = need;
            else g += (1.0f - g) * lim_rel_;
            float y = x[i] * g;
            y = std::clamp(y, -ceil, ceil);
            x[i] = y;
            gmin = std::min(gmin, g);
        }
        lim_g_ = g;
        lim_gr_db_ = gain_to_db(gmin);
    }
}

void ChannelStrip::apply_fader(float *x, uint32_t n, float fader_t) {
    float g = fader_g_;
    if (g == fader_t) {
        if (g != 1.0f) for (uint32_t i = 0; i < n; ++i) x[i] *= g;
        return;
    }
    for (uint32_t i = 0; i < n; ++i) {
        g += (fader_t - g) * smooth_a_;
        x[i] *= g;
    }
    fader_g_ = std::fabs(g - fader_t) <= 5e-5f * fader_t + 1e-8f ? fader_t : g;
}

} /* namespace daw::dsp */
