import 'dart:async';
import 'dart:convert';

import 'package:flutter/foundation.dart';

import '../domain/models/audio_device.dart';
import '../domain/models/live_engine_state.dart';
import '../domain/models/platform_capabilities.dart';
import '../domain/models/sound_profile.dart';
import '../domain/services/schema_migrator.dart';
import '../infrastructure/audio/audio_engine_gateway.dart';
import '../infrastructure/storage/app_store.dart';

/// Phase 2 & Phase 3 Application Controller: Live Dynamic Balancing & SoundProfiles.
/// Enforces atomic profile updates (EQ + dynamics together), factory profile
/// immutability, explicit unsaved-change tracking, bypass, and loudness-matched A/B.
class LiveBalanceController extends ChangeNotifier {
  LiveBalanceController({
    required this.engine,
    required this.store,
    required this.capabilities,
  })  : _routeMode = capabilities.liveMicBalancing.supported
            ? LiveRouteMode.micMonitor
            : LiveRouteMode.testSignal,
        _workingProfile = SoundProfile.factoryProfiles.first,
        _selectedProfile = SoundProfile.factoryProfiles.first {
    if (!engine.isNativeLoaded && engine.loadError != null) {
      _statusMessage = engine.loadError;
    }
    _meterSub = engine.meterStream.listen((frame) {
      _meters = frame;
      if (engine.hasPlatformDeviceStreams && _routeMode != LiveRouteMode.testSignal) {
        _streamHealth = engine.readStreamHealth();
        if (_streamHealth.state == NativeStreamState.deviceLost) {
          _status = AudioRouteStatus.deviceDisconnected;
          _statusMessage =
              'Audio device disconnected (bounded recovery exhausted: ${_streamHealth.recoveryAttempts} attempts). Reconnect device and click Start Live Engine.';
        } else if (_streamHealth.state == NativeStreamState.recovering) {
          _status = AudioRouteStatus.recovering;
          _statusMessage =
              'Audio device interrupted — attempting bounded recovery (${_streamHealth.recoveryAttempts}/3)...';
        }
      }
      notifyListeners();
    });
  }

  final AudioEngineGateway engine;
  final AppStore store;
  final PlatformCapabilities capabilities;

  StreamSubscription<MeterSnapshot>? _meterSub;
  List<AudioDevice> _devices = const [];
  AudioDevice? _selectedInput;
  AudioDevice? _selectedOutput;
  LiveRouteMode _routeMode;
  AudioRouteStatus _status = AudioRouteStatus.idle;
  String? _statusMessage;
  StreamHealthStats _streamHealth = const StreamHealthStats();
  bool _hasInitializedOutput = false;

  List<SoundProfile> _customProfiles = const [];
  SoundProfile _selectedProfile;
  SoundProfile _workingProfile;
  bool _bypass = false;
  bool _wholeComputerConsent = false;
  AbCompareMode _abMode = AbCompareMode.processed;
  MeterSnapshot _meters = const MeterSnapshot();

  List<AudioDevice> get inputDevices =>
      _devices.where((d) => d.kind == AudioDeviceKind.inputMicOrLine).toList();
  List<AudioDevice> get outputDevices =>
      _devices.where((d) => d.kind == AudioDeviceKind.outputPhysical).toList();
  AudioDevice? get selectedInput => _selectedInput;
  AudioDevice? get selectedOutput => _selectedOutput;
  LiveRouteMode get routeMode => _routeMode;
  AudioRouteStatus get status => _status;
  String? get statusMessage => _statusMessage;
  StreamHealthStats get streamHealth => _streamHealth;
  bool get isSyntheticTestSignalActive =>
      isRunning && _routeMode == LiveRouteMode.testSignal;

  List<SoundProfile> get factoryProfiles => SoundProfile.factoryProfiles;
  List<SoundProfile> get customProfiles => _customProfiles;
  List<SoundProfile> get allProfiles => [...factoryProfiles, ...customProfiles];

