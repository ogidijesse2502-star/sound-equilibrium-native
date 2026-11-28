# Sound Equilibrium — Phases 1–4 Engineering & Verification Report (Rev 3)

**Date:** 2026-11-27  
**Repository:** `/home/user/sound_equilibrium`  
**Overall Status:** **Phases 1–4 are NOT yet end-to-end complete.** Portable C++17 DSP and WAV recording components are verified on Linux `x86_64` with synthetic/test-signal stimuli; Flutter static/unit/web checks and real microphone, output rendering, and selected-output loopback stream wiring remain **`pending`**.  
**Host Tested:** `Linux e2b.local 6.1.189+ #1 SMP PREEMPT_DYNAMIC x86_64 GNU/Linux` (`g++ 14.2.0`, `python3`; **no Flutter/Dart SDK, no CMake, no Windows SDK, no Android NDK**)  
**Reference Files Integrity:** `/home/user/uploads/` and all prior archive files remain 100% untouched.  
**Phase 5 Status:** **DISABLED / STRICTLY GATED** (`se_win_is_phase5_virtual_route_enabled() == 0` in C++ and `PlatformCapabilities.wholeComputerLiveProcessing.supported == false` across all platforms) until Windows 10/11 whole-computer routing, crash/reboot recovery, and device-change checks pass on hardware.

> **Verification Policy:** The status **`verified`** is used **exclusively** for checks that actually executed on the stated target platform with reproducible logs captured below. Unrun checks, uncompiled targets, and unwired platform audio streams are explicitly marked **`pending`**, **`unavailable`**, or **`disabled / gated`**.

---

## 1. Granular Component vs. End-to-End App Feature Status

| Phase / Slice | Scope | Component Status (`native/engine/`) | End-to-End App / Platform Status (`app/` + OS Audio I/O) |
|---|---|---|---|
| **Phase 1a** | Hann-windowed 4096-pt FFT & relative Low/Mid/High dBFS math (`se_fft.hpp`) | **verified (Linux `x86_64` unit test):** synthetic `1 kHz` sine (`996.094 Hz` peak) & silence | **pending** Flutter FFI consumption (`flutter analyze` / `flutter test`) |
| **Phase 1b** | `SystemProfile` model, `AnalyzerSession` local JSON persistence, schema migration & Markdown report export (`app/`) | *N/A (Dart/Flutter domain & storage layer)* | **pending:** authored in `app/lib/` & `app/test/`, but **not verified** until `flutter analyze` and `flutter test` execute |
| **Phase 1c** | Live microphone capture into Room Analyzer | *N/A (platform audio stream)* | **pending:** platform microphone capture streams not yet wired into `se_audio_engine_process_block()` or exercised on real devices |
| **Phase 2a** | 10-band EQ, dual-detector adaptive leveler, stereo-linked compressor, safety limiter, loudness-matched A/B, 30 Hz telemetry (`se_biquad_eq.hpp`, `se_dynamics.hpp`, `se_audio_engine.cpp`) | **verified (Linux `x86_64` unit test + Python `ctypes` ABI v2 + TSan + ASan/UBSan):** synthetic tones, noise, transients, built-in test signal | **pending:** Flutter `dart:ffi` `NativeCallable.listener` integration pending Flutter SDK |
| **Phase 2b** | Live microphone/line input & live physical output rendering | *N/A (platform audio streams)* | **pending:** real WASAPI / Oboe capture & output render streams not yet wired or exercised on hardware |
| **Phase 3a** | 6 factory presets & exact biquad curve evaluation (`se_audio_engine.cpp`) | **verified (Linux `x86_64` unit test):** all 6 presets validated & atomically swapped mid-stream; `Music / Natural` leveler verified OFF by default; EQ gain matches `se_eq_evaluate_curve_db()` within `0.0002 dB` | **pending:** Flutter profile UI, persistence, schema migration tests, and custom editor pending `flutter analyze` & `flutter test` |
| **Phase 4a** | Non-blocking SPSC WAV PCM writer (`16-bit`/`24-bit`, `raw`/`processed`/`paired`) + `.meta.json` sidecar (`se_wav_recorder.hpp`) | **verified (Linux `x86_64` unit test + Python stdlib `wave`/`json` + TSan + ASan/UBSan):** built-in test signal recorded with `dropped=0` | **pending:** Flutter Recording Library UI & sidecar parsing tests pending `flutter test` |
| **Phase 4b** | Live microphone recording & Windows selected-output loopback recording (capture/record only) | *N/A (platform audio streams)* | **pending:** real WASAPI mic & selected-output loopback streams not yet wired or exercised on Windows 10/11 hardware |
| **Web Target** | Flutter Web audio & storage behavior | **unavailable:** `dart:ffi` does not run on Flutter Web | **audio unavailable / storage temporary:** conditional imports (`audio_engine_factory.dart`, `store_factory.dart`) route Web to `WebUnavailableAudioEngine` (all Web audio features marked unavailable) and `MemoryWebStore` (**explicitly labeled temporary/session-only** via `isPersistent = false` & an `AppShell` banner warning data is lost on page reload; IndexedDB planned for Phase 6 Web slice). Web build check is **pending** `flutter analyze` / `flutter build web` |
| **Phase 5** | Windows whole-computer live processing | **disabled / gated** (`se_win_is_phase5_virtual_route_enabled() == 0`) | **disabled / gated** (`PlatformCapabilities.wholeComputerLiveProcessing.supported == false`) until Windows 10/11 route, recovery, and device-change checks pass |

