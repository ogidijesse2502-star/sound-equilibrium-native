# Sound Equilibrium — Phases 1–4 Verification & Windows Readiness Report (Rev 8)

**Date:** 2026-11-27  
**Repository:** `/home/user/sound_equilibrium`  
**Overall Status:** **NOT end-to-end verified.** A Windows 10/11 host with Visual Studio 2022, Windows SDK, Flutter/Dart SDK, and physical audio devices is **not available** in this Linux `x86_64` sandbox. Linux-supported native engine checks ran and passed (including verified DSP stage ordering `input headroom → EQ → adaptive leveler → compressor → output trim → final limiter`); all Windows MSVC/DLL builds, Flutter SDK checks, and physical audio device tests remain **`pending`**.  
**Windows Verification Harness:** `scripts/verify_windows_phases_1_to_4.ps1` (validates `-RepoRoot` before creating logs/artifacts, checks prerequisites, runs available native/Flutter commands with `0`/`1`/`2` exit-code contract, keeps DLL staging opt-in and gated on all native + Flutter Windows gates passing, never mutates Windows default audio devices, and outputs separate manual hardware checklists).  
**Reference Files Integrity:** `/home/user/uploads/` (22 entries / 20 reference files) remains 100% untouched.  
**Phase 5 Status:** **DISABLED / GATED** in both native code and Flutter capabilities.

---

## 1. Environment Check Results

Probed on `Linux e2b.local 6.1.189+ #1 SMP PREEMPT_DYNAMIC Mon Nov 2 21:08:28 UTC 2026 x86_64 GNU/Linux`:
- **Available:** `gcc`, `g++` (`Debian 14.2.0-19`, `14.2.0`), `make`, `python3` (`3.13.18`), `git`.
- **Unavailable (`MISSING`):** Windows 10/11 host, Visual Studio 2022 / `cl`, Windows SDK, `cmake`, `ninja`, `flutter`, `dart`, `pwsh` / `powershell`, `x86_64-w64-mingw32-g++`, `wine`, and physical audio devices (`/dev/snd: No such file or directory`).

---

## 2. Default-Device Preservation & Phase 5 Gate Confirmation (Source-Audited)

- **Windows Default Audio Devices Preserved (`native/platform/windows/se_wasapi_adapter.cpp`):**
  - `IMMDeviceEnumerator::GetDefaultAudioEndpoint` is called **read-only** only at lines `292` (fallback endpoint open if no explicit device ID is supplied) and `780` (to mark the read-only `is_default` badge during enumeration).
  - `DeviceChangeWatcher::OnDefaultDeviceChanged` (line `210`) returns `S_OK` without switching streams or altering defaults.
  - Zero calls to `IPolicyConfig`, `SetDefaultEndpoint`, or registry default-device mutation exist anywhere in the repository.
  - `scripts/verify_windows_phases_1_to_4.ps1` runs strictly read-only audio queries (`Get-CimInstance Win32_SoundDevice`, `Get-PnpDevice -Class AudioEndpoint -Status OK`) and never changes Windows defaults.
- **Phase 5 Strictly Disabled (`native/` + `app/lib/`):**
  - Native C++ (`native/platform/windows/se_wasapi_adapter.cpp`): `se_win_is_phase5_virtual_route_enabled()` returns `0` (line `919`); `se_win_stream_start()` rejects `SE_ROUTE_WINDOWS_VIRTUAL_BRIDGE_GATED` with `SE_ERR_INVALID_STATE` (lines `857–859`).
  - Flutter (`app/lib/domain/models/platform_capabilities.dart`): `wholeComputerLiveProcessing.supported` is `false` on Windows (line `135`), Web (line `175`), Android (line `214`), and Linux (line `252`).

---

## 3. Runtime Evidence vs. Source-Audit Findings (Strictly Separated)

