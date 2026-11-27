# Phase 0 Windows 10/11 WASAPI Route Prototype

> **Verification Status:** `NOT RUN / BLOCKED in Linux sandbox` — requires a Windows 10/11 host with Visual Studio (Desktop development with C++ workload) and active audio endpoints to compile and execute.

## Purpose

Proves the Windows 10/11 native audio signal path before building product UI:

1. **Bridge Mode (`--mode bridge`)**: Captures from a selected capture endpoint (microphone, line-in, or the capture side of a Microsoft-signed Virtual Audio Endpoint such as VB-CABLE `CABLE Output`), passes audio through the shared C++17 `se_engine_process_block()` DSP callback, and renders to a selected physical output via `IAudioClient3` low-latency shared mode (falling back to standard 10 ms shared mode if the hardware driver does not expose low-latency periods).
2. **Loopback Mode (`--mode loopback`)**: Captures from a selected render endpoint using `AUDCLNT_STREAMFLAGS_LOOPBACK` for metering/recording **only** (structurally opens zero render streams so echo/doubling cannot occur).

This prototype **never changes Windows default audio devices**.

## Build on Windows 10/11 (PowerShell)

```powershell
cd prototypes\phase0\windows_wasapi_route
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

## Manual Verification Steps (Phase 0 Exit Gate)

1. **Enumerate endpoints:**
   ```powershell
   .\build\Release\wasapi_route_prototype.exe --list
   ```
2. **Test 1 — Mic/Line-in → DSP → Physical Output (use headphones to avoid acoustic feedback):**
   ```powershell
   .\build\Release\wasapi_route_prototype.exe --mode bridge --in-index <MIC_IDX> --out-index <HEADPHONES_IDX> --duration 15
   ```
   Confirm voice is heard once, meters move, dynamic gain and limiter respond, and latency is printed.
3. **Test 2 — Whole-Computer Virtual Endpoint Route (with user-installed Microsoft-signed Virtual Audio Cable, e.g. VB-CABLE):**
   - Temporarily set a single desktop media app (or Windows Output Device) to `CABLE Input (VB-Audio Virtual Cable)`.
   - Run:
     ```powershell
     .\build\Release\wasapi_route_prototype.exe --mode bridge --in-index <CABLE_OUTPUT_IDX> --out-index <PHYSICAL_SPEAKER_IDX> --duration 30
     ```
   - Confirm desktop audio is processed and heard **once** on physical speakers/headphones.
   - Re-run with `--bypass` to verify clean unity passthrough.
   - Unplug/disable the physical USB/headset endpoint mid-run to confirm clean `[RECOVERED]` shutdown without crash.
   - Switch Windows Output Device back to your original physical speakers to verify normal playback restoration.
4. **Test 3 — Loopback Capture Only:**
   ```powershell
   .\build\Release\wasapi_route_prototype.exe --mode loopback --out-index <PHYSICAL_SPEAKER_IDX> --duration 15
   ```
   Confirm playback levels are metered with zero doubled audio.
