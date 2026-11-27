# Sound Equilibrium — Phases 1–4 Engineering & Verification Report (Rev 2)

**Date:** 2026-11-27  
**Repository:** `/home/user/sound_equilibrium`  
**Host Tested:** `Linux e2b.local 6.1.189+ #1 SMP PREEMPT_DYNAMIC x86_64 GNU/Linux` (`g++ 14.2.0`, `python3`; **no Flutter/Dart SDK, no CMake, no Windows SDK, no Android NDK**)  
**Reference Files Integrity:** `/home/user/uploads/` and all prior archive files remain 100% untouched.  
**Phase 5 Status:** **DISABLED / STRICTLY GATED** (`se_win_is_phase5_virtual_route_enabled() == 0` in C++ and `PlatformCapabilities.wholeComputerLiveProcessing.supported == false` across all platforms) until Windows 10/11 whole-computer routing, crash/reboot recovery, and device-change checks pass on hardware.

> **Verification Policy:** The status **`verified`** is used **exclusively** for checks that actually executed on the stated target platform with reproducible logs captured below. Unrun checks, uncompiled targets, and unwired platform audio streams are explicitly marked **`pending`**, **`unavailable`**, or **`disabled / gated`**.

---

## 1. Component Implementation vs. End-to-End App Feature Status

A core distinction of Phases 1–4 is separating **implemented portable DSP / WAV recording components** (exercised on Linux `x86_64` with synthetic/test-signal buffers) from **end-to-end app features** (which require Flutter compilation/tests and real OS audio device streams):

| Phase | Capability | Portable C++17 Engine Component (`native/engine/`) | End-to-End App Feature (`app/` + Platform Audio I/O) |
|---|---|---|---|
| **Phase 1** | Room Analyzer FFT, Low/Mid/High relative dBFS, equipment `SystemProfile`, session storage, Markdown export | **verified (Linux `x86_64` unit test):** 4096-pt Hann FFT & relative band calculation on synthetic `1 kHz` sine & silence | **pending:** Flutter UI/storage/tests pending `flutter analyze` & `flutter test`; **live microphone input** pending platform audio stream wiring on real devices |
| **Phase 2** | 10-band EQ, dual-detector adaptive leveler, stereo-linked compressor, safety limiter, loudness-matched A/B, 30 Hz telemetry | **verified (Linux `x86_64` unit test + Python `ctypes` FFI + TSan + ASan/UBSan):** synthetic tones, noise, transients, built-in test signal | **pending:** Flutter `dart:ffi` `NativeCallable.listener` integration pending Flutter SDK; **live microphone capture** and **live output rendering** pending platform audio stream wiring on real devices |
| **Phase 3** | 6 read-only factory profiles, versioned `SoundProfile` v1, 10-band EQ curve matching, atomic live switching, custom profile CRUD | **verified (Linux `x86_64` unit test):** all 6 presets validated & atomically swapped mid-stream; EQ gain matches `se_eq_evaluate_curve_db()` within `0.0002 dB` | **pending:** Flutter profile UI, persistence, schema migration tests, and custom editor pending `flutter analyze` & `flutter test` |
| **Phase 4** | Non-blocking SPSC WAV PCM writer (`16-bit`/`24-bit`, `raw`/`processed`/`paired`) + `.meta.json` sidecar | **verified (Linux `x86_64` unit test + Python stdlib `wave`/`json` + TSan + ASan/UBSan):** built-in test signal recorded with `dropped=0` | **pending:** Flutter Recording Library UI pending Flutter SDK; **live mic recording** and **Windows selected-output loopback recording (capture/record only)** pending platform stream wiring on real devices |
| **Web Target** | Flutter Web audio capture, live DSP, and WAV recording | **unavailable:** `dart:ffi` does not run on Flutter Web | **unavailable (conditionally guarded):** conditional imports (`audio_engine_factory.dart`, `store_factory.dart`) exclude `dart:ffi`/`dart:io` on Web and route to `WebUnavailableAudioEngine` + `MemoryWebStore` (`PlatformCapabilities.forPlatformName('Web')` marks all audio features unsupported). Web compilation itself is **pending** `flutter analyze` / `flutter build web` |
| **Phase 5** | Windows whole-computer live processing | **disabled / gated** (`se_win_is_phase5_virtual_route_enabled() == 0`) | **disabled / gated** (`PlatformCapabilities.wholeComputerLiveProcessing.supported == false`) until Windows 10/11 route, recovery, and device-change checks pass |

