# Sound Equilibrium

Local-first sound analysis, real-time dynamic balancing, and WAV recording application (Windows 10/11 primary target; Android and Web honest capability slices).

## Current Status: Phase 0 — Feasibility & Architecture Gate

This fresh repository currently contains **Phase 0 artifacts only** (no product UI or Phases 1–7 features yet):

- `docs/adr/ADR-0001-phase0-audio-architecture-and-windows-route.md` — Architecture Decision Record: Windows route comparison (Virtual Endpoint vs APO vs Loopback), signal flow, Flutter/native FFI threading model, platform capability matrix, versioned data model, library/driver license audit, latency targets, risk register, and fallback scope.
- `docs/PHASE0_VERIFICATION.md` — Honest verification log separating passed sandbox checks from Windows-hardware-blocked checks.
- `prototypes/phase0/engine_boundary/` — Runnable C++17 audio engine C-ABI prototype (`se_engine.h`, `se_engine.cpp`), lock-free control/meter seqlock, C++ verification harness, Python `ctypes` FFI test, and static `dart:ffi` `NativeCallable.listener` reference binding.
- `prototypes/phase0/windows_wasapi_route/` — Isolated Windows 10/11 WASAPI C++17 prototype (`IAudioClient3` low-latency shared-mode bridge + explicitly separated loopback capture mode) ready to build and verify on Windows 10/11.

## Running Phase 0 Portable Engine Verification (Linux/macOS)

```bash
cd prototypes/phase0/engine_boundary
make test
```

## Running Phase 0 Windows Route Verification (Windows 10/11)

See `prototypes/phase0/windows_wasapi_route/README.md`.
