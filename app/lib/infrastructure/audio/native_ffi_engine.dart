import 'dart:async';
import 'dart:convert';
import 'dart:ffi';
import 'dart:io';

import 'package:ffi/ffi.dart';

import '../../domain/models/audio_device.dart';
import '../../domain/models/live_engine_state.dart';
import '../../domain/models/recording_models.dart';
import '../../domain/models/room_analyzer_models.dart';
import '../../domain/models/sound_profile.dart';
import 'audio_engine_gateway.dart';

/* --- FFI Struct Layouts matching native/engine/include/se_audio_engine.h (ABI v2) --- */

final class _SeDspConfig extends Struct {
  @Uint32()
  external int bypass;
  @Uint32()
  external int abMode;
  @Float()
  external double headroomTrimDb;
  @Float()
  external double outputTrimDb;
  @Uint32()
  external int eqEnabled;
  @Array(10)
  external Array<Float> eqBandGainsDb;
  @Uint32()
  external int levelerEnabled;
  @Float()
  external double balanceStrength;
  @Float()
  external double maxBoostDb;
  @Float()
  external double maxCutDb;
  @Float()
  external double noiseGateFloorDbfs;
  @Float()
  external double levelerAttackMs;
  @Float()
  external double levelerReleaseMs;
  @Uint32()
  external int compEnabled;
  @Float()
  external double compThresholdDbfs;
  @Float()
  external double compRatio;
  @Float()
  external double compKneeDb;
  @Float()
  external double compAttackMs;
  @Float()
  external double compReleaseMs;
  @Uint32()
  external int limiterEnabled;
  @Float()
  external double limiterCeilingDbfs;
  @Float()
  external double limiterReleaseMs;
}

final class _SeMeterFrame extends Struct {
  @Uint64()
  external int sequence;
  @Uint64()
  external int framesProcessed;
  @Uint64()
  external int recFramesWritten;
  @Float()
  external double inputPeakDbfsL;
  @Float()
  external double inputPeakDbfsR;
  @Float()
  external double postEqPeakDbfs;
  @Float()
  external double outputPeakDbfsL;
  @Float()
  external double outputPeakDbfsR;
  @Float()
  external double inputRmsDbfs;
  @Float()
  external double outputRmsDbfs;
  @Float()
  external double levelerGainDb;
  @Float()
  external double compressorGrDb;
  @Float()
  external double limiterGrDb;
  @Float()
  external double abMatchGainDb;
  @Uint32()
  external int inputClipped;
  @Uint32()
  external int postEqOverZero;
  @Uint32()
  external int outputClipped;
  @Uint32()
  external int bypassed;
  @Uint32()
  external int abMode;
  @Uint32()
  external int gateActive;
  @Uint32()
  external int xrunCount;
  @Uint32()
  external int recActive;
  @Uint32()
  external int recPaused;
  @Uint32()
  external int recDroppedFrames;
  @Uint32()
  external int recQueueOverflows;
  @Uint32()
  external int reservedPad;
  @Double()
  external double callbackLastUs;
  @Double()
  external double callbackMaxUs;
  @Float()
  external double reportedLatencyMs;
  @Float()
  external double reservedPadF;
}

final class _SeSpectrumSnapshot extends Struct {
  @Uint32()
  external int valid;
  @Uint32()
  external int sampleRateHz;
  @Uint32()
  external int fftSize;
  @Uint32()
  external int binCount;
  @Array(64)
  external Array<Float> binFreqsHz;
  @Array(64)
  external Array<Float> binRelDbfs;
  @Float()
  external double lowBandRelDbfs;
  @Float()
  external double midBandRelDbfs;
  @Float()
  external double highBandRelDbfs;
  @Float()
  external double overallRmsDbfs;
  @Float()
  external double peakTonalFreqHz;
  @Float()
  external double peakTonalProminenceDb;
}

final class _SeRecordingRequest extends Struct {
  external Pointer<Utf8> outputDir;
  external Pointer<Utf8> baseFilename;
  @Uint32()
  external int trackSelection;
  @Uint32()
  external int sampleFormat;
  @Uint32()
  external int routeMode;
  external Pointer<Utf8> sourceDeviceName;
  external Pointer<Utf8> outputDeviceName;
  external Pointer<Utf8> profileId;
  external Pointer<Utf8> profileName;
}

/* --- FFI Struct Layouts matching native/platform/windows/se_wasapi_adapter.h --- */