---

## 2. Explicit Leveler Noise-Gate Case (`-48 dBFS` vs. `-50 dBFS`) & Per-Profile Dynamics Policy

### A. Room Noise `-48 dBFS` vs. Configured Gate Floor `-50 dBFS`
In `native/engine/src/se_dynamics.hpp` (`DynamicsChain::step_leveler`):
- The `15 ms` fast RMS activity gate opens when `fast_db >= noise_gate_floor_dbfs` (`-50.0 dBFS` default) with `3.0 dB` closing hysteresis (`close_db = -53.0 dBFS`).
- When **steady `-48.0 dBFS` room noise** is fed with **`noise_gate_floor_dbfs = -50.0 dBFS`**:
  1. **Treated as active?** **YES** (`-48.0 dBFS >= -50.0 dBFS` -> `gate_active == 0`).
  2. **Can / will the leveler boost it?** **YES.** The `300 ms` slow tracker converges to `-48.0 dBFS` and computes `desired_db = (-18.0 - (-48.0)) * balance_strength`, clamped to `+max_boost_db` (`+5.99502 dB` observed under `Balanced` where `max_boost_db = +6.0 dB`).
  3. **Mitigation:** Raising `noise_gate_floor_dbfs` above the room floor (e.g., to `-44.0 dBFS`) keeps the gate closed (`gate_active == 1`, `0.0 dB` boost), and quieter rooms (`-55.0 dBFS` at `-50.0 dBFS` floor) remain gated (`gate_active == 1`, `0.0 dB` boost).

Reproducible Linux `x86_64` log (`test_phase2_leveler_room_noise_vs_gate`):
```text
[PASS] phase2_leveler_room_noise_vs_gate:
  (-48dBFS @ -50dBFS floor => gate_active=0, leveler_gain=5.99502 dB [ACTIVE/BOOSTED]);
  (-48dBFS @ -44dBFS floor => gate_active=1, leveler_gain=0 dB [GATED]);
  (-55dBFS @ -50dBFS floor => gate_active=1, leveler_gain=0 dB [GATED]);
  (Speech/Podcast preset @ -45dBFS floor vs -48dBFS noise => gate_active=1, leveler_gain=0 dB [GATED])
```

### B. Per-Profile Adaptive Leveler & Dynamics Policy (Synchronized in C++ & Flutter)
A single `-18.0 dBFS` relative RMS target should **not** impose identical leveling on every listening use case — especially music with intentional quiet intros/outros and wide macro-dynamics. Each read-only factory profile therefore defines its own explicit dynamics behavior (note: the gate opens whenever `fast_db >= noise_gate_floor_dbfs`, so a given floor suppresses steady noise **below** that threshold; noise **at or above** the floor is treated as active):

