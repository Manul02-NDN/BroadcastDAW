# BroadcastDAW v4.2.0 (`v4.2.0-broadcast-dsp`) — Live Broadcast DSP & Two-Machine Verification Report

Date: 2026-12-21  
Nodes: MacBook M1 Pro (macOS ARM64, wired Gigabit Ethernet `<LAN>.142`) and `studio-node` (Windows 11 x64, AMD Ryzen 7 7700, MSVC 19.44 AVX2, wired Gigabit Ethernet `<LAN>.226`)  
Stack: `ulac256 v1.8.1-eth-certified` (unmodified) · `CrossLink v1.0.2-ulac` (`aafdccb`) · `BroadcastDAW v4.2.0-broadcast-dsp`

---

## 1. Architectural Summary of `BroadcastDAW v4.2.0-broadcast-dsp`

`BroadcastDAW v4.2.0` adds a complete zero-dependency, sovereign C++20 live-broadcast DSP chain, multi-channel console automation, and 9-view vector UI on top of the `v4.1.0` RCU routing and `RF64 Poly-WAV` black-box core while preserving **`rt_alloc == 0`**, **`0` cycles on bypassed processors**, and **`24-bit Int32LSB Unity Direct` (`max_err == 0`)**.

### 1.1 Five Live-Broadcast DSP Subsystems (`src/dsp/` + `src/engine/`)

1. **Input Stage, Sample-Accurate Alignment Delay & `Hot-Spare A/B` Mic Failover (`channel_strip.*`, `daw_engine.*`)**:
   - Digital `Trim (-60 .. +36 dB)` with ULP-exact unity snap, 3-second **`Auto-Gain Set`** soundcheck assistant (`-18 dBFS` RMS target with `-6 dBFS` peak ceiling), polarity invert (`Ø`), and `Mono / Stereo / Mono-Sum / Mid / Side` input matrix.
   - **`Alignment Delay (0.0 .. 500.0 ms)`** at 1-sample resolution backed by a non-RT pre-allocated delay pool (`0` RT allocations).
   - **`Hot-Spare Mic Failover (Primary A / Backup B)`** supporting `Off`, `Manual B`, and `Auto-Failover` (detects `<-65 dBFS` signal dropout relative to active backup B or sustained digital clipping and crossfades seamlessly over a **5 ms raised-cosine** window with `0` boundary click and a live UI warning latch).

2. **Clean-Room 8-Band Parametric / Dynamic ZDF EQ + `Pre/Post RTA` + `Feedback Ring Finder` (`src/dsp/broadcast_eq.*`)**:
   - Trapezoidal **ZDF SVF** core with `float64` coefficient synthesis (eliminates Nyquist cramping and eliminates the `-66 dB` low-frequency biquad quantization noise shelf: `-91.24 dB` measured at `12 kHz` on an `80 Hz` `12 dB/oct` cut).
   - Band shapes: `Bell` ($Q_{\text{eff}} = Q / \sqrt{2}$, `0.000000%` half-dB bandwidth drift between `+12 dB` and `-12 dB`), `Low Shelf` / `High Shelf` ($Q_{\text{eff}} = 0.709 \cdot Q^{0.468}$), `Flat Tilt` ($0.2 \cdot G\text{ dB/oct}$ across 4-pole/zero ZDF cascade), `Notch`, `All-Pass`, and `Low Cut` / `High Cut` (`12 / 24 / 48 dB/oct` Butterworth plus a **10th-Order Elliptic `Brickwall`** synthesized analytically via Gauss-Landen Jacobi elliptic functions in 5 ZDF SVF stages: `-0.0215 dB` passband ripple, **`-98.20 dB` stopband**, `0` samples latency).
   - Phase & character modes: `Zero-Latency ZDF` and Orfanidis Nyquist-matched `Analog Phase`; stage saturation (`Clean`, `Subtle` odd-order soft state saturation, `Warm` `-28 dBc` 2nd-harmonic `< 300 Hz` shelf + DC blocker); per-band **`Dynamic EQ`** (`±30 dB` range, proportional soft knee, `Manual` or `Auto` `-52 dBFS`-floored adaptive threshold).
   - **64-Bar Log-Frequency `Pre/Post RTA` & `1-Click Feedback Ring Finder`**: parabolic-interpolated narrowband howl detector (`0.0166%` frequency error at `2370 Hz`) with `1-Click Kill Feedback` and continuous `Auto-Notch Guard` (`4 × Q = 18` ZDF notches, `-35.99 dB` howl suppression).

