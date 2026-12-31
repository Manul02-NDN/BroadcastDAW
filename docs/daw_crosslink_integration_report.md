# Directive 19: DAW ↔ CrossLink direct integration, report

Date: 2026-12-16. Machines: Mac (Apple M1 Pro, macOS, wired `<LAN>.142`) and studio-node (Windows 11, MSVC x64, `<LAN>.226`).
CrossLink: v1.0.1-ulac (`crosslink_node`, slot protocol from `include/crosslink/cl_virtual_shm.h`).

## 1. Build

| Build | Errors | Warnings |
|---|---|---|
| macOS ARM64 Release (`-Wall -Wextra -Wpedantic`) | 0 | 0 |
| macOS ARM64 ASan + UBSan | 0 | 0 |
| Windows MSVC x64 Release (`/W4 /permissive- /arch:AVX2`) | 0 | 0 |

## 2. ctest

| Test | macOS Release | macOS ASan+UBSan | Windows MSVC |
|---|---|---|---|
| `test_daw_disk_and_dsp` | PASS 4.6 s | PASS 7.8 s | PASS 4.6 s |
| `test_daw_ui_all_controls_bound` | PASS 14.5 s | PASS 22.3 s | PASS 17.5 s |
| `test_daw_crosslink_256ch_bitexact` | PASS 11.7 s | PASS 26.0 s | PASS 10.2 s (see 2.3) |
| `check_license_compliance` | PASS | PASS | PASS (PowerShell + dumpbin) |

Sanitizer reports: 0. `leaks --atExit` on macOS: 0 leaks.

### 2.1 Disk and DSP (measured values)

- WAV 24/32-bit round trip bit-exact including ±full scale; BWF `bext`; RF64 (ds64) above the size threshold.
- Unity Direct HW In 1 → HW Out 6: 12 800 samples bit-exact.
- Fader −6.02 dB: −12.041 dBFS. Phase: out == −in exactly. Mute: −180 dBFS. Master −6.02 dB: −15.051 dBFS.
- Pan: center L/R −9.031 dBFS (constant power), hard left L −6.021 / R −180 dBFS. Solo of another track: −180 dBFS.
- Gate −40 dB: −50 dBFS in → −128.9 dBFS out; −20 dBFS in → −20.000 dBFS out.
- EQ: low shelf +6 @30 Hz +5.95 dB (@1 kHz −0.01 dB), mid −9 dB @1 kHz −9.00 dB, high shelf +6 @18 kHz +5.91 dB.
- Compressor −20 dB 4:1 on a −9 dBFS sine: −16.19 dBFS, GR −7.17 dB. Limiter −3 dB with +6 dB trim: peak −3.000 dBFS.
- Meters: 0.5 FS sine, peak 0.500, RMS 0.3553.
- Record 64 tracks × 4 s at 24 and at 32 bit: 12 288 000 samples bit-exact each, 0 overruns. Playback of those 64 clips
  through Unity Direct to HW Out 1-64: bit-exact, 0 underruns. All at 4× real time.
- Heap allocations in the audio thread: 0.

### 2.2 UI

- 5180 controls pressed (5723 presses with counterparts) over 16 banks.
- Dead controls: 0. Skipped: 0. Studio opener called once.
- Draw ops per full pass: 103 842.

### 2.3 256-channel bit-exact (in-process, two engines, two loopback nodes)

DAW A plays 256 clips to CL Out 1..256 → node TX → UDP 127.0.0.1:50218 → node RX → DAW B CL In 1..256 → record.

- macOS: 256 × 8.000 s = 98 303 744 samples, errors 0, max_err 0. 0 transfer underruns/overruns, rt_alloc 0.
- Windows, scratch on C: (DRAM-less 256 GB NVMe, 10 GB free): 6 runs → 3 PASS / 3 FAIL.
  - Every failure was a disk stall of 2.1–7.6 s. That is larger than the 2.73 s record ring or the 1.37 s play ring, so it
    showed as `rec_overruns` or `disk_underruns`.
  - The link itself stayed LIVE L0 BIT-EXACT with 0 underruns in every run.
- Windows, scratch on D: (USB SSD): 5 runs → 5/5 PASS. errors 0, max_err 0, disk_max 96–101 ms.

What was fixed for this test:

- recording waits until the recorder has opened its 256 files (up to 4.4 s on C:);
- a clip ends without a false underrun once its last frame is queued;
- `DAW_TEST_DIR` selects the scratch drive.

The remaining failures on C: come from that drive's write latency, not from the DAW or the link.

## 3. Live test, two machines, 256 tracks L0