final class _SeWinDeviceInfo extends Struct {
  @Array(256)
  external Array<Uint8> idUtf8;
  @Array(256)
  external Array<Uint8> nameUtf8;
  @Uint32()
  external int isCapture;
  @Uint32()
  external int isDefault;
  @Uint32()
  external int sampleRateHz;
  @Uint32()
  external int channels;
  @Uint32()
  external int minPeriodFrames;
  @Uint32()
  external int defaultPeriodFrames;
  @Uint32()
  external int supportsV3Period;
}

final class _SeWinStreamConfig extends Struct {
  @Uint32()
  external int routeMode;
  external Pointer<Utf8> inputDeviceId;
  external Pointer<Utf8> outputDeviceId;
  @Uint32()
  external int engineSampleRateHz;
  @Uint32()
  external int enablePlayback;
  @Uint32()
  external int maxRecoveryAttempts;
  @Uint32()
  external int wholeComputerConsent;
}

final class _SeWinStreamStats extends Struct {
  @Uint32()
  external int state;
  @Uint32()
  external int activeRouteMode;
  @Uint32()
  external int captureSampleRateHz;
  @Uint32()
  external int renderSampleRateHz;
  @Uint32()
  external int capturePeriodFrames;
  @Uint32()
  external int renderPeriodFrames;
  @Uint32()
  external int captureUsedV3;
  @Uint32()
  external int renderUsedV3;
  @Uint32()
  external int queueOverruns;
  @Uint32()
  external int droppedCaptureFrames;
  @Uint32()
  external int queueUnderruns;
  @Uint32()
  external int underrunFrames;
  @Uint32()
  external int ringFillFrames;
  @Uint32()
  external int ringTargetFrames;
  @Uint32()
  external int ringCapacityFrames;
  @Uint32()
  external int recoveryAttempts;
  @Float()
  external double driftAppliedPpm;
  @Int32()
  external int lastHresult;
  @Uint32() external int captureGetnextCalls;
  @Uint32() external int capturePacketCount;
  @Uint32() external int captureFrames;
  @Uint32() external int captureSilentPackets;
  @Uint32() external int captureNullDataPackets;
  @Uint32() external int captureNonzeroSamples;
  @Uint32() external int capturePeakAbsMicrounits;
  @Int32() external int captureLastGetnextHresult;
  @Int32() external int captureLastGetbufferHresult;
  @Int32() external int captureLastReleasebufferHresult;
  @Int32() external int captureGetmixformatHresult;
  @Uint32() external int captureFormatChannels;
  @Uint32() external int captureFormatBits;
  @Uint32() external int captureFormatBlockAlign;
  @Uint32() external int captureFormatTag;
  @Uint32() external int captureFormatSubtype;
  @Uint32() external int dspProcessBlockCalls;
  @Uint32() external int dspInputNonzeroSamples;
  @Uint32() external int dspInputPeakAbsMicrounits;
  @Uint32() external int dspOutputNonzeroSamples;
  @Uint32() external int dspOutputPeakAbsMicrounits;
  @Uint64() external int meterSequence;
  @Float() external double meterInputPeakDbfs;
  @Float() external double meterOutputPeakDbfs;
}

typedef _MeterCbNative = Void Function(Pointer<_SeMeterFrame>, Pointer<Void>);

String _decodeFixedUtf8(Array<Uint8> buf, int maxLen) {
  final bytes = <int>[];
  for (var i = 0; i < maxLen; i++) {
    final b = buf[i];
    if (b == 0) break;
    bytes.add(b);
  }
  return utf8.decode(bytes, allowMalformed: true);
}

/// Production dart:ffi gateway binding native/engine/include/se_audio_engine.h (ABI v2)
/// and (on Windows) native/platform/windows/se_wasapi_adapter.h.
/// Receives telemetry via Dart 3.1+ NativeCallable.listener emitted ONLY from
/// the native engine's 30 Hz non-real-time telemetry thread.
class NativeFfiAudioEngine implements AudioEngineGateway {
  NativeFfiAudioEngine({String? overrideLibraryPath}) {
    _tryLoad(overrideLibraryPath);
  }

  DynamicLibrary? _lib;
  Pointer<Void>? _engineHandle;
  NativeCallable<_MeterCbNative>? _meterListener;
  bool _hasWinWasapi = false;
  String? _loadError;
  final StreamController<MeterSnapshot> _meterController =
      StreamController<MeterSnapshot>.broadcast();

