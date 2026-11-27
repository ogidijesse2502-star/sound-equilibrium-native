import 'package:flutter/material.dart';

class AppTheme {
  static const Color bgCanvas = Color(0xFF0E1116);
  static const Color bgSurface = Color(0xFF161B22);
  static const Color bgElevated = Color(0xFF1F2630);
  static const Color borderSubtle = Color(0xFF2D3644);
  static const Color accentTeal = Color(0xFF2DD4BF);
  static const Color accentBlue = Color(0xFF60A5FA);
  static const Color accentAmber = Color(0xFFF59E0B);
  static const Color accentRed = Color(0xFFEF4444);
  static const Color textPrimary = Color(0xFFE6EDF3);
  static const Color textSecondary = Color(0xFF8B949E);

  static ThemeData darkStudio() {
    final base = ThemeData.dark(useMaterial3: true);
    return base.copyWith(
      scaffoldBackgroundColor: bgCanvas,
      colorScheme: const ColorScheme.dark(
        primary: accentTeal,
        secondary: accentBlue,
        surface: bgSurface,
        error: accentRed,
        onPrimary: Color(0xFF061614),
        onSurface: textPrimary,
      ),
      cardTheme: CardThemeData(
        color: bgSurface,
        elevation: 0,
        shape: RoundedRectangleBorder(
          borderRadius: BorderRadius.circular(12),
          side: const BorderSide(color: borderSubtle),
        ),
      ),
      dividerColor: borderSubtle,
      navigationRailTheme: const NavigationRailThemeData(
        backgroundColor: bgSurface,
        selectedIconTheme: IconThemeData(color: accentTeal),
        selectedLabelTextStyle: TextStyle(color: accentTeal, fontWeight: FontWeight.w600),
        unselectedIconTheme: IconThemeData(color: textSecondary),
        unselectedLabelTextStyle: TextStyle(color: textSecondary),
      ),
    );
  }
}
