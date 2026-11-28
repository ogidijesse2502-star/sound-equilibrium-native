import 'dart:async';

import 'package:flutter/foundation.dart';

import '../domain/models/live_engine_state.dart';
import '../domain/models/recording_models.dart';
import '../domain/models/sound_profile.dart';
import '../infrastructure/audio/audio_engine_gateway.dart';
import '../infrastructure/storage/app_store.dart';

/// Phase 4 Application Controller: Local WAV PCM Recording & Recording Library.
/// Uses the native engine's non-blocking bounded SPSC queue + worker thread;
/// never performs disk I/O in the audio callback or Flutter widget tree.
class RecordingController extends ChangeNotifier {
  RecordingController({
    required this.engine,
    required this.store,
  }) {
    _meterSub = engine.meterStream.listen((frame) {
      // If the native recorder auto-finalized (e.g., on audio device disconnect),
      // keep UI recording state accurate and rescan the Recording Library.
      if (_isRecording && _sawActiveInMeters && !frame.recActive) {
        _isRecording = false;
        _isPaused = false;
        _activeBaseFilename = null;
        _sawActiveInMeters = false;
        unawaited(refreshLibrary());
        notifyListeners();
      } else if (_isRecording && frame.recActive) {
        _sawActiveInMeters = true;
      }
    });
  }

  final AudioEngineGateway engine;
  final AppStore store;

  StreamSubscription<MeterSnapshot>? _meterSub;
  RecordingTrackSelection _trackSelection = RecordingTrackSelection.paired;
  RecordingSampleFormat _sampleFormat = RecordingSampleFormat.pcm24;
  bool _isRecording = false;
  bool _isPaused = false;
  bool _sawActiveInMeters = false;
  String? _activeBaseFilename;
  String? _errorMessage;
  List<RecordingRecord> _library = const [];

  RecordingTrackSelection get trackSelection => _trackSelection;
  RecordingSampleFormat get sampleFormat => _sampleFormat;
  bool get isRecording => _isRecording;
  bool get isPaused => _isPaused;
  String? get activeBaseFilename => _activeBaseFilename;
  String? get errorMessage => _errorMessage;
  String get destinationDir => store.recordingsDirPath;
  List<RecordingRecord> get library => _library;

  Future<void> initialize() async {
    await store.ensureDirectories();
    await refreshLibrary();
  }

  void setTrackSelection(RecordingTrackSelection sel) {
    if (_isRecording) return;
    _trackSelection = sel;
    notifyListeners();
  }

  void setSampleFormat(RecordingSampleFormat fmt) {
    if (_isRecording) return;
    _sampleFormat = fmt;
    notifyListeners();
  }

  Future<void> setDestinationDir(String path) async {
    if (_isRecording) return;
    await store.setRecordingsDir(path);
    await refreshLibrary();
    notifyListeners();
  }

  Future<void> startRecording({
    required LiveRouteMode routeMode,
    required String sourceDeviceName,
    required String outputDeviceName,
    required SoundProfile activeProfile,
  }) async {
    if (_isRecording) return;
    if (routeMode == LiveRouteMode.windowsWholeComputerGated) {
      _errorMessage = 'Phase 5 whole-computer route is gated pending Windows verification.';
      notifyListeners();
      return;
    }

    try {
      await store.ensureDirectories();
      final routeTag = routeMode == LiveRouteMode.loopbackCaptureOnly
          ? 'loopback_capture'
          : routeMode == LiveRouteMode.testSignal
              ? 'test_signal'
              : 'mic';
      final baseName = RecordingRecord.buildSafeBaseFilename(
        timestampUtc: DateTime.now().toUtc(),
        routeTag: routeTag,
        profileName: activeProfile.name,
      );

      await engine.startRecording(
        outputDir: store.recordingsDirPath,
        baseFilename: baseName,
        trackSelection: _trackSelection,
        sampleFormat: _sampleFormat,
        routeMode: routeMode,
        sourceDeviceName: sourceDeviceName,
        outputDeviceName: outputDeviceName,
        activeProfile: activeProfile,
      );

      _activeBaseFilename = baseName;
      _isRecording = true;
      _isPaused = false;
      _sawActiveInMeters = false;
      _errorMessage = null;
      notifyListeners();
    } catch (e) {
      _errorMessage = 'Could not start recording: $e';
      notifyListeners();
    }
  }

  Future<void> pauseRecording() async {
    if (!_isRecording || _isPaused) return;
    await engine.pauseRecording();
    _isPaused = true;
    notifyListeners();
  }

  Future<void> resumeRecording() async {
    if (!_isRecording || !_isPaused) return;
    await engine.resumeRecording();
    _isPaused = false;
    notifyListeners();
  }

  Future<void> stopRecording({String? interruptionReason}) async {
    if (!_isRecording) return;
    await engine.stopRecording(interruptionReason: interruptionReason);
    _isRecording = false;
    _isPaused = false;
    _sawActiveInMeters = false;
    _activeBaseFilename = null;
    await refreshLibrary();
    notifyListeners();
  }

  Future<void> deleteRecording(RecordingRecord record) async {
    try {
      await store.deleteRecording(record);
      await refreshLibrary();
    } catch (e) {
      _errorMessage = 'Could not delete recording: $e';
      notifyListeners();
    }
  }

  void clearError() {
    if (_errorMessage == null) return;
    _errorMessage = null;
    notifyListeners();
  }

  Future<void> refreshLibrary() async {
    _library = await store.scanRecordingLibrary();
    notifyListeners();
  }

  @override
  void dispose() {
    _meterSub?.cancel();
    super.dispose();
  }
}