  static const int _sampleRateHz = 48000;
  static const int _channels = 2;
  static const int _blockFrames = 128;

  @override
  bool get isNativeLoaded => _lib != null && _engineHandle != null && _engineHandle != nullptr;

  @override
  bool get hasPlatformDeviceStreams => isNativeLoaded && _hasWinWasapi;

  @override
  String? get loadError => _loadError;

  @override
  Stream<MeterSnapshot> get meterStream => _meterController.stream;

  void _tryLoad(String? overridePath) {
    try {
      final baseName = Platform.isWindows
          ? 'se_audio_engine.dll'
          : Platform.isMacOS
              ? 'libse_audio_engine.dylib'
              : 'libse_audio_engine.so';

      DynamicLibrary? loaded;
      if (overridePath != null && overridePath.isNotEmpty) {
        loaded = DynamicLibrary.open(overridePath);
      } else {
        final exeDir = File(Platform.resolvedExecutable).parent.path;
        final besideExe = '$exeDir${Platform.pathSeparator}$baseName';
        if (File(besideExe).existsSync()) {
          loaded = DynamicLibrary.open(besideExe);
        } else {
          loaded = DynamicLibrary.open(baseName);
        }
      }
      final lib = loaded;
      final abiFn = lib.lookupFunction<Uint32 Function(), int Function()>(
        'se_audio_engine_abi_version',
      );
      final abi = abiFn();
      if (abi != 2) {
        _loadError = 'Native engine ABI mismatch: expected v2, found v$abi.';
        return;
      }

      final createFn = lib.lookupFunction<
          Pointer<Void> Function(Uint32, Uint32, Uint32),
          Pointer<Void> Function(int, int, int)>('se_audio_engine_create');
      final handle = createFn(_sampleRateHz, _channels, _blockFrames);
      if (handle == nullptr) {
        _loadError = 'se_audio_engine_create returned null.';
        return;
      }

      _lib = lib;
      _engineHandle = handle;
      _probeWindowsWasapiSymbols(lib);
      _attachMeterListener();
    } catch (e) {
      _loadError =
          'Native audio library unavailable ($e). Build native/engine (or native/platform/windows on Windows) first.';
    }
  }

  void _probeWindowsWasapiSymbols(DynamicLibrary lib) {
    if (!Platform.isWindows) {
      _hasWinWasapi = false;
      return;
    }
    try {
      lib.lookup<NativeFunction<Int32 Function(Uint32, Pointer<_SeWinDeviceInfo>, Uint32, Pointer<Uint32>)>>(
        'se_win_enumerate_devices',
      );
      lib.lookup<NativeFunction<Int32 Function(Pointer<Void>, Pointer<_SeWinStreamConfig>)>>(
        'se_win_stream_start',
      );
      lib.lookup<NativeFunction<Int32 Function()>>('se_win_stream_stop');
      lib.lookup<NativeFunction<Int32 Function(Pointer<_SeWinStreamStats>)>>(
        'se_win_stream_get_stats',
      );
      _hasWinWasapi = true;
    } catch (_) {
      _hasWinWasapi = false;
    }
  }

  void _attachMeterListener() {
    if (!isNativeLoaded) return;
    _meterListener = NativeCallable<_MeterCbNative>.listener(_onNativeMeterFrame);
    final setCb = _lib!.lookupFunction<
        Int32 Function(Pointer<Void>, Pointer<NativeFunction<_MeterCbNative>>, Pointer<Void>, Uint32),
        int Function(Pointer<Void>, Pointer<NativeFunction<_MeterCbNative>>, Pointer<Void>, int)>(
      'se_audio_engine_set_meter_callback',
    );
    setCb(_engineHandle!, _meterListener!.nativeFunction, nullptr, 33);
  }

