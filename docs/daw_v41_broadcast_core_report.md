# BroadcastDAW v4.1.0 (`v4.1.0-broadcast-core`) & CrossLink `v1.0.2-ulac` — Engineering Verification Report

Date: 2026-12-21  
Nodes: MacBook M1 Pro (macOS ARM64, wired Gigabit Ethernet `<LAN>.142`) and `studio-node` (Windows 11 x64, MSVC 19.44 AVX2, wired Gigabit Ethernet `<LAN>.226`)  
Stack: `ulac256 v1.8.1-eth-certified` (sibling `../ulac256/`, unmodified) · `CrossLink v1.0.2-ulac` · `BroadcastDAW v4.1.0-broadcast-core`

---

## 1. Summary of Architectural & Engineering Changes

### 1.1 Clean `ulac256` Relocation
- Relocated clean `ulac256` (`main` @ `927b5b3`, tag `v1.8.1-eth-certified`) out of `obs-lanvid` into sibling `../ulac256` (`obs-lanvid` working tree is 100% clean).
- Updated `CrossLink/CMakeLists.txt` and `CrossLink/scripts/check_license_compliance.sh` to auto-discover `../ulac256` first, with fallback to `../LanVid/ulac256` and support for explicit `-DULAC256_DIR=...`.

### 1.2 `CrossLink v1.0.2-ulac` — Sample-Accurate `timeline_lock`
- Added `timeline_lock` (`--timeline-lock 0|1`) to `CrossLinkEngine` (`src/engine/cl_engine.{hpp,cpp}` and `src/app/node_main.cpp`).
- Anchors RX ring write positions to incoming `sample_seq` relative to consumer `read_pos` (`tl_off` sampled strictly during healthy complete frames `!S.prev_incomplete`). Across any network blackout (`LINK_GAP`) up to 60 s, exact missing samples are zero-padded so returning `LIVE L0 BIT-EXACT` audio lands at **`timeline_shift_samples == 0`**.
- Added `LOOP_TIMELINE_LOCK` (Case F in `tests/test_engine_loopback.cpp`): 256-channel `L0` + `RAID-6` + `300 ms` TX blackout -> verified `timeline_shift_samples = 0..0`, `max_err = 0`, `post_underruns = 0`.

### 1.3 `BroadcastDAW v4.1.0` — Broadcast Console Core & RF64 Black-Box Recorder
1. **Broadcast Bus Matrix**:
   - `PGM L/R` (9-partition deterministic fixed-order sum: unbound + guest `1..8`), `Clean Feed / M&E L/R`, `8 × Mix-Minus (N-1)` (partition `k` omitted with exact `0.0f` self-contribution, `-240.0 dBFS < -120 dBFS`), `Cue L/R` (`PFL` pre-fader / `AFL` post-fader post-pan), `8 × Stereo Stems`, `16 × Aux / IEM` (`Pre` / `Post`), and `16 × DCA` groups + **DCA Spill** UI view.
2. **Lock-Free RCU `RoutingPlan` with Latest-Wins Mailbox**:
   - Added atomic **latest-wins mailbox** coalescing (`pending_.exchange(-1)` reclaiming un-adopted slots in the 8-slot RCU pool) so arbitrarily rapid bursts of UI edits never exhaust `kPlanSlots = 8`.
   - Cold edits (engine stopped or `rt_blocks_ == 0`) adopt immediately with zero crossfade, preserving sample-0 `Unity Direct` bit transparency; hot edits during active streaming switch on a block boundary with a **5 ms raised-cosine crossfade** (`240` samples @ 48 kHz) restricted strictly to modified lines while untouched neighbors remain bit-exact (`max_err == 0`).