| Factory Profile | Leveler Default | Strength / Max Boost / Max Cut | Gate Floor | Compressor | Limiter Ceiling | Rationale |
|---|---|---|---|---|---|---|
| **Balanced** | **ON** | `0.45` / `+6.0` / `12.0 dB` | `-50 dBFS` | `2.0:1 @ -18 dBFS` | `-1.0 dBFS` | Moderate general-purpose leveling; suppresses steady noise below `-50 dBFS`. |
| **Speech / Podcast** | **ON** | `0.60` / `+8.0` / `14.0 dB` | `-45 dBFS` | `3.0:1 @ -20 dBFS` | `-1.0 dBFS` | Lifts quiet voices while suppressing steady room/mic noise **below `-45 dBFS`** (verified on Linux `x86_64` against `-48 dBFS` noise with `0.0 dB` boost; noise at or above `-45 dBFS` still opens the gate). |
| **Music / Natural** | **OFF by default** | `0.00` / `0.0` / `0.0 dB` | `-56 dBFS` | `1.5:1 @ -14 dBFS` | `-1.0 dBFS` | **Preserves musical macro-dynamics & quiet passages**; avoids pulling up intros/room tone toward `-18 dBFS`. Users can manually opt in to `Gentle` leveling live (which enables the leveler and flags unsaved changes for saving as a Custom profile). |
| **Movie / Dialogue** | **ON** | `0.55` / `+7.0` / `16.0 dB` | `-50 dBFS` | `3.2:1 @ -22 dBFS` | `-1.0 dBFS` | Keeps dialogue intelligible while clamping loud sound effects/explosions. |
| **Gaming / Clarity** | **ON** | `0.50` / `+6.0` / `14.0 dB` | `-50 dBFS` | `2.5:1 @ -19 dBFS` | `-1.0 dBFS` | Preserves subtle positional cues/comms while taming harsh peaks. |
| **Night / Low Volume** | **ON (Strong)** | `0.70` / `+9.0` / `18.0 dB` | `-50 dBFS` | `4.0:1 @ -24 dBFS` | `-2.0 dBFS` | Strongest dynamic containment for quiet late-night listening. |

---

## 3. Limiter Invariant Status (Combined DSP Test vs. Pending Full Invariant)

1. **Combined C++17 DSP Unit Test (`verified` on Linux `x86_64` — sample-peak only):**
   - `test_phase2_combined_eq_comp_limiter_ac_chain()` runs 10-band EQ (`+12 dB` @ `1 kHz` & `4 kHz`) + Adaptive Leveler + Stereo-Linked Compressor (`-18 dBFS, 4:1`) + Post-Gain Safety Limiter (`-1.0 dBFS`) + clamped output trim simultaneously on stereo AC multi-tone + step transients:
     ```text
     [PASS] phase2_combined_eq_comp_limiter_ac_chain:
       post_eq_over_zero=1, worst_comp_gr=-17.0303 dB, worst_lim_gr=-8.67886 dB,
       max_out_abs=0.891251 (ceiling=0.891251), stereo 2:1 ratio preserved
     ```
2. **Full End-to-End Limiter Invariant (`pending`):**
   - Marked **`pending`** because the current limiter enforces a **sample-peak** ceiling (not oversampled inter-sample true-peak / ISP) and has not yet been tested end-to-end across real OS capture/render float↔PCM conversion, WASAPI/Oboe resamplers, and target hardware.

---

## 4. Target-Specific Atomic Lock-Free Verification Matrix

All RT-path atomics are restricted to `std::atomic<uint8_t>`, `std::atomic<uint32_t>`, and `std::atomic<float>` with compile-time `static_assert(std::atomic<T>::is_always_lock_free)`:

| Target Architecture / Toolchain | Compile-Time `is_always_lock_free` Status | Evidence |
|---|---|---|
| **Linux `x86_64` (`g++ 14.2.0`, `-std=c++17`)** | **verified** | Compiled cleanly with `-Wall -Wextra -Werror` (release, TSan, ASan/UBSan). |
| **Windows `x64` (MSVC / VS 2022)** | **pending** | Not compiled (no MSVC / Windows SDK in container). |
| **Windows `ARM64` (MSVC)** | **pending** | Not compiled. |
| **Android `arm64-v8a` (NDK Clang)** | **pending** | Not compiled (no Android NDK). |
| **Android `armeabi-v7a` (NDK Clang, 32-bit)** | **pending** | Not compiled (no Android NDK). |
| **macOS `arm64` / `x86_64` (Apple Clang)** | **pending** | Not compiled. |

---

## 5. Flutter Web Conditional Architecture & Temporary Storage Notice

