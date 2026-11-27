enum AbCompareMode {
  processed('Processed'),
  dryLoudnessMatched('Dry (Matched)'),
  dryRaw('Dry (Raw)');

  const AbCompareMode(this.label);
  final String label;
}

enum LiveRouteMode {
  testSignal('Test Signal (Built-in)'),
  micMonitor('Microphone / Line-In'),
  loopbackCaptureOnly('Windows Loopback (Capture / Record Only)'),
  windowsWholeComputerGated('Whole-Computer Live Processing (Phase 5 Gated)');

  const LiveRouteMode(this.label);
  final String label;
}

class MeterSnapshot {
  const MeterSnapshot({
    this.sequence = 0,
    this.framesProcessed = 0,
    this.recFramesWritten = 0,
    this.inputPeakDbfsL = -120.0,
    this.inputPeakDbfsR = -120.0,
    this.postEqPeakDbfs = -120.0,
    this.outputPeakDbfsL = -120.0,
    this.outputPeakDbfsR = -120.0,
    this.inputRmsDbfs = -120.0,
    this.outputRmsDbfs = -120.0,
    this.levelerGainDb = 0.0,
    this.compressorGrDb = 0.0,
    this.limiterGrDb = 0.0,
    this.abMatchGainDb = 0.0,
    this.inputClipped = false,
    this.postEqOverZero = false,
    this.outputClipped = false,
    this.bypassed = false,
    this.abMode = AbCompareMode.processed,
    this.gateActive = false,
    this.xrunCount = 0,
    this.recActive = false,
    this.recPaused = false,
    this.recDroppedFrames = 0,
    this.recQueueOverflows = 0,
    this.callbackLastUs = 0.0,
    this.callbackMaxUs = 0.0,
    this.reportedLatencyMs = 0.0,
  });

  final int sequence;
  final int framesProcessed;
  final int recFramesWritten;
  final double inputPeakDbfsL;
  final double inputPeakDbfsR;
  final double postEqPeakDbfs;
  final double outputPeakDbfsL;
  final double outputPeakDbfsR;
  final double inputRmsDbfs;
  final double outputRmsDbfs;
  final double levelerGainDb;
  final double compressorGrDb;
  final double limiterGrDb;
  final double abMatchGainDb;
  final bool inputClipped;
  final bool postEqOverZero;
  final bool outputClipped;
  final bool bypassed;
  final AbCompareMode abMode;
  final bool gateActive;
  final int xrunCount;
  final bool recActive;
  final bool recPaused;
  final int recDroppedFrames;
  final int recQueueOverflows;
  final double callbackLastUs;
  final double callbackMaxUs;
  final double reportedLatencyMs;

  double get inputPeakMaxDbfs =>
      inputPeakDbfsL > inputPeakDbfsR ? inputPeakDbfsL : inputPeakDbfsR;
  double get outputPeakMaxDbfs =>
      outputPeakDbfsL > outputPeakDbfsR ? outputPeakDbfsL : outputPeakDbfsR;
  double get totalGainReductionDb => compressorGrDb + limiterGrDb;
}
