import 'package:flutter/material.dart';

import '../../application/live_balance_controller.dart';
import '../../application/recording_controller.dart';
import '../../application/room_analyzer_controller.dart';
import '../live_balance/live_balance_screen.dart';
import '../recordings/recordings_screen.dart';
import '../room_analyzer/room_analyzer_screen.dart';
import '../theme/app_theme.dart';

class AppShell extends StatefulWidget {
  const AppShell({
    super.key,
    required this.roomAnalyzerController,
    required this.liveBalanceController,
    required this.recordingController,
  });

  final RoomAnalyzerController roomAnalyzerController;
  final LiveBalanceController liveBalanceController;
  final RecordingController recordingController;

  @override
  State<AppShell> createState() => _AppShellState();
}

class _AppShellState extends State<AppShell> {
  int _selectedIndex = 1; // Default to Live Balance & Profiles workspace

  @override
  Widget build(BuildContext context) {
    final caps = widget.liveBalanceController.capabilities;
    final screens = [
      RoomAnalyzerScreen(controller: widget.roomAnalyzerController),
      LiveBalanceScreen(controller: widget.liveBalanceController),
      RecordingsScreen(
        recordingController: widget.recordingController,
        liveController: widget.liveBalanceController,
      ),
    ];

    return Scaffold(
      body: Row(
        children: [
          NavigationRail(
            extended: MediaQuery.of(context).size.width >= 1100,
            selectedIndex: _selectedIndex,
            onDestinationSelected: (idx) => setState(() => _selectedIndex = idx),
            leading: Padding(
              padding: const EdgeInsets.symmetric(vertical: 16, horizontal: 12),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  const Text(
                    'Sound Equilibrium',
                    style: TextStyle(fontSize: 16, fontWeight: FontWeight.w800, color: AppTheme.accentTeal),
                  ),
                  const SizedBox(height: 4),
                  Text(
                    'Platform: ${caps.platformName}',
                    style: const TextStyle(fontSize: 11, color: AppTheme.textSecondary),
                  ),
                ],
              ),
            ),
            destinations: const [
              NavigationRailDestination(
                icon: Icon(Icons.graphic_eq_outlined),
                selectedIcon: Icon(Icons.graphic_eq),
                label: Text('Room Analyzer'),
              ),
              NavigationRailDestination(
                icon: Icon(Icons.tune_outlined),
                selectedIcon: Icon(Icons.tune),
                label: Text('Live Balance & EQ'),
              ),
              NavigationRailDestination(
                icon: Icon(Icons.library_music_outlined),
                selectedIcon: Icon(Icons.library_music),
                label: Text('Recordings'),
              ),
            ],
          ),
          const VerticalDivider(width: 1),
          Expanded(
            child: Column(
              children: [
                if (!widget.liveBalanceController.store.isPersistent &&
                    widget.liveBalanceController.store.storageNotice != null)
                  Container(
                    width: double.infinity,
                    padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 10),
                    color: AppTheme.accentAmber.withValues(alpha: 0.16),
                    child: Row(
                      children: [
                        const Icon(Icons.info_outline, size: 18, color: AppTheme.accentAmber),
                        const SizedBox(width: 10),
                        Expanded(
                          child: Text(
                            widget.liveBalanceController.store.storageNotice!,
                            style: const TextStyle(fontSize: 12, color: AppTheme.textPrimary),
                          ),
                        ),
                      ],
                    ),
                  ),
                Expanded(child: screens[_selectedIndex]),
              ],
            ),
          ),
        ],
      ),
    );
  }
}
