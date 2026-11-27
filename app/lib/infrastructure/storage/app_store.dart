import '../../domain/models/recording_models.dart';
import '../../domain/models/room_analyzer_models.dart';
import '../../domain/models/sound_profile.dart';

/// Platform-agnostic persistence interface.
/// Native platforms use LocalJsonStore (dart:io); Web uses MemoryWebStore (no dart:io).
abstract class AppStore {
  String get appDataDirPath;
  String get recordingsDirPath;

  Future<void> ensureDirectories();
  Future<void> setRecordingsDir(String path);

  Future<SystemProfile> loadSystemProfile();
  Future<void> saveSystemProfile(SystemProfile profile);

  Future<List<AnalyzerSession>> loadAnalyzerSessions();
  Future<void> saveAnalyzerSessions(List<AnalyzerSession> sessions);

  Future<List<SoundProfile>> loadCustomSoundProfiles();
  Future<void> saveCustomSoundProfiles(List<SoundProfile> customProfiles);

  Future<List<RecordingRecord>> scanRecordingLibrary();
}