  SoundProfile get selectedProfile => _selectedProfile;
  SoundProfile get workingProfile => _workingProfile;
  bool get hasUnsavedChanges => !_workingProfile.dspEquals(_selectedProfile);
  bool get bypass => _bypass;
  bool get wholeComputerConsent => _wholeComputerConsent;
  AbCompareMode get abMode => _abMode;
  MeterSnapshot get meters => _meters;
  bool get isRunning => _status == AudioRouteStatus.running || _status == AudioRouteStatus.bypassed;

  bool get canStartSelectedRoute {
    return switch (_routeMode) {
      LiveRouteMode.testSignal => capabilities.nativeTestSignalDsp.supported,
      LiveRouteMode.micMonitor => capabilities.liveMicBalancing.supported,
      LiveRouteMode.loopbackCaptureOnly => capabilities.loopbackCaptureOnly.supported,
      LiveRouteMode.windowsWholeComputerGated => capabilities.wholeComputerLiveProcessing.supported && _wholeComputerConsent,
    };
  }

  Future<void> initialize() async {
    _customProfiles = await store.loadCustomSoundProfiles();
    await refreshDevices();
    _pushStateToNative();
    notifyListeners();
  }

  Future<void> refreshDevices() async {
    _devices = await engine.enumerateDevices();
    if (_selectedInput == null || !inputDevices.any((d) => d.id == _selectedInput!.id)) {
      _selectedInput = inputDevices.where((d) => d.isDefault).firstOrNull ?? inputDevices.firstOrNull;
    }
    if (!_hasInitializedOutput) {
      // Pre-select the current Windows default output (read-only; never changes OS defaults).
      _selectedOutput = outputDevices.where((d) => d.isDefault).firstOrNull ?? outputDevices.firstOrNull;
      _hasInitializedOutput = true;
    } else if (_selectedOutput != null && !outputDevices.any((d) => d.id == _selectedOutput!.id)) {
      _selectedOutput = null;
    }
    notifyListeners();
  }

  void setRouteMode(LiveRouteMode mode) {
    if (mode == LiveRouteMode.windowsWholeComputerGated &&
        !capabilities.wholeComputerLiveProcessing.supported) {
      _statusMessage = capabilities.wholeComputerLiveProcessing.reason;
      notifyListeners();
      return;
    }
    if (mode == LiveRouteMode.loopbackCaptureOnly &&
        !capabilities.loopbackCaptureOnly.supported) {
      _statusMessage = capabilities.loopbackCaptureOnly.reason;
      notifyListeners();
      return;
    }
    if (mode == LiveRouteMode.micMonitor &&
        !capabilities.liveMicBalancing.supported) {
      _statusMessage = capabilities.liveMicBalancing.reason;
      notifyListeners();
      return;
    }
    if (mode == LiveRouteMode.testSignal &&
        !capabilities.nativeTestSignalDsp.supported) {
      _statusMessage = capabilities.nativeTestSignalDsp.reason;
      notifyListeners();
      return;
    }
    if (isRunning && mode != _routeMode) {
      unawaited(stopLiveEngine());
    }
    if (mode != _routeMode) _wholeComputerConsent = false;
    _routeMode = mode;
    if (mode == LiveRouteMode.loopbackCaptureOnly && _selectedOutput == null) {
      _selectedOutput = outputDevices.where((d) => d.isDefault).firstOrNull ?? outputDevices.firstOrNull;
    }
    _statusMessage = null;
    notifyListeners();
  }

  void setWholeComputerConsent(bool value) {
    _wholeComputerConsent = value;
    notifyListeners();
  }

  void selectInput(AudioDevice? d) {
    _selectedInput = d;
    notifyListeners();
  }

  void selectOutput(AudioDevice? d) {
    _selectedOutput = d;
    notifyListeners();
  }

