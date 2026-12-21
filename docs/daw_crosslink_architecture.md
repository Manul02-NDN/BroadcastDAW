# BroadcastDAW 4.1 ↔ CrossLink: Architecture

## 1. Sovereign Native Foundation

BroadcastDAW 4.x is a zero-dependency native broadcast console and multitrack black-box recorder written in C++20/C99 directly on OS APIs:

- **macOS**: Cocoa, CoreGraphics, CoreText, CoreAudio HAL, POSIX / Mach real-time policies (`THREAD_TIME_CONSTRAINT_POLICY`, `fcntl(F_PREALLOCATE)`).
- **Windows**: Win32, Direct2D, DirectWrite, WASAPI, MMCSS (`"Pro Audio"` + `THREAD_PRIORITY_TIME_CRITICAL`), Win32 `FileAllocationInfo`.
- **Zero third-party libraries or SDKs**: no JUCE, Qt, Steinberg VST/ASIO SDK, GPL/LGPL code, or external CMake fetches. The only shared headers are `include/crosslink/cl_virtual_shm.h` and `cl_shm_map.hpp` synced from `CrossLink v1.0.2-ulac`.

## 2. Repository Layout

```
include/crosslink/       cl_virtual_shm.h + cl_shm_map.hpp (CrossLink SHM v2 bus contract)
src/core/                RT primitives: lock-free SPSC SampleRing, clocks, precise_wait_until, RT thread promotion, AllocProbe
src/dsp/                 ChannelStrip: trim/fader (ULP-exact unity snap), phase, constant-power pan, gate, 3-band EQ, comp, limiter
src/disk/                wav.{hpp,cpp} (mono BWF/RF64) + poly_wav.{hpp,cpp} (RF64 Poly-WAV black-box, 4K alignment, trkm, PolyMirror)
src/io/                  audio_device_{mac,win}: CoreAudio / WASAPI; crosslink_direct: named SHM slot + crosslink_node launcher
src/engine/              Engine: 256-channel broadcast bus matrix, RCU RoutingPlan, ON AIR lock, VSC, RAM Pre-Roll, transport
src/ui/                  DawUi (7 views, 8175 bound controls on abstract Canvas); mac/ (Cocoa), win/ (Direct2D)
src/app/                 broadcastdaw_cli, daw_testwav
tests/                   6 automated CTest verification suites
scripts/                 check_license_compliance.{sh,ps1}, sync_crosslink_headers.sh
```

## 3. Broadcast Console Bus Matrix (`4.1`)

All 256 mono input channels feed a deterministic fixed-order broadcast summing matrix:

| Bus Group | Channels | Architecture & Broadcast Guarantees |
|---|---|---|
| **Program (`PGM`)** | Stereo L/R | Primary transmission mix (`HW Out 1-2` by default), summed across 9 fixed partitions (`unbound` + `guest 1..8`). |
| **Clean Feed (`M&E`)** | Stereo L/R | Parallel Music & Effects feed without host/commentator voices (per-channel and per-stem `-> PGM`, `-> CLEAN` switches). |
| **8 × Mix-Minus (`N-1`)** | 8 × Stereo L/R | `MM k` sums the exact 8 non-guest partitions of `PGM`, omitting partition `k` completely (`0.0f` self-contribution, `< -120 dBFS` / exact `-inf` suppression, while remaining bit-identical to `PGM` on all other sources). |
| **Cue (`PFL / AFL`)** | Stereo L/R | Solo / PFL (pre-fader mono-center) / AFL (post-fader, post-pan) monitoring of channels and buses; falls back to `PGM` when no cue is active. |
| **8 × Stereo Stems** | 8 × Stereo L/R | `Drums`, `Band`, `Vocals`, `Hosts`, `Ambience`, `SFX`, `Playback`, `Spare` — preserve guest `N-1` partitioning when routed into `PGM` / `Clean`. |
| **16 × Aux / IEM** | 16 × Mono | Independent per-channel send level (`dB`), on/off, and `Pre` (post-mute, pre-fader) / `Post` fader tap. |
| **16 × DCA** | 16 Control Groups | Multi-DCA membership bitmask per channel (`dB` offset summed onto fader + logical DCA mute) plus dedicated **DCA Spill** UI view. |

