import '../../domain/models/audio_device.dart';
import '../../domain/models/live_engine_state.dart';
import '../../domain/models/recording_models.dart';
import '../../domain/models/room_analyzer_models.dart';
import '../../domain/models/sound_profile.dart';

/// Clean boundary between Flutter application layer and the native C++17 audio engine.
/// Flutter widgets never touch audio buffers or real-time callbacks.
abstract class AudioEngineGateway {
  bool get isNativeLoaded;
  bool get hasPlatformDeviceStreams;
  String? get loadError;

  Stream<MeterSnapshot> get meterStream;

  Future<List<AudioDevice>> enumerateDevices();
  StreamHealthStats readStreamHealth();
  Future<void> startEngine({
    required LiveRouteMode routeMode,
    AudioDevice? inputDevice,
    AudioDevice? outputDevice,
    bool wholeComputerConsent = false,
  });
  Future<void> stopEngine();

  /// Atomically applies full SoundProfile EQ + dynamics + bypass + A/B state.
  void applyDspState({
    required SoundProfile profile,
    required bool bypass,
    required AbCompareMode abMode,
  });

  /// Evaluates exact biquad transfer curve (dB) matching applied native EQ.
  List<double> evaluateEqCurveDb(SoundProfile profile, List<double> freqsHz);

  /// Phase 1 Room Analyzer relative spectrum snapshot (off-RT).
  SpectrumReading readSpectrumSnapshot();

  /// Phase 4 non-blocking WAV PCM recording controls.
  Future<void> startRecording({
    required String outputDir,
    required String baseFilename,
    required RecordingTrackSelection trackSelection,
    required RecordingSampleFormat sampleFormat,
    required LiveRouteMode routeMode,
    required String sourceDeviceName,
    required String outputDeviceName,
    required SoundProfile activeProfile,
  });

  Future<void> pauseRecording();
  Future<void> resumeRecording();
  Future<void> stopRecording({String? interruptionReason});

  void dispose();
}
