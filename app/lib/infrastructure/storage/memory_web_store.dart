import '../../domain/models/recording_models.dart';
import '../../domain/models/room_analyzer_models.dart';
import '../../domain/models/sound_profile.dart';
import 'app_store.dart';

/// Web-safe in-memory store with zero dart:io imports.
/// Local filesystem WAV recording is unavailable on Flutter Web.
class MemoryWebStore implements AppStore {
  SystemProfile _systemProfile = SystemProfile(
    id: 'default-room',
    name: 'Primary Room Setup',
    updatedAtUtc: DateTime.now().toUtc(),
  );
  List<AnalyzerSession> _sessions = const [];
  List<SoundProfile> _customProfiles = const [];

  @override
  String get appDataDirPath => 'web-memory://temporary_session';

  @override
  String get recordingsDirPath => 'Unavailable on Flutter Web (local WAV filesystem required)';

  @override
  bool get isPersistent => false;

  @override
  String? get storageNotice =>
      'Temporary Web Session Storage: custom profiles and Room Analyzer sessions are kept in memory only and will be lost on page reload (IndexedDB persistence is planned for the Phase 6 Web slice).';

  @override
  Future<void> ensureDirectories() async {}

  @override
  Future<void> setRecordingsDir(String path) async {}

  @override
  Future<SystemProfile> loadSystemProfile() async => _systemProfile;

  @override
  Future<void> saveSystemProfile(SystemProfile profile) async {
    _systemProfile = profile;
  }

  @override
  Future<List<AnalyzerSession>> loadAnalyzerSessions() async => _sessions;

  @override
  Future<void> saveAnalyzerSessions(List<AnalyzerSession> sessions) async {
    _sessions = List<AnalyzerSession>.from(sessions);
  }

  @override
  Future<List<SoundProfile>> loadCustomSoundProfiles() async => _customProfiles;

  @override
  Future<void> saveCustomSoundProfiles(List<SoundProfile> customProfiles) async {
    _customProfiles = customProfiles.where((p) => !p.isFactory).toList();
  }

  @override
  Future<List<RecordingRecord>> scanRecordingLibrary() async => const [];

  @override
  Future<void> deleteRecording(RecordingRecord record) async {}
}