### Lock-Free RCU `RoutingPlan` & Latest-Wins Mailbox

- Routing topologies (`ChanRoute[256]`, `BusRoute[kBusCount]`) reside in an 8-slot RCU pool (`plans_[8]`).
- **Latest-Wins Mailbox Coalescing**: UI mutations edit `edit_` under `route_m_` and atomically reclaim any un-adopted `pending_` slot (`pending_.exchange(-1)`) before publishing the newest plan. Even thousands of rapid UI clicks while the audio thread is idle or mid-crossfade never exhaust the 8-slot pool.
- **Zero-Crossfade Cold Adoption / 5 ms Hot Crossfade**: When the engine is stopped or before the first RT block (`rt_blocks_ == 0`), new plans adopt immediately with zero crossfade. During active audio streaming, the RT thread adopts the pending plan at a block boundary and applies a **5 ms raised-cosine crossfade** (`240` samples @ 48 kHz, `480` @ 96 kHz) **exclusively** to channels/buses whose routing changed. Untouched neighboring channels remain 100% bit-identical (`max_err == 0`).
- **Unity Direct Bypass**: When a channel strip sits at unity (`trim == 0 dB`, `fader == 0 dB`, smoothers snapped to `1.0f`, processors off, no DCA offset/mute, not crossfading) and routes to a `Direct Out` (`HW` or `CrossLink`), 24-bit integer PCM samples bypass float conversion completely (`max_err == 0`).

### `ON AIR` Lock & Virtual Soundcheck (`VSC`)

- **`ON AIR` Broadcast Guard**: Engaging `ON AIR` disables destructive Solo-In-Place muting on `PGM` / `Clean` / `Stems` / `Mix-Minus` (routing Solo, PFL, and AFL strictly to `Cue L/R`) and locks out `Virtual Soundcheck` toggling, `1-Click` re-patching, `reset_tracks()`, and `power_off()`.
- **Virtual Soundcheck (`LIVE <-> VSC`)**: Per-channel or global `VSC` switches input sources between live `HW / CrossLink` inputs and multi-track playback (`Poly-WAV` mapped automatically via its `trkm` chunk, or mono `track_NNN.wav` folders) using the same click-free 5 ms RCU raised-cosine crossfade.

## 4. Thread Model

| Thread | Responsibilities | Real-Time Invariants |
|---|---|---|
| **Audio** (`PureEngine` clock or `Hybrid` CoreAudio/WASAPI callback) | `Engine::process()`: read `CL In`, RCU plan swap, 256 strips + bus matrix, push capture rings, write `CL Out` & `HW Out` | **0 heap allocations** (`AllocProbe == 0`), 0 mutex locks, 0 syscalls |
| **Disk** | Circular RAM Pre-Roll drain, `PolyWavWriter` / `WavWriter` 4 MiB block writes, `PolyWavReader` playback prefetch | Non-RT; communicates with Audio strictly via lock-free SPSC `SampleRing`s |
| **Mirror** (`PolyMirror`) | Drains copied 4 MiB encoded blocks onto secondary backup drive | Never blocks Disk or Audio; marks mirror degraded if secondary storage stalls |
| **UI** | 60 FPS Vector UI rendering & hit-test interaction | Mutates atomic DSP parameters and publishes RCU `RoutingPlan`s |
| **Node** (`crosslink_node`) | External ULAC-256 AoIP transport (`v1.0.2-ulac`) | Zero-copy IPC via named 16.06 MB SHM slot (`CrossLink_DAW_Direct`) |

## 5. RF64 Poly-WAV Black-Box Recorder, RAM Pre-Roll & Dual-Drive Mirror

To eliminate NTFS/APFS metadata storms caused by writing 256 separate mono files on single system SSDs, `RecFormat::PolyWav` (the `4.1` default) writes a single interleaved **RF64 / BW64** container (`blackbox_YYYYMMDD_HHMMSS.wav`):

