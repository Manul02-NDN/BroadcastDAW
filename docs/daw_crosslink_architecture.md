# BroadcastDAW 4.2 ↔ CrossLink: Architecture

## 1. Sovereign Native Foundation

BroadcastDAW 4.x is a zero-dependency native live-broadcast console and multitrack black-box recorder written in C++20/C99 directly on OS APIs:

- **macOS**: Cocoa, CoreGraphics, CoreText, CoreAudio HAL, ARM NEON SIMD, POSIX / Mach real-time policies (`THREAD_TIME_CONSTRAINT_POLICY`, `fcntl(F_PREALLOCATE)`).
- **Windows**: Win32, Direct2D, DirectWrite, WASAPI, x86_64 AVX2 SIMD, MMCSS (`"Pro Audio"` + `THREAD_PRIORITY_TIME_CRITICAL`), Win32 `FileAllocationInfo`.
- **Zero third-party libraries or SDKs**: no JUCE, Qt, Steinberg VST/ASIO SDK, GPL/LGPL code, or external CMake fetches. The only shared headers are `include/crosslink/cl_virtual_shm.h` and `cl_shm_map.hpp` synced from `CrossLink v1.0.2-ulac`.

## 2. Repository Layout

```
include/crosslink/       cl_virtual_shm.h + cl_shm_map.hpp (CrossLink SHM v2 bus contract)
src/core/                RT primitives: lock-free SPSC SampleRing, clocks, precise_wait_until, RT thread promotion, AllocProbe
src/dsp/                 broadcast_eq (8-band ZDF/Dynamic EQ + Brickwall + RTA/Feedback Finder),
                         speech_clean (Adaptive De-Hum, 1.33 ms Bark Denoiser, ZDF Gate, Split-Band De-Esser),
                         dynamics (Fast VCA / Smooth Opto channel & stereo Bus Glue),
                         automix_duck (64-ch Gain-Sharing Automixer, Speech Target Rider, Smart Ducking Matrix),
                         channel_strip (Trim, Auto-Gain Set, Alignment Delay, Polarity, Strip integration)
src/disk/                wav.{hpp,cpp} (mono BWF/RF64) + poly_wav.{hpp,cpp} (RF64 Poly-WAV black-box, 4K alignment, trkm, PolyMirror)
src/io/                  audio_device_{mac,win}: CoreAudio / WASAPI; crosslink_direct: named SHM slot + crosslink_node launcher
src/engine/              Engine: 3-pass 256-ch RT pipeline, Hot-Spare A/B failover, bus matrix, RCU RoutingPlan, ON AIR, VSC, Pre-Roll
src/ui/                  DawUi (9 views, 8,457 bound controls on abstract Canvas + HUD Disk Monitor); mac/ (Cocoa), win/ (Direct2D)
src/app/                 broadcastdaw_cli, daw_testwav
tests/                   8 automated CTest verification suites
scripts/                 check_license_compliance.{sh,ps1}, sync_crosslink_headers.sh
```

## 3. Live-Broadcast DSP Signal Path (`4.2`)

`Engine::rt_block()` executes a lock-free, zero-allocation (`AllocProbe == 0`) 3-pass audio pipeline across all 256 channels:

1. **Pass A — Input Stage, `Hot-Spare A/B` Failover, ISO Capture & Pre-Fader Channel DSP**:
   - **Unity Direct Fast-Path**: Channels at unity (`trim == 0 dB`, `fader == 0 dB`, `InputMatrix::Mono`, `Hot-Spare` on Primary A, all channel processors bypassed, no DCA offset/mute, not mid-crossfade) write raw 24-bit integer PCM directly to ISO capture rings and `Direct Out` (`HW` or `CrossLink`) with **0 float conversions (`max_err == 0`)**; bypassed DSP modules consume **0 cycles**.
   - **Input Matrix & `Hot-Spare A/B` Failover**: Active channels support `Mono / Stereo / Mono-Sum / Mid / Side`, `0..500 ms` sample-accurate `Alignment Delay` (pre-allocated non-RT pool), 3 s `Auto-Gain Set` (`-18 dBFS` RMS / `-6 dBFS` peak), and `Primary A / Backup B` mic failover (`Manual B` or `Auto` 5 ms raised-cosine failover on `<-65 dBFS` dropout or sustained digital clip).
   - **Channel Broadcast DSP Chain**:
     - `Adaptive 50/60 Hz De-Hum` (`±1.5 Hz` quadrature tracker + up to 8 ZDF harmonic notches, `0` latency)
     - `Bark-Band Speech Denoiser` (`64`-sample @ 48 kHz / `128` @ 96 kHz = **`1.333 ms` latency**, 16 Bark bands, speech-guarded Wiener PSD tracker + `Learn Noise Floor`, `0..18 dB`)
     - `De-Bleed Expander / Gate` (ZDF HPF/LPF sidechain, hysteresis, hold, range)
     - `8-Band ZDF Parametric / Dynamic EQ` (`float64` trapezoidal ZDF SVF: `Bell`, `Shelf`, `Flat Tilt`, `Notch`, `All-Pass`, `12/24/48 dB/oct` + **10th-order Elliptic `Brickwall` `-98 dB`**, `Zero-Latency` & `Analog Phase`, `Clean/Subtle/Warm` saturation, per-band `Dynamic EQ`, 64-bar `Pre/Post RTA`, and `1-Click Kill Feedback` / `Auto-Notch Guard`)
     - `Zero-Latency Split-Band De-Esser` (`Split-Band` / `Wideband` + `Listen Sibilance -> Cue`)
     - `Speech Target Rider` (`-24..-14 dBFS`, `±12 dB`, VAD `Freeze Gate`)
     - `VCA / Opto Compressor` (`Fast VCA` / `Smooth Opto`, `SC HPF Off/80/150 Hz`, soft knee, parallel `Dry/Wet`) + Peak Limiter.
