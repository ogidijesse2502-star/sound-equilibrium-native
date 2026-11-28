# Sound Equilibrium — Phases 1–4 Verification & RT-Path Audit Report (Rev 6)

**Date:** 2026-11-27  
**Repository:** `/home/user/sound_equilibrium`  
**Overall Status:** **NOT end-to-end verified.** Only checks supported by this Linux `x86_64` host ran and passed (portable C++17 DSP/FFT/recording/stream-bridge/drift-control unit tests, zero-allocation RT probe, Python `ctypes` FFI, ThreadSanitizer, ASan/UBSan, Phase 0 boundary suite, and static RT/Web-isolation audits). Windows MSVC DLL compilation, Flutter SDK checks, and physical Windows 10/11 audio device verification (live mic monitoring, 30-minute two-device clock-drift soak, unplug/reconnect, and loopback capture-only hardware validation) remain **`pending`**.  
**Reference Files Integrity:** `/home/user/uploads/` (22 directory entries / 20 reference files) remains 100% untouched.  
**Phase 5 Status:** **DISABLED / GATED** (`se_win_is_phase5_virtual_route_enabled() == 0`, `SE_ROUTE_WINDOWS_VIRTUAL_BRIDGE_GATED` returns `SE_ERR_INVALID_STATE`, and `PlatformCapabilities.wholeComputerLiveProcessing.supported == false`).

---

## 1. Environment Check Results

Probed directly on `Linux e2b.local 6.1.189+ #1 SMP PREEMPT_DYNAMIC Mon Nov 2 21:08:28 UTC 2026 x86_64 GNU/Linux`:
- **Available:** `gcc`, `g++` (`Debian 14.2.0-19`, `14.2.0`), `make`, `python3` (`3.13.18`), `git`.
- **Unavailable (`MISSING`):** Windows 10/11 host, `cl` / MSVC / Windows SDK, `cmake`, `ninja`, `clang` / `clang++`, `x86_64-w64-mingw32-g++`, `wine`, `flutter`, `dart`, `aplay`, `arecord`, `pw-cli`, `pactl`, and physical audio devices (`/dev/snd: No such file or directory`).

> **Strict Honesty Rule:** No Windows build, Flutter check, or hardware audio test is claimed as passed. Synthetic Linux tests validate portable C++17 algorithms and lock-free concurrency only — never Windows WASAPI hardware clocks or real devices.

---

## 2. Defects Found & Fixed During This Verification & RT-Path Audit

