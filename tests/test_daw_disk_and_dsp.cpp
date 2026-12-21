/*
 * test_daw_disk_and_dsp — mixer, channel DSP and multitrack WAV / BWF on the real engine (manual clock: the test is
 * the audio device). Checks:
 *   1  WAV 24-bit and 32-bit round trip (extremes included), BWF bext present, RF64 promotion past the threshold
 *   2  Unity Direct HW In -> HW Out bit-exact; fader -6.02 dB, phase, mute, solo, pan law on the master bus
 *   3  Gate, EQ (low shelf / mid peak / high shelf), compressor, limiter, Peak / RMS meters
 *   4  64-track record (24 and 32 bit) of HW inputs through the lock-free disk rings: files bit-exact
 *   5  64-track playback of those files to HW Out 1..64 (Unity Direct): output bit-exact, 0 disk underruns
 *   6  0 heap allocations in the audio thread over all of it
 */
#include "alloc_hook.hpp"
#include "disk/poly_wav.hpp"
#include "disk/wav.hpp"
#include "engine/daw_engine.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using namespace daw;
namespace fs = std::filesystem;

namespace {
/* DAW_TEST_DIR selects the drive the test records to (default: the system temp directory) */
fs::path test_root() {
    const char *d = std::getenv("DAW_TEST_DIR");
    return d != nullptr && *d != 0 ? fs::path(d) : fs::temp_directory_path();
}
int g_fail = 0;
void check(bool ok, const char *what) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_fail;
}
constexpr uint32_t kRate = 48000u, kBlock = 256u, kHw = 64u;

/* a fake device: kHw in / kHw out planar buffers */
struct Io {
    std::vector<std::vector<int32_t>> in, out;
    std::vector<const int32_t *> ip;
    std::vector<int32_t *> op;
    Io() : in(kHw, std::vector<int32_t>(kBlock)), out(kHw, std::vector<int32_t>(kBlock)), ip(kHw), op(kHw) {
        for (uint32_t c = 0; c < kHw; ++c) { ip[c] = in[c].data(); op[c] = out[c].data(); }
    }
    void run(Engine &e, int64_t t) { e.process(ip.data(), kHw, op.data(), kHw, kBlock, t); }
};

int32_t noise(uint32_t ch, uint64_t i) {
    uint32_t s = static_cast<uint32_t>(i * 2654435761u) ^ (ch * 0x9E3779B9u) ^ 0x1234567u;
    s ^= s >> 13; s *= 0x5bd1e995u; s ^= s >> 15;
    return static_cast<int32_t>(s << 8) >> 8;
}
int32_t sine(double f, uint64_t i, double amp) { return static_cast<int32_t>(std::lround(amp * 8388607.0 * std::sin(2.0 * 3.14159265358979 * f * static_cast<double>(i) / kRate))); }

/* runs one track (HW In 1 -> out) with a sine and returns the output's peak in dBFS after settling */
double sine_through(Engine &e, Io &io, double f, double amp, int out_ch, int blocks = 200) {
    uint64_t pos = 0;
    double pk = 0.0;
    for (int b = 0; b < blocks; ++b) {
        for (uint32_t i = 0; i < kBlock; ++i) io.in[0][i] = sine(f, pos + i, amp);
        io.run(e, 0);
        pos += kBlock;
        if (b >= blocks / 2)
            for (uint32_t i = 0; i < kBlock; ++i) pk = std::max(pk, std::fabs(static_cast<double>(io.out[static_cast<size_t>(out_ch)][i])) / 8388608.0);
    }
    return 20.0 * std::log10(std::max(pk, 1e-9));
}
} /* namespace */