---

## 2. Explicit Leveler Noise-Gate Case: `-48 dBFS` Room Noise vs. `-50 dBFS` Gate Floor

### Behavior Analysis
In `native/engine/src/se_dynamics.hpp` (`DynamicsChain::step_leveler`), the dual-detector activity gate uses:
- Fast RMS detector (`15 ms` time constant) compared against `open_db = noise_gate_floor_dbfs` (`-50.0 dBFS` default) with `3.0 dB` closing hysteresis (`close_db = -53.0 dBFS`).
- Slow RMS level tracker (`300 ms` time constant, frozen while gated) referenced to `-18.0 dBFS` relative RMS (never labeled LUFS).

For **steady `-48.0 dBFS` room noise** with **`noise_gate_floor_dbfs = -50.0 dBFS`**:
1. **Is the signal treated as active?** **YES.** Because `-48.0 dBFS >= -50.0 dBFS` (`fast_db >= open_db`), the fast activity gate opens (`gate_active == 0`).
2. **Can / will the leveler boost it?** **YES.** While active, the slow tracker converges to `-48.0 dBFS` and computes `desired_db = (-18.0 - (-48.0)) * balance_strength`, clamped to `+max_boost_db`. Under the `Balanced` preset (`balance_strength = 0.45`, `max_boost_db = +6.0 dB`), the leveler boosts the `-48.0 dBFS` room noise by **`+6.0 dB`** (measured `+5.99502 dB` after 3.0 s settling).
3. **Mitigation & Expected Behavior:** A level-only fixed-threshold gate cannot distinguish steady `-48 dBFS` HVAC/fan noise from quiet speech when the gate floor sits below the ambient noise floor. Raising `noise_gate_floor_dbfs` above the room floor (e.g., to `-44.0 dBFS`) keeps the gate closed (`gate_active == 1`, `0.0 dB` boost), and quieter rooms (`-55.0 dBFS` noise at `-50.0 dBFS` floor) remain gated (`gate_active == 1`, `0.0 dB` boost). Users in noisy environments should raise `Noise-Gate Floor` in the Advanced Dynamics Drawer or reduce `Max Boost`.

### Reproducible Linux `x86_64` Log (`test_phase2_leveler_room_noise_vs_gate`)
```text
[PASS] phase2_leveler_room_noise_vs_gate:
  (-48dBFS @ -50dBFS floor => gate_active=0, leveler_gain=5.99502 dB [ACTIVE/BOOSTED]);
  (-48dBFS @ -44dBFS floor => gate_active=1, leveler_gain=0 dB [GATED]);
  (-55dBFS @ -50dBFS floor => gate_active=1, leveler_gain=0 dB [GATED])
```

---

## 3. Limiter Invariant Status (Combined DSP Test vs. Full System Invariant)

1. **Combined C++17 DSP Unit Test (`verified` on Linux `x86_64` — sample-peak only):**
   - `test_phase2_combined_eq_comp_limiter_ac_chain()` runs **10-band EQ (`+12 dB` @ `1 kHz` & `4 kHz`) + Adaptive Leveler (`strength=0.70, max_boost=+9 dB`) + Stereo-Linked Compressor (`-18 dBFS, 4:1, 6 dB knee`) + Post-Gain Safety Limiter (`-1.0 dBFS`) + attempted `+6 dB` output trim (clamped to `0.0 dB`)** simultaneously on stereo AC multi-tone (`1 kHz + 4 kHz`) bursts with 2:1 L/R balance (`L = 2 * R`) and quiet-to-loud step transients.
   - Reproducible log:
     ```text
     [PASS] phase2_combined_eq_comp_limiter_ac_chain:
       post_eq_over_zero=1, worst_comp_gr=-17.0303 dB, worst_lim_gr=-8.67886 dB,
       max_out_abs=0.891251 (ceiling=0.891251), stereo 2:1 ratio preserved
     ```
