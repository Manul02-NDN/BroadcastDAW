/*
 * daw_testwav — deterministic multitrack test material and bit-exact comparison.
 *
 *   daw_testwav gen DIR --tracks N --seconds S [--rate R] [--bits 24|32]
 *       track_001.wav .. track_NNN.wav. Track k (k < N) carries a full-scale 24-bit pseudo-random signal seeded by k
 *       (every bit toggles), the last track carries the sample index (24-bit ramp) and serves as the alignment marker.
 *   daw_testwav compare SRC_DIR REC_DIR --tracks N [--skip-ms M]
 *       finds the source position of the recording through the last track's ramp, then compares every track bit by bit
 *       over the overlap. Prints COMPARE ... max_err=... errors=... and exits 0 only for a bit-exact overlap of >= 1 s.
 *       --allow-gap-ms G: errors confined to one span of at most G ms (a deliberate LINK_GAP) are reported apart
 *       (gap_errors, gap_span_ms); the rest of the overlap must be bit-exact, which proves the stream realigned.
 */
#include "disk/wav.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace daw;

namespace {
uint32_t lcg(uint32_t &s) { s = s * 1664525u + 1013904223u; return s; }
int32_t sample_of(uint32_t track, uint64_t i, uint32_t ntracks) {
    if (track + 1u == ntracks) return static_cast<int32_t>((i & 0xFFFFFFu) << 8) >> 8; /* 24-bit ramp, sign-extended */
    uint32_t s = static_cast<uint32_t>(i * 2654435761u) ^ (track * 0x9E3779B9u) ^ 0x5bd1e995u;
    (void)lcg(s);
    const uint32_t v = lcg(s);
    return static_cast<int32_t>(v << 8) >> 8;
}
std::string tname(const std::string &dir, uint32_t t) {
    char b[32];
    std::snprintf(b, sizeof(b), "/track_%03u.wav", t + 1u);
    return dir + b;
}
} /* namespace */