3. **DSP, Disk Ring & Transport Determinism Fixes**:
   - Widened `ChannelStrip` (`trim_g_`, `fader_g_`) and bus `gain_ramp` target-snap threshold from `1e-5f` to `5e-5f * target + 1e-8f` (`> 2^-24 / smooth_a` at 48 & 96 kHz), eliminating IEEE-754 single-precision ULP stall at `1.0000143f` after gain excursion and guaranteeing deterministic return to `Unity Direct` integer bypass.
   - Added atomic `locate_pending_` latch in `Engine::locate()` / `disk_main()` so immediate `locate(s)` followed by `play()` or `record()` never loses the locate target.
   - Expanded per-track lock-free SPSC disk rings to `131,072` playback frames (`2.73 s` @ 48 kHz) and `262,144` capture frames (`5.46 s` @ 48 kHz), and upgraded `daw_testwav` + `test_daw_crosslink_256ch_bitexact` to 64-bit safe single-file `RF64 Poly-WAV` generation and comparison.
4. **RF64 Poly-WAV Black-Box, RAM Pre-Roll & Dual-Drive `PolyMirror`**:
   - Single interleaved `RF64 / ds64` file (`blackbox_YYYYMMDD_HHMMSS.wav`) with `bext` `time_reference`, `trkm` channel map (`1..256` + `0x8001..0x8004` `PGM/Clean`), `4096`-byte aligned `data` start, `4 MiB` sequential writes, and `256 MiB` file preallocation (`F_PREALLOCATE` / `FileAllocationInfo`).
   - Circular 24-bit RAM Pre-Roll (`0..60 s`, up to `~553 MB`) seamlessly prepended on `Record` punch with `0`-sample phase jump, plus non-blocking secondary `PolyMirror` thread (`--mirror-dir`).
5. **7-View Vector UI & `ON AIR` Broadcast Guard**:
   - `ON AIR` locks out destructive `Solo-In-Place` bus muting (Solo/PFL/AFL feed `Cue` exclusively) and refuses `VSC`, `1-Click` re-patching, `reset_tracks()`, and `power_off()`.
   - Full hit-test audit (`test_daw_ui_all_controls_bound`) exercises **8175** controls (`8788` presses) across all 7 views, 8 banks × 32 strips, and 16 DCA Spill tabs: **`dead == 0`**.

---

## 2. Cross-Platform Build & CTest Verification (macOS ARM64 + Windows MSVC AVX2)

### 2.1 `CrossLink v1.0.2-ulac` (`16/16` CTests Across All 3 Configurations)

| Target / Metric | macOS ARM64 Release (`-O3`) | macOS ARM64 ASan + UBSan | Windows MSVC 19.44 AVX2 (`/W4`) |
|---|---|---|---|
| Compiler Warnings / Errors | `0 / 0` | `0 / 0` | `0 / 0` |
| `ulac_no_fp_check` (`0` FP in `libulac256`) | PASS (`2.13 s`) | PASS (`10.69 s`) | PASS (`0.84 s`, `dumpbin /disasm`) |
| `test_bit_identity` (`10/10` SHA-256) | PASS (`0.19 s`) | PASS (`0.34 s`) | PASS (`0.01 s`) |
| `test_engine_loopback` (`LOOP_TIMELINE_LOCK`) | PASS (`49.00 s`, `shift=0..0`) | PASS (`49.24 s`, `shift=0..0`) | PASS (`48.96 s`, `shift=0..0`) |
| `test_clock_sync_0ppm` | PASS (`68.28 s`) | PASS (`68.34 s`) | PASS (`68.08 s`) |
| Virtual Driver (`HAL` macOS / `ASIO` Windows) | PASS (`8.89 s` + `8.65 s`) | PASS (`9.35 s` + `9.12 s`) | PASS (`10.83 s` + `10.91 s`) |
| `test_ui_all_controls_bound` | PASS (`3.14 s`, `dead=0`) | PASS (`4.60 s`, `dead=0`) | PASS (`2.64 s`, `dead=0`) |
| `test_daw_direct_slot` | PASS (`16.61 s`) | PASS (`16.34 s`) | PASS (`16.04 s`) |
| `check_license_compliance` | PASS (`0.39 s`) | PASS (`0.37 s`) | PASS (`0.58 s`) |
| **Total (`16/16` targets)** | **16/16 PASS (`169.55 s`)** | **16/16 PASS (`216.59 s`, `0` errors)** | **16/16 PASS (`169.71 s`)** |

### 2.2 `BroadcastDAW v4.1.0` (`6/6` CTests Across All 3 Configurations)