2. **Pass B — Zero-Lag Multi-Channel Console Automation**:
   - **64-Channel Gain-Sharing Automixer** (`4` groups `AMX A..D`): constant-total-power Dugan law across arbitrary subsets of channels (`±0.02 dB` group power stability from 1 to 32+ open mics).
   - **Smart Ducking Matrix** (`4` trigger buses `DUCK 1..4`): multi-key envelope triggers attenuating target channels (e.g. Crowd Ambience under commentators) with configurable `Depth`, `Attack`, `Hold`, and `Release`.
3. **Pass C — Faders, SIMD Summing Matrix & Stereo `Bus Glue`**:
   - ARM NEON / x86_64 AVX2 vectorized bus accumulation across 9 fixed `N-1` partitions (`unbound` + `guest 1..8`).
   - Partition-coherent stereo **`VCA / Opto Bus Glue`** + **`Stem Smart Ducking`** on **`8 Stems`**, plus stereo `Bus Glue` on **`PGM Master`** and **`Clean Feed`**, preserving `< -120 dBFS` (`-240 dBFS` exact) self-voice cancellation on all `8 × Mix-Minus` buses.
   - **Performance**: 64 channels of full broadcast DSP + 256-channel broadcast summing executes a `48`-sample (`1.000 ms` @ 48 kHz) block in **`~202 µs`** on Apple M1 Pro (NEON) and **`~207 µs`** on AMD Ryzen 7 7700 (AVX2) — `~20%` of one CPU core (`rt_alloc == 0`).

## 4. Broadcast Console Bus Matrix & RCU Routing (`4.1` + `4.2`)

| Bus Group | Channels | Architecture & Broadcast Guarantees |
|---|---|---|
| **Program (`PGM`)** | Stereo L/R | Primary transmission mix (`HW Out 1-2` default), 9-partition deterministic sum + stereo `VCA/Opto Bus Glue`. |
| **Clean Feed (`M&E`)** | Stereo L/R | Parallel Music & Effects feed without host/commentator voices + independent stereo `VCA/Opto Bus Glue`. |
| **8 × Mix-Minus (`N-1`)** | 8 × Stereo L/R | `MM k` sums the 8 non-guest partitions of `PGM`, omitting partition `k` (`0.0f` self-contribution, `< -120 dBFS`). |
| **Cue (`PFL / AFL / Sib`)** | Stereo L/R | Solo / PFL / AFL / De-Esser `Listen Sibilance` monitoring; falls back to `PGM` when no cue is active. |
| **8 × Stereo Stems** | 8 × Stereo L/R | `Drums`, `Band`, `Vocals`, `Hosts`, `Ambience`, `SFX`, `Playback`, `Spare` — partition-coherent `Bus Glue` & `Smart Ducking`. |
| **16 × Aux / IEM** | 16 × Mono | Independent per-channel send level (`dB`), on/off, and `Pre` / `Post` fader tap. |
| **16 × DCA** | 16 Control Groups | Multi-DCA membership bitmask per channel (`dB` offset + logical mute) plus dedicated **DCA Spill** UI view. |

- **Lock-Free RCU `RoutingPlan` with Latest-Wins Mailbox**: 8-slot RCU pool coalesces rapid UI edits atomically, adopts cold edits with zero crossfade, and crossfades modified lines over a **5 ms raised-cosine** window during live audio while untouched neighbors remain bit-identical (`max_err == 0`).
- **`ON AIR` Broadcast Guard & Virtual Soundcheck (`VSC`)**: `ON AIR` routes Solo/PFL/AFL strictly to `Cue` (never muting `PGM`/`Clean`) and locks out `VSC`, `1-Click` re-patching, `reset_tracks()`, `power_off()`, and window close.

