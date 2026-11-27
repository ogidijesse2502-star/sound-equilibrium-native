# Sound Equilibrium — Phases 1–4 Engineering & Verification Report

**Date:** 2026-11-27  
**Repository:** `/home/user/sound_equilibrium`  
**Scope Executed:** ADR-0001 clarifications + Phases 1, 2, 3, and 4 implementation.  
**Phase 5 Status:** **STRICTLY GATED / DISABLED** in native C++ (`se_win_is_phase5_virtual_route_enabled() == 0`), Windows WASAPI adapter, and Flutter capability matrix until Windows 10/11 hardware and recovery checks pass.  
**Reference Files Integrity:** `/home/user/uploads/` remains 100% untouched.

---

## 1. Architecture Clarifications Applied to ADR-0001

Before implementing Phases 1–4, two clarifying subsections were added to `docs/adr/ADR-0001-phase0-audio-architecture-and-windows-route.md`:

1. **Section 3.3.1 — Target-Specific C++17 Atomic Lock-Free Guarantees:**
   - Every RT-path atomic is restricted to 32-bit-or-smaller types (`std::atomic<uint8_t>`, `std::atomic<uint32_t>`, `std::atomic<float>`), enforced at compile time via `static_assert(std::atomic<T>::is_always_lock_free)` across `x86_64` (Windows/Linux), `arm64-v8a` (Android/Windows ARM64), and 32-bit `armeabi-v7a` (Android).
   - 64-bit counters (`frames_processed`, `sequence`, `rec_frames_written`) are mutated exclusively by the RT thread inside `TripleBuffer<SeMeterFrame>` (never shared via `std::atomic<uint64_t>` on the RT path), preventing any 32-bit helper-lock fallback.
2. **Section 6.2 (Item 4) — Bounded Adaptive Leveler, Compressor, Limiter & Loudness-Matched A/B Specification:**
   - Target level: `-18.0 dBFS` relative RMS (explicitly never labeled LUFS).
   - Dual-detector activity gate: `15 ms` fast RMS gate with `3.0 dB` hysteresis around `noise_gate_floor_dbfs` (`[-80, -30]`, default `-50 dBFS`), freezing the `300 ms` slow level tracker during silence/decay tails (`250 ms` hold, `1500 ms` gentle unity decay) so silence and decaying speech tails are never boosted.
   - Balance Strength presets (strictly distinct from 10-band EQ bars):
     - `Gentle`: strength `0.25`, max boost `+4.0 dB`, max cut `8.0 dB`
     - `Balanced`: strength `0.45`, max boost `+6.0 dB`, max cut `12.0 dB`
     - `Strong`: strength `0.70`, max boost `+9.0 dB`, max cut `16.0 dB`
   - Non-negative `max_boost_db` / `max_cut_db` magnitudes; attenuation-only `output_trim_db <= 0.0 dB` after the post-gain safety limiter; ceiling-safe loudness-matched Dry/Processed A/B comparison.

---

## 2. What Changed (Files & Modules Created)

### A. Production Portable C++17 Audio Engine (`native/engine/`, C ABI v2)
- `native/engine/include/se_audio_engine.h` — Stable C ABI v2 covering Phase 1 (FFT spectrum snapshot), Phase 2 (DSP config, meter telemetry, bypass, loudness-matched A/B), Phase 3 (6 factory presets, exact EQ curve evaluator), Phase 4 (non-blocking WAV recorder + `.meta.json` sidecar), and gated Phase 5 enum.
- `native/engine/src/se_triple_buffer.hpp` — Formally race-free O(1) wait-free `TripleBuffer<T>` using `std::atomic<uint8_t>` (`static_assert(is_always_lock_free)`).
- `native/engine/src/se_spsc_ring.hpp` — Bounded lock-free power-of-two `SpscRingBuffer<T, Cap>` using `std::atomic<uint32_t>` (`static_assert(is_always_lock_free)`).
- `native/engine/src/se_fft.hpp` — Phase 1 off-RT Hann-windowed 4096-point radix-2 FFT producing 64 logarithmic bins (`20 Hz – 20 kHz`), relative Low/Mid/High dBFS bands, and peak tonal frequency.
- `native/engine/src/se_biquad_eq.hpp` — Phase 2/3 stereo 10-band RBJ peaking EQ (`31, 62, 125, 250, 500, 1k, 2k, 4k, 8k, 16k Hz`) with smoothed gain updates and exact complex transfer-function evaluation `evaluate_curve_db()`.
- `native/engine/src/se_dynamics.hpp` — Phase 2 dual-detector adaptive leveler + stereo-linked soft-knee compressor + look-free post-gain safety limiter + attenuation-only output trim + ceiling-safe loudness-matched A/B.
- `native/engine/src/se_wav_recorder.hpp` — Phase 4 non-blocking RT enqueue into a 16,384-frame SPSC ring + background writer thread emitting valid 16-bit or 24-bit PCM RIFF/WAVE files (`raw`, `processed`, or `paired`) and `.meta.json` sidecar metadata.
- `native/engine/src/se_audio_engine.cpp` — Complete engine orchestration, 6 factory presets, deterministic built-in test signal generator, 30 Hz telemetry thread, and C ABI v2 exports.
- `native/engine/tests/test_phases_1_to_4.cpp`, `native/engine/tests/test_ffi_phases_1_to_4.py`, `native/engine/Makefile` — Comprehensive native + FFI test suites and build targets (`test`, `tsan`, `asan`).

