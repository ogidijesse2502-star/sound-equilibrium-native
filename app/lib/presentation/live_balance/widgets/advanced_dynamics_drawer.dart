import 'package:flutter/material.dart';

import '../../../domain/models/sound_profile.dart';
import '../../theme/app_theme.dart';

/// Advanced Dynamics Drawer (Phase 2 & 3).
/// Exposes bounded leveler, compressor, headroom trim, attenuation-only output
/// trim (<= 0 dB), and post-gain safety limiter controls without cluttering the
/// main novice-friendly workspace.
class AdvancedDynamicsPanel extends StatelessWidget {
  const AdvancedDynamicsPanel({
    super.key,
    required this.profile,
    required this.onChanged,
  });

  final SoundProfile profile;
  final ValueChanged<SoundProfile> onChanged;

  @override
  Widget build(BuildContext context) {
    return ExpansionTile(
      title: const Text(
        'Advanced Dynamics & Gain Staging',
        style: TextStyle(fontSize: 14, fontWeight: FontWeight.w600),
      ),
      subtitle: const Text(
        'Leveler limits, noise-gate floor, stereo-linked compressor, safety limiter ceiling & attenuation-only trim',
        style: TextStyle(fontSize: 12, color: AppTheme.textSecondary),
      ),
      childrenPadding: const EdgeInsets.fromLTRB(16, 4, 16, 16),
      children: [
        Wrap(
          spacing: 16,
          runSpacing: 8,
          children: [
            _SwitchChip(
              label: '10-Band EQ',
              value: profile.eqEnabled,
              onChanged: (v) => onChanged(profile.copyWith(eqEnabled: v)),
            ),
            _SwitchChip(
              label: 'Adaptive Leveler',
              value: profile.levelerEnabled,
              onChanged: (v) => onChanged(profile.copyWith(levelerEnabled: v)),
            ),
            _SwitchChip(
              label: 'Stereo Compressor',
              value: profile.compEnabled,
              onChanged: (v) => onChanged(profile.copyWith(compEnabled: v)),
            ),
            _SwitchChip(
              label: 'Post-Gain Safety Limiter',
              value: profile.limiterEnabled,
              onChanged: (v) => onChanged(profile.copyWith(limiterEnabled: v)),
            ),
          ],
        ),
        const Divider(height: 24),
        _ParamSlider(
          label: 'Pre-EQ Headroom Trim',
          value: profile.headroomTrimDb,
          min: -12.0,
          max: 0.0,
          unit: 'dB',
          onChanged: (v) => onChanged(profile.copyWith(headroomTrimDb: v)),
        ),
        _ParamSlider(
          label: 'Leveler Max Boost (Quiet Speech Lift)',
          value: profile.maxBoostDb,
          min: 0.0,
          max: 12.0,
          unit: 'dB',
          onChanged: (v) => onChanged(profile.copyWith(maxBoostDb: v)),
        ),
        _ParamSlider(
          label: 'Leveler Max Cut (Loud Spike Attenuation)',
          value: profile.maxCutDb,
          min: 0.0,
          max: 24.0,
          unit: 'dB',
          onChanged: (v) => onChanged(profile.copyWith(maxCutDb: v)),
        ),
        _ParamSlider(
          label: 'Noise-Gate Floor (Level-Only Threshold)',
          value: profile.noiseGateFloorDbfs,
          min: -80.0,
          max: -30.0,
          unit: 'dBFS',
          onChanged: (v) => onChanged(profile.copyWith(noiseGateFloorDbfs: v)),
        ),
        const Padding(
          padding: EdgeInsets.only(left: 2, bottom: 8),
          child: Text(
            'Trade-off: This gate uses signal level only (cannot distinguish speech from room noise). '
            'Signals below this floor — including very quiet speech — are held/not boosted; '
            'steady room noise at or above this floor is treated as active and may be boosted. '
            'Raise in noisy rooms; lower for very soft voices.',
            style: TextStyle(fontSize: 11, color: AppTheme.textSecondary),
          ),
        ),
        _ParamSlider(
          label: 'Compressor Threshold',
          value: profile.compThresholdDbfs,
          min: -36.0,
          max: 0.0,
          unit: 'dBFS',
          onChanged: (v) => onChanged(profile.copyWith(compThresholdDbfs: v)),
        ),
        _ParamSlider(
          label: 'Compressor Ratio',
          value: profile.compRatio,
          min: 1.0,
          max: 10.0,
          unit: ':1',
          onChanged: (v) => onChanged(profile.copyWith(compRatio: v)),
        ),
        _ParamSlider(
          label: 'Output Trim (Pre-Limiter, Attenuation Only <= 0 dB)',
          value: profile.outputTrimDb,
          min: -24.0,
          max: 0.0,
          unit: 'dB',
          onChanged: (v) => onChanged(profile.copyWith(outputTrimDb: v)),
        ),
        _ParamSlider(
          label: 'Final Safety Limiter Ceiling (Strictly Last Stage)',
          value: profile.limiterCeilingDbfs,
          min: -6.0,
          max: -0.1,
          unit: 'dBFS',
          onChanged: (v) => onChanged(profile.copyWith(limiterCeilingDbfs: v)),
        ),
      ],
    );
  }
}

class _SwitchChip extends StatelessWidget {
  const _SwitchChip({required this.label, required this.value, required this.onChanged});

  final String label;
  final bool value;
  final ValueChanged<bool> onChanged;

  @override
  Widget build(BuildContext context) {
    return FilterChip(
      label: Text(label),
      selected: value,
      onSelected: onChanged,
    );
  }
}

class _ParamSlider extends StatelessWidget {
  const _ParamSlider({
    required this.label,
    required this.value,
    required this.min,
    required this.max,
    required this.unit,
    required this.onChanged,
  });

  final String label;
  final double value;
  final double min;
  final double max;
  final String unit;
  final ValueChanged<double> onChanged;

  @override
  Widget build(BuildContext context) {
    return Row(
      children: [
        SizedBox(
          width: 280,
          child: Text(label, style: const TextStyle(fontSize: 12, color: AppTheme.textSecondary)),
        ),
        Expanded(
          child: Slider(
            value: value.clamp(min, max),
            min: min,
            max: max,
            onChanged: onChanged,
          ),
        ),
        SizedBox(
          width: 82,
          child: Text(
            '${value.toStringAsFixed(1)} $unit',
            textAlign: TextAlign.right,
            style: const TextStyle(fontSize: 12, fontFamily: 'monospace'),
          ),
        ),
      ],
    );
  }
}
