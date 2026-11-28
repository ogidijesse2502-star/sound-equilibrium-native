import 'package:flutter/material.dart';

import 'application/live_balance_controller.dart';
import 'application/recording_controller.dart';
import 'application/room_analyzer_controller.dart';
import 'domain/models/platform_capabilities.dart';
import 'infrastructure/audio/audio_engine_factory.dart';
import 'infrastructure/storage/store_factory.dart';
import 'presentation/shell/app_shell.dart';
import 'presentation/theme/app_theme.dart';

/// Platform-safe entry point:
/// - Never imports dart:ffi or dart:io directly so Flutter Web compiles cleanly.
/// - On native targets: binds dart:ffi NativeFfiAudioEngine + LocalJsonStore.
/// - On Flutter Web: uses WebUnavailableAudioEngine + MemoryWebStore and marks
///   Web audio features explicitly unavailable.
Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();

  final store = createPlatformStore();
  await store.ensureDirectories();

  final engine = createPlatformAudioEngine();
  final capabilities = PlatformCapabilities.forCurrentPlatform(
    hasNativeWindowsWasapiStreams: engine.hasPlatformDeviceStreams,
  );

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