### B. Windows 10/11 WASAPI Platform Adapter (`native/platform/windows/`)
- `native/platform/windows/CMakeLists.txt` — Builds `se_audio_engine.dll` combining the portable C++17 core and WASAPI adapter.
- `native/platform/windows/se_wasapi_adapter.cpp` — COM/IMMDeviceEnumerator device discovery with runtime `IAudioClient3::GetSharedModeEnginePeriod` probing and explicit Phase 5 gate (`se_win_is_phase5_virtual_route_enabled()` hardcoded to `0`).

### C. Clean-Start Flutter 3.x / Dart 3.3+ Application (`app/`)
- **Manifest & Lints:** `app/pubspec.yaml`, `app/analysis_options.yaml`
- **Domain Models (`app/lib/domain/models/`):**
  - `platform_capabilities.dart` — Honest per-platform capability matrix (Phase 5 gated everywhere; Windows loopback explicitly marked capture/record-only; Android/Web never claim system-wide processing).
  - `audio_device.dart` — Explicit route modes, device kinds, permission states, and connection/silence/error states.
  - `room_analyzer_models.dart` — `SystemProfile`, `SpectrumReading`, `PositionSample`, `AnalyzerSession` (strictly separated from `SoundProfile`).
  - `sound_profile.dart` — Versioned `SoundProfile` v1 with 6 read-only factory profiles matching C++ presets byte-for-byte, 10-band EQ invariants, and `BalanceStrengthPreset`.
  - `live_engine_state.dart` — `AbCompareMode` and `MeterSnapshot`.
  - `recording_models.dart` — `RecordingTrackSelection`, `RecordingSampleFormat`, safe filename builder, and `.meta.json` sidecar parser.
- **Domain Services (`app/lib/domain/services/`):**
  - `schema_migrator.dart` — Forward-compatible schema migrations for `SoundProfile` and `AnalyzerSession`.
  - `report_formatter.dart` — Uncalibrated relative-dBFS Room Analyzer Markdown report exporter.
- **Infrastructure (`app/lib/infrastructure/`):**
  - `storage/local_json_store.dart` — Local-first JSON persistence keeping app data separate from user WAV recording folder.
  - `audio/audio_engine_gateway.dart` & `audio/native_ffi_engine.dart` — Production `dart:ffi` ABI v2 binding using Dart 3.1+ `NativeCallable.listener`.
- **Application Controllers (`app/lib/application/`):**
  - `room_analyzer_controller.dart`, `live_balance_controller.dart`, `recording_controller.dart`.
- **Presentation (`app/lib/presentation/` & `app/lib/main.dart`):**
  - `theme/app_theme.dart`, `shell/app_shell.dart`
  - `room_analyzer/room_analyzer_screen.dart`, `room_analyzer/widgets/spectrum_painter.dart`
  - `live_balance/live_balance_screen.dart`, `live_balance/widgets/{eq_bar_strip.dart,meter_panel.dart,advanced_dynamics_drawer.dart}`
  - `recordings/recordings_screen.dart`
- **Unit Tests (`app/test/`):**
  - `sound_profile_test.dart`, `room_analyzer_and_recording_test.dart`.

---

## 3. Commands & Verification Matrix (Honest Status Taxonomy)

Environment: `Linux e2b.local 6.1.189+ #1 SMP PREEMPT_DYNAMIC x86_64 GNU/Linux`, `g++ (Debian 14.2.0-19) 14.2.0`, `python3`. Flutter/Dart SDK, CMake, and Windows SDK are not installed in this Linux container.

