import 'dart:io';

import 'package:flutter/material.dart';
import 'package:path/path.dart' as p;

import 'application/live_balance_controller.dart';
import 'application/recording_controller.dart';
import 'application/room_analyzer_controller.dart';
import 'domain/models/platform_capabilities.dart';
import 'infrastructure/audio/native_ffi_engine.dart';
import 'infrastructure/storage/local_json_store.dart';
import 'presentation/shell/app_shell.dart';
import 'presentation/theme/app_theme.dart';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();

  final home = Platform.environment['USERPROFILE'] ??
      Platform.environment['HOME'] ??
      Directory.current.path;

  final store = LocalJsonStore(
    appDataDirPath: p.join(home, '.sound_equilibrium', 'app_data'),
    defaultRecordingsDirPath: p.join(home, 'SoundEquilibriumRecordings'),
  );
  await store.ensureDirectories();

  final engine = NativeFfiAudioEngine();
  final capabilities = PlatformCapabilities.forCurrentPlatform();

  final roomAnalyzerController = RoomAnalyzerController(engine: engine, store: store);
  final liveBalanceController = LiveBalanceController(
    engine: engine,
    store: store,
    capabilities: capabilities,
  );
  final recordingController = RecordingController(engine: engine, store: store);

  await roomAnalyzerController.initialize();
  await liveBalanceController.initialize();
  await recordingController.initialize();

  runApp(
    SoundEquilibriumApp(
      roomAnalyzerController: roomAnalyzerController,
      liveBalanceController: liveBalanceController,
      recordingController: recordingController,
    ),
  );
}

class SoundEquilibriumApp extends StatelessWidget {
  const SoundEquilibriumApp({
    super.key,
    required this.roomAnalyzerController,
    required this.liveBalanceController,
    required this.recordingController,
  });

  final RoomAnalyzerController roomAnalyzerController;
  final LiveBalanceController liveBalanceController;
  final RecordingController recordingController;

  @override
  Widget build(BuildContext context) {
    return MaterialApp(
      title: 'Sound Equilibrium',
      debugShowCheckedModeBanner: false,
      theme: AppTheme.darkStudio(),
      home: AppShell(
        roomAnalyzerController: roomAnalyzerController,
        liveBalanceController: liveBalanceController,
        recordingController: recordingController,
      ),
    );
  }
}