  Future<void> startLiveEngine() async {
    if (_routeMode == LiveRouteMode.windowsWholeComputerGated && !_wholeComputerConsent) {
      _status = AudioRouteStatus.error;
      _statusMessage = 'Confirm the virtual-audio routing consent before starting.';
      notifyListeners();
      return;
    }
    if (!engine.isNativeLoaded) {
      _status = AudioRouteStatus.error;
      _statusMessage = engine.loadError ?? 'Native engine unavailable.';
      notifyListeners();
      return;
    }

    try {
      _pushStateToNative();
      await engine.startEngine(
        routeMode: _routeMode,
        inputDevice: _selectedInput,
        outputDevice: _selectedOutput,
        wholeComputerConsent: _wholeComputerConsent,
      );
      _status = _bypass ? AudioRouteStatus.bypassed : AudioRouteStatus.running;
      _statusMessage = null;
      notifyListeners();
    } catch (e) {
      _wholeComputerConsent = false;
      _status = AudioRouteStatus.error;
      _statusMessage = '$e';
      notifyListeners();
    }
  }

  Future<void> stopLiveEngine() async {
    await engine.stopEngine();
    _wholeComputerConsent = false; // consent is deliberately per activation
    _status = AudioRouteStatus.idle;
    notifyListeners();
  }

  /// Atomically applies both EQ and dynamics from a named profile.
  void selectProfile(SoundProfile profile) {
    _selectedProfile = profile;
    _workingProfile = profile.copyWith();
    _pushStateToNative();
    notifyListeners();
  }

  void setBypass(bool value) {
    _bypass = value;
    if (isRunning) {
      _status = _bypass ? AudioRouteStatus.bypassed : AudioRouteStatus.running;
    }
    _pushStateToNative();
    notifyListeners();
  }

  void setAbMode(AbCompareMode mode) {
    _abMode = mode;
    _pushStateToNative();
    notifyListeners();
  }

  /// Sets Balance Strength preset (Gentle / Balanced / Strong / Custom) independently of EQ bars.
  /// Explicitly enables the adaptive leveler when the user selects an active strength preset.
  /// Selecting Custom preserves the user's current custom dynamics values instead of overwriting them.
  void applyBalanceStrengthPreset(BalanceStrengthPreset preset) {
    if (preset == BalanceStrengthPreset.custom) {
      _workingProfile = _workingProfile.copyWith(levelerEnabled: true);
    } else {
      _workingProfile = _workingProfile.copyWith(
        levelerEnabled: true,
        balanceStrength: preset.defaultStrength,
        maxBoostDb: preset.defaultMaxBoostDb,
        maxCutDb: preset.defaultMaxCutDb,
      );
    }
    _pushStateToNative();
    notifyListeners();
  }

  void setLevelerEnabled(bool enabled) {
    _workingProfile = _workingProfile.copyWith(levelerEnabled: enabled);
    _pushStateToNative();
    notifyListeners();
  }

  void setEqEnabled(bool enabled) {
    _workingProfile = _workingProfile.copyWith(eqEnabled: enabled);
    _pushStateToNative();
    notifyListeners();
  }

  void resetEqFlat() {
    _workingProfile = _workingProfile.copyWith(
      eqBandGainsDb: List<double>.filled(SoundProfile.eqBandCount, 0.0),
    );
    _pushStateToNative();
    notifyListeners();
  }

  /// Evaluates the exact applied 10-band biquad EQ transfer curve (in dB) for the
  /// current working profile via the native engine gateway so the visible EQ curve
  /// matches the applied DSP filter bank.
  List<double> evaluateWorkingEqCurveDb(List<double> freqsHz) {
    if (!_workingProfile.eqEnabled) {
      return List<double>.filled(freqsHz.length, 0.0);
    }
    return engine.evaluateEqCurveDb(_workingProfile, freqsHz);
  }

  void updateEqBand(int bandIndex, double gainDb) {
    if (bandIndex < 0 || bandIndex >= 10) return;
    final nextBands = List<double>.from(_workingProfile.eqBandGainsDb);
    nextBands[bandIndex] = gainDb.clamp(-12.0, 12.0);
    _workingProfile = _workingProfile.copyWith(eqBandGainsDb: nextBands);
    _pushStateToNative();
    notifyListeners();
  }

  void updateWorkingProfile(SoundProfile updated) {
    _workingProfile = updated.sanitized();
    _pushStateToNative();
    notifyListeners();
  }

