import 'dart:async';

import 'package:flutter/foundation.dart';

import '../domain/models/audio_device.dart';
import '../domain/models/live_engine_state.dart';
import '../domain/models/room_analyzer_models.dart';
import '../domain/services/report_formatter.dart';
import '../infrastructure/audio/audio_engine_gateway.dart';
import '../infrastructure/storage/app_store.dart';

/// Phase 1 Application Controller: Room Analyzer workspace.
/// Handles equipment/room profile, explicit microphone selection, live FFT
/// polling, silence/permission/no-device/disconnect states, named position
/// sampling, session persistence, and copy/export reports.
class RoomAnalyzerController extends ChangeNotifier {
  RoomAnalyzerController({
    required this.engine,
    required this.store,
  });

  final AudioEngineGateway engine;
  final AppStore store;

  SystemProfile _systemProfile = SystemProfile(
    id: 'default-room',
    name: 'Primary Room Setup',
    updatedAtUtc: DateTime.now().toUtc(),
  );
  List<AudioDevice> _inputDevices = const [];
  AudioDevice? _selectedInput;
  AudioPermissionState _permission = AudioPermissionState.granted;
  AudioRouteStatus _status = AudioRouteStatus.idle;
  String? _statusMessage;
  SpectrumReading _liveSpectrum = SpectrumReading.empty();
  List<AnalyzerSession> _savedSessions = const [];
  AnalyzerSession? _activeSession;
  Timer? _fftPollTimer;

  SystemProfile get systemProfile => _systemProfile;
  List<AudioDevice> get inputDevices => _inputDevices;
  AudioDevice? get selectedInput => _selectedInput;
  AudioPermissionState get permission => _permission;
  AudioRouteStatus get status => _status;
  String? get statusMessage => _statusMessage;
  SpectrumReading get liveSpectrum => _liveSpectrum;
  List<AnalyzerSession> get savedSessions => _savedSessions;
  AnalyzerSession? get activeSession => _activeSession;

  Future<void> initialize() async {
    _systemProfile = await store.loadSystemProfile();
    _savedSessions = await store.loadAnalyzerSessions();
    await refreshDevices();
    notifyListeners();
  }

  Future<void> refreshDevices() async {
    final all = await engine.enumerateDevices();
    // Present real microphones separately from the synthetic test signal so
    // test-signal output is never mistaken for live hardware audio.
    _inputDevices = all
        .where((d) =>
            d.kind == AudioDeviceKind.inputMicOrLine ||
            d.kind == AudioDeviceKind.testSignal)
        .toList();
    if (_inputDevices.isEmpty) {
      _selectedInput = null;
      _status = AudioRouteStatus.noDevice;
      _statusMessage = 'No active microphone or capture source found.';
    } else if (_selectedInput == null || !_inputDevices.any((d) => d.id == _selectedInput!.id)) {
      final realMic = _inputDevices.where((d) => d.kind == AudioDeviceKind.inputMicOrLine).firstOrNull;
      _selectedInput = realMic ?? _inputDevices.first;
      if (_status == AudioRouteStatus.noDevice) {
        _status = AudioRouteStatus.idle;
        _statusMessage = null;
      }
    }
    notifyListeners();
  }

  void selectInput(AudioDevice? device) {
    _selectedInput = device;
    notifyListeners();
  }

  void setPermissionState(AudioPermissionState state) {
    _permission = state;
    if (state == AudioPermissionState.denied || state == AudioPermissionState.permanentlyDenied) {
      _status = AudioRouteStatus.permissionDenied;
      _statusMessage = 'Microphone access was denied. Enable microphone permission to analyze room spectrum.';
    }
    notifyListeners();
  }

  Future<void> updateSystemProfile(SystemProfile updated) async {
    _systemProfile = updated;
    await store.saveSystemProfile(updated);
    notifyListeners();
  }

