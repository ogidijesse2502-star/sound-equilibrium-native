import 'dart:io';

import 'package:path/path.dart' as p;

import 'app_store.dart';
import 'local_json_store.dart';

AppStore createPlatformStoreImpl() {
  final home = Platform.environment['USERPROFILE'] ??
      Platform.environment['HOME'] ??
      Directory.current.path;
  return LocalJsonStore(
    appDataDirPath: p.join(home, '.sound_equilibrium', 'app_data'),
    defaultRecordingsDirPath: p.join(home, 'SoundEquilibriumRecordings'),
  );
}
