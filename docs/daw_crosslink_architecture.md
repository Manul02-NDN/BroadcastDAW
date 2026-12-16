# BroadcastDAW 4.0 ↔ CrossLink: architecture

## 1. What was removed

The previous BroadcastDAW (3.x) was a JUCE application. Directive 19 removed it completely:

- the JUCE sources, CMake FetchContent of JUCE and its 613 MB build tree;
- the vendored `third_party/CrossLinkSDK` copy (replaced by one header synced from our CrossLink repository);
- the old transports, placeholder tabs and buttons without an action.

Backups of the old tree are a git bundle, a worktree archive and an archive of the old app build. They are on both
machines with SHA-256 checksums.

What remains is ~4.3 k lines of our own code (`src/`), ~0.9 k lines of tests and scripts.

## 2. Layout

```
include/crosslink/       cl_virtual_shm.h + cl_shm_map.hpp (synced from CrossLink v1.0.1-ulac)
src/core/                RT helpers: SPSC SampleRing, clocks, precise_wait_until, RT thread priority, AllocProbe
src/dsp/                 ChannelStrip: trim/fader, phase, pan (−3 dB law), gate, 3-band EQ, compressor, limiter, peak/RMS
src/disk/                WAV/BWF writer+reader (24/32-bit int, bext, RF64 above 4 GiB)
src/io/                  audio_device_{mac,win}: CoreAudio HAL / WASAPI; crosslink_direct: the slot + node launcher
src/engine/              Engine: 256 tracks, routing, transport, disk thread, clock thread, status
src/ui/                  DawUi (platform-neutral controls + drawing on a Canvas); mac/ (Cocoa), win/ (Direct2D)
src/app/                 broadcastdaw_cli, daw_testwav
tests/                   the four ctest tests
scripts/                 check_license_compliance.{sh,ps1}, sync_crosslink_headers.sh
```

## 3. Threads

| Thread | Work | Real-time rules |
|---|---|---|
| Audio (clock thread in Pure mode, device callback in Hybrid) | `Engine::process()`: read CL In, 256 strips, mix, write CL Out and HW out | no allocation, no lock, no syscall except the wait; time-constraint policy (macOS) / MMCSS + TIME_CRITICAL (Windows) |
| Disk | opens/closes files, refills play rings, drains record rings | may block; never touched by audio except through SPSC rings |
| UI | 60 Hz redraw, control clicks | writes parameter atomics and transport requests only |
| Node | `crosslink_node` child process started from the UI/CLI | separate process; talks to the DAW only through the slot |

Parameters are `std::atomic` fields of `StripParams`; the audio thread smooths gains per block and snaps to the target
within a relative 1e-5. Transport requests go UI → disk thread (`req_`) → audio (`run_state_`); the public state becomes
Stopped only after the writers have closed their files.

`AllocProbe` marks the audio thread. The tests replace global `operator new` and count allocations on that thread.
Every test asserts 0.

## 4. Disk path

- Playback: each track has an SPSC ring of 65 536 frames (1.37 s at 48 kHz). The disk thread refills in 8 192-frame chunks.
  It marks a clip finished once the last frame is queued, so the end of a clip is not counted as an underrun.
- Recording: rings of 131 072 frames (2.73 s). The disk thread drains each ring completely on every pass and records the
  worst pass time (`disk_max_ms`) and the remaining headroom.
- Files: one mono BWF per track (`track_NNN.wav`), 24- or 32-bit integer, `bext` chunk, RF64 header when the data
  exceeds 4 GiB. Recording stores the raw source before the channel strip, so a recording is always the input bit for bit.
- 256 open files: `RLIMIT_NOFILE` raised to 8192 (macOS), `_setmaxstdio(4096)` (Windows).

## 5. The CrossLink slot (zero copy)

The DAW maps the CrossLink shared-memory slot named by `--shm-name` (default `CrossLink_DAW_Direct`). The engine node
(`crosslink_node --source virtual` / `--sink virtual`) maps the same slot. Nothing else is in between. There is no OS audio
driver and no extra buffer.