int main() {
    const fs::path dir = test_root() / ("daw_disk_dsp_" + std::to_string(static_cast<long long>(mono_ns() % 1000000007LL)));
    fs::create_directories(dir);

    /* ---------------- 1 WAV / BWF / RF64 ---------------- */
    {
        std::vector<int32_t> v(48000);
        for (size_t i = 0; i < v.size(); ++i) v[i] = noise(7u, i);
        v[0] = kS24Max; v[1] = kS24Min; v[2] = 0; v[3] = -1; v[4] = 1;
        bool ok = true;
        for (uint16_t bits : { uint16_t{24}, uint16_t{32} }) {
            const std::string p = (dir / ("rt" + std::to_string(bits) + ".wav")).string();
            disk::WavWriter w;
            disk::BextInfo b;
            b.description = "round trip";
            ok &= w.open(p, kRate, bits, b) && w.write(v.data(), static_cast<uint32_t>(v.size())) && w.close();
            disk::WavReader r;
            std::vector<int32_t> back(v.size());
            ok &= r.open(p) && r.bits() == bits && r.frames() == v.size() && r.read(back.data(), static_cast<uint32_t>(back.size())) == v.size();
            ok &= back == v;
            /* bext chunk with our description */
            std::FILE *f = std::fopen(p.c_str(), "rb");
            std::vector<char> raw(4096);
            const size_t got = f != nullptr ? std::fread(raw.data(), 1, raw.size(), f) : 0u;
            if (f != nullptr) std::fclose(f);
            const std::string head(raw.data(), got);
            ok &= head.find("bext") != std::string::npos && head.find("round trip") != std::string::npos;
        }
        check(ok, "WAV 24/32-bit round trip bit-exact (incl. +/-full scale), BWF bext written");
        const std::string p = (dir / "rf64.wav").string();
        disk::WavWriter w;
        w.set_rf64_threshold(100000u);
        bool r64 = w.open(p, kRate, 24u) && w.write(v.data(), static_cast<uint32_t>(v.size())) && w.rf64() && w.close();
        disk::WavReader r;
        std::vector<int32_t> back(v.size());
        r64 &= r.open(p) && r.rf64() && r.frames() == v.size() && r.read(back.data(), static_cast<uint32_t>(back.size())) == v.size() && back == v;
        check(r64, "RF64 promotion (ds64) past the size threshold, read back bit-exact");
    }

    Engine e;
    SessionConfig c;
    c.clock = ClockMode::Manual;
    c.crosslink = false;
    c.sample_rate = kRate;
    c.block = kBlock;
    c.rec_dir = dir.string();
    c.rec_format = RecFormat::MonoPerTrack;
    c.preroll_sec = 0.0;
    std::string err;
    check(e.start(c, err), "engine start (manual clock, no CrossLink)");
    Io io;
    AllocProbe::count() = 0u;

    /* ---------------- 2 mixer ---------------- */
    {
        e.set_input(0, InKind::Hw, 0);
        e.set_output(0, OutKind::Hw, 5);
        bool exact = true;
        for (uint64_t b = 0; b < 50; ++b) {
            for (uint32_t i = 0; i < kBlock; ++i) io.in[0][i] = noise(0, b * kBlock + i);
            io.run(e, 0);
            for (uint32_t i = 0; i < kBlock; ++i) exact &= io.out[5][i] == io.in[0][i];
        }
        check(exact, "Unity Direct HW In 1 -> HW Out 6: 12800 samples bit-exact");
        e.track(0).p.fader_db = -6.0206f;
        const double g = sine_through(e, io, 1000.0, 0.5, 5);
        check(std::fabs(g - (-12.04)) < 0.05, ("fader -6.02 dB: 0.5 FS sine -> " + std::to_string(g) + " dBFS (want -12.04)").c_str());
        e.track(0).p.fader_db = 0.0f;
        e.track(0).p.phase = true;
        bool inv = true;
        for (int b = 0; b < 40; ++b) {
            for (uint32_t i = 0; i < kBlock; ++i) io.in[0][i] = noise(1, static_cast<uint64_t>(b) * kBlock + i) / 2;
            io.run(e, 0);
            if (b >= 30) for (uint32_t i = 0; i < kBlock; ++i) {
                if (inv && io.out[5][i] != -io.in[0][i]) std::printf("  phase: block %d i %u in %d out %d\n", b, i, io.in[0][i], io.out[5][i]);
                inv &= io.out[5][i] == -io.in[0][i];
            }
        }
        check(inv, "phase invert: out == -in exactly");
        e.track(0).p.phase = false;
        e.track(0).p.mute = true;
        const double m = sine_through(e, io, 1000.0, 0.5, 5);
        check(m < -100.0, ("mute: " + std::to_string(m) + " dBFS").c_str());
        e.track(0).p.mute = false;
        /* master bus: center pan -3 dB per side, hard left = 0 dB left / silence right */
        e.set_output(0, OutKind::Master, 0);
        const double cl = sine_through(e, io, 1000.0, 0.5, 0), cr = sine_through(e, io, 1000.0, 0.5, 1);
        check(std::fabs(cl - (-9.03)) < 0.1 && std::fabs(cr - (-9.03)) < 0.1, ("constant-power pan center: L " + std::to_string(cl) + " R " + std::to_string(cr) + " dBFS").c_str());
        e.track(0).p.pan = -1.0f;
        const double ll = sine_through(e, io, 1000.0, 0.5, 0), lr = sine_through(e, io, 1000.0, 0.5, 1);
        check(std::fabs(ll - (-6.02)) < 0.1 && lr < -100.0, ("pan hard left: L " + std::to_string(ll) + " R " + std::to_string(lr)).c_str());
        e.track(0).p.pan = 0.0f;
        /* solo: track 2 soloed -> track 1 leaves the master bus */
        e.set_input(1, InKind::Hw, 1);
        e.track(1).p.solo = true;
        const double s = sine_through(e, io, 1000.0, 0.5, 0);
        check(s < -100.0, ("solo on another track silences track 1 on master: " + std::to_string(s)).c_str());
        e.track(1).p.solo = false;
        e.set_input(1, InKind::None, 0);
        e.master_db = -6.0206f;
        const double md = sine_through(e, io, 1000.0, 0.5, 0);
        check(std::fabs(md - (-15.05)) < 0.1, ("master -6.02 dB: " + std::to_string(md)).c_str());
        e.master_db = 0.0f;
        e.set_output(0, OutKind::Hw, 5);
    }

    /* ---------------- 3 DSP ---------------- */
    {
        Track &t = e.track(0);
        t.p.gate_on = true;
        t.p.gate_thresh_db = -40.0f;
        const double gl = sine_through(e, io, 1000.0, 0.003, 5, 400); /* -50 dBFS < threshold */
        const double gh = sine_through(e, io, 1000.0, 0.1, 5, 400);   /* -20 dBFS */
        check(gl < -80.0 && std::fabs(gh - (-20.0)) < 0.2, ("gate -40 dB: -50 dBFS in -> " + std::to_string(gl) + ", -20 dBFS in -> " + std::to_string(gh)).c_str());
        t.p.gate_on = false;
        t.p.eq_on = true;
        t.p.eq_low_db = 6.0f;
        const double el = sine_through(e, io, 30.0, 0.25, 5, 600), eh = sine_through(e, io, 1000.0, 0.25, 5);
        t.p.eq_low_db = 0.0f;
        t.p.eq_mid_db = -9.0f;
        t.p.eq_mid_hz = 1000.0f;
        const double em = sine_through(e, io, 1000.0, 0.25, 5);
        t.p.eq_mid_db = 0.0f;
        t.p.eq_high_db = 6.0f;
        const double eH = sine_through(e, io, 18000.0, 0.25, 5);
        t.p.eq_high_db = 0.0f;
        t.p.eq_on = false;
        const double ref = 20.0 * std::log10(0.25);
        check(std::fabs(el - ref - 6.0) < 0.6 && std::fabs(eh - ref) < 0.6 && std::fabs(em - ref + 9.0) < 0.3 && std::fabs(eH - ref - 6.0) < 0.6,
              ("EQ: low shelf +6 @30 Hz " + std::to_string(el - ref) + " dB, @1k " + std::to_string(eh - ref) + ", mid -9 @1k " + std::to_string(em - ref) +
               ", high shelf +6 @18k " + std::to_string(eH - ref)).c_str());
        t.p.comp_on = true;
        t.p.comp_thresh_db = -20.0f;
        t.p.comp_ratio = 4.0f;
        const double co = sine_through(e, io, 1000.0, 1.0 / std::sqrt(2.0) * 0.5, 5, 600); /* peak -9 dBFS, 11 dB over */
        const float gr = t.gr_db.load();
        t.p.comp_on = false;
        check(co < -9.0 - 6.0 && co > -9.0 - 10.5 && gr < -5.0, ("compressor -20 dB 4:1 on a -9 dBFS sine: " + std::to_string(co) + " dBFS, GR " + std::to_string(gr)).c_str());
        t.p.lim_on = true;
        t.p.lim_ceiling_db = -3.0f;
        t.p.trim_db = 6.0f;
        const double lo = sine_through(e, io, 1000.0, 0.9, 5, 400);
        t.p.lim_on = false;
        t.p.trim_db = 0.0f;
        check(lo <= -3.0 + 0.01 && lo > -3.6, ("limiter -3 dB ceiling, +6 dB trim on a -0.9 dBFS sine: peak " + std::to_string(lo) + " dBFS").c_str());
        (void)sine_through(e, io, 1000.0, 1.0, 5, 20);
        (void)t.meter.take_peak();
        (void)sine_through(e, io, 1000.0, 0.5, 5, 40);
        const float pk = t.meter.take_peak(), rms = t.meter.rms.load();
        check(std::fabs(pk - 0.5f) < 0.01f && std::fabs(rms - 0.3536f) < 0.01f, ("meters: sine 0.5 FS peak " + std::to_string(pk) + " rms " + std::to_string(rms)).c_str());
    }

    /* ---------------- 4/5 multitrack record and playback ---------------- */
    const uint64_t frames = static_cast<uint64_t>(kRate) * 4u;
    for (uint16_t bits : { uint16_t{24}, uint16_t{32} }) {
        const fs::path rd = dir / ("rec" + std::to_string(bits));
        fs::create_directories(rd);
        e.reset_tracks();
        e.clear_clips();
        e.set_bus_dest(kBusPgm, Dest{});
        e.set_record_dir(rd.string());
        e.set_rec_bits(bits);
        e.patch_hw_inputs(kHw);
        for (int i = 0; i < 4; ++i) io.run(e, 0); /* finish 5 ms RCU input crossfade before arming & recording */
        for (uint32_t t = 0; t < kHw; ++t) e.track(t).arm = true;
        e.locate(0);
        check(e.record(), "record armed");
        for (int i = 0; i < 8000 && e.transport() != TransportState::Recording; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        uint64_t pos = 0;
        const auto t0 = std::chrono::steady_clock::now();
        while (pos < frames) {
            for (uint32_t ch = 0; ch < kHw; ++ch)
                for (uint32_t i = 0; i < kBlock; ++i) io.in[ch][i] = noise(ch, pos + i);
            io.run(e, 0);
            pos += kBlock;
            /* 4x real time: the disk thread must keep up */
            std::this_thread::sleep_until(t0 + std::chrono::microseconds(static_cast<int64_t>(pos * 1e6 / kRate / 4.0)));
        }
        e.stop_transport();
        for (int i = 0; i < 8000 && e.transport() != TransportState::Stopped; ++i) {
            io.run(e, 0);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        bool ok = true;
        uint64_t compared = 0;
        for (uint32_t ch = 0; ch < kHw && ok; ++ch) {
            char nm[32];
            std::snprintf(nm, sizeof(nm), "track_%03u.wav", ch + 1u);
            disk::WavReader r;
            if (!r.open((rd / nm).string()) || r.bits() != bits) { std::printf("  cannot read %s (bits %u)\n", (rd / nm).string().c_str(), r.bits()); ok = false; break; }
            std::vector<int32_t> v(static_cast<size_t>(r.frames()));
            r.read(v.data(), static_cast<uint32_t>(v.size()));
            ok &= v.size() >= frames;
            if (!ok) std::printf("  %s: %zu frames < %llu\n", nm, v.size(), static_cast<unsigned long long>(frames));
            for (uint64_t i = 0; i < frames && ok; ++i) {
                ok &= v[i] == noise(ch, i);
                if (!ok) std::printf("  %s: first mismatch at %llu: %d vs %d\n", nm, static_cast<unsigned long long>(i), v[i], noise(ch, i));
            }
            compared += frames;
        }
        const EngineStatus st = e.status();
        check(ok && st.rec_overruns == 0u, ("record " + std::to_string(kHw) + " tracks x 4 s, " + std::to_string(bits) + "-bit: " + std::to_string(compared) +
                                            " samples bit-exact, rec overruns " + std::to_string(st.rec_overruns)).c_str());

        /* playback of the same files to HW Out 1..64 */
        e.reset_tracks();
        std::string err2;
        const int n = e.load_clips(rd.string(), err2);
        for (uint32_t t = 0; t < kHw; ++t) e.set_output(t, OutKind::Hw, static_cast<uint16_t>(t));
        e.locate(0);
        for (int i = 0; i < 100; ++i) { io.run(e, 0); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        const uint64_t u0 = e.status().disk_underruns;
        check(e.play(), "play");
        for (int i = 0; i < 8000 && e.transport() != TransportState::Playing; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        bool pok = n == static_cast<int>(kHw);
        pos = 0;
        const auto t1 = std::chrono::steady_clock::now();
        while (pos < frames) {
            io.run(e, 0);
            for (uint32_t ch = 0; ch < kHw && pok; ++ch)
                for (uint32_t i = 0; i < kBlock && pos + i < frames; ++i) {
                    if (io.out[ch][i] != noise(ch, pos + i)) {
                        std::printf("  mono play mismatch: ch=%u pos=%llu i=%u got=%d want=%d state=%u\n",
                                    ch, static_cast<unsigned long long>(pos), i, io.out[ch][i], noise(ch, pos + i),
                                    static_cast<unsigned>(e.transport()));
                        pok = false;
                        break;
                    }
                }
            pos += kBlock;
            std::this_thread::sleep_until(t1 + std::chrono::microseconds(static_cast<int64_t>(pos * 1e6 / kRate / 4.0)));
        }
        e.stop_transport();
        for (int i = 0; i < 8000 && e.transport() != TransportState::Stopped; ++i) { io.run(e, 0); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        const uint64_t und = e.status().disk_underruns - u0;
        check(pok && und == 0u, ("playback " + std::to_string(n) + " clips -> HW Out 1-64 Unity Direct bit-exact, disk underruns " + std::to_string(und)).c_str());
    }

    /* ---------------- 6 multitrack Poly-WAV RF64 record and playback ---------------- */
    {
        const fs::path pd = dir / "poly24";
        fs::create_directories(pd);
        e.reset_tracks();
        e.clear_clips();
        e.set_bus_dest(kBusPgm, Dest{});
        e.set_rec_format(RecFormat::PolyWav);
        e.set_preroll_sec(0.0);
        e.set_record_dir(pd.string());
        e.set_rec_bits(24u);
        e.patch_hw_inputs(kHw);
        for (int i = 0; i < 4; ++i) io.run(e, 0); /* finish 5 ms RCU input crossfade before arming & recording */
        for (uint32_t t = 0; t < kHw; ++t) e.track(t).arm = true;
        e.locate(0);
        const uint64_t pframes = static_cast<uint64_t>(kRate) * 2u;
        bool rec_ok = e.record();
        for (int i = 0; i < 8000 && e.transport() != TransportState::Recording; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        uint64_t pos = 0;
        const auto t0 = std::chrono::steady_clock::now();
        while (pos < pframes) {
            for (uint32_t ch = 0; ch < kHw; ++ch)
                for (uint32_t i = 0; i < kBlock; ++i) io.in[ch][i] = noise(ch + 100u, pos + i);
            io.run(e, 0);
            pos += kBlock;
            std::this_thread::sleep_until(t0 + std::chrono::microseconds(static_cast<int64_t>(pos * 1e6 / kRate / 4.0)));
        }
        e.stop_transport();
        for (int i = 0; i < 8000 && e.transport() != TransportState::Stopped; ++i) {
            io.run(e, 0);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const std::string poly_path = e.last_recording();
        disk::PolyWavReader pr;
        rec_ok &= !poly_path.empty() && pr.open(poly_path) && pr.channels() == kHw && pr.frames() >= pframes;
        if (rec_ok) {
            std::vector<std::vector<int32_t>> chb(kHw, std::vector<int32_t>(static_cast<size_t>(pframes)));
            std::vector<int32_t *> ptrs(kHw);
            for (uint32_t ch = 0; ch < kHw; ++ch) ptrs[ch] = chb[ch].data();
            rec_ok &= pr.read(ptrs.data(), static_cast<uint32_t>(pframes)) == pframes;
            for (uint32_t ch = 0; ch < kHw && rec_ok; ++ch)
                for (uint64_t i = 0; i < pframes && rec_ok; ++i) rec_ok &= chb[ch][i] == noise(ch + 100u, i);
        }
        check(rec_ok && e.status().rec_overruns == 0u, "record 64 tracks x 2 s in RecFormat::PolyWav bit-exact");

        e.reset_tracks();
        std::string err3;
        const int n = e.load_clips(poly_path, err3);
        for (uint32_t t = 0; t < kHw; ++t) e.set_output(t, OutKind::Hw, static_cast<uint16_t>(t));
        e.locate(0);
        for (int i = 0; i < 10; ++i) io.run(e, 0); /* finish 5 ms RCU crossfade before Play */
        const uint64_t u0 = e.status().disk_underruns;
        bool pok = (n == static_cast<int>(kHw)) && e.play();
        for (int i = 0; i < 8000 && e.transport() != TransportState::Playing; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        pos = 0;
        const auto t1 = std::chrono::steady_clock::now();
        while (pos < pframes) {
            io.run(e, 0);
            for (uint32_t ch = 0; ch < kHw && pok; ++ch)
                for (uint32_t i = 0; i < kBlock && pos + i < pframes; ++i) {
                    if (io.out[ch][i] != noise(ch + 100u, pos + i)) {
                        std::printf("  poly play mismatch: ch=%u pos=%llu i=%u got=%d want=%d state=%u\n",
                                    ch, static_cast<unsigned long long>(pos), i, io.out[ch][i], noise(ch + 100u, pos + i),
                                    static_cast<unsigned>(e.transport()));
                        pok = false;
                        break;
                    }
                }
            pos += kBlock;
            std::this_thread::sleep_until(t1 + std::chrono::microseconds(static_cast<int64_t>(pos * 1e6 / kRate / 4.0)));
        }
        e.stop_transport();
        for (int i = 0; i < 8000 && e.transport() != TransportState::Stopped; ++i) { io.run(e, 0); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        const uint64_t und = e.status().disk_underruns - u0;
        check(pok && und == 0u, "playback Poly-WAV 64 tracks -> HW Out 1-64 Unity Direct bit-exact");
    }
    const uint64_t rt_alloc = AllocProbe::count().load();
    check(rt_alloc == 0u, ("heap allocations in the audio thread: " + std::to_string(rt_alloc)).c_str());
    e.stop();
    std::error_code ec;
    fs::remove_all(dir, ec);
    std::printf("test_daw_disk_and_dsp: %s (%d failure(s))\n", g_fail == 0 ? "PASS" : "FAIL", g_fail);
    return g_fail == 0 ? 0 : 1;
}