  void _onNativeMeterFrame(Pointer<_SeMeterFrame> ptr, Pointer<Void> _) {
    if (ptr == nullptr || _meterController.isClosed) return;
    final m = ptr.ref;
    final ab = m.abMode == 1
        ? AbCompareMode.dryLoudnessMatched
        : m.abMode == 2
            ? AbCompareMode.dryRaw
            : AbCompareMode.processed;
    _meterController.add(
      MeterSnapshot(
        sequence: m.sequence,
        framesProcessed: m.framesProcessed,
        recFramesWritten: m.recFramesWritten,
        inputPeakDbfsL: m.inputPeakDbfsL,
        inputPeakDbfsR: m.inputPeakDbfsR,
        postEqPeakDbfs: m.postEqPeakDbfs,
        outputPeakDbfsL: m.outputPeakDbfsL,
        outputPeakDbfsR: m.outputPeakDbfsR,
        inputRmsDbfs: m.inputRmsDbfs,
        outputRmsDbfs: m.outputRmsDbfs,
        levelerGainDb: m.levelerGainDb,
        compressorGrDb: m.compressorGrDb,
        limiterGrDb: m.limiterGrDb,
        abMatchGainDb: m.abMatchGainDb,
        inputClipped: m.inputClipped != 0,
        postEqOverZero: m.postEqOverZero != 0,
        outputClipped: m.outputClipped != 0,
        bypassed: m.bypassed != 0,
        abMode: ab,
        gateActive: m.gateActive != 0,
        xrunCount: m.xrunCount,
        recActive: m.recActive != 0,
        recPaused: m.recPaused != 0,
        recDroppedFrames: m.recDroppedFrames,
        recQueueOverflows: m.recQueueOverflows,
        callbackLastUs: m.callbackLastUs,
        callbackMaxUs: m.callbackMaxUs,
        reportedLatencyMs: m.reportedLatencyMs,
      ),
    );
  }

  List<AudioDevice> _enumerateWinFlow({required bool captureFlow}) {
    if (!hasPlatformDeviceStreams) return const [];
    const maxDevices = 32;
    final listPtr = calloc<_SeWinDeviceInfo>(maxDevices);
    final countPtr = calloc<Uint32>();
    try {
      final enumFn = _lib!.lookupFunction<
          Int32 Function(Uint32, Pointer<_SeWinDeviceInfo>, Uint32, Pointer<Uint32>),
          int Function(int, Pointer<_SeWinDeviceInfo>, int, Pointer<Uint32>)>(
        'se_win_enumerate_devices',
      );
      final rc = enumFn(captureFlow ? 1 : 0, listPtr, maxDevices, countPtr);
      if (rc != 0) return const [];
      final count = countPtr.value.clamp(0, maxDevices);
      final out = <AudioDevice>[];
      for (var i = 0; i < count; i++) {
        final d = listPtr[i];
        out.add(
          AudioDevice(
            id: _decodeFixedUtf8(d.idUtf8, 256),
            name: _decodeFixedUtf8(d.nameUtf8, 256),
            kind: captureFlow ? AudioDeviceKind.inputMicOrLine : AudioDeviceKind.outputPhysical,
            sampleRateHz: d.sampleRateHz > 0 ? d.sampleRateHz : 48000,
            channels: d.channels > 0 ? d.channels : 2,
            minPeriodFrames: d.minPeriodFrames > 0 ? d.minPeriodFrames : null,
            defaultPeriodFrames: d.defaultPeriodFrames > 0 ? d.defaultPeriodFrames : null,
            supportsV3Period: d.supportsV3Period != 0,
            isDefault: d.isDefault != 0,
          ),
        );
      }
      return out;
    } finally {
      calloc.free(listPtr);
      calloc.free(countPtr);
    }
  }

  @override
  Future<List<AudioDevice>> enumerateDevices() async {
    final devices = <AudioDevice>[
      // Built-in test signal is explicitly typed as AudioDeviceKind.testSignal
      // so it is NEVER presented as a real hardware microphone.
      const AudioDevice(
        id: 'builtin-test-signal',
        name: 'Built-in Synthetic Test Signal (NOT Live Device Audio)',
        kind: AudioDeviceKind.testSignal,
        isDefault: false,
      ),
    ];
    if (hasPlatformDeviceStreams) {
      devices.addAll(_enumerateWinFlow(captureFlow: true));
      devices.addAll(_enumerateWinFlow(captureFlow: false));
    }
    return devices;
  }