| Header field | Writer | Use |
|---|---|---|
| `rx` ring (engine → DAW) | node RX | CL In 1..256; the DAW reads it at the top of `process()` |
| `tx` ring (DAW → engine) | DAW | CL Out 1..256; written at the end of `process()` |
| `driver_heartbeat`, `driver_io_frames`, clock publish | DAW | the node's RX sink paces itself on the DAW clock |
| telemetry seqlock (`engine_state`, wire Mbps, fill ms, PLL ppm, counters) | node | the Link Pill |
| `telem_flags` (TX / RX / MASK_APPLIED) | node | the DAW reads only rings the node serves, so a TX-only node does not show RX underruns |
| `daw_active_tx_mask[4]` | DAW | the 256-bit set of CL Out channels that have a source. The node skips silent channels (Silent-Skip) |

The mask is recomputed on every routing change (`Engine::update_routing`) and published without a lock.

### Unity Direct

When a strip is at unity (trim 0 dB, fader 0 dB, no phase flip, gate/EQ/comp/limiter off, not muted) and its output is
a CL Out or HW channel (not the stereo Master, where pan applies), the audio thread copies the 24-bit integer sample instead of running the float
strip. CL In → track → CL Out is therefore bit-transparent (proven by `test_daw_crosslink_256ch_bitexact`: max_err 0).

## 6. Clock modes

- **Pure CrossLink Engine Clock**: the DAW's own clock thread runs `process()` every block, waiting with `precise_wait_until`
  (sleep then spin). It publishes its frame clock to the slot, and the node's PLL follows it. No audio device is needed.
- **Hybrid**: the OS device callback (CoreAudio / WASAPI) runs `process()`. The master bus goes to HW 1-2, and the slot is
  served from the same callback.
- **Manual** (tests only): the test calls `process()` directly, faster than real time.

Sample rate 48 or 96 kHz. The block is selected in the UI (32 to 2048, powers of two).

## 7. UI

One window, drawn by `DawUi` through a small Canvas interface (CoreGraphics/CoreText or Direct2D/DirectWrite):

- transport (RTZ, Stop, Play, Record), engine power, Pure/Hybrid clock, 48/96 kHz, block −/+, device selector;
- **Link Pill**, redrawn at 60 Hz: OFFLINE / WAITING FOR STREAM / LIVE L0 BIT-EXACT / FEC HEALING / CONCEALING (PLC) / LINK_GAP,
  then Wire Mbps, Fill ms, PLL ppm, XRUN count;
- CrossLink node start (TX / RX / Duplex, peer field) and the CrossLink Studio button;
- 1-Click Patch: CL In → tracks and tracks → CL Out for 8/16/32/256 channels, HW 1-2, reset;
- 16 banks × 16 strips: input kind and channel (None / HW / CL In 1..256; an imported clip plays when the transport plays), output kind and
  channel (Master / HW / CL Out 1..256 / None),
  arm, mute, solo, phase, gate, EQ, comp, limiter, pan, fader, meters;
- a detail panel for the selected track's DSP values; master −/0/+/mute; folder chooser for import and recording.

Every control has an id. `test_daw_ui_all_controls_bound` presses each through the same click path as the mouse, then
checks that the engine or UI state changed: 5180 controls, dead 0.

## 8. License policy

- Allowed: our own code, OS SDKs (Apple frameworks, Windows SDK), the C++ standard library, the CMake `Threads` package.
- Forbidden: GPL/LGPL/AGPL code, JUCE, Qt, Steinberg VST/ASIO SDK files, third-party binary drivers, FetchContent/ExternalProject.
- Enforced by `check_license_compliance` in ctest:
  - copyleft and SDK markers in sources;
  - forbidden SDK file names;
  - CMake fetch directives;
  - binaries: `otool -L` must show only system libraries, and `dumpbin /dependents` must show only system DLLs and the MSVC runtime.