1. **Header & Page Alignment**: `RF64` + 64-bit `ds64` + `WAVE_FORMAT_EXTENSIBLE` (24/32-bit PCM) + BWF v1 `bext` (`time_reference` = exact session sample of frame 0) + `trkm` channel-map chunk (`1..256` track IDs plus `0x8001..0x8004` for `PGM L/R` and `Clean L/R`) + `JUNK` padding aligning `data` payload start to **4096 bytes**.
2. **4 MiB Sequential Block I/O + Preallocation**: Sample blocks (`4 MiB`) are written sequentially while extending file allocation in `256 MiB` runs (`F_PREALLOCATE` / `FileAllocationInfo`), turning 256-channel 48 kHz 24-bit capture (`36.86 MB/s`) into ~9 sequential I/O operations per second.
3. **Circular RAM Pre-Roll (`0..60 s`, capped at `~553 MB`)**: Armed tracks (and optional `PGM`/`Clean` stems) continuously stream into a circular 24-bit RAM buffer while Stopped. Punching `Record` flushes the newest pre-roll window ahead of `rec_start_mark_` and splices seamlessly into live capture with **0-sample phase discontinuity (`max_err == 0`)**.
4. **Dual-Drive `PolyMirror`**: Optional `--mirror-dir` streams identical 4 MiB encoded blocks to an independent background writer thread for redundant backup media.

## 6. CrossLink Direct Slot & `timeline_lock` (`v1.0.2-ulac`)

BroadcastDAW maps `CrossLink_DAW_Direct` directly without virtual OS driver hops:
- Publishes `daw_active_tx_mask[4]` (union during active 5 ms RCU crossfades, narrowed on completion) for instant `ULAC-256` `Silent-Skip` bandwidth savings.
- Launches/operates with `crosslink_node --timeline-lock 1`: across network blackouts (`LINK_GAP`), the receiver pads exact silence matching the missed `sample_seq` span and re-anchors live `L0` audio at **`timeline_shift_samples == 0`**, preserving absolute multi-hour multitrack timecode alignment.

## 7. Native Console UI (7 Views) & Verification Suite

`DawUi` renders 7 views at 60 FPS: **Channels (`8 banks × 32 strips`)**, **256-Channel Overview**, **DCA Spill (`1..16`)**, **Stems (`1..8`)**, **Aux / IEM (`1..16`)**, **Mix-Minus (`N-1 1..8`)**, and **Masters (`PGM / Clean / Cue / Monitor`)**, plus the **ON AIR** safety latch, **VSC** toggle, **Pre-Roll / Mirror** status bar, and **60 Hz Link Pill**.

Automated `ctest` suite (6/6 targets):
1. `test_daw_disk_and_dsp`: BWF/RF64 round-trip, Unity Direct, strip DSP (Gate/EQ/Comp/Limiter/Meters), 64-track Mono-WAV & Poly-WAV record/playback (`rt_alloc == 0`).
2. `test_daw_ui_all_controls_bound`: exercises `ON AIR` safety lock + all **8175** interactive controls across every view/bank/DCA tab (`dead == 0`).
3. `test_broadcast_rcu_and_buses`: 500 hot RCU routing switches on 256 channels (`rt_alloc == 0`, untouched neighbors `max_err == 0`), `ON AIR + PFL/AFL` broadcast isolation, `Mix-Minus 1..8` self-voice suppression `< -120 dBFS`.
4. `test_rf64_preroll_and_vsc`: sparse `> 4 GiB` `RF64/ds64 + trkm` seek/read, seamless `1.5 s Pre-Roll + Live REC` splice (`max_err == 0`), bit-identical `PolyMirror`, and `LIVE <-> VSC` 5 ms crossfade.
5. `test_daw_crosslink_256ch_bitexact`: 256-channel `L0` transfer into `RF64 Poly-WAV` across a `300 ms LINK_GAP` with `--timeline-lock 1` (`timeline_shift_samples == 0`, `max_err == 0` outside gap, `rt_alloc == 0`).
6. `check_license_compliance`: verifies 0 copyleft/SDK markers in sources and 0 non-OS shared libraries in binaries.