Setup on each side: `broadcastdaw_cli` (Pure CrossLink Engine Clock, 48 kHz, block 256) on its slot + `crosslink_node`
(`--ch 256 --quality L0 --fec raid6 --buffer locked --buffer-ms 12 --asrc bypass`, port 50210).

- Sender: plays 256 × 12 s test clips (track 256 is a sample-index ramp, the others are deterministic noise).
- Receiver: records 256 tracks for 30 s.
- At 12 s, the TX node blacks out the wire for 300 ms (`--tx-blackout 12000:300`).
- `daw_testwav compare --allow-gap-ms 400` aligns every recorded sample by the ramp. It checks all content outside the gap
  bit by bit and reports the timeline slip after the gap.

| Direction (wired) | Pill timeline (receiver DAW) | Gap seen | Content outside gap | Timeline slip |
|---|---|---|---|---|
| PC → Mac | LIVE L0 BIT-EXACT; LINK_GAP 12.635 s; LIVE 12.907 s | 300.2 ms | 143 764 992 samples, 0 errors | +8 samples (0.167 ms) |
| Mac → PC, run 1 | LIVE; CONCEALING (PLC) 11.195–11.456 s; LINK_GAP 12.683 s; LIVE 12.949 s | 300.5 ms | 143 762 688 samples, **10 240 errors** (40 samples × 256 tracks in the PLC event) | −9 samples |
| Mac → PC, run 2 | LIVE; LINK_GAP 12.677 s; FEC HEALING 12.944 s; LIVE 13.211 s | 300.5 ms | 143 762 688 samples, 0 errors | −9 samples |
| Mac → PC, run 3 | LIVE; LINK_GAP 12.693 s; LIVE 12.960 s | 300.5 ms | 143 762 944 samples, 0 errors | −8 samples |

Notes:

- The Link Pill reacts to the gap within one 50 ms status period and returns to LIVE L0 BIT-EXACT about 270 ms later.
- After the gap, the receiver re-locks with an 8–9-sample (< 0.2 ms) timeline shift. The content is bit-exact on both sides
  of the gap.
- Mac → PC run 1 had one real packet-loss event before the blackout. It was concealed by PLC (`plc` counter, pill
  CONCEALING). That span is not bit-exact, and the comparator reports it as such. Runs 2 and 3 had none.
- An earlier PC → Mac run that went to the Mac's Wi-Fi address had dozens of gaps and PLC events. It is not counted: the
  measurement must use the wired interface.

Resources during the live runs:

| | DAW CPU | DAW RAM | Node CPU (one core) | Node RAM | Xruns / late blocks / rt_alloc |
|---|---|---|---|---|---|
| Mac, sender | 11–12 % | 231 MB | 39–47 % | 20.5 MB | 0 / 0 / 0 |
| Mac, receiver | 28 % | 259 MB | 23 % | 15.7 MB | 0 / 0 / 0 |
| PC, sender | 3 % | 234 MB | 55–58 % | 27.7 MB | 0 / 0 / 0 |
| PC, receiver | 11–17 % | 229–231 MB | 9–12 % | 22.4 MB | 0 / 0 / 0 |

Other counters:

- DAW-side `cl_rx_underruns` of 18–42 happen only during the receiver's start-up priming (before the stream is LIVE). After
  LIVE they stay constant.
- Engine underruns: 0. Device xruns: 0. Recorder overruns: 0 in the counted runs.
- One extra PC receive run lost data to a 4.1 s C: write stall (`rec_overruns`); it is not in the table. A 256-track
  recording on that drive measured 12.7–14.1 ms worst write in two 30 s runs without the network.
- Wire rate during Play: 338.7 Mbps (node and Link Pill agree). With the transport stopped, Silent-Skip drops the silent
  channels and the wire carries 1.38 Mbps of keep-alive.

## 4. License and privacy

- Sources: 0 copyleft markers, 0 SDK identifiers, 0 forbidden SDK files, 0 FetchContent/ExternalProject/third_party.
- Binaries: macOS links only CoreAudio, CoreFoundation, Cocoa, CoreGraphics, CoreText, libc++ and libSystem. Windows imports
  only system DLLs (d2d1, dwrite, ole32, avrt, …) and the MSVC runtime.
- Privacy audit (CrossLink `scripts/privacy_audit.sh` rules + the local private pattern list): 0 hits.

## 5. Not changed

- REAPER: the Mac REAPER process was running before and after every run, with the same PID. No REAPER was running on the PC.
- OBS, obs-lanvid, the ulac256 repository: not touched.
- ASIO Fireface USB: rate and buffer not touched.
- coreaudiod and Audiosrv: not restarted. No driver install. No bcdedit.
- NIC, MTU and firewall: not touched.
- Commits are local; nothing was pushed.