  @override
  StreamHealthStats readStreamHealth() {
    if (!hasPlatformDeviceStreams) return const StreamHealthStats();
    final statsPtr = calloc<_SeWinStreamStats>();
    try {
      final fn = _lib!.lookupFunction<
          Int32 Function(Pointer<_SeWinStreamStats>),
          int Function(Pointer<_SeWinStreamStats>)>('se_win_stream_get_stats');
      if (fn(statsPtr) != 0) return const StreamHealthStats();
      final s = statsPtr.ref;
      final state = switch (s.state) {
        1 => NativeStreamState.starting,
        2 => NativeStreamState.running,
        3 => NativeStreamState.deviceLost,
        4 => NativeStreamState.recovering,
        5 => NativeStreamState.error,
        _ => NativeStreamState.idle,
      };
      return StreamHealthStats(
        state: state,
        captureSampleRateHz: s.captureSampleRateHz,
        renderSampleRateHz: s.renderSampleRateHz,
        capturePeriodFrames: s.capturePeriodFrames,
        renderPeriodFrames: s.renderPeriodFrames,
        captureUsedV3: s.captureUsedV3 != 0,
        renderUsedV3: s.renderUsedV3 != 0,
        queueOverruns: s.queueOverruns,
        droppedCaptureFrames: s.droppedCaptureFrames,
        queueUnderruns: s.queueUnderruns,
        underrunFrames: s.underrunFrames,
        ringFillFrames: s.ringFillFrames,
        ringTargetFrames: s.ringTargetFrames,
        ringCapacityFrames: s.ringCapacityFrames,
        recoveryAttempts: s.recoveryAttempts,
        driftAppliedPpm: s.driftAppliedPpm,
        lastHresult: s.lastHresult,
        captureGetnextCalls: s.captureGetnextCalls,
        capturePacketCount: s.capturePacketCount,
        captureFrames: s.captureFrames,
        captureSilentPackets: s.captureSilentPackets,
        captureNullDataPackets: s.captureNullDataPackets,
        captureNonzeroSamples: s.captureNonzeroSamples,
        capturePeakAbsMicrounits: s.capturePeakAbsMicrounits,
        captureLastGetnextHresult: s.captureLastGetnextHresult,
        captureLastGetbufferHresult: s.captureLastGetbufferHresult,
        captureLastReleasebufferHresult: s.captureLastReleasebufferHresult,
        captureGetmixformatHresult: s.captureGetmixformatHresult,
        captureFormatChannels: s.captureFormatChannels,
        captureFormatBits: s.captureFormatBits,
        captureFormatBlockAlign: s.captureFormatBlockAlign,
        captureFormatTag: s.captureFormatTag,
        captureFormatSubtype: s.captureFormatSubtype,
        dspProcessBlockCalls: s.dspProcessBlockCalls,
        dspInputNonzeroSamples: s.dspInputNonzeroSamples,
        dspInputPeakAbsMicrounits: s.dspInputPeakAbsMicrounits,
        dspOutputNonzeroSamples: s.dspOutputNonzeroSamples,
        dspOutputPeakAbsMicrounits: s.dspOutputPeakAbsMicrounits,
        meterSequence: s.meterSequence,
        meterInputPeakDbfs: s.meterInputPeakDbfs,
        meterOutputPeakDbfs: s.meterOutputPeakDbfs,
      );
    } finally {
      calloc.free(statsPtr);
    }
  }