| Test Target | macOS ARM64 Release | macOS ARM64 ASan + UBSan | Windows MSVC 19.44 AVX2 | Key Verified Metrics |
|---|---|---|---|---|
| `test_daw_disk_and_dsp` | PASS (`6.59 s`) | PASS (`7.62 s`) | PASS (`6.81 s`) | 24/32-bit BWF+RF64, Unity Direct, DSP strip, 64-ch Mono & Poly-WAV rec/play bit-exact, `rt_alloc=0` |
| `test_daw_ui_all_controls_bound` | PASS (`28.32 s`) | PASS (`35.72 s`) | PASS (`45.19 s`) | `8175` controls (`8788` presses), `dead=0`, `skipped=0`, `onair_lock=1`, `394,207` draw ops |
| `test_broadcast_rcu_and_buses` | PASS (`0.34 s`) | PASS (`0.53 s`) | PASS (`0.26 s`) | `500` hot RCU switches (`seq=1503`, `rt_alloc=0`), 128 neighbors `max_err=0`, `N-1` self-leak `-240.0 dBFS` (`< -120 dBFS`) |
| `test_rf64_preroll_and_vsc` | PASS (`1.57 s`) | PASS (`1.85 s`) | PASS (`1.47 s`) | `4.52 GB` (`4,522,180,608 B`) `RF64/ds64 + trkm` `max_err=0`; `1.5 s` Pre-Roll + Live splice `max_err=0` (`0` phase jump); 20-ch `PolyMirror` `dropped=0, max_err=0`; `LIVE <-> VSC` `max_err=0, rt_alloc=0` |
| `test_daw_crosslink_256ch_bitexact` | PASS (`11.75 s`) | PASS (`12.85 s`) | PASS (`10.32 s`) | 256 ch × 8.0 s `L0` into `RF64 Poly-WAV` across `300.33 ms LINK_GAP` (`--timeline-lock 1`): **`timeline_shift_samples=0`**, `94,613,504` samples outside gap `max_err=0`, `rt_alloc=0` |
| `check_license_compliance` | PASS (`0.32 s`) | PASS (`0.29 s`) | PASS (`0.41 s`) | `37` sources scanned, `0` GPL/LGPL/SDK markers, `6` binaries checked (`0` non-OS dependencies) |
| **Total (`6/6` targets)** | **6/6 PASS (`48.83 s`)** | **6/6 PASS (`59.29 s`, `0` errors)** | **6/6 PASS (`64.47 s`, `0` warnings)** | `0` warnings on `-Wall -Wextra -Wpedantic` & `/W4 /permissive-` |

---

## 3. Windows `studio-node` System Drive `C:` 6/6 `RF64 Poly-WAV` Regression

In `BroadcastDAW 4.0`, recording 256 separate mono BWF files simultaneously on the `studio-node` DRAM-less 256 GB system NVMe (`C:`) suffered `2.1–7.6 s` NTFS metadata stalls (`3/6` runs failing). In `BroadcastDAW 4.1`, all 6 consecutive 256-channel `RF64 Poly-WAV` runs were executed directly on `C:` (with only `4.23 GiB` free space remaining on the SSD):

| Run on `C:` (`4.23 GiB` free) | `poly_chunk_max` (4 MiB Write) | `rec_overruns` | `disk_underruns` | `rt_alloc` | `LINK_GAP` (`300.33 ms`) `timeline_shift_samples` | Samples Compared Outside Gap | `max_err` | Result |
|---|---|---|---|---|---|---|---|---|
| **Run 1 / 6** | **`1.13 ms`** | `0` | `0` | `0` | **`0`** | `94,613,504` | `0` | **PASS** |
| **Run 2 / 6** | **`1.20 ms`** | `0` | `0` | `0` | **`0`** | `94,613,504` | `0` | **PASS** |
| **Run 3 / 6** | **`1.18 ms`** | `0` | `0` | `0` | **`0`** | `94,613,504` | `0` | **PASS** |
| **Run 4 / 6** | **`1.25 ms`** | `0` | `0` | `0` | **`0`** | `94,613,504` | `0` | **PASS** |
| **Run 5 / 6** | **`1.28 ms`** | `0` | `0` | `0` | **`0`** | `94,613,504` | `0` | **PASS** |
| **Run 6 / 6** | **`1.33 ms`** | `0` | `0` | `0` | **`0`** | `94,613,504` | `0` | **PASS** |

