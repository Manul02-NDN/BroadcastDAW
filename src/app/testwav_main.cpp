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
 *       REC_DIR may also be a Poly-WAV (RF64) file: the tracks are found through its trkm channel map. With a gap,
 *       timeline_shift_samples is the latency change across it (0 = the timeline held to the sample).
 *   daw_testwav split POLY OUTDIR
 *       one mono BWF per channel of a Poly-WAV: track_NNN.wav by the trkm map, pgm_L / pgm_R / clean_L / clean_R.
 */
#include "disk/poly_wav.hpp"
#include "disk/wav.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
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

/* a recording: a folder of mono track_NNN.wav, or one Poly-WAV file (tracks found through the trkm map) */
struct Recording {
    const char *kind = "mono";
    uint64_t frames = 0u;
    uint32_t tracks = 0u;
    std::vector<std::unique_ptr<disk::WavReader>> mono;
    disk::PolyWavReader poly;
    std::vector<int> ch_track; /* poly channel -> track (-1 none) */
    std::vector<int32_t *> pdst;
    bool is_poly = false;

    bool open(const std::string &path, uint32_t n) {
        tracks = n;
        std::error_code ec;
        const bool file = std::filesystem::is_regular_file(path, ec);
        if (file && poly.open(path)) {
            is_poly = true;
            kind = poly.rf64() ? "poly-rf64" : "poly-riff";
            frames = poly.frames();
            ch_track.assign(poly.channels(), -1);
            std::vector<bool> seen(n, false);
            for (uint16_t c = 0; c < poly.channels(); ++c) {
                const uint16_t m = poly.map()[c];
                if (m >= 1u && m <= n) { ch_track[c] = m - 1; seen[m - 1u] = true; }
            }
            for (uint32_t t = 0; t < n; ++t)
                if (!seen[t]) { std::printf("COMPARE missing=track %u in %s\n", t + 1u, path.c_str()); return false; }
            pdst.assign(poly.channels(), nullptr);
            return true;
        }
        frames = UINT64_MAX;
        mono.resize(n);
        for (uint32_t t = 0; t < n; ++t) {
            mono[t] = std::make_unique<disk::WavReader>();
            if (!mono[t]->open(tname(path, t))) { std::printf("COMPARE missing=%s\n", tname(path, t).c_str()); return false; }
            frames = std::min(frames, mono[t]->frames());
        }
        return true;
    }
    void rewind() {
        if (is_poly) poly.seek(0u);
        else for (auto &r : mono) r->seek(0u);
    }
    /* up to k frames of every track into dst[t] (null: skipped) */
    uint32_t read(const std::vector<int32_t *> &dst, uint32_t k) {
        if (is_poly) {
            for (size_t c = 0; c < ch_track.size(); ++c) pdst[c] = ch_track[c] >= 0 ? dst[static_cast<size_t>(ch_track[c])] : nullptr;
            return poly.read(pdst.data(), k);
        }
        uint32_t got = k;
        bool any = false;
        for (uint32_t t = 0; t < tracks; ++t) {
            if (dst[t] == nullptr) continue;
            got = std::min(got, mono[t]->read(dst[t], k));
            any = true;
        }
        if (!any) { /* keep the readers in step */
            for (uint32_t t = 0; t < tracks; ++t) { std::vector<int32_t> tmp(k); got = std::min(got, mono[t]->read(tmp.data(), k)); }
        }
        return got;
    }
    /* the whole recording into dst[t] (frames long), streamed */
    void read_all(const std::vector<int32_t *> &dst) {
        rewind();
        const uint32_t chunk = 65536u;
        std::vector<int32_t *> d(tracks, nullptr);
        for (uint64_t p = 0; p < frames;) {
            const uint32_t k = static_cast<uint32_t>(std::min<uint64_t>(chunk, frames - p));
            for (uint32_t t = 0; t < tracks; ++t) d[t] = dst[t] != nullptr ? dst[t] + p : nullptr;
            const uint32_t got = read(d, k);
            if (got == 0u) break;
            p += got;
        }
    }
};
} /* namespace */


