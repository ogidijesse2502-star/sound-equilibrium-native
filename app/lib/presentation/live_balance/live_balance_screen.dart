import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../../application/live_balance_controller.dart';
import '../../domain/models/audio_device.dart';
import '../../domain/models/live_engine_state.dart';
import '../../domain/models/sound_profile.dart';
import '../theme/app_theme.dart';
import 'widgets/advanced_dynamics_drawer.dart';
import 'widgets/eq_bar_strip.dart';
import 'widgets/meter_panel.dart';

/// Phases 2 & 3 Workspace: Live Dynamic Balancing, Sound Profiles & 10-Band EQ.
/// Keeps Dynamic Balance Strength strictly distinct from EQ tone bars, keeps
/// factory profiles read-only, and explicitly gates Phase 5 whole-computer mode.
class LiveBalanceScreen extends StatelessWidget {
  const LiveBalanceScreen({super.key, required this.controller});

  final LiveBalanceController controller;

  @override
  Widget build(BuildContext context) {
    return AnimatedBuilder(
      animation: controller,
      builder: (context, _) {
        final working = controller.workingProfile;
        final caps = controller.capabilities;

        return ListView(
          padding: const EdgeInsets.all(20),
          children: [
            // Header + Primary Live Controls
            Wrap(
              spacing: 12,
              runSpacing: 10,
              crossAxisAlignment: WrapCrossAlignment.center,
              alignment: WrapAlignment.spaceBetween,
              children: [
                const Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(
                      'Live Balance & Sound Profiles',
                      style: TextStyle(fontSize: 22, fontWeight: FontWeight.w700),
                    ),
                    SizedBox(height: 2),
                    Text(
                      '10-Band EQ + Bounded Adaptive Leveler + Stereo Compressor + Output Trim + Final Safety Limiter',
                      style: TextStyle(fontSize: 13, color: AppTheme.textSecondary),
                    ),
                  ],
                ),
                Wrap(
                  spacing: 10,
                  runSpacing: 8,
                  crossAxisAlignment: WrapCrossAlignment.center,
                  children: [
                    Chip(
                      avatar: Icon(
                        controller.isRunning
                            ? (controller.bypass ? Icons.power_off : Icons.graphic_eq)
                            : Icons.stop_circle_outlined,
                        size: 16,
                        color: controller.isRunning
                            ? (controller.bypass ? AppTheme.accentAmber : AppTheme.accentTeal)
                            : AppTheme.textSecondary,
                      ),
                      label: Text(
                        controller.status.label,
                        style: const TextStyle(fontSize: 12, fontWeight: FontWeight.w600),
                      ),
                    ),
                    OutlinedButton.icon(
                      style: OutlinedButton.styleFrom(
                        foregroundColor: controller.bypass ? AppTheme.accentAmber : AppTheme.textPrimary,
                        side: BorderSide(
                          color: controller.bypass ? AppTheme.accentAmber : AppTheme.borderSubtle,
                        ),
                      ),
                      icon: Icon(controller.bypass ? Icons.power_off : Icons.bolt, size: 18),
                      label: Text(controller.bypass ? 'Bypass ON' : 'Bypass'),
                      onPressed: () => controller.setBypass(!controller.bypass),
                    ),
                    FilledButton.icon(
                      style: FilledButton.styleFrom(
                        backgroundColor: controller.isRunning ? AppTheme.accentRed : AppTheme.accentTeal,
                      ),
                      icon: Icon(controller.isRunning ? Icons.stop : Icons.play_arrow),
                      label: Text(controller.isRunning ? 'Stop Engine' : 'Start Live Engine'),
                      onPressed: !controller.canStartSelectedRoute
                          ? null
                          : (controller.isRunning
                              ? controller.stopLiveEngine
                              : controller.startLiveEngine),
                    ),
                  ],
                ),
              ],
            ),
            const SizedBox(height: 12),

            if (controller.statusMessage != null)
              Container(
                margin: const EdgeInsets.only(bottom: 12),
                padding: const EdgeInsets.all(12),
                decoration: BoxDecoration(
                  color: AppTheme.accentAmber.withValues(alpha: 0.14),
                  borderRadius: BorderRadius.circular(8),
                  border: Border.all(color: AppTheme.accentAmber),
                ),
                child: Text(controller.statusMessage!, style: const TextStyle(fontSize: 13)),
              ),

            // Route Mode + Bypass + Loudness-Matched A/B Card
            Card(
              child: Padding(
                padding: const EdgeInsets.all(14),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    const Text(
                      'Audio Route & Real-Time Comparison',
                      style: TextStyle(fontSize: 14, fontWeight: FontWeight.w600),
                    ),
                    const SizedBox(height: 10),
                    Wrap(
                      spacing: 10,
                      runSpacing: 10,
                      crossAxisAlignment: WrapCrossAlignment.center,
                      children: [
                        Tooltip(
                          message: caps.nativeTestSignalDsp.reason,
                          child: ChoiceChip(
                            label: const Text('Built-in Synthetic Test Signal (NOT Live Device)'),
                            selected: controller.routeMode == LiveRouteMode.testSignal,
                            onSelected: caps.nativeTestSignalDsp.supported
                                ? (_) => controller.setRouteMode(LiveRouteMode.testSignal)
                                : null,
                          ),
                        ),
                        Tooltip(
                          message: caps.liveMicBalancing.reason,
                          child: ChoiceChip(
                            label: Text(
                              caps.liveMicBalancing.supported
                                  ? 'Windows Mic / Line-In -> Live DSP'
                                  : 'Mic / Line-In -> Live DSP (Unavailable / Pending Platform Stream)',
                            ),
                            selected: controller.routeMode == LiveRouteMode.micMonitor,
                            onSelected: caps.liveMicBalancing.supported
                                ? (_) => controller.setRouteMode(LiveRouteMode.micMonitor)
                                : null,
                          ),
                        ),
                        Tooltip(
                          message: caps.loopbackCaptureOnly.reason,
                          child: ChoiceChip(
                            label: Text(
                              caps.loopbackCaptureOnly.supported
                                  ? 'Windows Output Loopback (Capture & Record Only)'
                                  : 'Windows Output Loopback (Capture/Record Only — Unavailable)',
                            ),
                            selected: controller.routeMode == LiveRouteMode.loopbackCaptureOnly,
                            onSelected: caps.loopbackCaptureOnly.supported
                                ? (_) => controller.setRouteMode(LiveRouteMode.loopbackCaptureOnly)
                                : null,
                          ),
                        ),
                        Tooltip(
                          message: caps.wholeComputerLiveProcessing.reason,
                          child: ChoiceChip(
                            label: const Text('Experimental Virtual Cable → Physical Output (Phase 5)'),
                            selected: controller.routeMode == LiveRouteMode.windowsWholeComputerGated,
                            onSelected: caps.wholeComputerLiveProcessing.supported
                                ? (_) => controller.setRouteMode(LiveRouteMode.windowsWholeComputerGated)
                                : null,
                          ),
                        ),
                      ],
                    ),
                    if (controller.routeMode == LiveRouteMode.windowsWholeComputerGated) ...[
                      const SizedBox(height: 12),
                      CheckboxListTile(
                        value: controller.wholeComputerConsent,
                        onChanged: controller.isRunning
                            ? null
                            : (value) => controller.setWholeComputerConsent(value ?? false),
                        controlAffinity: ListTileControlAffinity.leading,
                        title: const Text('I consent to route audio from the selected virtual capture endpoint through Sound Equilibrium to the selected physical output.'),
                        subtitle: const Text('This does not change Windows default devices. Stop the stream before changing endpoints. For system-wide audio, Windows playback must be manually set to CABLE Input and manually restored afterward.'),
                      ),
                    ],
                    if (controller.routeMode == LiveRouteMode.micMonitor ||
                        controller.routeMode == LiveRouteMode.windowsWholeComputerGated ||
                        controller.routeMode == LiveRouteMode.loopbackCaptureOnly) ...[
                      const SizedBox(height: 12),
                      Wrap(
                        spacing: 12,
                        runSpacing: 10,
                        crossAxisAlignment: WrapCrossAlignment.center,
                        children: [
                          if (controller.routeMode == LiveRouteMode.micMonitor ||
                              controller.routeMode == LiveRouteMode.windowsWholeComputerGated)
                            SizedBox(
                              width: 300,
                              child: InputDecorator(
                                decoration: InputDecoration(
                                  labelText: controller.routeMode == LiveRouteMode.windowsWholeComputerGated
                                      ? 'Virtual Capture Endpoint (e.g. CABLE Output)'
                                      : 'Input Microphone / Line-In',
                                  border: const OutlineInputBorder(),
                                  isDense: true,
                                  contentPadding: const EdgeInsets.symmetric(horizontal: 12, vertical: 6),
                                ),
                                child: DropdownButtonHideUnderline(
                                  child: DropdownButton<AudioDevice?>(
                                    isExpanded: true,
                                    isDense: true,
                                    value: controller.inputDevices.contains(controller.selectedInput)
                                        ? controller.selectedInput
                                        : null,
                                    items: controller.inputDevices
                                        .map((d) => DropdownMenuItem<AudioDevice?>(
                                              value: d,
                                              child: Text(
                                                '${d.name}${d.isDefault ? " (Default)" : ""}',
                                                overflow: TextOverflow.ellipsis,
                                              ),
                                            ))
                                        .toList(),
                                    onChanged: controller.isRunning ? null : controller.selectInput,
                                  ),
                                ),
                              ),
                            ),
                          SizedBox(
                            width: 320,
                            child: InputDecorator(
                              decoration: InputDecoration(
                                labelText: controller.routeMode == LiveRouteMode.loopbackCaptureOnly
                                    ? 'Output Endpoint to Capture (Loopback Record Only)'
                                    : controller.routeMode == LiveRouteMode.windowsWholeComputerGated
                                        ? 'Physical Render Endpoint (not the virtual capture endpoint)'
                                        : 'Physical Output (Optional Playback — Never Changes OS Default)',
                                border: const OutlineInputBorder(),
                                isDense: true,
                                contentPadding: const EdgeInsets.symmetric(horizontal: 12, vertical: 6),
                              ),
                              child: DropdownButtonHideUnderline(
                                child: DropdownButton<AudioDevice?>(
                                  isExpanded: true,
                                  isDense: true,
                                  value: controller.outputDevices.contains(controller.selectedOutput)
                                      ? controller.selectedOutput
                                      : null,
                                  items: [
                                    if (controller.routeMode == LiveRouteMode.micMonitor)
                                      const DropdownMenuItem<AudioDevice?>(
                                        value: null,
                                        child: Text('None (Capture / Meter / Record Only)'),
                                      ),
                                    ...controller.outputDevices.map(
                                      (d) => DropdownMenuItem<AudioDevice?>(
                                        value: d,
                                        child: Text(
                                          '${d.name}${d.isDefault ? " (Default)" : ""}',
                                          overflow: TextOverflow.ellipsis,
                                        ),
                                      ),
                                    ),
                                  ],
                                  onChanged: controller.isRunning ? null : controller.selectOutput,
                                ),
                              ),
                            ),
                          ),
                          OutlinedButton.icon(
                            icon: const Icon(Icons.refresh, size: 16),
                            label: const Text('Refresh Devices'),
                            onPressed: controller.isRunning ? null : controller.refreshDevices,
                          ),
                        ],
                      ),
                    ],
                    const Divider(height: 22),
                    Wrap(
                      spacing: 16,
                      runSpacing: 10,
                      crossAxisAlignment: WrapCrossAlignment.center,
                      children: [
                        FilterChip(
                          avatar: Icon(
                            controller.bypass ? Icons.power_off : Icons.bolt,
                            size: 16,
                          ),
                          label: Text(controller.bypass ? 'BYPASSED (Dry Pass-Through)' : 'DSP Active'),
                          selected: controller.bypass,
                          selectedColor: AppTheme.accentAmber.withValues(alpha: 0.28),
                          onSelected: controller.setBypass,
                        ),
                        SegmentedButton<AbCompareMode>(
                          segments: const [
                            ButtonSegment(
                              value: AbCompareMode.processed,
                              label: Text('Processed'),
                            ),
                            ButtonSegment(
                              value: AbCompareMode.dryLoudnessMatched,
                              label: Text('Dry (Loudness-Matched A/B)'),
                            ),
                            ButtonSegment(
                              value: AbCompareMode.dryRaw,
                              label: Text('Dry (Raw)'),
                            ),
                          ],
                          selected: {controller.abMode},
                          onSelectionChanged: (set) => controller.setAbMode(set.first),
                        ),
                      ],
                    ),
                  ],
                ),
              ),
            ),
            const SizedBox(height: 14),

            // Live Meters
            MeterPanel(
              meters: controller.meters,
              streamHealth: controller.streamHealth,
              isSyntheticTestSignal: controller.isSyntheticTestSignalActive,
            ),
            const SizedBox(height: 14),

            // Dynamic Balance Strength (Explicitly distinct from EQ bars)
            Card(
              child: Padding(
                padding: const EdgeInsets.all(14),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Row(
                      children: [
                        const Expanded(
                          child: Text(
                            'Automatic Dynamic Balancing (Leveler & Dynamics — Distinct from Tone EQ)',
                            style: TextStyle(fontSize: 14, fontWeight: FontWeight.w600),
                          ),
                        ),
                        Text(
                          working.levelerEnabled
                              ? 'Strength: ${(working.balanceStrength * 100).round()}%  |  +${working.maxBoostDb.toStringAsFixed(0)} / -${working.maxCutDb.toStringAsFixed(0)} dB'
                              : 'Auto Balancing Off (Tone EQ Only)',
                          style: TextStyle(
                            fontSize: 12,
                            color: working.levelerEnabled ? AppTheme.accentTeal : AppTheme.textSecondary,
                            fontFamily: 'monospace',
                          ),
                        ),
                        const SizedBox(width: 8),
                        Switch(
                          value: working.levelerEnabled,
                          onChanged: controller.setLevelerEnabled,
                        ),
                      ],
                    ),
                    const SizedBox(height: 10),
                    Wrap(
                      spacing: 10,
                      runSpacing: 8,
                      children: BalanceStrengthPreset.values.map((preset) {
                        final isMatch = working.levelerEnabled &&
                            working.strengthPreset == preset;
                        return ChoiceChip(
                          label: Text(preset.label),
                          selected: isMatch,
                          onSelected: (_) => controller.applyBalanceStrengthPreset(preset),
                        );
                      }).toList(),
                    ),
                    if (working.levelerEnabled) ...[
                      const SizedBox(height: 10),
                      Row(
                        children: [
                          Expanded(
                            child: _InlineBalanceSlider(
                              label: 'Custom Strength',
                              valueText: '${(working.balanceStrength * 100).round()}%',
                              value: working.balanceStrength,
                              min: 0.0,
                              max: 1.0,
                              onChanged: (v) => controller.updateWorkingProfile(
                                working.copyWith(balanceStrength: v),
                              ),
                            ),
                          ),
                          const SizedBox(width: 12),
                          Expanded(
                            child: _InlineBalanceSlider(
                              label: 'Max Boost',
                              valueText: '+${working.maxBoostDb.toStringAsFixed(1)} dB',
                              value: working.maxBoostDb,
                              min: 0.0,
                              max: 12.0,
                              onChanged: (v) => controller.updateWorkingProfile(
                                working.copyWith(maxBoostDb: v),
                              ),
                            ),
                          ),
                          const SizedBox(width: 12),
                          Expanded(
                            child: _InlineBalanceSlider(
                              label: 'Max Cut',
                              valueText: '-${working.maxCutDb.toStringAsFixed(1)} dB',
                              value: working.maxCutDb,
                              min: 0.0,
                              max: 24.0,
                              onChanged: (v) => controller.updateWorkingProfile(
                                working.copyWith(maxCutDb: v),
                              ),
                            ),
                          ),
                        ],
                      ),
                    ],
                  ],
                ),
              ),
            ),
            const SizedBox(height: 14),

            // Phase 3: Sound Profiles Selector + Unsaved Change Actions
            Card(
              child: Padding(
                padding: const EdgeInsets.all(14),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Row(
                      children: [
                        Text(
                          'Sound Profiles (${controller.selectedProfile.name})',
                          style: const TextStyle(fontSize: 15, fontWeight: FontWeight.w700),
                        ),
                        const SizedBox(width: 10),
                        if (controller.selectedProfile.isFactory)
                          const Chip(
                            label: Text('Factory (Read-Only)', style: TextStyle(fontSize: 11)),
                            visualDensity: VisualDensity.compact,
                          ),
                        if (controller.hasUnsavedChanges) ...[
                          const SizedBox(width: 8),
                          Chip(
                            backgroundColor: AppTheme.accentAmber.withValues(alpha: 0.2),
                            label: const Text(
                              'Unsaved Changes',
                              style: TextStyle(fontSize: 11, color: AppTheme.accentAmber),
                            ),
                            visualDensity: VisualDensity.compact,
                          ),
                        ],
                        const Spacer(),
                        if (controller.hasUnsavedChanges)
                          TextButton(
                            onPressed: controller.resetUnsavedChanges,
                            child: const Text('Reset'),
                          ),
                        if (!controller.selectedProfile.isFactory && controller.hasUnsavedChanges)
                          OutlinedButton(
                            onPressed: controller.saveChangesToSelectedCustomProfile,
                            child: const Text('Update Custom Profile'),
                          ),
                        const SizedBox(width: 8),
                        FilledButton.icon(
                          icon: const Icon(Icons.save_as, size: 16),
                          label: const Text('Save current controls as Custom Profile'),
                          onPressed: () => _showSaveCustomDialog(context),
                        ),
                      ],
                    ),
                    const SizedBox(height: 12),
                    Wrap(
                      spacing: 10,
                      runSpacing: 10,
                      children: controller.allProfiles.map((prof) {
                        final selected = prof.id == controller.selectedProfile.id;
                        return InkWell(
                          onTap: () => controller.selectProfile(prof),
                          borderRadius: BorderRadius.circular(10),
                          child: Container(
                            width: 210,
                            padding: const EdgeInsets.all(10),
                            decoration: BoxDecoration(
                              color: selected
                                  ? AppTheme.accentTeal.withValues(alpha: 0.12)
                                  : AppTheme.bgCanvas,
                              borderRadius: BorderRadius.circular(10),
                              border: Border.all(
                                color: selected ? AppTheme.accentTeal : AppTheme.borderSubtle,
                                width: selected ? 1.5 : 1,
                              ),
                            ),
                            child: Column(
                              crossAxisAlignment: CrossAxisAlignment.start,
                              children: [
                                Row(
                                  children: [
                                    Expanded(
                                      child: Text(
                                        prof.name,
                                        maxLines: 1,
                                        overflow: TextOverflow.ellipsis,
                                        style: const TextStyle(fontSize: 13, fontWeight: FontWeight.w600),
                                      ),
                                    ),
                                    if (!prof.isFactory)
                                      IconButton(
                                        icon: const Icon(Icons.delete_outline, size: 16),
                                        padding: EdgeInsets.zero,
                                        constraints: const BoxConstraints(),
                                        tooltip: 'Delete custom profile',
                                        onPressed: () => controller.deleteCustomProfile(prof.id),
                                      ),
                                  ],
                                ),
                                const SizedBox(height: 6),
                                EqBarStrip(
                                  bandGainsDb: prof.eqBandGainsDb,
                                  eqEnabled: prof.eqEnabled,
                                  onBandChanged: null,
                                  compact: true,
                                ),
                                const SizedBox(height: 6),
                                Row(
                                  children: [
                                    Text(
                                      prof.isFactory ? 'Factory' : 'Custom',
                                      style: const TextStyle(fontSize: 10, color: AppTheme.textSecondary),
                                    ),
                                    const Spacer(),
                                    InkWell(
                                      onTap: () async {
                                        final json = controller.exportProfileJson(prof);
                                        await Clipboard.setData(ClipboardData(text: json));
                                        if (context.mounted) {
                                          ScaffoldMessenger.of(context).showSnackBar(
                                            SnackBar(content: Text('Exported "${prof.name}" JSON to clipboard.')),
                                          );
                                        }
                                      },
                                      child: const Text(
                                        'Export JSON',
                                        style: TextStyle(fontSize: 10, color: AppTheme.accentBlue),
                                      ),
                                    ),
                                  ],
                                ),
                              ],
                            ),
                          ),
                        );
                      }).toList(),
                    ),
                  ],
                ),
              ),
            ),
            const SizedBox(height: 14),

            // 10-Band EQ Slider Bank (with applied native biquad response curve)
            EqBarStrip(
              bandGainsDb: working.eqBandGainsDb,
              eqEnabled: working.eqEnabled,
              evaluatedCurveDb: controller.evaluateWorkingEqCurveDb(
                EqBarStrip.curveProbeFreqsHz,
              ),
              onBandChanged: controller.updateEqBand,
              onToggleEq: controller.setEqEnabled,
              onResetFlat: controller.resetEqFlat,
            ),
            const SizedBox(height: 14),

            // Advanced Dynamics Drawer
            Card(
              child: AdvancedDynamicsPanel(
                profile: working,
                onChanged: controller.updateWorkingProfile,
              ),
            ),
          ],
        );
      },
    );
  }

  Future<void> _showSaveCustomDialog(BuildContext context) async {
    final nameCtrl = TextEditingController(
      text: '${controller.selectedProfile.name} Custom',
    );
    final result = await showDialog<String>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Save Current Controls as Custom Profile'),
        content: TextField(
          controller: nameCtrl,
          autofocus: true,
          decoration: const InputDecoration(
            labelText: 'Custom Profile Name',
            border: OutlineInputBorder(),
          ),
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(ctx), child: const Text('Cancel')),
          FilledButton(
            onPressed: () => Navigator.pop(ctx, nameCtrl.text),
            child: const Text('Save'),
          ),
        ],
      ),
    );
    if (result != null && result.trim().isNotEmpty) {
      await controller.saveCurrentAsCustomProfile(name: result.trim());
    }
  }
}

class _InlineBalanceSlider extends StatelessWidget {
  const _InlineBalanceSlider({
    required this.label,
    required this.valueText,
    required this.value,
    required this.min,
    required this.max,
    required this.onChanged,
  });

  final String label;
  final String valueText;
  final double value;
  final double min;
  final double max;
  final ValueChanged<double> onChanged;

  @override
  Widget build(BuildContext context) {
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Row(
          children: [
            Text(label, style: const TextStyle(fontSize: 11, color: AppTheme.textSecondary)),
            const Spacer(),
            Text(
              valueText,
              style: const TextStyle(fontSize: 11, fontFamily: 'monospace', color: AppTheme.textPrimary),
            ),
          ],
        ),
        SliderTheme(
          data: SliderTheme.of(context).copyWith(
            trackHeight: 3,
            thumbShape: const RoundSliderThumbShape(enabledThumbRadius: 7),
          ),
          child: Slider(
            value: value.clamp(min, max),
            min: min,
            max: max,
            onChanged: onChanged,
          ),
        ),
      ],
    );
  }
}
