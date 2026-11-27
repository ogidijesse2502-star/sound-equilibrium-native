# Phase 0 Verification & Evidence Log

**Date:** 2026-11-27  
**Environment:** `Linux e2b.local 6.1.189+ x86_64 GNU/Linux` (`g++`, `make`, `python3`, `git`)  
**Missing Toolchains in Current Sandbox:** Windows 10/11 OS & WASAPI runtime, Visual Studio / MSVC / Windows SDK / WDK, Flutter / Dart SDK, EV Code Signing Certificate.

---

## Check Execution Matrix

| Check ID | Description | Status | Evidence / Blocker |
|---|---|---|---|
| **P0-01** | Fresh repository initialized without modifying or copying `/home/user/uploads/` | **RUN — PASSED** | `/home/user/sound_equilibrium` initialized with `git init -b main`; `/home/user/uploads/` left completely untouched (read-only reference). |
| **P0-02** | Compile portable C++17 audio engine shared library (`libse_engine.so`) with strict warnings (`-Wall -Wextra -Werror`) | **RUN — PASSED** | `make test` in `prototypes/phase0/engine_boundary` compiled cleanly with zero warnings/errors. |
| **P0-03** | Verify bit-exact unity bypass (`bypass = 1`) | **RUN — PASSED** | `[PASS] unity_bypass: bit-exact dry passthrough verified` |
| **P0-04** | Verify stereo-linked gain & peak safety ceiling limiter (asymmetric 3:1 L/R transient clamped <= -1.0 dBFS with exact 3:1 ratio preserved) | **RUN — PASSED** | `[PASS] stereo_link_and_limiter_ceiling: L/R ratio preserved & peaks clamped <= -1.0 dBFS` |
| **P0-05** | Verify noise-floor boost gate prevents runaway gain in silence (-70 dBFS input over 2 s) | **RUN — PASSED** | `[PASS] silence_noise_gate: applied_dynamic_gain_db=0 dB (no runaway boost in silence)` |
| **P0-06** | Verify simulated real-time thread (48 kHz / 128-frame = 2,667 µs budget), live parameter updates, and off-RT async telemetry callback delivery | **RUN — PASSED** | `[PASS] simulated_rt_and_telemetry: callbacks=19, frames=24064, cb_last_us=0.595, cb_max_us=21.96, xruns=0` |
| **P0-07** | Verify cross-language C-ABI FFI shared-library boundary + async listener callback (`ctypes` modeling `dart:ffi` `NativeCallable.listener`) | **RUN — PASSED** | `[PASS] FFI ctypes boundary: abi=v1, callbacks=16, final_frames=19328, cb_max_us=15.04` |
| **P0-08** | Compile & run Dart `dart:ffi` `NativeCallable.listener` binding (`se_engine_ffi.dart`) inside Flutter desktop runner | **NOT RUN — BLOCKED** | Flutter/Dart SDK is not installed in this Linux sandbox. Static binding contract written in `prototypes/phase0/engine_boundary/dart_ffi_binding/se_engine_ffi.dart` matching `se_engine.h` v1 struct layout. |
| **P0-09** | Compile Windows 10/11 WASAPI route prototype (`wasapi_route_prototype.cpp`) with MSVC / Windows SDK | **NOT RUN — BLOCKED** | Sandbox runs Linux x86_64; no Windows OS or Windows SDK headers (`audioclient.h`, `mmdeviceapi.h`, `avrt.h`). |
| **P0-10** | Live Windows end-to-end verification: Desktop App → Virtual Playback Endpoint → WASAPI Capture → `se_engine_process_block` → Physical Speakers (including bypass, unplug recovery, and restore-previous-device) | **NOT RUN — BLOCKED** | Requires Windows 10/11 hardware host with an audio output device and user-installed signed Virtual Audio Endpoint (e.g., VB-CABLE). Exact build and test instructions documented in `prototypes/phase0/windows_wasapi_route/README.md`. |
| **P0-11** | Live Windows WASAPI Loopback capture-only verification (`--mode loopback`) | **NOT RUN — BLOCKED** | Requires Windows 10/11 hardware host with active audio playback. |
| **P0-12** | Architecture Decision Record, route comparison, capability matrix, signal flow, data model, license audit, latency budget, risk register, and fallback scope | **RUN — PASSED** | Completed in `docs/adr/ADR-0001-phase0-audio-architecture-and-windows-route.md`. |

---

## Remaining Phase 0 Exit Criteria (Requires Windows 10/11 Host)

Before authorizing **Phase 5 (Windows whole-computer live processing)**, run `prototypes/phase0/windows_wasapi_route` on a Windows 10/11 machine and capture:
1. Successful MSVC Release build output (`cmake --build build --config Release`).
2. Measured `IAudioClient3` period & round-trip latency printout from `--mode bridge`.
3. Confirmation that desktop playback routed to a signed virtual endpoint is processed once, heard once on physical speakers, bypasses cleanly (`--bypass`), recovers cleanly on USB/headset unplug (`AUDCLNT_E_DEVICE_INVALIDATED`), and restores normal playback when switching Windows default output back to physical speakers.

**Fallback Decision:** Phases 1–3 (Flutter Room Analyzer + C++ DSP Core + Profiles) and Phase 4 (Mic/Line + Loopback Recording) can proceed cleanly once the Flutter/Windows toolchain decision is confirmed, while keeping Phase 5 explicitly gated until P0-09..P0-11 pass on live Windows hardware.