  void resetUnsavedChanges() {
    _workingProfile = _selectedProfile.copyWith();
    _pushStateToNative();
    notifyListeners();
  }

  /// One-action save of current EQ + dynamics as a custom profile.
  /// Never overwrites read-only factory profiles.
  Future<SoundProfile> saveCurrentAsCustomProfile({
    required String name,
    String description = 'Saved from Live Balance controls',
  }) async {
    final created = _workingProfile.duplicateAsCustom(
      newId: 'custom-${DateTime.now().toUtc().millisecondsSinceEpoch}',
      newName: name.trim().isEmpty ? 'Custom Profile' : name.trim(),
    ).copyWith(description: description);

    _customProfiles = [..._customProfiles, created];
    _selectedProfile = created;
    _workingProfile = created.copyWith();
    await store.saveCustomSoundProfiles(_customProfiles);
    _pushStateToNative();
    notifyListeners();
    return created;
  }

  Future<void> saveChangesToSelectedCustomProfile() async {
    if (_selectedProfile.isFactory) {
      throw StateError('Factory profiles are read-only. Save as a Custom profile instead.');
    }
    final updated = _workingProfile.copyWith(id: _selectedProfile.id, isFactory: false);
    _customProfiles = _customProfiles.map((p) => p.id == updated.id ? updated : p).toList();
    _selectedProfile = updated;
    _workingProfile = updated.copyWith();
    await store.saveCustomSoundProfiles(_customProfiles);
    _pushStateToNative();
    notifyListeners();
  }

  Future<SoundProfile> duplicateProfile(SoundProfile source, {String? customName}) async {
    final copy = source.duplicateAsCustom(
      newId: 'custom-${DateTime.now().toUtc().millisecondsSinceEpoch}',
      newName: customName ?? '${source.name} (Copy)',
    );
    _customProfiles = [..._customProfiles, copy];
    await store.saveCustomSoundProfiles(_customProfiles);
    notifyListeners();
    return copy;
  }

  Future<void> renameCustomProfile(String id, String newName) async {
    _customProfiles = _customProfiles.map((p) {
      if (p.id == id && !p.isFactory) {
        return p.copyWith(name: newName);
      }
      return p;
    }).toList();
    if (_selectedProfile.id == id) {
      _selectedProfile = _selectedProfile.copyWith(name: newName);
      _workingProfile = _workingProfile.copyWith(name: newName);
    }
    await store.saveCustomSoundProfiles(_customProfiles);
    notifyListeners();
  }

  Future<void> deleteCustomProfile(String id) async {
    final target = _customProfiles.where((p) => p.id == id).firstOrNull;
    if (target == null || target.isFactory) return;
    _customProfiles = _customProfiles.where((p) => p.id != id).toList();
    if (_selectedProfile.id == id) {
      selectProfile(factoryProfiles.first);
    }
    await store.saveCustomSoundProfiles(_customProfiles);
    notifyListeners();
  }

  String exportProfileJson(SoundProfile profile) {
    const encoder = JsonEncoder.withIndent('  ');
    return encoder.convert(profile.toJson());
  }

  Future<SoundProfile> importProfileJson(String rawJson) async {
    final map = jsonDecode(rawJson) as Map<String, dynamic>;
    final migrated = SchemaMigrator.migrateSoundProfileJson(map);
    final imported = SoundProfile.fromJson(migrated).duplicateAsCustom(
      newId: 'custom-import-${DateTime.now().toUtc().millisecondsSinceEpoch}',
      newName: '${migrated['name'] ?? 'Imported'} (Imported)',
    );
    _customProfiles = [..._customProfiles, imported];
    await store.saveCustomSoundProfiles(_customProfiles);
    notifyListeners();
    return imported;
  }

  void _pushStateToNative() {
    engine.applyDspState(
      profile: _workingProfile,
      bypass: _bypass,
      abMode: _abMode,
    );
  }

  @override
  void dispose() {
    _meterSub?.cancel();
    super.dispose();
  }
}
