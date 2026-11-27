// Phase 0 reference Dart FFI binding matching prototypes/phase0/engine_boundary/include/se_engine.h
// NOTE: Static reference for Phase 1/2 Flutter integration — NOT executed in Phase 0
// because Flutter/Dart SDK is not installed in the current Linux verification sandbox.

import 'dart:ffi';

final class SeControlParams extends Struct {
  @Uint32()
  external int bypass;

  @Float()
  external double inputTrimDb;

  @Float()
  external double outputTrimDb;

  @Float()
  external double balanceStrength;

  @Float()
  external double maxBoostDb;

  @Float()
  external double limiterCeilingDb;

  @Array(10)
  external Array<Float> eqBandGainsDb;
}

final class SeMeterSnapshot extends Struct {
  @Uint64()
  external int sequence;

  @Uint64()
  external int framesProcessed;

  @Float()
  external double inputPeakDbfsL;

  @Float()
  external double inputPeakDbfsR;

  @Float()
  external double outputPeakDbfsL;

  @Float()
  external double outputPeakDbfsR;

  @Float()
  external double inputRmsDbfs;

  @Float()
  external double outputRmsDbfs;

  @Float()
  external double appliedDynamicGainDb;

  @Float()
  external double limiterGainReductionDb;

  @Uint32()
  external int inputClipped;

  @Uint32()
  external int outputClipped;

  @Uint32()
  external int bypassed;

  @Uint32()
  external int xrunCount;

  @Double()
  external double callbackLastUs;

  @Double()
  external double callbackMaxUs;

  @Double()
  external double reportedLatencyMs;
}

typedef SeMeterCallbackNative = Void Function(
  Pointer<SeMeterSnapshot> snapshot,
  Pointer<Void> userData,
);

/// Demonstrates how Flutter subscribes to telemetry via Dart 3.1+
/// `NativeCallable.listener` WITHOUT touching the real-time audio callback thread.
///
/// The C++ engine emits `SeMeterCallbackNative` ONLY from its dedicated 30 Hz
/// non-real-time telemetry thread, while the real-time audio callback communicates
/// strictly through a wait-free seqlock.
class SeEngineFfiContract {
  static NativeCallable<SeMeterCallbackNative> createMeterListener(
    void Function(Pointer<SeMeterSnapshot> snapshot, Pointer<Void> userData) handler,
  ) {
    return NativeCallable<SeMeterCallbackNative>.listener(handler);
  }
}