| Check ID | Scope | Command / Method | Status | Evidence / Notes |
|---|---|---|---|---|
| `P14-01` | C++17 Production Engine Build & Unit Suite (Phases 1–4) | `cd native/engine && make clean && make test` (`-std=c++17 -Wall -Wextra -Werror`) | **verified** | Exit `0`, zero compiler warnings. Verified: Phase 1 FFT `996.094 Hz` peak for `1 kHz` sine; Phase 2 EQ measured vs curve within `0.0002 dB` (`+5.77957` vs `+5.77969 dB`, `-5.77981` vs `-5.77969 dB`); compressor GR `-9.00003 dB` on 4:1 ratio; limiter ceiling & 3:1 stereo image preserved; loudness-matched A/B (`-26.53` vs `-26.91 dBFS`); all 6 factory presets applied mid-stream; paired 24-bit WAV (`~24,000` frames, `dropped=0`) + `.meta.json` valid under concurrent 200-swap UI/FFT/meter stress. |
| `P14-02` | C ABI v2 Python `ctypes` + stdlib `wave`/`json` FFI Integration | `python3 tests/test_ffi_phases_1_to_4.py` (invoked by `make test`) | **verified** | Exit `0`. Verified ABI `v2`, 14 async 30 Hz telemetry callbacks, live factory preset apply, paired 16-bit stereo 48 kHz WAV decoding via stdlib `wave` (equal frame counts, distinct raw vs processed PCM), and `.meta.json` validation via `json.load`. |
| `P14-03` | ThreadSanitizer Race Check (Phases 1–4 Concurrent Stress) | `cd native/engine && make tsan` (`-fsanitize=thread -g -O1`) | **verified** | Exit `0`, zero data races across RT audio thread, 30 Hz telemetry thread, WAV disk writer thread, and UI parameter/FFT swap threads. |
| `P14-04` | AddressSanitizer + UBSan Memory & UB Check | `cd native/engine && make asan` (`-fsanitize=address,undefined -g -O1`) | **verified** | Exit `0`, zero leaks, zero buffer overflows, zero undefined behavior (dead-branch `-Werror=array-bounds` resolved via `static_assert(kChunkN < kFftN)`). |
| `P14-05` | Windows WASAPI Adapter (`native/platform/windows/`) | Code review of `CMakeLists.txt` & `se_wasapi_adapter.cpp` | **source-reviewed / pending Windows verification** | Cannot compile or execute COM/WASAPI (`mmdeviceapi.h`, `audioclient.h`) on Linux without Windows SDK/MSVC. |
| `P14-06` | Flutter Static Analysis & Dart Unit Tests (`app/`) | `flutter analyze` & `flutter test` | **blocked / pending Flutter SDK** | `flutter` and `dart` binaries are unavailable in this Linux sandbox; all Dart code and unit tests are authored and source-reviewed, pending execution on a machine with Flutter 3.x / Dart 3.3+ SDK. |
| `P14-07` | Windows 10/11 Hardware Live I/O, Loopback Capture & Recovery | Real Windows 10/11 machine with mic, speakers/headphones | **pending Windows verification** | Must run real-device capture, WASAPI loopback recording, device unplug/sleep recovery, and acoustic latency tests on Windows 10/11 hardware. |

---

## 4. Known Limitations & Remaining Acceptance Criteria Before Phase 5

1. **Flutter / Dart SDK Verification Pending (`P14-06`):** Run `cd app && flutter pub get && flutter analyze && flutter test` in a Flutter 3.x environment and verify widget rendering, live `NativeCallable.listener` FFI telemetry, and local JSON/WAV persistence on Windows/Linux.
2. **Windows WASAPI Build & Device I/O Wiring (`P14-05`, `P14-07`):** Compile `native/platform/windows` with MSVC/Windows SDK, wire real WASAPI mic capture, playback rendering, and selected-output loopback capture streams into `se_audio_engine_process_block()`, and verify xruns, device hot-unplug, and sleep/wake recovery.
3. **Phase 5 Gate Remains Closed:** Whole-computer Windows live processing (`LiveRouteMode.windowsWholeComputerGated` / `se_win_is_phase5_virtual_route_enabled()`) MUST remain disabled until all 7 Phase 0 Windows verification items (licensing, install, crash recovery, device unplug/switch, reboot/sleep restore, immediate bypass, and end-to-end acoustic latency) pass on Windows 10/11 hardware.
