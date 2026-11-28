import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../../application/room_analyzer_controller.dart';
import '../../domain/models/audio_device.dart';
import '../theme/app_theme.dart';
import 'widgets/spectrum_painter.dart';

/// Phase 1 Workspace: Room Analyzer.
/// Strictly kept separate from SoundProfile live EQ/dynamics settings.
class RoomAnalyzerScreen extends StatefulWidget {
  const RoomAnalyzerScreen({super.key, required this.controller});

  final RoomAnalyzerController controller;

  @override
  State<RoomAnalyzerScreen> createState() => _RoomAnalyzerScreenState();
}

class _RoomAnalyzerScreenState extends State<RoomAnalyzerScreen> {
  final _positionLabelCtrl = TextEditingController(text: 'Desk Center');
  final _positionNotesCtrl = TextEditingController();
  final _speakersCtrl = TextEditingController();
  final _microphoneCtrl = TextEditingController();
  final _roomNotesCtrl = TextEditingController();

  @override
  void initState() {
    super.initState();
    _syncRoomFields();
  }

  void _syncRoomFields() {
    final p = widget.controller.systemProfile;
    _speakersCtrl.text = p.speakers;
    _microphoneCtrl.text = p.microphone;
    _roomNotesCtrl.text = p.roomNotes;
  }