| # | Location | Defect Found | Fix Applied |
|---|---|---|---|
| 1 | `native/platform/windows/se_wasapi_adapter.cpp` | `std::vector<float> resamp_buf` was allocated **inside** `render_thread` after `AvSetMmThreadCharacteristicsW(L"Pro Audio")` (heap allocation on MMCSS RT thread). | Pre-allocated `ren_resamp_buf` off-RT before starting `render_thread` (zero heap allocations inside either capture or render RT loops). |
| 2 | `native/platform/windows/se_wasapi_adapter.cpp` | `render_thread` accessed MTA WASAPI COM objects without initializing COM on the thread. | Added `CoInitializeEx(nullptr, COINIT_MULTITHREADED)` before raising MMCSS priority and `CoUninitialize()` after reverting MMCSS (zero COM apartment setup inside RT loop). |
| 3 | `native/platform/windows/se_wasapi_adapter.cpp` & `CMakeLists.txt` | Missing `<initguid.h>` before `<functiondiscoverykeys_devpkey.h>` / `<ksmedia.h>`, missing `uuid` / `propsys` link libraries, and missing `_CRT_SECURE_NO_WARNINGS` for `std::fopen` on MSVC (`LNK2001` / `C4996` risk). | Added `#include <initguid.h>`, linked `uuid` and `propsys`, defined `_CRT_SECURE_NO_WARNINGS`, enabled `/W4`, and added `se_native_tests` CMake executable target. |
| 4 | `native/platform/windows/se_wasapi_adapter.cpp` | Capture drain `while (packet_frames > 0u)` lacked an explicit per-wake packet cap, and packets larger than `kMaxScratchFrames` (or upsampled past `kMaxScratchFrames`) could silently truncate. | Bounded drain to `kMaxPacketsPerWake = 16` (checking `stop_requested` / `device_lost_flag` each iteration) and sliced packets into `<= 1024`-frame sub-chunks so zero frames truncate. |
| 5 | `native/platform/windows/se_wasapi_adapter.cpp` | `DeviceChangeWatcher` stored raw `s->input_id` (empty when using default device), missing removal events for default endpoints. | Resolved actual endpoint IDs via `cap_dev->GetId()` and `ren_dev->GetId()` before registering `IMMNotificationClient`. |
| 6 | `native/platform/windows/se_wasapi_adapter.cpp` | Non-RT `drift_control_thread` passed hardcoded `0.020 s` `dt` (inaccurate under Windows 15.6 ms timer ticks) and updated before render startup priming finished. | Added `render_primed` atomic gate and measured actual `std::chrono::steady_clock` elapsed `dt` per non-RT drift tick. |
| 7 | `native/engine/tests/test_phases_1_to_4.cpp` & `app/lib/**` | `M_PI` is non-standard on MSVC; `DropdownButtonFormField(initialValue:)` breaks on Flutter `< 3.35` and ignores programmatic refresh; `StreamHealthStats` / `RecordingHealth` did not surface ring occupancy, `driftAppliedPpm`, `writeError`, or `partialFilePreserved`. | Replaced `M_PI` with `kPi`, added runtime zero-allocation RT test (`operator new` interposition), replaced `DropdownButtonFormField(initialValue:)` with universal Flutter 3.x `InputDecorator` + `DropdownButton`, and wired drift/ring/write-error fields into `StreamHealthStats`, `RecordingHealth`, `NativeFfiAudioEngine`, and `MeterPanel`. |

---

## 3. Real-Time Path Audit Summary

| RT Invariant | Portable C++17 Engine (`native/engine/src/*`) | Windows WASAPI Adapter (`se_wasapi_adapter.cpp`) |
|---|---|---|
| **No non-stream COM calls in RT** | N/A (portable C++17) | **Source-audited:** Only WASAPI data-plane calls (`GetNextPacketSize`/`GetBuffer`/`ReleaseBuffer`, `GetCurrentPadding`). Zero `CoCreateInstance`, `IMMDeviceEnumerator`, `IPropertyStore`, `GetMixFormat`, or `IAudioClock` in RT loops. |
| **No disk I/O in RT** | **Verified:** `WavRecorder::tap_rt_block()` pushes whole frames into bounded SPSC rings; `signal_interrupted_rt()` executes 2 wait-free atomics only. All `fopen`/`fwrite`/`fseek`/`fclose`/`.meta.json` run exclusively on `worker_thread_`. | **Source-audited:** Capture thread calls only wait-free `se_recorder_signal_interrupted_rt()` on exit/device loss. |
| **No UI calls in RT** | **Verified:** RT publishes to wait-free `TripleBuffer<SeMeterFrame>`; 30 Hz non-RT `telemetry_thread_` invokes Dart `NativeCallable.listener`. | **Source-audited:** Zero UI callbacks in capture/render threads. |
| **No heap allocations in RT** | **Runtime-verified (Linux `x86_64`):** `rt_path_zero_allocations` interposed `operator new` across 64 blocks (EQ+leveler+comp+limiter+FFT+WAV tap+bridge+pull resampler+RT interrupt) -> **0 allocations**. | **Source-audited:** All capture/DSP/render scratch buffers pre-allocated off-RT prior to thread launch. |
| **No blocking locks / unbounded retries in RT** | **Verified:** Zero mutexes/CVs/syscalls in `se_audio_engine_process_block()`; TSan clean across all concurrent tests. | **Source-audited:** Zero mutexes in RT loops; capture drain capped at `kMaxPacketsPerWake = 16`; recovery runs strictly off-RT capped at `<= 3` attempts. |
| **Clock / drift updates strictly non-RT** | **Verified:** `ClockDriftController::update_from_occupancy()` runs off-RT; RT render thread reads wait-free `std::atomic<float>` `effective_ratio()`. | **Source-audited:** Dedicated non-RT `drift_control_thread` samples lock-free `bridge_ring.available_frames()` every ~20 ms using measured `steady_clock` `dt`. |