3. **Ultra-Low-Latency Live Speech Hygiene (`src/dsp/speech_clean.*`)**:
   - **`Adaptive 50/60 Hz De-Hum`**: zero-trig Hann-windowed 3-point quadrature mains frequency tracker (`±1.5 Hz` range, `50.7995 Hz` lock on `50.8000 Hz` drifted mains) driving up to 8 harmonic ZDF notches (**`46.56 dB` suppression**, `0` samples latency).
   - **`Bark-Band Speech Denoiser`**: `64`-sample sqrt-Hann COLA STFT @ 48 kHz (`128` @ 96 kHz -> **`1.333 ms <= 2.0 ms` latency**, `0.000000000` COLA passthrough error) using a precomputed half-size complex real-FFT across 16 perceptual Bark bands, dual-timescale speech-guarded stationary noise PSD estimator + `Learn Noise Floor`, and decision-directed Parametric Wiener filter (**`17.76 dB` stationary noise suppression** and **`+12.86 dB` end-to-end utterance waveform SNR gain**).
   - **`De-Bleed Expander / Gate`**: `float32` ZDF SVF band-pass sidechain (`HPF 20..600 Hz`, `LPF 1..20 kHz`), open/close hysteresis, hold timer, and bounded floor range (`0..-60 dB`).
   - **`Zero-Latency Split-Band De-Esser`**: phase-compensated ZDF crossover (`2.5..12 kHz`) in `Split-Band` or `Wideband` mode plus **`Listen Sibilance`** solo monitor routed to `Cue L/R`.

4. **Channel & Bus `VCA / Opto` Dynamics (`src/dsp/dynamics.*`)**:
   - **`Fast VCA`** (tight RMS/peak transient control) and **`Smooth Opto`** (dual-stage program-dependent optical cell memory release), with `Threshold`, `Ratio (1.2:1 .. 20:1)`, `Soft Knee`, `Attack`, `Release`, `Sidechain HPF (Off / 80 / 150 Hz)`, `Make-Up`, and parallel **`Dry / Wet (0..100%)`**.
   - Available on all **256 input channels** and as stereo-linked **`Bus Glue`** on **`8 Stems`**, **`PGM Master`**, and **`Clean Feed`** (applied partition-coherently across the 9 `N-1` stem partitions so `Mix-Minus 1..8` self-voice cancellation remains exact `< -120 dBFS`).

5. **Live Broadcast Console Automation (`src/dsp/automix_duck.*`)**:
   - **`64-Channel Gain-Sharing Automixer` (`4` groups `AMX A/B/C/D`)**: Dugan-style constant-total-power law $g_i = P_i w_i / (\sum_k P_k w_k + P_{\text{floor}})$ with per-talker priority `Weight (-12..+12 dB)` and idle mic attenuation clamp (`-6..-24 dB`) — total group power holds within **`0.019 dB`** from 1 to 32 simultaneously open microphones.
   - **`Speech Target Rider (AGC)`**: slow dialogue leveler (`Target -24..-14 dBFS`, `±12 dB` range) ahead of the compressor with VAD **`Freeze Gate`** (`0.000 dB` noise pull-up during speech pauses).
   - **`Smart Ducking Matrix` (`4` trigger buses `DUCK 1..4`)**: any channel(s) act as `Key (Trigger)` and any channel(s) or stereo `Stems 1..8` act as `Target (Ducked)` with `Depth (0..-30 dB)`, `Attack`, `Hold`, and smooth `Release`.

