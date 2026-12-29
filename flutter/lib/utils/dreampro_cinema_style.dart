import 'package:flutter/material.dart';

const cinemaCanvas = Color(0xfff4f5f8);
const cinemaInk = Color(0xff191b21);
const cinemaMutedInk = Color(0xff515965);
const cinemaAccent = Color(0xff0059b3);
const cinemaOutline = Color(0xffd9dfe8);
const cinemaSelection = Color(0xffe0efff);
const cinemaMotion = Duration(milliseconds: 180);
const _controlRadius = 16.0;

ButtonStyle cinemaControlStyle(BuildContext context, {bool selected = false}) {
  final colors = ColorScheme.of(context);
  return TextButton.styleFrom(
    foregroundColor: selected ? colors.primary : colors.onSurface,
    backgroundColor: selected ? colors.primary.withValues(alpha: 0.09) : null,
    shape: RoundedRectangleBorder(
      borderRadius: BorderRadius.circular(_controlRadius),
    ),
    minimumSize: const Size(48, 48),
    padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 8),
    textStyle: Theme.of(context).textTheme.bodyMedium
        ?.copyWith(fontSize: 15, fontWeight: FontWeight.w600, letterSpacing: 0),
  ).copyWith(backgroundBuilder: _buttonEdge);
}

ButtonStyle cinemaIconControlStyle(
  BuildContext context, {
  bool primary = false,
  bool selected = false,
}) {
  final colors = ColorScheme.of(context);
  return IconButton.styleFrom(
    foregroundColor: primary
        ? colors.onPrimary
        : selected
        ? colors.primary
        : colors.onSurface,
    backgroundColor: primary ? colors.primary : null,
    minimumSize: const Size.square(48),
    shape: const CircleBorder(),
  ).copyWith(
    backgroundBuilder: (_, states, child) => CinemaButtonEdge(
      radius: null,
      enabled: !states.contains(WidgetState.disabled),
      child: child!,
    ),
  );
}

Widget _buttonEdge(
  BuildContext context,
  Set<WidgetState> states,
  Widget? child,
) => CinemaButtonEdge(
  enabled: !states.contains(WidgetState.disabled),
  child: child!,
);

class CinemaControlSurface extends StatelessWidget {
  const CinemaControlSurface({required this.child, super.key});

  final Widget child;

  @override
  Widget build(BuildContext context) => Material(
    color: ColorScheme.of(context).surface,
    shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(24)),
    clipBehavior: Clip.antiAlias,
    child: child,
  );
}

class CinemaButtonEdge extends StatelessWidget {
  const CinemaButtonEdge({
    required this.child,
    this.radius = _controlRadius,
    this.enabled = true,
    super.key,
  });

  final Widget child;
  final double? radius;
  final bool enabled;

  @override
  Widget build(BuildContext context) => CustomPaint(
    foregroundPainter: _CinemaButtonEdgePainter(
      ColorScheme.of(context),
      radius,
      enabled,
    ),
    child: child,
  );
}

class CinemaFeatureSwitch extends StatelessWidget {
  const CinemaFeatureSwitch(
    this.label,
    this.value,
    this.onChanged, {
    super.key,
  });

  final String label;
  final bool value;
  final ValueChanged<bool>? onChanged;

  @override
  Widget build(BuildContext context) => MergeSemantics(
    child: Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        GestureDetector(
          onTap: onChanged == null ? null : () => onChanged!(!value),
          excludeFromSemantics: true,
          child: Text(label),
        ),
        Switch(value: value, onChanged: onChanged),
      ],
    ),
  );
}

class _CinemaButtonEdgePainter extends CustomPainter {
  const _CinemaButtonEdgePainter(this.colors, this.radius, this.enabled);

  final ColorScheme colors;
  final double? radius;
  final bool enabled;

  @override
  void paint(Canvas canvas, Size size) {
    if (size.shortestSide < 4) return;
    final bounds = (Offset.zero & size).deflate(1);
    final corners = Radius.circular(radius ?? bounds.shortestSide / 2);
    final outline = RRect.fromRectAndRadius(bounds, corners);
    final opacity = enabled ? 1.0 : 0.45;
    final tintedEdge = Color.alphaBlend(
      colors.primary.withValues(alpha: 0.36),
      colors.outlineVariant,
    );
    final rim = LinearGradient(
      begin: Alignment.topLeft,
      end: Alignment.bottomRight,
      stops: const [0, 0.36, 0.72, 1],
      colors: [
        colors.onPrimary,
        colors.outlineVariant,
        tintedEdge,
        colors.onPrimary,
      ].map((color) => color.withValues(alpha: opacity)).toList(),
    );
    final stroke = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = 1.5
      ..shader = rim.createShader(bounds);
    canvas.drawRRect(outline, stroke);
    canvas.drawRRect(
      outline.deflate(1.5),
      Paint()
        ..style = PaintingStyle.stroke
        ..color = colors.onPrimary.withValues(alpha: 0.72 * opacity),
    );
  }

  @override
  bool shouldRepaint(_CinemaButtonEdgePainter oldDelegate) =>
      colors != oldDelegate.colors ||
      radius != oldDelegate.radius ||
      enabled != oldDelegate.enabled;
}
