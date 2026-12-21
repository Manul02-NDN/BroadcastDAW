/*
 * Channel DSP of a BroadcastDAW track (mono in, mono direct out or stereo to the master bus):
 *   Trim -> Phase -> Gate -> EQ (low shelf, peak, high shelf) -> Compressor -> Limiter -> Fader -> Pan
 * Zero latency, no allocation, no locks: parameters are atomics written by the UI thread, read once per block by the
 * audio thread (gain changes are smoothed per sample). unity() tells the engine that the strip is bit-transparent
 * (Trim 0 dB, no phase flip, every processor off, fader 0.0 dB, not muted): the engine then copies the 24-bit
 * samples without converting them (Unity Direct).
 */
#ifndef DAW_CHANNEL_STRIP_HPP
#define DAW_CHANNEL_STRIP_HPP

#include <atomic>
#include <cstdint>

namespace daw::dsp {

struct StripParams {
    std::atomic<float> trim_db{0.0f};      /* -24..+24 */
    std::atomic<bool>  phase{false};
    std::atomic<bool>  gate_on{false};
    std::atomic<float> gate_thresh_db{-50.0f};
    std::atomic<bool>  eq_on{false};
    std::atomic<float> eq_low_db{0.0f};    /* low shelf 100 Hz, -15..+15 */
    std::atomic<float> eq_mid_db{0.0f};    /* peak, Q 1.0 */
    std::atomic<float> eq_mid_hz{1000.0f}; /* 100..10000 */
    std::atomic<float> eq_high_db{0.0f};   /* high shelf 8 kHz */
    std::atomic<bool>  comp_on{false};
    std::atomic<float> comp_thresh_db{-18.0f};
    std::atomic<float> comp_ratio{4.0f};   /* 1..20 */
    std::atomic<float> comp_makeup_db{0.0f};
    std::atomic<bool>  lim_on{false};
    std::atomic<float> lim_ceiling_db{-1.0f};
    std::atomic<float> fader_db{0.0f};     /* -120 (off) .. +12 */
    std::atomic<float> pan{0.0f};          /* -1..+1, master bus only */
    std::atomic<bool>  mute{false};
    std::atomic<bool>  solo{false};

    bool unity() const {
        return trim_db.load(std::memory_order_relaxed) == 0.0f && !phase.load(std::memory_order_relaxed) &&
               !gate_on.load(std::memory_order_relaxed) && !eq_on.load(std::memory_order_relaxed) &&
               !comp_on.load(std::memory_order_relaxed) && !lim_on.load(std::memory_order_relaxed) &&
               fader_db.load(std::memory_order_relaxed) == 0.0f && !mute.load(std::memory_order_relaxed);
    }
    void reset();
};

/* RBJ biquad, transposed direct form II */
struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    float run(float x) {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void low_shelf(double fs, double f0, double db);
    void high_shelf(double fs, double f0, double db);
    void peak(double fs, double f0, double db, double q);
};

class ChannelStrip {
public:
    void prepare(double sample_rate);
    void reset_state();
    /*
     * Processes n samples of x in place (everything up to and including the limiter), then applies the smoothed
     * fader (and mute). Returns the post-fader gain-stage output in x. Pan gains for the master bus are returned in
     * pan_l / pan_r (constant power, -3 dB centre).
     */
    void process(const StripParams &p, float *x, uint32_t n, float &pan_l, float &pan_r);
    /* the same in two stages (the console engine taps pre-fader between them):
       process_pre: trim, phase, gate, EQ, compressor, limiter in place; apply_fader: smoothed gain toward target */
    void process_pre(const StripParams &p, float *x, uint32_t n);
    void apply_fader(float *x, uint32_t n, float target);
    float fader_gain() const { return fader_g_; }
    /* trim and fader smoothers sit exactly at 1.0 (a unity strip is bit-transparent only then) */
    bool gains_at_unity() const { return trim_g_ == 1.0f && fader_g_ == 1.0f; }

    /* gain reduction of the last block (dB, <= 0), for the UI */
    float gate_gr_db() const { return gate_gr_db_; }
    float comp_gr_db() const { return comp_gr_db_; }
    float lim_gr_db() const { return lim_gr_db_; }

private:
    double fs_ = 48000.0;
    /* smoothed gains */
    float trim_g_ = 1.0f, fader_g_ = 1.0f, smooth_a_ = 0.01f;
    /* gate */
    float gate_env_ = 0.0f, gate_g_ = 1.0f, gate_att_ = 0.0f, gate_rel_ = 0.0f;
    /* eq */
    Biquad lo_, mid_, hi_;
    float eq_cache_[4] = { 1e9f, 1e9f, 1e9f, 1e9f };
    /* compressor */
    float comp_env_db_ = -120.0f, comp_att_ = 0.0f, comp_rel_ = 0.0f;
    /* limiter */
    float lim_g_ = 1.0f, lim_rel_ = 0.0f;
    float gate_gr_db_ = 0.0f, comp_gr_db_ = 0.0f, lim_gr_db_ = 0.0f;
};

/* constant-power pan law */
void pan_gains(float pan, float &l, float &r);

} /* namespace daw::dsp */
#endif