  Future<void> startAnalysis() async {
    if (_permission != AudioPermissionState.granted) {
      _status = AudioRouteStatus.permissionDenied;
      _statusMessage = 'Microphone permission is required before starting room analysis.';
      notifyListeners();
      return;
    }
    if (_selectedInput == null) {
      _status = AudioRouteStatus.noDevice;
      _statusMessage = 'Select a microphone or capture device first.';
      notifyListeners();
      return;
    }
    if (!engine.isNativeLoaded) {
      _status = AudioRouteStatus.error;
      _statusMessage = engine.loadError ?? 'Native audio engine is not loaded.';
      notifyListeners();
      return;
    }

    try {
      _status = AudioRouteStatus.connecting;
      _statusMessage = null;
      notifyListeners();

      final isSynthetic = _selectedInput!.isSyntheticTestSignal;
      await engine.startEngine(
        routeMode: isSynthetic ? LiveRouteMode.testSignal : LiveRouteMode.micMonitor,
        inputDevice: _selectedInput,
        outputDevice: null, // Room Analyzer never plays back captured mic audio
      );

      _activeSession ??= AnalyzerSession(
        id: 'session-${DateTime.now().toUtc().millisecondsSinceEpoch}',
        systemProfileId: _systemProfile.id,
        inputDeviceName: _selectedInput!.name,
        createdAtUtc: DateTime.now().toUtc(),
        samples: const [],
      );

      _status = AudioRouteStatus.running;
      _fftPollTimer?.cancel();
      _fftPollTimer = Timer.periodic(const Duration(milliseconds: 80), (_) {
        _liveSpectrum = engine.readSpectrumSnapshot();
        if (_liveSpectrum.valid && _liveSpectrum.isSilence) {
          _status = AudioRouteStatus.silenceDetected;
          _statusMessage = 'Signal below -75 dBFS (silence or muted input).';
        } else if (_liveSpectrum.valid) {
          _status = AudioRouteStatus.running;
          _statusMessage = null;
        }
        notifyListeners();
      });
      notifyListeners();
    } catch (e) {
      _status = AudioRouteStatus.error;
      _statusMessage = 'Could not start analysis: $e';
      notifyListeners();
    }
  }

  Future<void> stopAnalysis() async {
    _fftPollTimer?.cancel();
    _fftPollTimer = null;
    await engine.stopEngine();
    _status = AudioRouteStatus.idle;
    _statusMessage = null;
    notifyListeners();
  }

  Future<void> capturePositionSample({
    required String positionLabel,
    String notes = '',
  }) async {
    if (!_liveSpectrum.valid) return;
    final sample = PositionSample(
      id: 'pos-${DateTime.now().toUtc().millisecondsSinceEpoch}',
      positionLabel: positionLabel.trim().isEmpty ? 'Position ${(_activeSession?.samples.length ?? 0) + 1}' : positionLabel.trim(),
      capturedAtUtc: DateTime.now().toUtc(),
      lowBandRelDbfs: _liveSpectrum.lowBandRelDbfs,
      midBandRelDbfs: _liveSpectrum.midBandRelDbfs,
      highBandRelDbfs: _liveSpectrum.highBandRelDbfs,
      overallRmsDbfs: _liveSpectrum.overallRmsDbfs,
      peakTonalFreqHz: _liveSpectrum.peakTonalFreqHz,
      peakTonalProminenceDb: _liveSpectrum.peakTonalProminenceDb,
      notes: notes.trim(),
    );

    final base = _activeSession ??
        AnalyzerSession(
          id: 'session-${DateTime.now().toUtc().millisecondsSinceEpoch}',
          systemProfileId: _systemProfile.id,
          inputDeviceName: _selectedInput?.name ?? 'Unknown Input',
          createdAtUtc: DateTime.now().toUtc(),
          samples: const [],
        );
    _activeSession = base.copyWith(samples: [...base.samples, sample]);
    await _persistActiveSession();
    notifyListeners();
  }

  Future<void> startNewSession() async {
    _activeSession = AnalyzerSession(
      id: 'session-${DateTime.now().toUtc().millisecondsSinceEpoch}',
      systemProfileId: _systemProfile.id,
      inputDeviceName: _selectedInput?.name ?? 'Unknown Input',
      createdAtUtc: DateTime.now().toUtc(),
      samples: const [],
    );
    notifyListeners();
  }

  void loadSession(AnalyzerSession session) {
    _activeSession = session;
    notifyListeners();
  }

  String buildMarkdownReport() {
    final session = _activeSession ??
        AnalyzerSession(
          id: 'empty',
          systemProfileId: _systemProfile.id,
          inputDeviceName: _selectedInput?.name ?? 'None',
          createdAtUtc: DateTime.now().toUtc(),
          samples: const [],
        );
    return RoomAnalyzerReportFormatter.formatMarkdown(
      systemProfile: _systemProfile,
      session: session,
    );
  }

  Future<void> _persistActiveSession() async {
    if (_activeSession == null) return;
    final idx = _savedSessions.indexWhere((s) => s.id == _activeSession!.id);
    if (idx >= 0) {
      _savedSessions = [
        ..._savedSessions.sublist(0, idx),
        _activeSession!,
        ..._savedSessions.sublist(idx + 1),
      ];
    } else {
      _savedSessions = [_activeSession!, ..._savedSessions];
    }
    await store.saveAnalyzerSessions(_savedSessions);
  }

  @override
  void dispose() {
    _fftPollTimer?.cancel();
    super.dispose();
  }
}