  @override
  Future<void> startEngine({
    required LiveRouteMode routeMode,
    AudioDevice? inputDevice,
    AudioDevice? outputDevice,
    bool wholeComputerConsent = false,
  }) async {
    if (routeMode == LiveRouteMode.windowsWholeComputerGated && !wholeComputerConsent) {
      throw StateError('Whole-computer routing requires explicit per-session consent.');
    }
    if (!isNativeLoaded) {
      throw StateError(_loadError ?? 'Native engine not loaded.');
    }

    await stopEngine();

    if (routeMode == LiveRouteMode.testSignal) {
      final startTest = _lib!.lookupFunction<Int32 Function(Pointer<Void>), int Function(Pointer<Void>)>(
        'se_audio_engine_start_test_signal',
      );
      final rc = startTest(_engineHandle!);
      if (rc != 0) {
        throw StateError('Failed to start synthetic test signal (code $rc).');
      }
      return;
    }

    if (!hasPlatformDeviceStreams) {
      throw StateError(
        'Real platform audio streams are unavailable in the loaded library. '
        'Build native/platform/windows on Windows 10/11 for WASAPI device I/O.',
      );
    }

    if (routeMode == LiveRouteMode.micMonitor) {
      if (inputDevice == null || inputDevice.kind != AudioDeviceKind.inputMicOrLine) {
        throw StateError('Select a real Windows microphone/line-in capture device first.');
      }
      final cfgPtr = calloc<_SeWinStreamConfig>();
      final pIn = inputDevice.id.toNativeUtf8();
      final hasOut = outputDevice != null && outputDevice.kind == AudioDeviceKind.outputPhysical;
      final pOut = hasOut ? outputDevice.id.toNativeUtf8() : ''.toNativeUtf8();
      try {
        cfgPtr.ref
          ..routeMode = 1 // SE_ROUTE_MIC_MONITOR
          ..inputDeviceId = pIn
          ..outputDeviceId = pOut
          ..engineSampleRateHz = _sampleRateHz
          ..enablePlayback = hasOut ? 1 : 0
          ..maxRecoveryAttempts = 3;
        final startWin = _lib!.lookupFunction<
            Int32 Function(Pointer<Void>, Pointer<_SeWinStreamConfig>),
            int Function(Pointer<Void>, Pointer<_SeWinStreamConfig>)>('se_win_stream_start');
        final rc = startWin(_engineHandle!, cfgPtr);
        if (rc != 0) {
          throw StateError('Failed to start Windows WASAPI mic stream (code $rc).');
        }
      } finally {
        calloc.free(pIn);
        calloc.free(pOut);
        calloc.free(cfgPtr);
      }
      return;
    }

    if (routeMode == LiveRouteMode.loopbackCaptureOnly) {
      if (outputDevice == null || outputDevice.kind != AudioDeviceKind.outputPhysical) {
        throw StateError('Select a Windows physical output device to capture via WASAPI loopback.');
      }
      final cfgPtr = calloc<_SeWinStreamConfig>();
      final pLoopSrc = outputDevice.id.toNativeUtf8();
      final pEmptyOut = ''.toNativeUtf8();
      try {
        cfgPtr.ref
          ..routeMode = 2 // SE_ROUTE_LOOPBACK_CAPTURE_ONLY (zero render path)
          ..inputDeviceId = pLoopSrc
          ..outputDeviceId = pEmptyOut
          ..engineSampleRateHz = _sampleRateHz
          ..enablePlayback = 0 // Structurally capture & recording ONLY
          ..maxRecoveryAttempts = 3;
        final startWin = _lib!.lookupFunction<
            Int32 Function(Pointer<Void>, Pointer<_SeWinStreamConfig>),
            int Function(Pointer<Void>, Pointer<_SeWinStreamConfig>)>('se_win_stream_start');
        final rc = startWin(_engineHandle!, cfgPtr);
        if (rc != 0) {
          throw StateError('Failed to start Windows WASAPI loopback capture (code $rc).');
        }
      } finally {
        calloc.free(pLoopSrc);
        calloc.free(pEmptyOut);
        calloc.free(cfgPtr);
      }
      return;
    }

    if (routeMode == LiveRouteMode.windowsWholeComputerGated) {
      if (inputDevice == null || inputDevice.kind != AudioDeviceKind.inputMicOrLine ||
          outputDevice == null || outputDevice.kind != AudioDeviceKind.outputPhysical ||
          inputDevice.id == outputDevice.id) {
        throw StateError('Select distinct active virtual capture and physical render endpoints.');
      }
      final cfgPtr = calloc<_SeWinStreamConfig>();
      final pCapture = inputDevice.id.toNativeUtf8();
      final pRender = outputDevice.id.toNativeUtf8();
      try {
        cfgPtr.ref
          ..routeMode = 3 // SE_ROUTE_WINDOWS_VIRTUAL_BRIDGE_GATED
          ..inputDeviceId = pCapture
          ..outputDeviceId = pRender
          ..engineSampleRateHz = _sampleRateHz
          ..enablePlayback = 1
          ..maxRecoveryAttempts = 3
          ..wholeComputerConsent = 1;
        final startWin = _lib!.lookupFunction<
            Int32 Function(Pointer<Void>, Pointer<_SeWinStreamConfig>),
            int Function(Pointer<Void>, Pointer<_SeWinStreamConfig>)>('se_win_stream_start');
        final rc = startWin(_engineHandle!, cfgPtr);
        if (rc != 0) throw StateError('Failed to start consented virtual audio bridge (code $rc).');
      } finally {
        calloc.free(pCapture);
        calloc.free(pRender);
        calloc.free(cfgPtr);
      }
      return;
    }
  }

  @override
  Future<void> stopEngine() async {
    if (!isNativeLoaded) return;
    if (hasPlatformDeviceStreams) {
      final stopWin = _lib!.lookupFunction<Int32 Function(), int Function()>('se_win_stream_stop');
      stopWin();
    }
    final stopTest = _lib!.lookupFunction<Int32 Function(Pointer<Void>), int Function(Pointer<Void>)>(
      'se_audio_engine_stop_test_signal',
    );
    stopTest(_engineHandle!);
  }