2. **Full Limiter Invariant (`pending`):**
   - Marked **`pending`** because:
     1. The current limiter enforces a **sample-peak** ceiling (`|x[n]| <= ceiling_lin`), not an oversampled inter-sample true-peak (ISP) ceiling after DAC reconstruction or OS sample-rate conversion.
     2. End-to-end invariance across real OS capture/render float↔PCM conversion, WASAPI/Oboe resamplers, arbitrary dynamic EQ/compressor automation changes, and real target hardware (Windows, Android) has not yet been tested.

---

## 4. Target-Specific Atomic Lock-Free Verification Matrix

All RT-path atomics in `native/engine/src/` are restricted to `std::atomic<uint8_t>`, `std::atomic<uint32_t>`, and `std::atomic<float>` guarded by `static_assert(std::atomic<T>::is_always_lock_free)` (64-bit counters stay RT-thread-private inside `TripleBuffer<SeMeterFrame>`). Each target remains **`pending`** until compiled on that target toolchain:

| Target Architecture / Toolchain | Compile-Time `is_always_lock_free` Check Status | Evidence |
|---|---|---|
| **Linux `x86_64` (`g++ 14.2.0`, `-std=c++17`)** | **verified** | Compiled cleanly with `-Wall -Wextra -Werror` (standard, TSan, and ASan/UBSan builds). |
| **Windows `x64` (MSVC / VS 2022)** | **pending** | Not compiled in this Linux container (no MSVC / Windows SDK). |
| **Windows `ARM64` (MSVC)** | **pending** | Not compiled. |
| **Android `arm64-v8a` (NDK Clang)** | **pending** | Not compiled (no Android NDK). |
| **Android `armeabi-v7a` (NDK Clang, 32-bit)** | **pending** | Not compiled (no Android NDK). |
| **macOS `arm64` / `x86_64` (Apple Clang)** | **pending** | Not compiled. |

---

## 5. Flutter Web Conditional Architecture (No `dart:ffi` on Web)

Because `dart:ffi` and `dart:io` do not run on Flutter Web:
- `app/lib/infrastructure/audio/audio_engine_factory.dart` conditionally imports `audio_engine_factory_native.dart` (`if (dart.library.ffi)`) vs `audio_engine_factory_stub.dart` (`WebUnavailableAudioEngine`).
- `app/lib/infrastructure/storage/store_factory.dart` conditionally imports `store_factory_io.dart` (`if (dart.library.io)`) vs `store_factory_stub.dart` (`MemoryWebStore`).
- `app/lib/main.dart` contains zero `dart:ffi` or `dart:io` imports.
- `app/lib/domain/models/platform_capabilities.dart` uses `kIsWeb` and `defaultTargetPlatform` and explicitly marks **all Flutter Web audio features unavailable** (`supported: false`) with clear explanatory messages until a future Web Audio / AudioWorklet backend is implemented.
- **Verification status:** **pending** (`flutter analyze`, `flutter test`, and `flutter build web` have not yet been executed because Flutter SDK is not installed in this container).

---

## 6. Complete Verification Log & Status Table

