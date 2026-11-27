import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../../../domain/models/room_analyzer_models.dart';
import '../../theme/app_theme.dart';

/// Paints a Hann-windowed 64-bin logarithmic relative dBFS spectrum (20 Hz - 20 kHz).
/// Explicitly displays an uncalibrated relative dBFS scale (never SPL).
class SpectrumChart extends StatelessWidget {
  const SpectrumChart({super.key, required this.reading});

  final SpectrumReading reading;

  @override
  Widget build(BuildContext context) {
    return Container(
      height: 220,
      decoration: BoxDecoration(
        color: AppTheme.bgCanvas,
        borderRadius: BorderRadius.circular(10),
        border: Border.all(color: AppTheme.borderSubtle),
      ),
      padding: const EdgeInsets.all(12),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              const Text(
                'Live Relative Spectrum (Hann FFT — Uncalibrated dBFS, NOT SPL)',
                style: TextStyle(fontSize: 12, color: AppTheme.textSecondary, fontWeight: FontWeight.w600),
              ),
              const Spacer(),
              if (reading.valid)
                Text(
                  'Peak: ${reading.peakTonalFreqHz.toStringAsFixed(0)} Hz  |  Overall: ${reading.overallRmsDbfs.toStringAsFixed(1)} dBFS',
                  style: const TextStyle(fontSize: 12, color: AppTheme.accentTeal),
                )
              else
                const Text(
                  'Idle — Start analysis to read spectrum',
                  style: TextStyle(fontSize: 12, color: AppTheme.textSecondary),
                ),
            ],
          ),
          const SizedBox(height: 8),
          Expanded(
            child: CustomPaint(
              size: Size.infinite,
              painter: _SpectrumPainter(reading),
            ),
          ),
          const SizedBox(height: 4),
          const Row(
            mainAxisAlignment: MainAxisAlignment.spaceBetween,
            children: [
              Text('20 Hz (Low)', style: TextStyle(fontSize: 10, color: AppTheme.textSecondary)),
              Text('250 Hz (Mid)', style: TextStyle(fontSize: 10, color: AppTheme.textSecondary)),
              Text('2 kHz (High)', style: TextStyle(fontSize: 10, color: AppTheme.textSecondary)),
              Text('20 kHz', style: TextStyle(fontSize: 10, color: AppTheme.textSecondary)),
            ],
          ),
        ],
      ),
    );
  }
}

class _SpectrumPainter extends CustomPainter {
  _SpectrumPainter(this.reading);

  final SpectrumReading reading;

  @override
  void paint(Canvas canvas, Size size) {
    final gridPaint = Paint()
      ..color = AppTheme.borderSubtle
      ..strokeWidth = 1;

    // Horizontal reference lines (-20, -40, -60, -80 dBFS)
    for (var i = 1; i <= 4; i++) {
      final y = size.height * (i / 5.0);
      canvas.drawLine(Offset(0, y), Offset(size.width, y), gridPaint);
    }

    if (!reading.valid || reading.binRelDbfs.isEmpty) return;

    final path = Path();
    final n = reading.binRelDbfs.length;
    for (var i = 0; i < n; i++) {
      final x = (i / math.max(1, n - 1)) * size.width;
      final db = reading.binRelDbfs[i].clamp(-100.0, 0.0);
      final norm = (db + 100.0) / 100.0;
      final y = size.height * (1.0 - norm);
      if (i == 0) {
        path.moveTo(x, y);
      } else {
        path.lineTo(x, y);
      }
    }

    final linePaint = Paint()
      ..color = AppTheme.accentTeal
      ..strokeWidth = 2.0
      ..style = PaintingStyle.stroke;

    final fillPath = Path.from(path)
      ..lineTo(size.width, size.height)
      ..lineTo(0, size.height)
      ..close();
    final fillPaint = Paint()
      ..color = AppTheme.accentTeal.withValues(alpha: 0.16)
      ..style = PaintingStyle.fill;

    canvas.drawPath(fillPath, fillPaint);
    canvas.drawPath(path, linePaint);
  }

  @override
  bool shouldRepaint(covariant _SpectrumPainter oldDelegate) => oldDelegate.reading != reading;
}