## 5. Thread Model, RF64 Black-Box Recorder & CrossLink Direct

| Thread | Responsibilities | Real-Time Invariants |
|---|---|---|
| **Audio** (`PureEngine` or `Hybrid` CoreAudio/WASAPI) | `Engine::process()`: `CL In`, RCU plan swap, 3-pass 256-ch DSP + bus matrix, capture rings, `CL Out` & `HW Out` | **0 heap allocations** (`AllocProbe == 0`), 0 mutex locks, 0 syscalls |
| **Disk** | Circular RAM Pre-Roll, `PolyWavWriter` / `WavWriter` 4 MiB sequential I/O, `PolyWavReader` prefetch, **1 Hz Disk Free / Remaining `HH:MM:SS` monitor** | Non-RT; communicates with Audio strictly via lock-free SPSC `SampleRing`s |
| **Mirror** (`PolyMirror`) | Streams identical 4 MiB blocks onto secondary backup storage (`--mirror-dir`) | Non-blocking; marks mirror degraded if secondary media stalls |
| **UI** | 60 FPS native Vector UI (`9` views, `8,457` controls, live `Pre/Post RTA` & gain-reduction telemetry) | Mutates atomic DSP parameters and publishes RCU `RoutingPlan`s |
| **Node** (`crosslink_node`) | External ULAC-256 AoIP transport (`v1.0.2-ulac`, `--timeline-lock 1`) | Zero-copy IPC via named 16.06 MB SHM slot (`CrossLink_DAW_Direct`) |

## 6. Native Console UI (9 Views) & Automated `8/8` CTest Suite

`DawUi` renders 9 views at 60 FPS: **Channels (`8 banks × 32 strips`)**, **256-Channel Overview**, **DCA Spill (`1..16`)**, **Stems (`1..8`)**, **Aux / IEM (`1..16`)**, **Mix-Minus (`N-1 1..8`)**, **Masters (`PGM / Clean / Cue / Monitor`)**, **Channel & Bus DSP Inspector (`8-Band EQ + Pre/Post RTA + Feedback Finder + Speech Clean + VCA/Opto + Presets`)**, and **Automix & Ducking Matrix (`AMX A..D + DUCK 1..4`)**, plus the top-HUD **`DISK Free GiB / REM HH:MM:SS`** pill.

Automated `ctest` suite (`8/8` targets):
1. `test_daw_disk_and_dsp`: BWF/RF64 round-trip, Unity Direct, strip DSP, 64-track Mono & Poly-WAV record/playback (`rt_alloc == 0`).
2. `test_daw_ui_all_controls_bound`: exercises `ON AIR` safety lock + all **8,457** interactive controls across all 9 views (`dead == 0`).
3. `test_broadcast_rcu_and_buses`: 500 hot RCU switches on 256 channels (`rt_alloc == 0`, neighbors `max_err == 0`), `ON AIR` isolation, `Mix-Minus` self-suppression `< -120 dBFS`.
4. `test_rf64_preroll_and_vsc`: `> 4 GiB` `RF64/ds64 + trkm`, seamless `1.5 s Pre-Roll + Live REC` splice (`max_err == 0`), `PolyMirror`, and `LIVE <-> VSC`.
5. `test_broadcast_eq_and_clean`: 8-band ZDF EQ (`Bell`, `Shelf`, `Flat Tilt`, `10th-Order Elliptic Brickwall -98.2 dB`, `Analog Phase`, `Dynamic EQ`), `Feedback Ring Finder`, `Adaptive De-Hum`, `1.33 ms Bark Speech Denoiser` (`+12.86 dB` SNR), and `Hot-Spare A/B` 5 ms failover (`rt_alloc == 0`).
6. `test_automixer_rider_and_ducking`: 64-ch Gain-Sharing Automixer (`0.019 dB` power stability), Speech Target Rider (`Freeze Gate`), Smart Ducking Matrix, and 64-ch Full DSP + 256-ch Mix `1 ms` benchmark (`< 250 µs`, `rt_alloc == 0`).
7. `test_daw_crosslink_256ch_bitexact`: 256-channel `L0` transfer into `RF64 Poly-WAV` across a `300 ms LINK_GAP` with `--timeline-lock 1` (`timeline_shift_samples == 0`, `max_err == 0`, `rt_alloc == 0`).
8. `check_license_compliance`: verifies 0 copyleft/SDK markers in sources and 0 non-OS shared libraries in binaries.
