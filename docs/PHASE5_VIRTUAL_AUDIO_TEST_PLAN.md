# Phase 5 — Virtual Endpoint / WASAPI Test Plan

## Signal path

`Desktop applications -> CABLE Input -> CABLE Output (WASAPI capture) -> Sound Equilibrium DSP -> bounded bridge ring -> WASAPI render -> selected physical output`

The WASAPI loopback-capture-only path is not suitable for this purpose. The Phase 5 bridge must use the VB-CABLE recording endpoint as a capture source and a separately selected physical render endpoint.

## Safety model

- The application requires explicit consent each time whole-computer routing is started; consent resets on stop.
- The user must see and confirm the virtual capture endpoint and physical output endpoint.
- The application must not silently change Windows default audio devices.
- Initial PLM validation should first send a controlled test tone directly to CABLE Input while Windows defaults remain unchanged. A desktop-wide test requires separate explicit approval to manually switch the Windows default playback to CABLE Input, record the original default first, and manually restore it after testing.
- No microphone endpoint is modified.
- Bypass is an atomic DSP dry-path selection; it must not create a parallel render loop.
- On stop, error, device loss or crash, close WASAPI clients and leave Windows endpoint policy unchanged.

## Source implementation checkpoint (2026-12-02)

The `phase5-7` branch now contains the consent-gated route in the WASAPI adapter and Flutter Live Balance UI. The native route requires a per-start consent flag, explicit capture and render endpoint IDs, active endpoint state, correct endpoint flow, and distinct endpoints. It reuses the existing capture/DSP/lock-free ring/render, drift-control and bounded recovery path. The UI resets consent on stop and does not call any Windows default-device policy API. Existing DSP bypass is applied at the engine configuration boundary. These are source-level facts only; no Windows compile or physical Phase 5 pass is claimed until CI and PLM tests complete.

## Acceptance tests

1. Reject start without explicit consent.
2. Reject missing, inactive, or invalid capture/render endpoint IDs.
3. Enumerate VB-CABLE capture endpoint and selected physical output by stable endpoint ID.
4. Verify test tone and desktop audio traverse capture -> DSP -> render.
5. Toggle processed/dry bypass while audio is playing; measure for clicks, silence and gain discontinuity.
6. Remove or disable the render endpoint; verify bounded recovery and correct terminal state.
7. Restore the endpoint; verify stream recovery or a clear user-directed restart requirement.
8. Switch physical outputs; verify no feedback loop, stale endpoint handle or stuck stream.
9. Stop the app; verify the stream closes and Windows default devices are unchanged by the app.
10. Restart Windows and the app; verify no forced device selection or orphaned stream.

Record Windows build, device IDs, sample rates, periods, measured latency, underruns, overruns, recovery attempts and pass/fail evidence. Physical-device results must never be inferred from CI compilation or simulated tests.
