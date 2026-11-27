# Phase 0 Windows 10/11 WASAPI Route Prototype

> **Verification Status:** `pending Windows verification` / `blocked` in current Linux sandbox — requires a Windows 10/11 host with Visual Studio (Desktop development with C++ workload) and active audio endpoints to compile and execute.

## Purpose

Proves the Windows 10/11 native audio signal path before authorizing Phase 5 (whole-computer live processing):

1. **Runtime Period Discovery (`--list`)**: Enumerates active Capture & Render endpoints and queries `IAudioClient3::GetSharedModeEnginePeriod` (`min`, `fundamental`, `default`, `max` frames and ms) plus legacy `IAudioClient::GetDevicePeriod` at runtime.
2. **Bridge Mode (`--mode bridge`)**: Captures from a selected capture endpoint (microphone, line-in, or the capture side of a provisional virtual audio cable such as user-installed VB-CABLE `CABLE Output`), passes audio through the shared C++17 `se_engine_process_block()` DSP callback, and renders to a selected physical output using runtime-queried `IAudioClient3` shared periods (falling back to standard shared mode if unsupported).
3. **Loopback Mode (`--mode loopback`)**: Captures from a selected render endpoint using `AUDCLNT_STREAMFLAGS_LOOPBACK` for metering/recording **only** (structurally opens zero render streams so echo/doubling cannot occur).

This prototype **never changes Windows default audio devices**.

## Build on Windows 10/11 (PowerShell)

```powershell
cd prototypes\phase0\windows_wasapi_route
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

## Required Windows 10/11 Verification Checklist (Phase 5 Gate)

Do **not** mark the provisional virtual-endpoint route verified or release-ready until **all** of the following checks are executed on Windows 10/11 hardware and logged:

1. **Runtime WASAPI Period Query (`--list`):**
   ```powershell
   .\build\Release\wasapi_route_prototype.exe --list
   ```
   Record exact `min`, `fundamental`, `default`, and `max` shared-mode periods reported by both the virtual cable endpoint and physical speakers/headphones.
2. **Mic/Line-In Bridge (`--mode bridge` with headphones):**
   ```powershell
   .\build\Release\wasapi_route_prototype.exe --mode bridge --in-index <MIC_IDX> --out-index <HEADPHONES_IDX> --duration 30
   ```
   Record xrun count, callback timing, API latency estimate, and audible confirmation.
3. **Provisional Virtual-Endpoint Whole-Computer Route (e.g., user-installed VB-CABLE):**
   - Confirm licensing & clean install/uninstall behavior on Windows 10/11 with Secure Boot + HVCI enabled.
   - Route a desktop media player (or Windows default output explicitly) to `CABLE Input`, then run:
     ```powershell
     .\build\Release\wasapi_route_prototype.exe --mode bridge --in-index <CABLE_OUTPUT_IDX> --out-index <PHYSICAL_SPEAKER_IDX> --duration 60
     ```
   - Verify processed audio is heard **once** (no doubling/echo).
   - **Bypass test:** Re-run with `--bypass` and verify unity passthrough.
   - **Device-change test:** Unplug/disable the physical USB/headset device mid-stream and verify clean `[RECOVERED]` stop without hang/crash; replug and restart.
   - **App-crash / forced-kill test:** Kill `wasapi_route_prototype.exe` via Task Manager (`taskkill /F /IM wasapi_route_prototype.exe`) while desktop output is pointed at `CABLE Input`; document the silent-playback failure mode and confirm manual/helper restoration restores normal audio.
   - **Reboot / sleep-resume test:** Reboot Windows with virtual cable installed; confirm Windows playback state on login and verify clean restore to physical speakers.
   - **End-to-end latency measurement:** Measure actual physical/electrical impulse round-trip latency on the selected route (separate from WASAPI API estimate).
4. **Loopback Capture Only (`--mode loopback`):**
   ```powershell
   .\build\Release\wasapi_route_prototype.exe --mode loopback --out-index <PHYSICAL_SPEAKER_IDX> --duration 15
   ```
   Confirm playback levels are metered with zero doubled audio.
