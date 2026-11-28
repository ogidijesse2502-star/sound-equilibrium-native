# Sound Equilibrium (Clean-Start Implementation)

A clean-start, native-engine-backed desktop & mobile audio utility built in `/home/user/sound_equilibrium` with strict separation between:
1. **Room Analyzer (Phase 1):** Uncalibrated relative dBFS Hann-windowed FFT spectrum, equipment/room `SystemProfile`, named listening-position samples, and Markdown export.
2. **Live Dynamic Balancing & 10-Band EQ (Phase 2):** Portable C++17 lock-free DSP core (10-band peaking EQ, dual-detector activity-gated adaptive leveler, stereo-linked soft-knee compressor, post-gain safety limiter, attenuation-only output trim, and loudness-matched Dry/Processed A/B) bridged via `dart:ffi` (`NativeCallable.listener`).
3. **Sound Profiles & Custom 10-Band EQ (Phase 3):** Versioned `SoundProfile` v1 storage + migrations, 6 read-only factory profiles (`Balanced`, `Speech / Podcast`, `Music / Natural`, `Movie / Dialogue`, `Gaming / Clarity`, `Night / Low Volume`), visible 10-band EQ (`31 Hz – 16 kHz`), live atomic apply, unsaved-change tracking, JSON import/export, and one-action "Save current controls as Custom Profile".
4. **Local Lossless WAV Recording (Phase 4):** Non-blocking SPSC ring buffer + background disk writer producing 16-bit or 24-bit PCM `.wav` files (`Raw`, `Processed`, or `Paired`) plus `.meta.json` sidecars and Recording Library.
5. **Windows Whole-Computer Live Processing (Phase 5 — STRICTLY GATED):** Remains disabled/gated in both C++ (`se_win_is_phase5_virtual_route_enabled() == 0`) and Flutter (`PlatformCapabilities.wholeComputerLiveProcessing.supported == false`) until end-to-end Windows 10/11 hardware and recovery verification passes.

## Repository Layout

- `docs/adr/ADR-0001-phase0-audio-architecture-and-windows-route.md` — Architecture Decision Record (Rev 2 + target-specific lock-free atomic & leveler clarifications).
- `docs/PHASE0_VERIFICATION.md` — Phase 0 verification evidence log.
- `docs/PHASES_1_TO_4_REPORT.md` — Complete Phases 1–4 implementation & verification report.
- `native/engine/` — Production portable C++17 DSP, FFT analyzer, WAV recorder, and C ABI v2 shared library (`libse_audio_engine.so` / `se_audio_engine.dll`).
- `native/platform/windows/` — Windows 10/11 WASAPI endpoint enumerator (`IAudioClient3` period discovery + gated Phase 5 stub; pending Windows build/hardware verification).
- `app/` — Clean-start Flutter 3.x / Dart 3.3+ application (`domain`, `infrastructure`, `application`, `presentation`, `test`).
- `prototypes/phase0/` — Retained Phase 0 validation prototypes and benchmarks.

## Building & Verifying the Native C++17 Engine (Linux)

```bash
cd native/engine
make clean && make test && make tsan && make asan
```

## Building & Packaging the Runnable Windows 10/11 App

Prerequisites on your Windows 10/11 (x64) laptop:
- **Flutter SDK 3.32.x** (`stable`, `flutter\bin` in `PATH`)
- **Visual Studio 2022** with the **"Desktop development with C++"** workload and Windows 10/11 SDK

Build and package the self-contained app (automatically builds `sound_equilibrium.exe` and bundles `se_audio_engine.dll`):
```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build_windows_app.ps1
```
Pass `-Launch` to start the packaged app immediately after building:
```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build_windows_app.ps1 -Launch
```
Packaged output:
- Runnable folder: `dist\SoundEquilibrium-windows-x64\sound_equilibrium.exe` (with `se_audio_engine.dll`, `flutter_windows.dll`, and `data\`)
- Portable archive: `dist\SoundEquilibrium-windows-x64.zip`

For iterative development with hot reload:
```powershell
cd app
flutter pub get
flutter run -d windows
```
