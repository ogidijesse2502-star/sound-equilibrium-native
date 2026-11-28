# Rev 10 - Room Analyzer frequency accuracy fix

**Defect found during audit:** `RoomAnalyzerFft` reported the tonal peak as `peak_bin * sample_rate / fft_size`
(bin spacing 10.8 Hz at 44.1 kHz and 11.7 Hz at 48 kHz). A 1 kHz tone therefore read **996.09 Hz**, and the old
test tolerance (15 Hz) hid it. Engineers reading peak frequency to place a notch filter would be off by several Hz,
which matters at low frequencies.

**Fix:** parabolic interpolation on the log-magnitude of the peak bin and its two neighbours
(`native/engine/src/se_fft.hpp`). Interpolation is skipped on silence or non-concave peaks. The interpolated peak
level also feeds the prominence calculation.

**Evidence (Linux x86_64, executed):** `make clean && make test` passes. 1 kHz at 48 kHz now reads 1000.18 Hz.
New sweep test (110, 440, 1000, 3150, 8000 Hz at 44.1 and 48 kHz) requires every reading within 1 Hz.
The Phase 1 tolerance was tightened from 15 Hz to 1 Hz.

**Audit results (no further defects found):**
- Dart FFI struct layouts (`SeDspConfig`, `SeMeterFrame`, `SeSpectrumSnapshot`, `SeRecordingRequest`) match the C header
  field-for-field and in order.
- All Dart `import` paths resolve, brackets balance, and no project type is referenced without a definition (static script).
- Not verified: `flutter analyze`, `flutter test`, Windows MSVC build, hardware checks HW-A/B/C (no SDK or Windows host here).

**Phase 5 remains gated.** Whole-computer processing needs a signed virtual audio endpoint or APO tested on real Windows
hardware, which cannot be built or verified in this environment.
