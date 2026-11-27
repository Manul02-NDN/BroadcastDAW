# BroadcastDAW — Real-Time Broadcast Mixing Console & Native CrossLink AoIP

Open-source (AGPLv3) real-time audio mixing and broadcast DAW built with **C++20**, **JUCE 9**, and native **CrossLink Audio SDK (`v1.0.0`)**.

## Phase 1 (Implemented)
- **Real-Time Lock-Free Core (`src/core/`)**: Cache-line-aligned multi-channel planar SPSC ring buffers, ARM64/x86 denormal flush-to-zero guards, `NaN/Inf` sanitizer, -0.5 dBFS broadcast safety ceiling, 60 Hz atomic Peak/RMS/Clip meters, and RT-thread allocation trap for tests.
- **Native CrossLink AoIP Engine (`src/crosslink/`)**:
  - Linked cleanly via `find_package(CrossLinkSDK REQUIRED)` (stable C ABI `cl_*`, zero video dependencies).
  - Strict RT-safe lock-free planar SPSC bridge isolating CoreAudio's RT thread from UDP/Opus/socket I/O.
  - Up to 64×64 phase-coherent AoIP RX/TX, LAN Audio Node Auto-Discovery (UDP `5021`), NIC enumeration, Dual-NIC 1+1 Failover, Wi-Fi 1+1 Staggered Redundancy, live latency (`2..2000 ms`), Adaptive/Fixed jitter, PCM/Opus/ADPCM codecs, and `MasterClock` telemetry.
- **Unified Audio I/O & 1-to-Many Patchbay (`src/audio/io/`)**:
  - macOS CoreAudio support + **CrossLink AoIP-Only Virtual Clock Mode** (run without a physical soundcard).
  - Unified matrix combining Hardware Inputs/Outputs + CrossLink RX/TX + Broadcast Calibration Signal Generator (1 kHz / 440 Hz / Pink / White Noise).
  - JSON I/O Profile Save/Load.
- **Broadcast Mixer Console (`src/audio/mixer/`, `src/ui/`)**:
  - 16 Input Strips (expandable to 32) with Trim, Phase (`Ø`), Butterworth HPF, Subgroup assignments, Pan, Mute, **Broadcast PFL/AFL Solo** (never interrupts Master PGM!), Fader, and Stereo LED meters.
  - 4 Subgroups, 4 Aux Buses, Master Broadcast PGM (with Safety Limiter & Dim), and isolated Control Room / Monitor (Cue) Bus.

## Building on macOS (Apple Silicon / Intel)

1. Sync local CrossLink Audio SDK (if developing CrossLink alongside BroadcastDAW):
   ```bash
   ./scripts/sync_crosslink_sdk.sh /Users/pasha_mac/LanVid/lanvid
   ```

2. Configure, build, and run tests:
   ```bash
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
   cmake --build build --parallel
   ctest --test-dir build --output-on-failure
   ```

3. Launch the Broadcast Console app:
   ```bash
   open build/BroadcastDAW_artefacts/RelWithDebInfo/BroadcastDAW.app
   ```

## License
- **BroadcastDAW** is open-source under **GNU AGPLv3** (matching JUCE 9's open-source license; zero commercial licenses required).
- **CrossLink Audio SDK** is licensed under **MIT**.