---

## 4. Exact Commands & Evidence Executed (Linux `x86_64` Only)

### A. Phases 1–4 Native Engine (`make test`, Python FFI, TSan, ASan/UBSan)
```bash
cd /home/user/sound_equilibrium/native/engine
make clean && make test && make tsan && make asan && make clean
```
- **Exit code:** `0` across standard (`-O2 -Wall -Wextra -Werror`), ThreadSanitizer (`-fsanitize=thread`), and ASan/UBSan (`-fsanitize=address,undefined`).
- **All 11 C++ test suites passed:**
  - `phase1_room_analyzer_fft`
  - `phase2_eq_matches_curve`
  - `phase2_dynamics_and_ab`
  - `phase2_leveler_room_noise_vs_gate` (including Speech `-45 dBFS` quiet-speech/room-noise trade-off cases)
  - `phase2_combined_eq_comp_limiter_ac_chain`
  - `stream_bridge_formats_resampler_and_ring`
  - `synthetic_clock_drift` (`+150 ppm` 120s, `-150 ppm` 120s, `44.1->48 kHz -80 ppm` 60s, `±1500 ppm` clamp & xrun reporting, plus 3-thread TSan concurrency) — **synthetic simulation only**
  - `phase3_factory_profiles`
  - `phase4_recording_and_concurrency`
  - `wav_finalization_case_a_device_loss`, `case_b_overflow_slow_writer`, `case_c_disk_failure`
  - `rt_path_zero_allocations`: **0 heap allocations** verified via interposed `operator new` across 64 full RT blocks
- **Python `ctypes` FFI (`python3 tests/test_ffi_phases_1_to_4.py`):** Passed (`callbacks=20`, paired 16-bit WAV decoded via stdlib `wave`, RT-signaled device-loss self-finalization & `.meta.json` verified).

### B. Phase 0 Boundary Prototype (`make test`, Python FFI, TSan, ASan/UBSan)
```bash
cd /home/user/sound_equilibrium/prototypes/phase0/engine_boundary
make clean && make test && make tsan && make asan && make clean
```
- **Exit code:** `0` across standard, Python `ctypes` FFI, TSan, and ASan/UBSan (zero warnings, races, or UB).

### C. Flutter Web `dart:ffi` / `dart:io` Isolation Audit
```bash
grep -rn "dart:ffi\|dart:io" /home/user/sound_equilibrium/app/lib/
```
- Confirmed `import 'dart:ffi'` and `import 'dart:io'` exist **only** in conditional native-only targets (`native_ffi_engine.dart`, `store_factory_io.dart`, `local_json_store.dart`).

---

## 5. Pending Hardware & Toolchain Verification Checklist (NOT YET RUN)

Requires a **Windows 10/11 (x64) host** with **Visual Studio 2022 + Windows SDK**, **Flutter 3.x / Dart 3.3+ SDK**, and **two physically separate audio devices** (e.g., USB microphone + motherboard/HDMI/headset speakers):

1. **Windows WASAPI DLL + Native Tests Build (`pending`):**
   ```powershell
   cmake -S native/platform/windows -B build-win -G "Visual Studio 17 2022" -A x64
   cmake --build build-win --config Release
   .\build-win\Release\se_native_tests.exe
   ```
2. **Flutter Desktop & Web Checks (`pending`):**
   ```powershell
   cd app
   flutter pub get
   flutter analyze
   flutter test
   flutter build windows --release
   flutter build web
   ```
