# BroadcastDAW 4.0 (native)

A 256-track broadcast recorder/mixer with a direct zero-copy link to the CrossLink audio transport.
Everything in this repository is our own C/C++ on native OS APIs:

| Area | macOS | Windows |
|---|---|---|
| Audio device (Hybrid clock) | CoreAudio HAL | WASAPI shared (MMCSS "Pro Audio") |
| UI | Cocoa + CoreGraphics + CoreText | Win32 + Direct2D + DirectWrite |
| Folder chooser | NSOpenPanel | IFileOpenDialog |
| CrossLink slot | POSIX shared memory | named file mapping |
| Node launcher | posix_spawn | CreateProcess |

No third-party code: no JUCE, no Qt, no Steinberg VST/ASIO SDK files, no GPL/LGPL/AGPL code, no FetchContent or
vendored libraries. `include/crosslink/` holds the CrossLink shared-memory header from our own CrossLink repository
(synced by `scripts/sync_crosslink_headers.sh`). `scripts/check_license_compliance.sh` (`.ps1` on Windows) enforces this
in ctest, on sources and on the linked binaries.

## Build

```bash
cmake -S . -B build-rel -DCMAKE_BUILD_TYPE=Release -DCROSSLINK_NODE=../CrossLink/build-mac/crosslink_node
cmake --build build-rel
cd build-rel && ctest
```

`-DDAW_ASAN=ON` builds with AddressSanitizer + UndefinedBehaviorSanitizer. On Windows use the MSVC x64 developer prompt
(`/W4 /arch:AVX2`). `DAW_TEST_DIR` moves the tests' scratch recordings to another drive.

## Targets

- `BroadcastDAW` — the application (`--snapshot FILE [SECONDS]` renders the UI to an image for checks).
- `broadcastdaw_cli` — headless engine: play a folder of `track_NNN.wav` to CrossLink Out, record CrossLink In.
- `daw_testwav` — test material generator and bit-exact comparator (`gen`, `compare [--allow-gap-ms]`).
- tests: `test_daw_disk_and_dsp`, `test_daw_ui_all_controls_bound`, `test_daw_crosslink_256ch_bitexact`,
  `check_license_compliance`.

See `docs/daw_crosslink_architecture.md` for the design and `docs/daw_crosslink_integration_report.md` for measurements.
