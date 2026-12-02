# Sound Equilibrium — Antseed Engineering Handover

**Working branch:** `phase5-7`  
**Canonical repository:** `ogidijesse2502-star/sound-equilibrium-native`  
**Baseline:** original Rev 10 history retained; `main` is not the Phase 5 work branch.

## Handover status

This document is an engineering handover draft, not a declaration that Phase 5 is complete. Antseed must not treat any item marked pending or blocked as implemented or validated.

| Area | Status | Evidence / next action |
|---|---|---|
| Original Rev 10 source and Git history | Preserved | Keep original ZIP and bundle; do not rewrite `main`. |
| Phase 1–4 native and Flutter baseline | Pending green Windows CI | Latest pushed commit at draft time: `0295371bbc553b63afa56f02c95b3298424df8ed`; run `46876445619` is in progress. |
| Linux native test suite | Passed locally | `make -C native/engine test`; all native and Python FFI tests passed. |
| Windows native tests | Pending | Previous run exposed a scheduler-sensitive recording-frame threshold; latest fix waits up to 3 seconds for the unchanged `> 10,000` frame requirement. Verify on Windows CI. |
| VB-CABLE driver on PLM | Installed / enumerated | CABLE Input, CABLE Output and CABLE In 16ch report `OK`; no default device change was made. |
| Phase 5 virtual-endpoint WASAPI bridge | Not implemented / still gated | Do not enable until baseline CI is green and Windows-specific code has independent review. |
| Physical routing, bypass, device loss, recovery, device switching and restart tests | Not run | Requires a Windows build and an explicitly consented, reversible audio-routing session on PLM. |
| Oracle independent review | Pending | Review implementation and test artifacts after Phase 5 changes exist. |

## Phase 5 target architecture

The intended PLM route uses the installed VB-CABLE endpoints as a virtual bridge:

1. Windows applications render into **CABLE Input** (VB-CABLE playback endpoint).
2. The corresponding **CABLE Output** recording endpoint is opened as the WASAPI capture source.
3. Sound Equilibrium converts the captured format to stereo float, resamples to the engine rate, processes through `se_audio_engine_process_block`, and sends frames through the bounded lock-free bridge ring.
4. A separate WASAPI render client outputs processed audio to the user-selected physical speakers/headphones.
5. The existing bounded drift controller, endpoint notification watcher, and recovery supervisor are reused where appropriate.

WASAPI loopback capture is not this route: it is capture/recording only and must never be described as whole-computer live processing.

## Consent and safety contract

- Whole-computer routing must require a fresh, explicit user opt-in in the application before the route can start.
- Show the exact virtual capture endpoint and physical output endpoint before activation.
- Never silently change the Windows default playback or recording device.
- The first PLM validation should use a documented manual Windows Sound settings switch to CABLE Input, after recording the original default endpoint. If the user declines, test only the non-invasive endpoint capture/render path.
- Provide a clear stop/bypass control and a recovery path that stops the bridge and tells the user how to restore the previously selected Windows default output. Do not claim automatic restoration unless a supported, tested device-policy implementation is added.
- Bypass must be bit-exact dry pass-through at the engine DSP boundary, not silence and not a second unprocessed render path.
- Never allow simultaneous feedback loops (physical output looped back into the virtual input).
- On crash, device loss, or app exit, close WASAPI clients and leave Windows device policy unchanged by the application.
- Do not change microphone defaults; this route is playback-only.

## Required implementation sequence

1. Get the Phase 1–4 Windows 2022 CI baseline green without relaxing tests.
2. Add a distinct virtual-bridge route mode and a required consent flag to the native ABI; preserve existing mic-monitor and loopback semantics.
3. Require explicit capture and render endpoint IDs. Validate both endpoints are active before starting.
4. Reuse the existing WASAPI capture -> DSP -> lock-free ring -> WASAPI render pipeline, with the virtual cable capture endpoint and selected physical output.
5. Add atomic runtime bypass control and ensure dry pass-through preserves channel/frame alignment.
6. Add application consent/onboarding, endpoint selection, clear routing-state messaging, and recovery/restore instructions.
7. Add automated tests for missing consent, wrong route mode, missing endpoints, start/stop idempotence, bypass state, and failure cleanup.
8. Build the Windows app and native DLL, stage them without overwriting unrelated PLM files, then run controlled physical tests.
9. Record measured latency, underruns/overruns, recovery attempts, endpoint IDs, Windows version, and test outcomes.
10. Oracle performs an independent code and evidence review before Antseed accepts implementation ownership.

## PLM acceptance matrix

| Test | Required evidence | Status |
|---|---|---|
| Baseline build | Green Windows CI and reproducible local Windows build | Pending |
| Virtual endpoint discovery | CABLE Output capture endpoint and CABLE Input playback endpoint identified by stable IDs | Installed endpoints enumerated; adapter discovery test pending |
| Explicit consent | Route refuses to start without consent; UI shows exact endpoints | Pending |
| Live routing | Test tone and ordinary desktop audio reach selected physical output after DSP | Pending |
| Bypass | Toggle processed/dry audio without interruption or gain jump | Pending |
| Device loss | Unplug/disable selected output; bounded recovery and clear state | Pending |
| Recovery | Reconnect endpoint; stream resumes or reports bounded terminal failure | Pending |
| Device switching | Switch physical output while running; no feedback or silent stuck stream | Pending |
| Stop and restoration | Stop closes streams; Windows defaults remain unchanged by app; user can restore previous default | Pending |
| Restart/crash recovery | After app and OS restart, no stuck stream or forced default-device change | Pending |
| Independent review | Oracle review notes and accepted fixes attached | Pending |

## Antseed operating rules

- Work only on `phase5-7`; do not force-push or rewrite `main`.
- Preserve the original Rev 10 ZIP and Git bundle.
- Do not weaken tests, delete assertions, widen DSP tolerances, or label simulated tests as hardware tests.
- Keep the WASAPI real-time path free of locks, allocations, disk I/O, UI calls and unbounded retries.
- Do not introduce a custom kernel driver or APO without a separately reviewed architecture decision; VB-CABLE is the current test bridge, not a Sound Equilibrium-owned signed driver.
- Treat PLM as the physical Windows validation machine and Oracle as independent reviewer/build coordinator.
- Report blockers honestly; do not claim Phase 5 complete until every required acceptance item has evidence.

## Current immediate checkpoint

Inspect the result of GitHub Actions run `46876445619` for commit `0295371`. If it fails, retrieve its `windows-phases-1-to-4-verification-logs` artifact, identify the exact failure, fix it without weakening tests, and rerun. Phase 5 remains gated until this baseline is green.