- **Verdict**: **`6/6 PASS` (`100%`)**, **`0` `rec_overruns`**, **`0` `disk_underruns`**, maximum 4 MiB block write time **`1.13 – 1.33 ms`** (vs. `2,100 – 7,600 ms` with 256 mono files in `4.0` — a **`> 1,500×`** reduction in peak write latency on `C:`).

---

## 4. Live Two-Machine 256-Track `L0` + `300 ms LINK_GAP` Test (`<LAN>.142 <-> <LAN>.226`)

Configuration on both machines:
- `broadcastdaw_cli` (`PureEngine` clock, `48 kHz`, block `256`, slot `CrossLink_DAW_Direct`, `--rec-format poly`, `256` tracks × `12.0 s` 24-bit `RF64 Poly-WAV`).
- `crosslink_node` (`v1.0.2-ulac`, `--ch 256 --rate 48000 --quality L0 --fec raid6 --buffer locked --buffer-ms 12 --asrc bypass --timeline-lock 1 --tx-blackout 8000:300`, UDP `50210` over wired `1000baseT` Ethernet `en11`).

| Wired Direction | Active Wire Rate / RTT | `tl_relocks` / `tl_fallbacks` | Gap Observed | `timeline_shift_samples` (vs. `v1.0.1` D19) | Verified Content Samples Outside Gap | `content_max_err` | `rec_overruns` / `xruns` / `late` / `rt_alloc` | Recorder `chunk_max_ms` |
|---|---|---|---|---|---|---|---|---|
| **`studio-node` (`<LAN>.226`) → MacBook (`<LAN>.142`)** | `338.7 Mbps` / `742–782 us` | `1 / 0` | `310.7 ms` | **`0 samples (0.000 ms)`** *(was `+8`)* | `143,638,016` (`0` errors) | **`0`** | `0 / 0 / 0 / 0` | `6.87 ms` |
| **MacBook (`<LAN>.142`) → `studio-node` (`<LAN>.226`, `C:`)** | `338.8 Mbps` / `829–915 us` | `1 / 0` | `300.3 ms` | **`0 samples (0.000 ms)`** *(was `-8..-9`)* | `143,764,992` (`0` errors) | **`0`** | `0 / 0 / 0 / 0` | **`1.34 ms`** |

Resource telemetry during live 256-channel `L0` streaming & `RF64 Poly-WAV` recording:
- **MacBook M1 Pro**: TX DAW `7.7–14.0%` CPU (`disk_max = 5.9 ms`), TX Node `42.97%` avg CPU (`20.5 MB` RAM); RX DAW `29.5–32.0%` CPU (`chunk_max = 6.87 ms`), RX Node `27.62%` avg CPU (`15.8 MB` RAM).
- **`studio-node` Windows 11**: TX DAW `3.1–9.4%` CPU (`disk_max = 30.0 ms`), TX Node `57.88%` avg CPU (`27.7 MB` RAM); RX DAW `3.1–15.6%` CPU (**`chunk_max = 1.34 ms` on `C:`**, `disk_max = 1.5 ms`), RX Node `12.48%` avg CPU (`22.5 MB` RAM).

---

## 5. License, Privacy & Local Bundle Sovereignty

- **License Compliance**: `0` third-party libraries, `0` copyleft markers, `0` Steinberg/JUCE/Qt SDK headers across both repositories (`otool -L` and `dumpbin /dependents` import exclusively OS system libraries).
- **Privacy Audit**: `0` local user home paths, `0` concrete `192.168.*` LAN addresses, `0` device serials/UDIDs, `0` `Co-Authored-By` trailers across `obs-lanvid`, `CrossLink`, and `BroadcastDAW`.
- **GitHub Isolation**: **`0` pushes performed**. All commits, annotated tags (`v1.0.2-ulac` and `v4.1.0-broadcast-core`), and SHA-256 verified `--all` git bundles are stored strictly locally on MacBook and `studio-node`.