int main(int argc, char **argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: daw_testwav gen DIR ... | compare SRC REC ...\n"); return 2; }
    const std::string cmd = argv[1];
    uint32_t tracks = 256u, first_track = 1u, rate = 48000u;
    uint16_t bits = 24u;
    double seconds = 10.0, skip_ms = 0.0, allow_gap_ms = 0.0;
    int first_opt = (cmd == "compare" || cmd == "split") ? 4 : 3;
    for (int i = first_opt; i < argc; ++i) {
        auto next = [&]() -> const char * { return i + 1 < argc ? argv[++i] : "0"; };
        if (!std::strcmp(argv[i], "--tracks")) tracks = static_cast<uint32_t>(std::atoi(next()));
        else if (!std::strcmp(argv[i], "--first-track")) first_track = static_cast<uint32_t>(std::max(1, std::atoi(next())));
        else if (!std::strcmp(argv[i], "--seconds")) seconds = std::atof(next());
        else if (!std::strcmp(argv[i], "--rate")) rate = static_cast<uint32_t>(std::atoi(next()));
        else if (!std::strcmp(argv[i], "--bits")) bits = static_cast<uint16_t>(std::atoi(next()));
        else if (!std::strcmp(argv[i], "--skip-ms")) skip_ms = std::atof(next());
        else if (!std::strcmp(argv[i], "--allow-gap-ms")) allow_gap_ms = std::atof(next());
    }
    if (tracks < 2u || tracks > 256u || first_track > tracks) { std::fprintf(stderr, "--tracks 2..256\n"); return 2; }
    if (cmd == "gen") {
        const std::string dir = argv[2];
        const uint64_t frames = static_cast<uint64_t>(seconds * rate);
        if (dir.size() > 4 && (dir.compare(dir.size() - 4, 4, ".wav") == 0 || dir.compare(dir.size() - 4, 4, ".WAV") == 0)) {
            disk::PolyFormat fmt;
            fmt.sample_rate = rate;
            fmt.bits = bits;
            fmt.map.resize(tracks);
            for (uint32_t t = 0; t < tracks; ++t) fmt.map[t] = static_cast<uint16_t>(t + 1u);
            fmt.bext.description = "daw_testwav Poly-WAV reference";
            disk::PolyWavWriter pw;
            if (!pw.open(dir, fmt)) { std::fprintf(stderr, "cannot write %s\n", dir.c_str()); return 1; }
            constexpr uint32_t kChunk = 1024u;
            std::vector<int32_t> inter(static_cast<size_t>(kChunk) * tracks);
            for (uint64_t p = 0; p < frames; p += kChunk) {
                const uint32_t k = static_cast<uint32_t>(std::min<uint64_t>(kChunk, frames - p));
                for (uint32_t f = 0; f < k; ++f)
                    for (uint32_t t = 0; t < tracks; ++t)
                        inter[static_cast<size_t>(f) * tracks + t] = sample_of(t, p + f, tracks);
                if (!pw.write_frames(inter.data(), k)) { std::fprintf(stderr, "write failed %s\n", dir.c_str()); return 1; }
            }
            if (!pw.close()) { std::fprintf(stderr, "close failed %s\n", dir.c_str()); return 1; }
            std::printf("GEN kind=poly-rf64 tracks=%u frames=%llu rate=%u bits=%u\n", tracks, static_cast<unsigned long long>(frames), rate, bits);
            return 0;
        }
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
    if (cmd == "split" && argc >= 4) {
        /* split POLY OUTDIR: one mono BWF per channel (track_NNN.wav by the trkm map; pgm_L / pgm_R / clean_L / clean_R) */
        const std::string src = argv[2], out = argv[3];
        disk::PolyWavReader r;
        if (!r.open(src)) { std::printf("SPLIT cannot_open=%s\n", src.c_str()); return 1; }
        const uint16_t nch = r.channels();
        std::vector<std::unique_ptr<disk::WavWriter>> w(nch);
        disk::BextInfo b;
        b.description = "split from Poly-WAV";
        b.time_reference = r.time_reference();
        for (uint16_t c = 0; c < nch; ++c) {
            const uint16_t m = r.map()[c];
            std::string name;
            if (m >= 1u && m <= 256u) name = tname(out, m - 1u);
            else if (m == disk::kMapPgmL) name = out + "/pgm_L.wav";
            else if (m == disk::kMapPgmR) name = out + "/pgm_R.wav";
            else if (m == disk::kMapCleanL) name = out + "/clean_L.wav";
            else if (m == disk::kMapCleanR) name = out + "/clean_R.wav";
            else { char nb[48]; std::snprintf(nb, sizeof(nb), "/channel_%03u.wav", c + 1u); name = out + nb; }
            w[c] = std::make_unique<disk::WavWriter>();
            if (!w[c]->open(name, r.sample_rate(), 24u, b)) { std::printf("SPLIT cannot_write=%s\n", name.c_str()); return 1; }
        }
        const uint32_t chunk = 8192u;
        std::vector<int32_t> buf(static_cast<size_t>(nch) * chunk);
        std::vector<int32_t *> ptr(nch);
        for (uint16_t c = 0; c < nch; ++c) ptr[c] = buf.data() + static_cast<size_t>(c) * chunk;
        uint64_t total = 0u;
        for (;;) {
            const uint32_t k = r.read(ptr.data(), chunk);
            if (k == 0u) break;
            for (uint16_t c = 0; c < nch; ++c) w[c]->write(ptr[c], k);
            total += k;
        }
        for (auto &x : w) x->close();
        std::printf("SPLIT channels=%u frames=%llu rf64=%d time_reference=%llu OK\n", nch, static_cast<unsigned long long>(total), r.rf64() ? 1 : 0,
                    static_cast<unsigned long long>(r.time_reference()));
        return 0;
    }
    if (cmd == "compare" && argc >= 4) {
        const std::string src = argv[2], rec = argv[3];
        /* the recording: a folder of track_NNN.wav or one Poly-WAV file (channels found through its trkm map) */
        Recording R;
        if (!R.open(rec, tracks)) return 1;
        const uint64_t rec_frames = R.frames;
        uint64_t src_frames = 0u;
        {
            std::error_code ec;
            if (std::filesystem::is_regular_file(src, ec)) {
                disk::PolyWavReader sp;
                if (!sp.open(src) || sp.channels() < tracks) { std::printf("COMPARE missing poly source\n"); return 1; }
                src_frames = sp.frames();
                rate = sp.sample_rate();
            } else {
                disk::WavReader s;
                if (!s.open(tname(src, tracks - 1u))) { std::printf("COMPARE missing source\n"); return 1; }
                src_frames = s.frames();
                rate = s.sample_rate();
            }
        }
        /* pass 1: the ramp (alignment) track */
        std::vector<int32_t> ramp(static_cast<size_t>(rec_frames));
        {
            std::vector<int32_t *> dst(tracks, nullptr);
            dst[tracks - 1u] = ramp.data();
            R.read_all(dst);
        }
        const uint64_t skip = static_cast<uint64_t>(skip_ms * rate / 1000.0);
        uint64_t r0 = UINT64_MAX;
        int64_t offset = 0; /* source index = rec index + offset */
        for (uint64_t i = skip; i + 1u < rec_frames; ++i) {
            if (ramp[i] != 0 && ramp[i + 1u] == ramp[i] + 1) { r0 = i; offset = static_cast<int64_t>(ramp[i] & 0xFFFFFF) - static_cast<int64_t>(i); break; }
        }
        if (r0 == UINT64_MAX) { std::printf("COMPARE no_alignment rec_frames=%llu\n", static_cast<unsigned long long>(rec_frames)); return 1; }
        uint64_t r_end = rec_frames;
        if (static_cast<int64_t>(r_end) + offset > static_cast<int64_t>(src_frames)) r_end = static_cast<uint64_t>(static_cast<int64_t>(src_frames) - offset);
        while (r_end > r0 && ramp[r_end - 1u] == 0) --r_end; /* the sender stopped before the recorder */
        /* segment-wise alignment: the ramp gives the source index of every recorded sample. A link gap may re-lock the
           receiver at another latency (timeline shift); the content after it is still checked bit by bit. */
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
        /* per-sample segment offset (INT64_MIN: unaligned or a segment < 10 ms, i.e. a concealment edge) */
        std::vector<int64_t> seg_off(static_cast<size_t>(rec_frames), INT64_MIN);
        uint64_t short_samples = 0u;
        for (const Seg &g : segs) {
            if (g.b - g.a < static_cast<uint64_t>(rate / 100u)) { short_samples += g.b - g.a; continue; }
            for (uint64_t i = g.a; i < g.b; ++i) seg_off[i] = g.off;
        }
        /* pass 2: every track, streamed in chunks */
        uint64_t errors = 0u, compared = 0u, seg_err = 0u, seg_cmp = 0u, dsp_diff = 0u, dsp_nonzero = 0u;
        int64_t max_err = 0, seg_max_err = 0;
        uint64_t e_first = UINT64_MAX, e_last = 0u;
        const uint32_t t0_idx = first_track - 1u;
        R.rewind();
        const uint32_t chunk = 16384u;
        std::vector<int32_t> buf(static_cast<size_t>(tracks) * chunk);
        std::vector<int32_t *> dst(tracks);
        for (uint32_t t = 0; t < tracks; ++t) dst[t] = buf.data() + static_cast<size_t>(t) * chunk;
        for (uint64_t base = 0u; base < r_end;) {
            const uint32_t k = R.read(dst, chunk);
            if (k == 0u) break;
            for (uint32_t t = 0; t < tracks; ++t) {
                const int32_t *a = dst[t];
                if (t < t0_idx) {
                    /* Track 1..(first_track-1): verify DSP-processed tracks are active & altered */
                    for (uint32_t j = 0; j < k; ++j) {
                        const uint64_t i = base + j;
                        if (i < r0 || i >= r_end) continue;
                        if (a[j] != 0) ++dsp_nonzero;
                        const int32_t want = sample_of(t, static_cast<uint64_t>(static_cast<int64_t>(i) + offset), tracks);
                        if (a[j] != want) ++dsp_diff;
                    }
                    continue;
                }
                for (uint32_t j = 0; j < k; ++j) {
                    const uint64_t i = base + j;
                    if (i < r0 || i >= r_end) continue;
                    const int32_t want = sample_of(t, static_cast<uint64_t>(static_cast<int64_t>(i) + offset), tracks);
                    const int64_t d = std::llabs(static_cast<int64_t>(a[j]) - want);
                    if (d != 0) {
                        ++errors;
                        max_err = std::max(max_err, d);
                        e_first = std::min(e_first, i);
                        e_last = std::max(e_last, i);
                    }
                    ++compared;
                    const int64_t so = seg_off[i];
                    if (so == INT64_MIN) continue;
                    const int64_t si = static_cast<int64_t>(i) + so;
                    if (si < 0 || si >= static_cast<int64_t>(src_frames)) continue;
                    const int64_t d2 = std::llabs(static_cast<int64_t>(a[j]) - sample_of(t, static_cast<uint64_t>(si), tracks));
                    if (d2 != 0) { ++seg_err; seg_max_err = std::max(seg_max_err, d2); }
                    ++seg_cmp;
                }
            }
            base += k;
        }
        const double secs = static_cast<double>(r_end - r0) / rate;
        const double span_ms = errors != 0u ? 1000.0 * static_cast<double>(e_last - e_first + 1u) / rate : 0.0;
        const bool gap_ok = errors == 0u || (allow_gap_ms > 0.0 && span_ms <= allow_gap_ms);
        const bool pass = gap_ok && secs >= 1.0;
        std::printf("COMPARE source=%s first_track=%u tracks=%u rec_frames=%llu aligned_at=%llu src_offset=%lld overlap_s=%.3f samples=%llu errors=%llu max_err=%lld",
                    R.kind, first_track, tracks, static_cast<unsigned long long>(rec_frames), static_cast<unsigned long long>(r0),
                    static_cast<long long>(offset + static_cast<int64_t>(r0)),
                    secs, static_cast<unsigned long long>(compared), static_cast<unsigned long long>(errors), static_cast<long long>(max_err));
        if (t0_idx > 0u)
            std::printf(" dsp_tracks=1..%u dsp_nonzero=%llu dsp_shaped=%llu", t0_idx,
                        static_cast<unsigned long long>(dsp_nonzero), static_cast<unsigned long long>(dsp_diff));
        if (errors != 0u)
            std::printf(" err_span=[%.3f s, %.3f s] (source time) span_ms=%.1f exact_before_s=%.3f exact_after_s=%.3f",
                        static_cast<double>(static_cast<int64_t>(e_first) + offset) / rate, static_cast<double>(static_cast<int64_t>(e_last) + offset) / rate, span_ms,
                        static_cast<double>(e_first - r0) / rate, static_cast<double>(r_end - 1u - e_last) / rate);
        std::printf(" %s\n", errors == 0u ? "BITEXACT" : (pass ? "BITEXACT_OUTSIDE_GAP" : "MISMATCH"));
        if (errors == 0u || allow_gap_ms <= 0.0) return pass ? 0 : 1;

        std::printf("SEGMENTS count=%zu", segs.size());
        int shown = 0;
        for (const Seg &g : segs)
            if (g.b - g.a >= static_cast<uint64_t>(rate / 100u) && shown++ < 6)
                std::printf(" [rec %.3f..%.3f s off %+lld]", static_cast<double>(g.a) / rate, static_cast<double>(g.b) / rate, static_cast<long long>(g.off));
        int64_t first_off = 0, last_off = 0;
        bool have = false;
        for (const Seg &g : segs)
            if (g.b - g.a >= static_cast<uint64_t>(rate / 100u)) { if (!have) first_off = g.off; last_off = g.off; have = true; }
        const int64_t slip = last_off - first_off;
        const double gap_ms = 1000.0 * static_cast<double>(unaligned + short_samples) / rate;
        const bool cpass = seg_err == 0u && gap_ms <= allow_gap_ms && have;
        std::printf(" unaligned_ms=%.1f timeline_slip=%lld timeline_shift_samples=%lld (%.3f ms) content_samples=%llu content_errors=%llu content_max_err=%lld %s\n",
                    gap_ms, static_cast<long long>(slip), static_cast<long long>(slip), 1000.0 * static_cast<double>(slip) / rate,
                    static_cast<unsigned long long>(seg_cmp), static_cast<unsigned long long>(seg_err), static_cast<long long>(seg_max_err),
                    cpass ? "CONTENT_BITEXACT_OUTSIDE_GAP" : "CONTENT_MISMATCH");
        return cpass ? 0 : 1;
    }
    std::fprintf(stderr, "unknown command\n");
    return 2;
}