int main(int argc, char **argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: daw_testwav gen DIR ... | compare SRC REC ...\n"); return 2; }
    const std::string cmd = argv[1];
    uint32_t tracks = 256u, rate = 48000u;
    uint16_t bits = 24u;
    double seconds = 10.0, skip_ms = 0.0, allow_gap_ms = 0.0;
    int first_opt = cmd == "compare" ? 4 : 3;
    for (int i = first_opt; i < argc; ++i) {
        auto next = [&]() -> const char * { return i + 1 < argc ? argv[++i] : "0"; };
        if (!std::strcmp(argv[i], "--tracks")) tracks = static_cast<uint32_t>(std::atoi(next()));
        else if (!std::strcmp(argv[i], "--seconds")) seconds = std::atof(next());
        else if (!std::strcmp(argv[i], "--rate")) rate = static_cast<uint32_t>(std::atoi(next()));
        else if (!std::strcmp(argv[i], "--bits")) bits = static_cast<uint16_t>(std::atoi(next()));
        else if (!std::strcmp(argv[i], "--skip-ms")) skip_ms = std::atof(next());
        else if (!std::strcmp(argv[i], "--allow-gap-ms")) allow_gap_ms = std::atof(next());
    }
    if (tracks < 2u || tracks > 256u) { std::fprintf(stderr, "--tracks 2..256\n"); return 2; }
    if (cmd == "gen") {
        const std::string dir = argv[2];
        const uint64_t frames = static_cast<uint64_t>(seconds * rate);
        std::vector<int32_t> buf(4096);
        for (uint32_t t = 0; t < tracks; ++t) {
            disk::WavWriter w;
            if (!w.open(tname(dir, t), rate, bits)) { std::fprintf(stderr, "cannot write %s\n", tname(dir, t).c_str()); return 1; }
            for (uint64_t p = 0; p < frames; p += buf.size()) {
                const uint32_t k = static_cast<uint32_t>(std::min<uint64_t>(buf.size(), frames - p));
                for (uint32_t i = 0; i < k; ++i) buf[i] = sample_of(t, p + i, tracks);
                w.write(buf.data(), k);
            }
            w.close();
        }
        std::printf("GEN tracks=%u frames=%llu rate=%u bits=%u\n", tracks, static_cast<unsigned long long>(frames), rate, bits);
        return 0;
    }
    if (cmd == "compare" && argc >= 4) {
        const std::string src = argv[2], rec = argv[3];
        std::vector<std::unique_ptr<disk::WavReader>> rr(tracks);
        uint64_t rec_frames = UINT64_MAX, src_frames = 0u;
        for (uint32_t t = 0; t < tracks; ++t) {
            rr[t] = std::make_unique<disk::WavReader>();
            if (!rr[t]->open(tname(rec, t))) { std::printf("COMPARE missing=%s\n", tname(rec, t).c_str()); return 1; }
            rec_frames = std::min(rec_frames, rr[t]->frames());
        }
        {
            disk::WavReader s;
            if (!s.open(tname(src, tracks - 1u))) { std::printf("COMPARE missing source\n"); return 1; }
            src_frames = s.frames();
            rate = s.sample_rate();
        }
        /* alignment: the first non-silent sample of the ramp track after skip */
        std::vector<int32_t> ramp(static_cast<size_t>(rec_frames));
        rr[tracks - 1u]->read(ramp.data(), static_cast<uint32_t>(rec_frames));
        const uint64_t skip = static_cast<uint64_t>(skip_ms * rate / 1000.0);
        uint64_t r0 = UINT64_MAX;
        int64_t offset = 0; /* source index = rec index + offset */
        for (uint64_t i = skip; i + 1u < rec_frames; ++i) {
            if (ramp[i] != 0 && ramp[i + 1u] == ramp[i] + 1) { r0 = i; offset = static_cast<int64_t>(ramp[i] & 0xFFFFFF) - static_cast<int64_t>(i); break; }
        }
        if (r0 == UINT64_MAX) { std::printf("COMPARE no_alignment rec_frames=%llu\n", static_cast<unsigned long long>(rec_frames)); return 1; }
        /* overlap: rec [r0, r_end) with src index inside [0, src_frames); the tail may still be silent (stream end) */
        uint64_t r_end = rec_frames;
        if (static_cast<int64_t>(r_end) + offset > static_cast<int64_t>(src_frames)) r_end = static_cast<uint64_t>(static_cast<int64_t>(src_frames) - offset);
        /* trim trailing zeros of the ramp (the sender stopped before the recorder) */
        while (r_end > r0 && ramp[r_end - 1u] == 0) --r_end;
        uint64_t errors = 0u, compared = 0u;
        int64_t max_err = 0;
        uint64_t e_first = UINT64_MAX, e_last = 0u;
        std::vector<int32_t> a(static_cast<size_t>(rec_frames));
        for (uint32_t t = 0; t < tracks; ++t) {
            rr[t]->seek(0u);
            rr[t]->read(a.data(), static_cast<uint32_t>(rec_frames));
            for (uint64_t i = r0; i < r_end; ++i) {
                const int32_t want = sample_of(t, static_cast<uint64_t>(static_cast<int64_t>(i) + offset), tracks);
                const int64_t d = std::llabs(static_cast<int64_t>(a[i]) - want);
                if (d != 0) {
                    ++errors;
                    max_err = std::max(max_err, d);
                    e_first = std::min(e_first, i);
                    e_last = std::max(e_last, i);
                }
                ++compared;
            }
        }
        const double secs = static_cast<double>(r_end - r0) / rate;
        const double span_ms = errors != 0u ? 1000.0 * static_cast<double>(e_last - e_first + 1u) / rate : 0.0;
        const bool gap_ok = errors == 0u || (allow_gap_ms > 0.0 && span_ms <= allow_gap_ms);
        const bool pass = gap_ok && secs >= 1.0;
        std::printf("COMPARE tracks=%u rec_frames=%llu aligned_at=%llu src_offset=%lld overlap_s=%.3f samples=%llu errors=%llu max_err=%lld", tracks,
                    static_cast<unsigned long long>(rec_frames), static_cast<unsigned long long>(r0), static_cast<long long>(offset + static_cast<int64_t>(r0)), secs,
                    static_cast<unsigned long long>(compared), static_cast<unsigned long long>(errors), static_cast<long long>(max_err));
        if (errors != 0u)
            std::printf(" err_span=[%.3f s, %.3f s] (source time) span_ms=%.1f exact_before_s=%.3f exact_after_s=%.3f",
                        static_cast<double>(static_cast<int64_t>(e_first) + offset) / rate, static_cast<double>(static_cast<int64_t>(e_last) + offset) / rate, span_ms,
                        static_cast<double>(e_first - r0) / rate, static_cast<double>(r_end - 1u - e_last) / rate);
        std::printf(" %s\n", errors == 0u ? "BITEXACT" : (pass ? "BITEXACT_OUTSIDE_GAP" : "MISMATCH"));
        if (errors == 0u || allow_gap_ms <= 0.0) return pass ? 0 : 1;

        /* segment-wise alignment: the ramp track gives the source index of every recorded sample. A link gap may
         * re-lock the receiver at another latency (timeline slip); the content after it is still checked bit by bit. */
        std::vector<int64_t> off_at(static_cast<size_t>(rec_frames), INT64_MIN);
        for (uint64_t i = r0 + 1u; i + 1u < r_end; ++i)
            if (ramp[i] != 0 && (ramp[i] == ramp[i - 1u] + 1 || ramp[i + 1u] == ramp[i] + 1))
                off_at[i] = static_cast<int64_t>(ramp[i] & 0xFFFFFF) - static_cast<int64_t>(i);
        off_at[r0] = offset;
        struct Seg { uint64_t a, b; int64_t off; };
        std::vector<Seg> segs;
        uint64_t unaligned = 0u;
        for (uint64_t i = r0; i < r_end; ++i) {
            if (off_at[i] == INT64_MIN) { ++unaligned; continue; }
            if (!segs.empty() && segs.back().b == i && segs.back().off == off_at[i]) segs.back().b = i + 1u;
            else segs.push_back({ i, i + 1u, off_at[i] });
        }
        uint64_t seg_err = 0u, seg_cmp = 0u, short_samples = 0u;
        for (uint32_t t = 0; t < tracks; ++t) {
            rr[t]->seek(0u);
            rr[t]->read(a.data(), static_cast<uint32_t>(rec_frames));
            for (const Seg &g : segs) {
                if (g.b - g.a < static_cast<uint64_t>(rate / 100u)) { if (t == 0u) short_samples += g.b - g.a; continue; } /* < 10 ms: concealment edges */
                for (uint64_t i = g.a; i < g.b; ++i) {
                    const int64_t si = static_cast<int64_t>(i) + g.off;
                    if (si < 0 || si >= static_cast<int64_t>(src_frames)) continue;
                    seg_err += a[i] != sample_of(t, static_cast<uint64_t>(si), tracks) ? 1u : 0u;
                    ++seg_cmp;
                }
            }
        }
        std::printf("SEGMENTS count=%zu", segs.size());
        int shown = 0;
        for (const Seg &g : segs)
            if (g.b - g.a >= static_cast<uint64_t>(rate / 100u) && shown++ < 6)
                std::printf(" [rec %.3f..%.3f s off %+lld]", static_cast<double>(g.a) / rate, static_cast<double>(g.b) / rate, static_cast<long long>(g.off));
        const int64_t slip = segs.empty() ? 0 : segs.back().off - segs.front().off;
        const double gap_ms = 1000.0 * static_cast<double>(unaligned + short_samples) / rate;
        const bool cpass = seg_err == 0u && gap_ms <= allow_gap_ms && segs.size() >= 1u;
        std::printf(" unaligned_ms=%.1f timeline_slip=%lld samples (%.3f ms) content_samples=%llu content_errors=%llu %s\n", gap_ms, static_cast<long long>(slip),
                    1000.0 * static_cast<double>(slip) / rate, static_cast<unsigned long long>(seg_cmp), static_cast<unsigned long long>(seg_err),
                    cpass ? "CONTENT_BITEXACT_OUTSIDE_GAP" : "CONTENT_MISMATCH");
        return cpass ? 0 : 1;
    }
    std::fprintf(stderr, "unknown command\n");
    return 2;
}