### A. Runtime Evidence (Executed on Linux `x86_64` — `verified`)
Command executed (`exit 0`, zero compiler warnings, zero TSan races, zero ASan/UBSan findings):
```bash
cd /home/user/sound_equilibrium/native/engine
make clean && make test && make tsan && make asan && make clean
```
- **Portable DSP, FFT, Dynamics & Level-Only Gate:** `phase1_room_analyzer_fft`, `phase2_eq_matches_curve`, `phase2_dynamics_and_ab`, `phase2_leveler_room_noise_vs_gate` (Speech `-45 dBFS` level-only quiet-speech/room-noise trade-off), `phase2_combined_eq_comp_limiter_ac_chain`, `phase2_output_trim_before_final_limiter_order` (verifies `output trim → final limiter` order with limiter strictly last), `phase2_gentle_balanced_strong_audible_difference` (verifies `Gentle < Balanced < Strong` audible gain separation, bounded ceilings, and unity gain in `-75 dBFS` silence), and `phase3_factory_profiles`.
- **Portable Stream Bridge & Synthetic Clock-Drift Math (Simulation ONLY — NOT Windows Hardware):** `stream_bridge_formats_resampler_and_ring`, `synthetic_clock_drift` (`+150 ppm` 120s, `-150 ppm` 120s, `44.1→48 kHz -80 ppm` 60s, `±1500 ppm` clamp & xrun reporting), and `synthetic_clock_drift_3thread_tsan`.
- **RT-Safe WAV Finalization & Python FFI:** `phase4_recording_and_concurrency`, `wav_finalization_case_a_device_loss` (`5,120/5,120` queued frames drained off-RT via wait-free signal), `wav_finalization_case_b_overflow_slow_writer` (`written + dropped = 5,120/5,120`, whole-frame aligned WAV), `wav_finalization_case_c_disk_failure` (recoverable partial WAV preserved, `writeError=true`, `partialFilePreserved=true`), and `python3 tests/test_ffi_phases_1_to_4.py` (`stdlib wave` + `.meta.json` verified).
- **Narrowed RT Allocation Runtime Probe (`rt_path_scalar_new_probe` — non-sanitizer Linux `x86_64` build only):**
  - **What this runtime probe DOES verify:** `0` calls to global throwing scalar `operator new(std::size_t)` on the test thread across 64 blocks of `se_audio_engine_process_block()` (EQ, leveler, compressor, limiter, FFT tap, paired WAV ring tap), `StereoStreamRing::push_interleaved()`, `ClockDriftController::effective_ratio()`, `StereoPullResampler::pull_from_ring()`, and `se_recorder_signal_interrupted_rt()` (including ELF-interposed calls inside `libse_audio_engine.so`).
  - **What this runtime probe does NOT cover:** Direct C allocator calls (`malloc`/`calloc`/`realloc`) in libc/OS libraries, over-aligned / array / `nothrow` `operator new` overloads, sanitizer builds (`test_phases_tsan` / `test_phases_asan`, where the custom hook is disabled), or any Windows-only WASAPI code in `se_wasapi_adapter.cpp`.

### B. Source-Audit Findings Only (NOT Runtime-Verified — Pending Target Build/Hardware)
- **Windows WASAPI RT loops (`native/platform/windows/se_wasapi_adapter.cpp`):** By code inspection, capture/render scratch buffers are pre-allocated before threads launch, only WASAPI data-plane stream calls (`GetNextPacketSize`/`GetBuffer`/`ReleaseBuffer`, `GetCurrentPadding`) appear in RT loops, zero `IAudioClock`/`CoCreateInstance`/`IMMDeviceEnumerator`/disk I/O/UI/mutex calls appear in RT loops, capture draining is bounded (`kMaxPacketsPerWake = 16`), recovery is off-RT (`<= 3` attempts), and `ClockDriftController` runs on non-RT `drift_control_thread`. **Requires Windows MSVC build & hardware execution to verify.**
- **Flutter Web `dart:ffi`/`dart:io` Isolation (`app/lib/`):** Static `grep` confirms `dart:ffi`/`dart:io` imports appear only in native-only conditional files (`native_ffi_engine.dart`, `store_factory_io.dart`, `local_json_store.dart`). **`flutter analyze`, `flutter test`, and `flutter build web` remain `pending` Flutter SDK.**

---

## 4. Windows Verification Script & Remaining Manual Hardware Checks (`pending`)