- **Audio (`dart:ffi` boundary):** `app/lib/infrastructure/audio/audio_engine_factory.dart` conditionally selects `NativeFfiAudioEngine` (`if (dart.library.ffi)`) vs `WebUnavailableAudioEngine` on Web. `PlatformCapabilities.forPlatformName('Web')` marks **all Web audio features unavailable** (`supported: false`) until a browser Web Audio / AudioWorklet backend is implemented (Phase 6 Web slice).
- **Storage (explicitly temporary on Web):** `app/lib/infrastructure/storage/store_factory.dart` conditionally selects `LocalJsonStore` (`if (dart.library.io)`) vs `MemoryWebStore` on Web. Because `MemoryWebStore` loses saved custom profiles and Room Analyzer sessions on page reload, `AppStore.isPersistent` returns `false` on Web and `AppShell` displays an explicit top banner warning users that Web data is **temporary / session-only** (persistent browser storage via W3C IndexedDB is planned for the Phase 6 Web slice).
- **Verification Status:** **`pending`** (`flutter analyze`, `flutter test`, and `flutter build web` have not yet executed).

---

## 6. Complete Verification Log & Status Table

| Check ID | Scope & Target Platform | Command | Status | Evidence / Reason |
|---|---|---|---|---|
| `V-01` | C++17 Native Engine Unit Suite (Linux `x86_64`) | `cd native/engine && make clean && make test` | **verified** | Exit `0`, zero warnings. All 7 C++ tests passed (`phase1_room_analyzer_fft`, `phase2_eq_matches_curve`, `phase2_dynamics_and_ab`, `phase2_leveler_room_noise_vs_gate`, `phase2_combined_eq_comp_limiter_ac_chain`, `phase3_factory_profiles` [incl. `Music / Natural` leveler OFF], `phase4_recording_and_concurrency`). |
| `V-02` | C ABI v2 Python `ctypes` + stdlib `wave`/`json` FFI (Linux `x86_64`) | `python3 tests/test_ffi_phases_1_to_4.py` | **verified** | Exit `0`. `callbacks=14`, paired 16-bit 48 kHz stereo WAV decoded via stdlib `wave`, distinct raw/processed PCM, `.meta.json` validated via `json.load`. |
| `V-03` | ThreadSanitizer Concurrent Stress (Linux `x86_64`) | `cd native/engine && make tsan` | **verified** | Exit `0`, zero data races across RT audio, telemetry, WAV disk writer, and UI threads. |
| `V-04` | AddressSanitizer + UBSan (Linux `x86_64`) | `cd native/engine && make asan` | **verified** | Exit `0`, zero leaks, zero buffer overflows, zero UB. |
| `V-05` | Flutter `SystemProfile`, session storage, Markdown export, profile CRUD, Web temporary-storage notice & static analysis (`app/`) | `cd app && flutter pub get && flutter analyze && flutter test` | **pending** | Flutter/Dart SDK unavailable in sandbox. |
| `V-06` | Flutter Web Conditional Compile Check | `cd app && flutter build web` | **pending** | Flutter SDK unavailable in sandbox. |
| `V-07` | Windows WASAPI Adapter Build (`native/platform/windows/`) | `cmake -S native/platform/windows -B build-win ...` | **pending** | MSVC & Windows SDK unavailable in sandbox. |
| `V-08` | Live Microphone Input, Output Rendering & Selected-Output Loopback | Real Windows 10/11 (and Android) audio hardware | **pending** | Platform audio streams not yet wired into `se_audio_engine_process_block()` or exercised on hardware. |
| `V-09` | Full End-to-End Limiter Invariant (incl. true-peak / platform streams) | Real platform streams + combined EQ/leveler/comp/limiter stress | **pending** | Only synthetic Linux `x86_64` sample-peak unit test has run (`V-01`). |
| `V-10` | Target Atomic `is_always_lock_free` (Windows x64/ARM64, Android arm64/v7a, macOS) | Target toolchain builds | **pending** | Only Linux `x86_64` compiled (`V-01`). |
| `V-11` | Phase 5 Windows Whole-Computer Live Processing | Windows 10/11 hardware virtual-endpoint + recovery & device-change checks | **disabled / gated** | Hard-disabled in C++ and Flutter until Windows 10/11 hardware verification passes. |