  @override
  void dispose() {
    _positionLabelCtrl.dispose();
    _positionNotesCtrl.dispose();
    _speakersCtrl.dispose();
    _microphoneCtrl.dispose();
    _roomNotesCtrl.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    return AnimatedBuilder(
      animation: widget.controller,
      builder: (context, _) {
        final ctrl = widget.controller;
        final isRunning = ctrl.status == AudioRouteStatus.running ||
            ctrl.status == AudioRouteStatus.silenceDetected;

        return ListView(
          padding: const EdgeInsets.all(20),
          children: [
            Row(
              children: [
                const Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(
                      'Room Analyzer (Phase 1)',
                      style: TextStyle(fontSize: 22, fontWeight: FontWeight.w700),
                    ),
                    SizedBox(height: 2),
                    Text(
                      'Compare relative Low / Mid / High room balance across listening positions. Uncalibrated dBFS only.',
                      style: TextStyle(fontSize: 13, color: AppTheme.textSecondary),
                    ),
                  ],
                ),
                const Spacer(),
                OutlinedButton.icon(
                  icon: const Icon(Icons.copy_all, size: 16),
                  label: const Text('Copy Markdown Report'),
                  onPressed: () async {
                    final report = ctrl.buildMarkdownReport();
                    await Clipboard.setData(ClipboardData(text: report));
                    if (context.mounted) {
                      ScaffoldMessenger.of(context).showSnackBar(
                        const SnackBar(content: Text('Room Analyzer Markdown report copied to clipboard.')),
                      );
                    }
                  },
                ),
              ],
            ),
            const SizedBox(height: 16),
            if (ctrl.statusMessage != null)
              Container(
                margin: const EdgeInsets.only(bottom: 12),
                padding: const EdgeInsets.all(12),
                decoration: BoxDecoration(
                  color: AppTheme.accentAmber.withValues(alpha: 0.14),
                  borderRadius: BorderRadius.circular(8),
                  border: Border.all(color: AppTheme.accentAmber),
                ),
                child: Text(ctrl.statusMessage!, style: const TextStyle(fontSize: 13)),
              ),

            // Capture Controls
            Card(
              child: Padding(
                padding: const EdgeInsets.all(14),
                child: Wrap(
                  spacing: 12,
                  runSpacing: 10,
                  crossAxisAlignment: WrapCrossAlignment.center,
                  children: [
                    SizedBox(
                      width: 340,
                      child: InputDecorator(
                        decoration: const InputDecoration(
                          labelText: 'Capture Microphone / Source',
                          border: OutlineInputBorder(),
                          isDense: true,
                          contentPadding: EdgeInsets.symmetric(horizontal: 12, vertical: 6),
                        ),
                        child: DropdownButtonHideUnderline(
                          child: DropdownButton<AudioDevice>(
                            isExpanded: true,
                            isDense: true,
                            value: ctrl.inputDevices.contains(ctrl.selectedInput)
                                ? ctrl.selectedInput
                                : null,
                            items: ctrl.inputDevices
                                .map((d) => DropdownMenuItem(
                                      value: d,
                                      child: Text(d.name, overflow: TextOverflow.ellipsis),
                                    ))
                                .toList(),
                            onChanged: isRunning ? null : ctrl.selectInput,
                          ),
                        ),
                      ),
                    ),
                    FilledButton.icon(
                      icon: Icon(isRunning ? Icons.stop : Icons.graphic_eq),
                      label: Text(isRunning ? 'Stop Analysis' : 'Start Live Spectrum'),
                      onPressed: isRunning ? ctrl.stopAnalysis : ctrl.startAnalysis,
                    ),
                    OutlinedButton.icon(
                      icon: const Icon(Icons.refresh, size: 16),
                      label: const Text('Refresh Devices'),
                      onPressed: ctrl.refreshDevices,
                    ),
                    OutlinedButton.icon(
                      icon: const Icon(Icons.add_box_outlined, size: 16),
                      label: const Text('New Session'),
                      onPressed: ctrl.startNewSession,
                    ),
                  ],
                ),
              ),
            ),
            const SizedBox(height: 14),

            // Live Spectrum Chart
            SpectrumChart(reading: ctrl.liveSpectrum),
            const SizedBox(height: 14),

            // Relative Band Summary & Capture Position Sample
            Card(
              child: Padding(
                padding: const EdgeInsets.all(14),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    const Text(
                      'Capture Named Listening Position Sample (Relative Uncalibrated dBFS)',
                      style: TextStyle(fontSize: 14, fontWeight: FontWeight.w600),
                    ),
                    const SizedBox(height: 10),
                    Row(
                      children: [
                        _BandChip('Low (20-250 Hz)', ctrl.liveSpectrum.lowBandRelDbfs),
                        const SizedBox(width: 10),
                        _BandChip('Mid (250-2k Hz)', ctrl.liveSpectrum.midBandRelDbfs),
                        const SizedBox(width: 10),
                        _BandChip('High (2k-20k Hz)', ctrl.liveSpectrum.highBandRelDbfs),
                      ],
                    ),
                    const SizedBox(height: 12),
                    Row(
                      children: [
                        Expanded(
                          child: TextField(
                            controller: _positionLabelCtrl,
                            decoration: const InputDecoration(
                              labelText: 'Position Label (e.g. Desk Center, Back Corner)',
                              border: OutlineInputBorder(),
                              isDense: true,
                            ),
                          ),
                        ),
                        const SizedBox(width: 10),
                        Expanded(
                          child: TextField(
                            controller: _positionNotesCtrl,
                            decoration: const InputDecoration(
                              labelText: 'Notes (optional)',
                              border: OutlineInputBorder(),
                              isDense: true,
                            ),
                          ),
                        ),
                        const SizedBox(width: 10),
                        FilledButton.icon(
                          icon: const Icon(Icons.pin_drop),
                          label: const Text('Capture Sample'),
                          onPressed: ctrl.liveSpectrum.valid
                              ? () => ctrl.capturePositionSample(
                                    positionLabel: _positionLabelCtrl.text,
                                    notes: _positionNotesCtrl.text,
                                  )
                              : null,
                        ),
                      ],
                    ),
                  ],
                ),
              ),
            ),
            const SizedBox(height: 14),

            // Captured Positions Comparison Table
            if ((ctrl.activeSession?.samples.isNotEmpty ?? false))
              Card(
                child: Padding(
                  padding: const EdgeInsets.all(14),
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      const Text(
                        'Position Comparison (Uncalibrated Relative dBFS)',
                        style: TextStyle(fontSize: 14, fontWeight: FontWeight.w600),
                      ),
                      const SizedBox(height: 8),
                      DataTable(
                        columns: const [
                          DataColumn(label: Text('Position')),
                          DataColumn(label: Text('Low dBFS')),
                          DataColumn(label: Text('Mid dBFS')),
                          DataColumn(label: Text('High dBFS')),
                          DataColumn(label: Text('Peak Tone')),
                        ],
                        rows: ctrl.activeSession!.samples
                            .map(
                              (s) => DataRow(
                                cells: [
                                  DataCell(Text(s.positionLabel)),
                                  DataCell(Text(s.lowBandRelDbfs.toStringAsFixed(1))),
                                  DataCell(Text(s.midBandRelDbfs.toStringAsFixed(1))),
                                  DataCell(Text(s.highBandRelDbfs.toStringAsFixed(1))),
                                  DataCell(Text('${s.peakTonalFreqHz.toStringAsFixed(0)} Hz')),
                                ],
                              ),
                            )
                            .toList(),
                      ),
                    ],
                  ),
                ),
              ),
            const SizedBox(height: 14),

            // Equipment / Room SystemProfile (Strictly separate from SoundProfile)
            Card(
              child: Padding(
                padding: const EdgeInsets.all(14),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    const Text(
                      'Equipment & Room Profile (SystemProfile — Separate from Sound EQ Profiles)',
                      style: TextStyle(fontSize: 14, fontWeight: FontWeight.w600),
                    ),
                    const SizedBox(height: 10),
                    Row(
                      children: [
                        Expanded(
                          child: TextField(
                            controller: _speakersCtrl,
                            decoration: const InputDecoration(
                              labelText: 'Speakers / Monitors',
                              border: OutlineInputBorder(),
                              isDense: true,
                            ),
                          ),
                        ),
                        const SizedBox(width: 10),
                        Expanded(
                          child: TextField(
                            controller: _microphoneCtrl,
                            decoration: const InputDecoration(
                              labelText: 'Microphone',
                              border: OutlineInputBorder(),
                              isDense: true,
                            ),
                          ),
                        ),
                        const SizedBox(width: 10),
                        Expanded(
                          child: TextField(
                            controller: _roomNotesCtrl,
                            decoration: const InputDecoration(
                              labelText: 'Room Size / Placement Notes',
                              border: OutlineInputBorder(),
                              isDense: true,
                            ),
                          ),
                        ),
                        const SizedBox(width: 10),
                        OutlinedButton(
                          onPressed: () {
                            ctrl.updateSystemProfile(
                              ctrl.systemProfile.copyWith(
                                speakers: _speakersCtrl.text,
                                microphone: _microphoneCtrl.text,
                                roomNotes: _roomNotesCtrl.text,
                                updatedAtUtc: DateTime.now().toUtc(),
                              ),
                            );
                          },
                          child: const Text('Save Room Info'),
                        ),
                      ],
                    ),
                  ],
                ),
              ),
            ),
          ],
        );
      },
    );
  }
}

class _BandChip extends StatelessWidget {
  const _BandChip(this.label, this.db);

  final String label;
  final double db;

  @override
  Widget build(BuildContext context) {
    return Container(
      padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 8),
      decoration: BoxDecoration(
        color: AppTheme.bgCanvas,
        borderRadius: BorderRadius.circular(8),
        border: Border.all(color: AppTheme.borderSubtle),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text(label, style: const TextStyle(fontSize: 11, color: AppTheme.textSecondary)),
          const SizedBox(height: 2),
          Text(
            '${db.toStringAsFixed(1)} dBFS',
            style: const TextStyle(fontSize: 15, fontWeight: FontWeight.w700, fontFamily: 'monospace'),
          ),
        ],
      ),
    );
  }
}