  @override
  void applyDspState({
    required SoundProfile profile,
    required bool bypass,
    required AbCompareMode abMode,
  }) {
    if (!isNativeLoaded) return;
    final clean = profile.sanitized();
    final cfgPtr = calloc<_SeDspConfig>();
    try {
      final c = cfgPtr.ref;
      c.bypass = bypass ? 1 : 0;
      c.abMode = abMode == AbCompareMode.dryLoudnessMatched
          ? 1
          : abMode == AbCompareMode.dryRaw
              ? 2
              : 0;
      c.headroomTrimDb = clean.headroomTrimDb;
      c.outputTrimDb = clean.outputTrimDb;
      c.eqEnabled = clean.eqEnabled ? 1 : 0;
      for (var i = 0; i < 10; i++) {
        c.eqBandGainsDb[i] = clean.eqBandGainsDb[i];
      }
      c.levelerEnabled = clean.levelerEnabled ? 1 : 0;
      c.balanceStrength = clean.balanceStrength;
      c.maxBoostDb = clean.maxBoostDb;
      c.maxCutDb = clean.maxCutDb;
      c.noiseGateFloorDbfs = clean.noiseGateFloorDbfs;
      c.levelerAttackMs = clean.levelerAttackMs;
      c.levelerReleaseMs = clean.levelerReleaseMs;
      c.compEnabled = clean.compEnabled ? 1 : 0;
      c.compThresholdDbfs = clean.compThresholdDbfs;
      c.compRatio = clean.compRatio;
      c.compKneeDb = clean.compKneeDb;
      c.compAttackMs = clean.compAttackMs;
      c.compReleaseMs = clean.compReleaseMs;
      c.limiterEnabled = clean.limiterEnabled ? 1 : 0;
      c.limiterCeilingDbfs = clean.limiterCeilingDbfs;
      c.limiterReleaseMs = clean.limiterReleaseMs;

      final applyFn = _lib!.lookupFunction<
          Int32 Function(Pointer<Void>, Pointer<_SeDspConfig>),
          int Function(Pointer<Void>, Pointer<_SeDspConfig>)>(
        'se_audio_engine_apply_config',
      );
      applyFn(_engineHandle!, cfgPtr);
    } finally {
      calloc.free(cfgPtr);
    }
  }

  @override
  List<double> evaluateEqCurveDb(SoundProfile profile, List<double> freqsHz) {
    if (!isNativeLoaded) {
      return List<double>.filled(freqsHz.length, 0.0);
    }
    final clean = profile.sanitized();
    final cfgPtr = calloc<_SeDspConfig>();
    try {
      final c = cfgPtr.ref;
      c.eqEnabled = clean.eqEnabled ? 1 : 0;
      for (var i = 0; i < 10; i++) {
        c.eqBandGainsDb[i] = clean.eqBandGainsDb[i];
      }
      final evalFn = _lib!.lookupFunction<
          Float Function(Pointer<_SeDspConfig>, Uint32, Float),
          double Function(Pointer<_SeDspConfig>, int, double)>('se_eq_evaluate_curve_db');
      return freqsHz.map((f) => evalFn(cfgPtr, _sampleRateHz, f)).toList();
    } finally {
      calloc.free(cfgPtr);
    }
  }

  @override
  SpectrumReading readSpectrumSnapshot() {
    if (!isNativeLoaded) return SpectrumReading.empty();
    final snapPtr = calloc<_SeSpectrumSnapshot>();
    try {
      final readFn = _lib!.lookupFunction<
          Int32 Function(Pointer<Void>, Pointer<_SeSpectrumSnapshot>),
          int Function(Pointer<Void>, Pointer<_SeSpectrumSnapshot>)>(
        'se_audio_engine_read_spectrum',
      );
      if (readFn(_engineHandle!, snapPtr) != 0) return SpectrumReading.empty();
      final s = snapPtr.ref;
      final freqs = List<double>.generate(64, (i) => s.binFreqsHz[i]);
      final dbs = List<double>.generate(64, (i) => s.binRelDbfs[i]);
      return SpectrumReading(
        valid: s.valid != 0,
        sampleRateHz: s.sampleRateHz,
        fftSize: s.fftSize,
        binFreqsHz: freqs,
        binRelDbfs: dbs,
        lowBandRelDbfs: s.lowBandRelDbfs,
        midBandRelDbfs: s.midBandRelDbfs,
        highBandRelDbfs: s.highBandRelDbfs,
        overallRmsDbfs: s.overallRmsDbfs,
        peakTonalFreqHz: s.peakTonalFreqHz,
        peakTonalProminenceDb: s.peakTonalProminenceDb,
      );
    } finally {
      calloc.free(snapPtr);
    }
  }