### 1.2 9-View Native Vector Console UI & HUD Disk Monitor (`src/ui/daw_ui.*`)
- Added **`View::Dsp` (`Channel & Bus DSP Inspector`)**: interactive 8-band EQ frequency-response plot (canvas click/placement) overlaid with 64-bar `Pre/Post RTA` and `Feedback Ring` callout + `Kill Feedback`, `Input & Hot-Spare A/B`, `Speech Clean`, `VCA/Opto + GR dB`, `Rider / Automix / Duck`, `Copy / Paste DSP`, 5 broadcast presets (`Host Mic`, `Guest Headset`, `Lead Vocal`, `Crowd Ambience`, `Playback Music`), and `Bus Glue` mode.
- Added **`View::Automix` (`Automix & Ducking Matrix`)**: 4 `AMX A..D` group controllers, 32-strip live gain-sharing attenuation bars, 4 `DUCK 1..4` trigger bus cards with live ducking meters, and 8 stem duck target toggles.
- Added top-HUD **`DISK Free GiB / REM HH:MM:SS`** telemetry badge (1 Hz non-RT `std::filesystem::space` monitor in `disk_main()` computing remaining time across armed channels, color-coded green / amber `< 10 min` / red `< 2 min`).
- Replaced `std::ostringstream` in `DawUi::fingerprint()` with direct binary state serialization, accelerating the 8,457-control full UI hit-test audit by **`7.6×`** (`85.91 s → 11.31 s` on macOS, `32.24 s` on Windows).

---

## 2. Cross-Platform Build & `8/8` CTest Verification

| Test Target | macOS ARM64 Release (`-O3`) | macOS ARM64 ASan + UBSan | Windows MSVC 19.44 AVX2 (`/W4`) | Verified Engineering Metrics |
|---|---|---|---|---|
| Compiler Warnings / Sanitizer Errors | `0 / 0` | `0 / 0` | `0 / 0` | `-Wall -Wextra -Wpedantic` & `/W4 /permissive- /arch:AVX2` |
| `1. test_daw_disk_and_dsp` | PASS (`6.54 s`) | PASS (`7.67 s`) | PASS (`23.00 s`) | 24/32-bit BWF+RF64, Unity Direct, strip DSP, 64-ch Mono & Poly-WAV bit-exact, `rt_alloc=0` |
| `2. test_daw_ui_all_controls_bound` | PASS (`11.31 s`) | PASS (`22.25 s`) | PASS (`32.24 s`) | **`8,457` controls (`9,082` presses), `dead=0`, `skipped=0`, `onair_lock=1`**, `403,852` draw ops |
| `3. test_broadcast_rcu_and_buses` | PASS (`0.39 s`) | PASS (`0.76 s`) | PASS (`0.29 s`) | `500` hot RCU switches (`rt_alloc=0`), 128 neighbors `max_err=0`, `N-1` self-leak `-240.0 dBFS` |
| `4. test_rf64_preroll_and_vsc` | PASS (`1.58 s`) | PASS (`1.95 s`) | PASS (`2.87 s`) | `4.52 GB` `RF64/ds64 + trkm`, `1.5 s` Pre-Roll splice `max_err=0`, `PolyMirror`, `LIVE <-> VSC` |
| `5. test_broadcast_eq_and_clean` | PASS (`0.07 s`) | PASS (`0.36 s`) | PASS (`0.12 s`) | ZDF Bell `0.000%` BW drift, **10th-ord Brickwall `-98.20 dB`**, Ring `0.017%` / `-35.99 dB`, De-Hum `46.56 dB`, **Bark Denoiser `1.333 ms` / `17.76 dB` NR / `+12.86 dB` SNR**, Hot-Spare `0` clicks |
| `6. test_automixer_rider_and_ducking` | PASS (`0.83 s`) | PASS (`3.62 s`) | PASS (`0.81 s`) | 64-ch Automixer drift **`0.019 dB`**, Speech Rider `-18.0 dBFS` / `0.000 dB` pause, Duck `-15.00 dB`, **64-ch DSP + 256-ch Mix `< 250 µs`**, `rt_alloc=0` |
| `7. test_daw_crosslink_256ch_bitexact` | PASS (`11.68 s`) | PASS (`12.90 s`) | PASS (`10.57 s`) | 256 ch × 8.0 s `L0` + `300 ms LINK_GAP` (`--timeline-lock 1`): `timeline_shift_samples=0`, `max_err=0`, `rt_alloc=0` |
| `8. check_license_compliance` | PASS (`0.35 s`) | PASS (`0.35 s`) | PASS (`0.38 s`) | `47` sources scanned, `0` GPL/LGPL/SDK markers, `6` binaries (`0` non-OS shared libraries) |
| **Total (`8/8` CTest targets)** | **`8/8 PASS`** | **`8/8 PASS` (`0` errors)** | **`8/8 PASS` (`70.30 s`)** | **100% cross-platform numerical parity (ARM64 NEON ↔ x86_64 AVX2)** |