3. **Real Microphone Monitoring & Recording on Two Separate Windows Devices (`pending`):**
   - Verify `se_win_enumerate_devices` lists active endpoints, reports `IAudioClient3` periods, and leaves Windows default devices unchanged.
   - Verify input/output meters, instant unity bypass, loudness-matched A/B, processed playback, and `raw` / `processed` / `paired` WAV recording.
   - Run a **30-minute physical clock-drift soak** across separate capture and playback devices; log `ringFillFrames / ringCapacityFrames`, `driftAppliedPpm`, `queueOverruns`, `queueUnderruns`, and subjective audio artifacts.
   - Physically unplug and reconnect the USB mic/headset mid-stream and mid-recording; verify bounded recovery (`<= 3` attempts), zero deadlock, and writer-thread WAV finalization containing all committed frames with valid headers and `"interruptedReason": "audio_device_disconnected"`.
4. **Loopback Capture-Only Verification (`pending`):**
   - Record a playing physical Windows output using `SE_ROUTE_LOOPBACK_CAPTURE_ONLY` (`AUDCLNT_STREAMFLAGS_LOOPBACK`); verify zero render/replay path, zero echo/doubled playback, and clean behavior across audio and silent desktop intervals.
5. **Phase 5 Gate (`disabled/gated`):**
   - Confirm `se_win_is_phase5_virtual_route_enabled() == 0` and Phase 5 remains disabled until separate Windows virtual-endpoint, crash/reboot recovery, and device-change verification passes.

---

## 6. Current Milestone Status Table

| Feature Area | Status | Evidence or Missing Requirement |
|---|---|---|
| **Room Analyzer** | **partial** | **Verified (Linux `x86_64`):** `se_fft.hpp` 4096-pt Hann FFT & relative dBFS math. **Pending:** `flutter analyze`/`flutter test` for `SystemProfile`/Markdown export and real Windows mic capture. |
| **Live mic processing** | **pending** | Portable DSP/EQ/level-only gate/resampler/zero-alloc RT path & synthetic clock-drift math **verified** on Linux `x86_64`. Windows WASAPI `SE_ROUTE_MIC_MONITOR` authored & RT-audited, **pending Windows MSVC build, Flutter desktop run, and 30-minute two-device hardware soak + unplug/reconnect**. |
| **Physical output** | **pending** | WASAPI `IAudioRenderClient` pull-resampled render path (`StereoPullResampler` + non-RT `ClockDriftController`) authored & RT-audited; **pending Windows MSVC build & speaker/headphone hardware verification**. |
| **Microphone recording** | **partial** | **Verified (Linux `x86_64`):** non-blocking SPSC WAV writer (`raw`/`processed`/`paired`, 16/24-bit), wait-free RT disconnect signal -> worker drain/finalization, slow-writer overflow accounting, disk-failure partial-WAV preservation, and Python FFI `wave`/`json` decoding (standard + TSan + ASan/UBSan). **Pending:** real Windows mic recording & physical USB unplug verification. |
| **Loopback recording** | **pending** | `SE_ROUTE_LOOPBACK_CAPTURE_ONLY` (`AUDCLNT_STREAMFLAGS_LOOPBACK`, structurally zero `IAudioRenderClient` / render path) authored & RT-audited; **pending Windows MSVC build & real-device zero-echo verification**. |
| **Web** | **unavailable** | `dart:ffi` does not run on Flutter Web; conditional imports route Web to `WebUnavailableAudioEngine` and temporary `MemoryWebStore` (with reload-loss banner). `flutter build web` is **pending** Flutter SDK. |
| **Phase 5 (Whole-Computer Processing)** | **disabled/gated** | Strictly disabled in C++ (`se_win_is_phase5_virtual_route_enabled() == 0`, `SE_ROUTE_WINDOWS_VIRTUAL_BRIDGE_GATED` returns `SE_ERR_INVALID_STATE`) and Flutter (`PlatformCapabilities.wholeComputerLiveProcessing.supported == false`). |