  @override
  Future<void> startRecording({
    required String outputDir,
    required String baseFilename,
    required RecordingTrackSelection trackSelection,
    required RecordingSampleFormat sampleFormat,
    required LiveRouteMode routeMode,
    required String sourceDeviceName,
    required String outputDeviceName,
    required SoundProfile activeProfile,
  }) async {
    if (!isNativeLoaded) {
      throw StateError(_loadError ?? 'Native engine unavailable for WAV recording.');
    }
    final reqPtr = calloc<_SeRecordingRequest>();
    final pDir = outputDir.toNativeUtf8();
    final pBase = baseFilename.toNativeUtf8();
    final pSrc = sourceDeviceName.toNativeUtf8();
    final pOut = outputDeviceName.toNativeUtf8();
    final pId = activeProfile.id.toNativeUtf8();
    final pName = activeProfile.name.toNativeUtf8();
    try {
      reqPtr.ref
        ..outputDir = pDir
        ..baseFilename = pBase
        ..trackSelection = trackSelection.index
        ..sampleFormat = sampleFormat.index
        ..routeMode = routeMode.index
        ..sourceDeviceName = pSrc
        ..outputDeviceName = pOut
        ..profileId = pId
        ..profileName = pName;
      final startFn = _lib!.lookupFunction<
          Int32 Function(Pointer<Void>, Pointer<_SeRecordingRequest>),
          int Function(Pointer<Void>, Pointer<_SeRecordingRequest>)>('se_recorder_start');
      final rc = startFn(_engineHandle!, reqPtr);
      if (rc != 0) {
        throw StateError('Failed to start WAV recording (code $rc).');
      }
    } finally {
      calloc.free(pDir);
      calloc.free(pBase);
      calloc.free(pSrc);
      calloc.free(pOut);
      calloc.free(pId);
      calloc.free(pName);
      calloc.free(reqPtr);
    }
  }

  @override
  Future<void> pauseRecording() async {
    if (!isNativeLoaded) return;
    final fn = _lib!.lookupFunction<Int32 Function(Pointer<Void>), int Function(Pointer<Void>)>(
      'se_recorder_pause',
    );
    fn(_engineHandle!);
  }

  @override
  Future<void> resumeRecording() async {
    if (!isNativeLoaded) return;
    final fn = _lib!.lookupFunction<Int32 Function(Pointer<Void>), int Function(Pointer<Void>)>(
      'se_recorder_resume',
    );
    fn(_engineHandle!);
  }

  @override
  Future<void> stopRecording({String? interruptionReason}) async {
    if (!isNativeLoaded) return;
    final reasonPtr = interruptionReason != null ? interruptionReason.toNativeUtf8() : nullptr;
    try {
      final fn = _lib!.lookupFunction<
          Int32 Function(Pointer<Void>, Pointer<Utf8>),
          int Function(Pointer<Void>, Pointer<Utf8>)>('se_recorder_stop');
      fn(_engineHandle!, reasonPtr);
    } finally {
      if (reasonPtr != nullptr) calloc.free(reasonPtr);
    }
  }

  @override
  void dispose() {
    if (isNativeLoaded) {
      if (hasPlatformDeviceStreams) {
        final stopWin = _lib!.lookupFunction<Int32 Function(), int Function()>('se_win_stream_stop');
        stopWin();
      }
      final setCb = _lib!.lookupFunction<
          Int32 Function(Pointer<Void>, Pointer<NativeFunction<_MeterCbNative>>, Pointer<Void>, Uint32),
          int Function(Pointer<Void>, Pointer<NativeFunction<_MeterCbNative>>, Pointer<Void>, int)>(
        'se_audio_engine_set_meter_callback',
      );
      setCb(_engineHandle!, nullptr, nullptr, 33);

      final destroyFn = _lib!.lookupFunction<Void Function(Pointer<Void>), void Function(Pointer<Void>)>(
        'se_audio_engine_destroy',
      );
      destroyFn(_engineHandle!);
      _engineHandle = null;
    }
    _meterListener?.close();
    _meterController.close();
  }
}
