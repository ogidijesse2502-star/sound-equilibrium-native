import 'dart:async';

import '../../domain/models/audio_device.dart';
import '../../domain/models/live_engine_state.dart';
import '../../domain/models/recording_models.dart';
import '../../domain/models/room_analyzer_models.dart';
import '../../domain/models/sound_profile.dart';
import 'audio_engine_gateway.dart';

/// Web-safe AudioEngineGateway used on Flutter Web where dart:ffi does not run.
/// Never fakes audio output or meters; explicitly reports audio features as
/// unavailable until a dedicated Web Audio / AudioWorklet backend is built.
class WebUnavailableAudioEngine implements AudioEngineGateway {
  final StreamController<MeterSnapshot> _meterController =
      StreamController<MeterSnapshot>.broadcast();

  static const String unavailableReason =
      'Audio features are unavailable on Flutter Web: dart:ffi native C++17 DSP '
      'does not run in browsers, and a Web Audio / AudioWorklet backend is not '
      'implemented in Phases 1–4.';

  @override
  bool get isNativeLoaded => false;

  @override
  bool get hasPlatformDeviceStreams => false;

  @override
  String? get loadError => unavailableReason;

  @override
  Stream<MeterSnapshot> get meterStream => _meterController.stream;

  @override
  Future<List<AudioDevice>> enumerateDevices() async => const [];

  @override
  StreamHealthStats readStreamHealth() => const StreamHealthStats();

  @override
  Future<void> startEngine({
    required LiveRouteMode routeMode,
    AudioDevice? inputDevice,
    AudioDevice? outputDevice,
    bool wholeComputerConsent = false,
  }) async {
    throw UnsupportedError(unavailableReason);
  }

  @override
  Future<void> stopEngine() async {}

  @override
  void applyDspState({
    required SoundProfile profile,
    required bool bypass,
    required AbCompareMode abMode,
  }) {}

  @override
  List<double> evaluateEqCurveDb(SoundProfile profile, List<double> freqsHz) {
    return List<double>.filled(freqsHz.length, 0.0);
  }

  @override
  SpectrumReading readSpectrumSnapshot() => SpectrumReading.empty();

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
    throw UnsupportedError(unavailableReason);
  }

  @override
  Future<void> pauseRecording() async {}

  @override
  Future<void> resumeRecording() async {}

  @override
  Future<void> stopRecording({String? interruptionReason}) async {}

  @override
  void dispose() {
    _meterController.close();
  }
}