| Check ID | Scope & Target Platform | Command | Status | Evidence / Reason |
|---|---|---|---|---|
| `V-01` | C++17 Native Engine Unit Suite (Linux `x86_64`) | `cd native/engine && make clean && make test` | **verified** | Exit `0`, zero `-Wall -Wextra -Werror` warnings. All 7 C++ tests passed (`phase1_room_analyzer_fft`, `phase2_eq_matches_curve`, `phase2_dynamics_and_ab`, `phase2_leveler_room_noise_vs_gate`, `phase2_combined_eq_comp_limiter_ac_chain`, `phase3_factory_profiles`, `phase4_recording_and_concurrency`). |
| `V-02` | C ABI v2 Python `ctypes` + stdlib `wave`/`json` FFI (Linux `x86_64`) | `python3 tests/test_ffi_phases_1_to_4.py` | **verified** | Exit `0`. `callbacks=14`, paired 16-bit 48 kHz stereo WAV decoded via stdlib `wave`, distinct raw/processed PCM, `.meta.json` validated via `json.load`. |
| `V-03` | ThreadSanitizer Concurrent Stress (Linux `x86_64`) | `cd native/engine && make tsan` | **verified** | Exit `0`, zero data races across RT audio thread, 30 Hz telemetry thread, WAV disk writer thread, and UI parameter/FFT swap threads. |
| `V-04` | AddressSanitizer + UBSan (Linux `x86_64`) | `cd native/engine && make asan` | **verified** | Exit `0`, zero leaks, zero buffer overflows, zero UB. |
| `V-05` | Flutter Static Analysis & Dart Unit Tests (`app/`) | `cd app && flutter pub get && flutter analyze && flutter test` | **pending** | Flutter/Dart SDK unavailable in sandbox. |
| `V-06` | Flutter Web Conditional Compile Check | `cd app && flutter build web` | **pending** | Flutter SDK unavailable in sandbox. |
| `V-07` | Windows WASAPI Adapter Build (`native/platform/windows/`) | `cmake -S native/platform/windows -B build-win ...` | **pending** | MSVC & Windows SDK unavailable in sandbox (`se_wasapi_adapter.cpp` currently implements device enumeration + `IAudioClient3` period probing + gated Phase 5 stub; live stream loops are not yet wired). |
| `V-08` | Live Microphone Input, Output Rendering & Selected-Output Loopback | Real Windows 10/11 (and Android) audio hardware | **pending** | Platform audio capture/render/loopback streams are not yet wired into `se_audio_engine_process_block()` or exercised on real devices. |
| `V-09` | Full End-to-End Limiter Invariant (including true-peak / platform streams) | Real platform streams + combined EQ/leveler/comp/limiter stress | **pending** | Only synthetic Linux `x86_64` sample-peak DSP unit test has run (`V-01`). |
| `V-10` | Target Atomic `is_always_lock_free` (Windows x64/ARM64, Android arm64/v7a, macOS) | Native cross/target builds | **pending** | Only Linux `x86_64` compiled so far (`V-01`). |
| `V-11` | Phase 5 Windows Whole-Computer Live Processing | Windows 10/11 hardware virtual-endpoint + crash/reboot/device-change recovery | **disabled / gated** | Remains hard-disabled until all Windows route, recovery, and device-change checks pass on hardware. |

---

## 7. Files Changed in This Revision

- `native/engine/tests/test_phases_1_to_4.cpp` — Added `test_phase2_leveler_room_noise_vs_gate()` (`-48 dBFS` vs `-50 dBFS` & `-44 dBFS`, `-55 dBFS` vs `-50 dBFS`) and `test_phase2_combined_eq_comp_limiter_ac_chain()` (EQ + leveler + compressor + limiter simultaneously on stereo AC multi-tone + transients).
- `app/lib/domain/models/platform_capabilities.dart` — Separated built-in test-signal DSP component availability from pending live platform audio streams (`roomAnalyzerMic`, `liveMicBalancing`, `liveOutputRendering`, `wavRecordingMic`, `loopbackCaptureOnly`), marked all Flutter Web audio features unavailable, and removed any `dart:io` dependency.
- `app/lib/domain/models/sound_profile.dart` & `app/lib/domain/services/schema_migrator.dart` — Added `eqBandCount`/`currentSchemaVersion` constants and flat legacy JSON key migration.
- `app/lib/infrastructure/audio/{web_unavailable_audio_engine.dart,audio_engine_factory_stub.dart,audio_engine_factory_native.dart,audio_engine_factory.dart}` — Added conditional `dart.library.ffi` factory so Flutter Web never imports `dart:ffi`.
- `app/lib/infrastructure/storage/{app_store.dart,memory_web_store.dart,store_factory_stub.dart,store_factory_io.dart,store_factory.dart,local_json_store.dart}` — Added conditional `dart.library.io` factory so Flutter Web never imports `dart:io`.
- `app/lib/application/{room_analyzer_controller.dart,live_balance_controller.dart,recording_controller.dart}`, `app/lib/presentation/{room_analyzer/room_analyzer_screen.dart,live_balance/live_balance_screen.dart,recordings/recordings_screen.dart}`, `app/lib/main.dart`, and `app/test/room_analyzer_and_recording_test.dart` — Wired conditional factories, fixed cross-file model alignment, disabled unwired/unavailable platform controls with honest reasons, and added Web/pending-stream unit tests.
- `docs/PHASES_1_TO_4_REPORT.md` — Updated with strict verification taxonomy, component vs. end-to-end separation, `-48 dBFS` noise-gate analysis, pending full limiter invariant, and per-target atomic lock-free status table.