---

## 3. Real-Time 64-Channel Full-DSP + 256-Channel Broadcast Mix Benchmark (`48` Samples = `1.000 ms` @ `48 kHz`)

Workload: **All 256 channels active** into `PGM / Clean / 8 × Mix-Minus`, with **channels `1..64` running the complete broadcast DSP chain simultaneously** (8-Band ZDF EQ + `1.333 ms` Bark Speech Denoiser + ZDF De-Bleed Gate + Split-Band De-Esser + Smooth Opto Compressor with 80 Hz SC HPF + 64-Channel Gain-Sharing Automixer Group A), measured over `2,000` consecutive `48`-sample (`1.000 ms`) RT blocks after cache warmup:

| Host Architecture | SIMD Kernel | `mean` (`µs` / 1 ms block) | `p50` (`µs`) | `p99` (`µs`) | `max` (`µs`) | Single-Core Budget (`1000 µs`) | `rt_alloc` |
|---|---|---|---|---|---|---|---|
| **Apple M1 Pro** (macOS ARM64 Release `-O3`) | **ARM NEON** | **`202.11 – 225.23 µs`** | `213.17 – 235.96 µs` | `232.21 – 262.54 µs` | `235.71 – 267.21 µs` | **`20.2 – 22.5%`** (`< 250 µs` PASS) | **`0`** |
| **AMD Ryzen 7 7700** (Windows 11 MSVC 19.44 `/O2`) | **x86_64 AVX2** | **`207.07 µs`** | `218.20 µs` | `302.70 µs` | `377.30 µs` | **`20.71%`** (`< 250 µs` PASS) | **`0`** |

---

## 4. Live Two-Machine 256-Channel Full-Duplex Gigabit Ethernet Broadcast Test (`<LAN>.142 <-> <LAN>.226`)

### 4.1 Live Broadcast Topology (`1000baseT` Wired Ethernet `en11`, UDP `50210`)
- **MacBook M1 Pro (`<LAN>.142`)**:
  - `DAW_Send` + `crosslink_node` (`TX`, `256 ch`, `48 kHz`, `24-bit`, `L0`, `RAID-6`, `--timeline-lock 1`, `338.8 Mbps` wire rate) plays deterministic `256 × 10.0 s` 24-bit `RF64 Poly-WAV` (`480,000` frames/ch = `122,880,000` source samples).
  - `DAW_Return` + `crosslink_node` (`RX`, `256 ch`, `L0`, `--timeline-lock 1`) records the 256-channel return stream coming back over Gigabit Ethernet from `studio-node`.
- **`studio-node` Ryzen 7 7700 (`<LAN>.226`) — Live `BroadcastDAW v4.2.0` Broadcast Console (`--dsp-live32 --cl-passthru --rec-pgm 1 --rec-clean 1`)**:
  - `crosslink_node.exe --mode duplex` sustains **`672.26 – 673.13 Mbps` bidirectional `L0` wire traffic** (`RTT = 518 µs`, `0` lost/healed/PLC packets across `595,635` UDP packets).
  - **Channels `1..32`** run live broadcast presets (`1..8 HostMic`, `9..24 GuestHeadset`, `25..28 CrowdAmbience`, `29..32 PlaybackMusic`) feeding `PGM L/R` (`Smooth Opto` Bus Glue), `Clean Feed L/R` (`Fast VCA` Bus Glue, dialogue excluded), `Mix-Minus 1..8`, `Gain-Sharing Automixer Group A` (`24` mics), and `Smart Ducking Bus 1` (`HostMic` ducking `CrowdAmbience` by `-15.0 dB`).
  - **Channels `33..256`** (`224` channels) traverse **`Unity Direct` (`0` float ops)** directly back onto the return `CrossLink` stream.
  - Simultaneously records a **260-channel `RF64 Poly-WAV`** (`642.89 MiB`: `256` ISO backup inputs + `PGM L/R` + `Clean Feed L/R`).