Run from the repository root on a Windows 10/11 (x64) host with Visual Studio 2022 + Windows SDK + Flutter SDK:
```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\verify_windows_phases_1_to_4.ps1
```
Or, if invoked from `Downloads` (or another directory outside the repository), pass `-RepoRoot <actual repository path>`:
```powershell
powershell -ExecutionPolicy Bypass -File "$env:USERPROFILE\Downloads\verify_windows_phases_1_to_4.ps1" -RepoRoot C:\path\to\sound_equilibrium
```
- **Pre-flight root validation:** Verifies the resolved root contains both `native/platform/windows/CMakeLists.txt` and `app/pubspec.yaml` before creating any logs or running builds (exits `2` with no files created if invalid).
- **Exit-code contract:** `0` = all required automated checks executed and passed (does NOT include manual hardware checks); `1` = an executed automated check or requested DLL staging step failed; `2` = blocked by missing prerequisites, wrong host OS, or invalid repo root.
- **Safe opt-in DLL staging (disabled by default):** Pass `-StageDllForRunner` (with `-ExistingDllAction Refuse|BackupAndOverwrite|Overwrite`, defaulting to `Refuse`). Staging runs only after native build, `se_native_tests.exe`, `flutter analyze`, `flutter test`, and `flutter build windows --release` all pass, and records its status in `summary.md` / `summary.json`.
- **Logging & separate manual hardware checklists:** Captures exact stdout/stderr and exit code for every command in `verification_logs/windows_<timestamp>/` (`summary.md` + `summary.json`), marks missing-prerequisite steps `PENDING`, and separates automated results from three manual physical-device checks (all **`pending`** until executed on physical Windows audio devices):
  1. **Manual Check A (`HW-A`, pending):** 30-minute two-device clock-drift soak (separate physical input & output devices; record enumerated devices, `IAudioClient3` periods, start/15m/30m `ringFillFrames / ringCapacityFrames` relative to the stream's runtime `ring_target_frames` inside the `16,384`-frame ring, steady-state `driftAppliedPpm` against the `±500 ppm` controller clamp, overruns, underruns, bypass/A-B behavior, audible artifacts, and unchanged Windows default devices).
  2. **Manual Check B (`HW-B`, pending):** Microphone unplug/reconnect during active paired WAV recording (verify bounded recovery `<= 3`, zero deadlock, writer-thread WAV finalization containing all committed frames with valid headers and `"interruptedReason": "audio_device_disconnected"`, plus clean reconnect/restart).
  3. **Manual Check C (`HW-C`, pending):** Separate selected-output WASAPI loopback capture-only verification (`AUDCLNT_STREAMFLAGS_LOOPBACK`; verify zero render/replay path, zero echo/doubled playback, clean recording across audio + silent gap, `"routeMode": "loopback_capture_only"`, and unchanged Windows defaults).

---

## 5. Concise Verified / Pending / Gated Status Table

| Feature Area | Status | Basis (Runtime vs. Source Audit / Missing Target) |
|---|---|---|
| **Room Analyzer** | **partial** | **Verified (Linux `x86_64` runtime):** `se_fft.hpp` 4096-pt Hann FFT & relative dBFS math. **Pending:** `flutter analyze`/`flutter test` for `SystemProfile`/Markdown export and Windows physical mic capture. |
| **Live mic processing** | **pending** | **Verified (Linux `x86_64` runtime):** portable DSP/EQ/level-only gate/resampler, synthetic clock-drift math (simulation only), and non-sanitizer scalar `operator new(size_t)` probe (`0` calls). **Source-audited only / Pending Windows:** `se_wasapi_adapter.cpp` MSVC build, Flutter desktop run, 30-min two-device hardware soak (`HW-A`), and unplug/reconnect (`HW-B`). |
| **Physical output** | **pending** | **Source-audited only:** `IAudioRenderClient` + `StereoPullResampler` + non-RT `ClockDriftController`. **Pending:** Windows MSVC build & physical speaker/headphone verification (`HW-A`). |
| **Microphone recording** | **partial** | **Verified (Linux `x86_64` runtime):** non-blocking SPSC WAV writer (`raw`/`processed`/`paired`, 16/24-bit), wait-free RT disconnect -> worker drain/finalization, overflow accounting, disk-failure partial-WAV preservation, Python FFI `wave`/`json`, TSan & ASan/UBSan. **Pending:** Windows mic recording & physical USB unplug (`HW-B`). |
| **Loopback recording** | **pending** | **Source-audited only:** `SE_ROUTE_LOOPBACK_CAPTURE_ONLY` (`AUDCLNT_STREAMFLAGS_LOOPBACK`, structurally zero `IAudioRenderClient`/render path). **Pending:** Windows MSVC build & physical zero-echo verification (`HW-C`). |
| **Web** | **unavailable / pending build** | `dart:ffi` does not run on Flutter Web; conditional imports route Web to `WebUnavailableAudioEngine` + temporary `MemoryWebStore` (**source-audited** via `grep`). `flutter build web` is **pending** Flutter SDK. |
| **Phase 5** | **disabled/gated** | Strictly disabled in C++ (`se_win_is_phase5_virtual_route_enabled() == 0`, `SE_ROUTE_WINDOWS_VIRTUAL_BRIDGE_GATED` -> `SE_ERR_INVALID_STATE`) and Flutter (`wholeComputerLiveProcessing.supported == false`). |