### 4.2 End-to-End Live Telemetry & Bit-Exact Verification

| Live Metric | Measured Result | Requirement / Verdict |
|---|---|---|
| Aggregate Bidirectional Wire Rate & RTT (`studio-node` Duplex) | **`672.26 – 673.13 Mbps`**, `RTT = 518 µs` (`827–911 µs` Mac view) | `1000baseT` full-duplex (`0` packet drops, `healed=0`, `plc=0`) |
| `studio-node` Live Console Load (`256 ch` + `32 ch` Full DSP + `260 ch` REC) | `DSP = 20.3 – 24.3%`, `CPU = 13.9 – 29.4%`, `RAM = 484.2 MB`, `chunk_max = 18.64 ms` | **`rec_overruns = 0`, `dev_xruns = 0`, `late = 0`, `rt_alloc = 0`** |
| `studio-node` Live HUD Disk Monitor (`260 ch` @ `48 kHz` 24-bit) | `1,623.05 → 1,622.55 GiB` free, **`REM = 46,547 s` (`12:55:47`)** | Live 1 Hz remaining-time tracking verified |
| `studio-node` Live Broadcast Buses (`t = 3.0 .. 12.1 s`) | `PGM = -7.8..-8.3 dBFS`, `Clean (M&E) = -12.1..-12.6 dBFS`, `MM1 = -7.8..-8.3 dBFS`, `AMX A = -4.0..-4.1 dBFS`, **`DUCK 1 = -15.0 dB`** | Constant Automix group power (`±0.05 dB`), `-15.0 dB` live Ambience ducking & clean release |
| `studio-node` 260-ch `RF64 Poly-WAV` (`256` ISO Tracks `1..256`) | `122,879,744` samples compared (`10.000 s` overlap), **`errors = 0, max_err = 0`** | **`100% BITEXACT` ISO Black-Box Capture** |
| **Round-Trip Return Channels `33..256` (`224` `Unity Direct` Ch)** | `107,519,776` samples compared (`10.000 s` overlap), **`errors = 0, max_err = 0`** | **`100% BITEXACT` across 2 Ethernet hops + live `v4.2.0` engine** |
| **Round-Trip Return Channels `1..32` (Live Broadcast DSP Ch)** | `15,359,965` DSP-shaped samples: `Ch 1 Host = -29.70 dBFS` (`+6.48 dB` priority over `Ch 9 Guest = -36.18 dBFS`), `Ch 25 Ambience = -30.98 dBFS` (ducked), `Ch 29 Music = -8.37 dBFS` (`pk -3.86 dBFS`), `Ch 33 Unity = -4.793 → -4.793 dBFS` (`0.000 dB`) | **Simultaneous live DSP shaping on `1..32` + bit-exact `Unity Direct` on `33..256`** |

---

## 5. Sovereignty, License, Privacy & Local Bundle Verification

- **Step 0 (`v4.1.0` Archive Parity)**: `broadcastdaw_v4.1.0-broadcast-core.bundle` synced to `studio-node` and verified bit-identical (`SHA-256: 515ed63d465b319f7971d6b71ed02fce46fde10a4f25babff386f2a08c211dc8`).
- **License & Dependency Sovereignty**: `47` C/C++/ObjC++ sources, `0` external libraries, `0` GPL/LGPL/AGPL markers, `0` VST/ASIO/JUCE/Qt SDK identifiers.
- **Privacy & GitHub Isolation**: `privacy_audit.sh` **`OK` (`0` findings)** across tracked files and unpushed commit messages; **`0` `git push` operations performed** (all releases and SHA-256 verified `--all` git bundles remain strictly local on MacBook and `studio-node`).
