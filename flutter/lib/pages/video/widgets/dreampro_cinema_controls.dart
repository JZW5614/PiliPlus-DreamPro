import 'dart:async';
import 'dart:math' as math;

import 'package:PiliPlus/common/widgets/custom_icon.dart';
import 'package:PiliPlus/models/common/video/base_quality.dart';
import 'package:PiliPlus/plugin/pl_player/models/video_fit_type.dart';
import 'package:PiliPlus/utils/dreampro_cinema.dart';
import 'package:PiliPlus/utils/dreampro_cinema_style.dart';
import 'package:PiliPlus/utils/dreampro_video_projection.dart';
import 'package:PiliPlus/utils/duration_utils.dart';
import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

const dreamProSeekStep = Duration(seconds: 10);

Duration cinemaSeekTarget(Duration position, Duration duration) => Duration(
  milliseconds: position.inMilliseconds.clamp(
    0,
    math.max(duration.inMilliseconds, 0),
  ),
);

Rect cinemaDepthRect(
  Size texture,
  Size viewport,
  double dpr,
  VideoFitType fit, {
  Offset origin = Offset.zero,
}) {
  final input =
      Size(
        fit.aspectRatio == null
            ? texture.width
            : texture.height * fit.aspectRatio!,
        texture.height,
      ) /
      dpr;
  final output = applyBoxFit(fit.boxFit, input, viewport).destination;
  final rect = Alignment.center.inscribe(output, origin & viewport);
  return Rect.fromLTRB(
    (rect.left * dpr).ceilToDouble(),
    (rect.top * dpr).ceilToDouble(),
    (rect.right * dpr).floorToDouble(),
    (rect.bottom * dpr).floorToDouble(),
  );
}

/// Shows transport controls on the separate dock below the video viewport.
class DreamProCinemaSurface extends StatefulWidget {
  const DreamProCinemaSurface({
    required this.enabled,
    required this.videoBuilder,
    required this.controls,
    required this.onSkip,
    this.onSpeedBoost,
    this.textureId,
    this.textureRect,
    this.videoFit = .contain,
    this.vrFormat,
    this.spatialDanmaku,
    super.key,
  });

  final bool enabled;
  final Widget Function(Rect viewport) videoBuilder;
  final Widget controls;
  final ValueChanged<int> onSkip;
  final Future<void> Function(bool)? onSpeedBoost;
  final ValueNotifier<int?>? textureId;
  final ValueNotifier<Rect?>? textureRect;
  final VideoFitType videoFit;
  final CinemaVideoFormat? vrFormat;
  final Widget? Function(Size)? spatialDanmaku;

  @override
  State<DreamProCinemaSurface> createState() => _DreamProCinemaSurfaceState();
}

class _DreamProCinemaSurfaceState extends State<DreamProCinemaSurface> {
  DreamProCinemaDock? _slot;
  Rect? _sentBounds;
  int _sentEffects = 0;

  void _publishEffects(bool videoReady) {
    final format = widget.vrFormat;
    // Shared with the native renderer: ready, spatial DM, projection, stereo.
    final effects = !videoReady
        ? 0
        : 1 |
              (widget.spatialDanmaku == null ? 0 : 2) |
              ((format == null ? 0 : format.$1.index + 1) << 2) |
              ((format?.$2.index ?? 0) << 4);
    if (effects == _sentEffects) return;
    _sentEffects = effects;
    unawaited(
      ServicesBinding.instance.defaultBinaryMessenger.send(
        'dreampro/cinema_effects/$effects',
        null,
      ),
    );
  }

  void _publishBounds(Rect? bounds) {
    if (_sentBounds == bounds) return;
    _sentBounds = bounds;
    final payload = bounds == null
        ? 'full'
        : '${bounds.left.toInt()}/${bounds.top.toInt()}/'
              '${bounds.right.toInt()}/${bounds.bottom.toInt()}';
    unawaited(
      ServicesBinding.instance.defaultBinaryMessenger.send(
        'dreampro/cinema_viewport/$payload',
        null,
      ),
    );
  }

  void _onPointerSignal(PointerSignalEvent event) {
    if (!widget.enabled ||
        event is! PointerScrollEvent ||
        event.scrollDelta.dy != 0 ||
        event.scrollDelta.dx == 0) {
      return;
    }
    GestureBinding.instance.pointerSignalResolver.register(event, (_) {
      if (ModalRoute.of(context)?.isCurrent == false) return;
      widget.onSkip(event.scrollDelta.dx > 0 ? 1 : -1);
    });
  }

  @override
  void dispose() {
    final slot = _slot;
    WidgetsBinding.instance.addPostFrameCallback((_) => slot?.hide(this));
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final slot = DreamProCinemaFrame.dockOf(context);
    final available = widget.enabled && slot != null;
    final current = available && (ModalRoute.isCurrentOf(context) ?? true);
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (!mounted) return;
      if (!identical(_slot, slot)) _slot?.hide(this);
      _slot = slot;
      if (current) {
        slot.present(
          this,
          InheritedTheme.captureAll(context, widget.controls),
          onSpeedBoost: widget.onSpeedBoost,
          spatialDanmaku: widget.spatialDanmaku,
        );
      } else {
        slot?.hide(this);
        _sentBounds = null;
        _sentEffects = 0;
      }
    });
    return Listener(
      behavior: HitTestBehavior.opaque,
      onPointerSignal: _onPointerSignal,
      child: LayoutBuilder(
        builder: (context, box) => ListenableBuilder(
          listenable: Listenable.merge([widget.textureId, widget.textureRect]),
          builder: (context, _) {
            final full = Offset.zero & box.biggest;
            var viewport = full;
            Rect? bounds;
            final texture = widget.textureRect?.value?.size;
            final videoReady =
                current &&
                widget.textureId?.value != null &&
                texture != null &&
                texture.width > 1 &&
                texture.height > 1;
            final fit = widget.vrFormat == null
                ? widget.videoFit
                : VideoFitType.contain;
            if (videoReady && fit.boxFit == BoxFit.contain) {
              final dpr = MediaQuery.devicePixelRatioOf(context);
              final pixels = cinemaDepthRect(texture, full.size, dpr, fit);
              if (!pixels.isEmpty) {
                bounds = pixels;
                viewport = Rect.fromLTRB(
                  pixels.left / dpr,
                  pixels.top / dpr,
                  pixels.right / dpr,
                  pixels.bottom / dpr,
                );
              }
            }
            if (current) {
              WidgetsBinding.instance.addPostFrameCallback((_) {
                if (mounted &&
                    widget.enabled &&
                    ModalRoute.isCurrentOf(this.context) != false) {
                  _publishBounds(bounds);
                  _publishEffects(videoReady);
                }
              });
            }
            return Stack(
              fit: StackFit.expand,
              children: [
                Positioned.fromRect(
                  rect: viewport,
                  child: ClipRect(child: widget.videoBuilder(viewport)),
                ),
              ],
            );
          },
        ),
      ),
    );
  }
}

class DreamProCinemaControls extends StatefulWidget {
  const DreamProCinemaControls({
    required this.duration,
    required this.position,
    required this.onSeek,
    required this.onReturnToPicker,
    this.speed = 1,
    this.speeds = const [],
    this.onSpeedChanged,
    this.danmakuEnabled = false,
    this.onDanmakuChanged,
    this.quality,
    this.qualities = const [],
    this.onQualityChanged,
    this.videoFit = .contain,
    this.onVideoFitChanged,
    this.vrEnabled = false,
    this.onVrChanged,
    this.vrFormat = const (CinemaProjection.vr180, CinemaStereo.mono),
    this.onVrFormatChanged,
    this.spatialDanmakuEnabled = false,
    this.onSpatialDanmakuChanged,
    this.aiDepthEnabled = false,
    this.onAiDepthChanged,
    this.subtitleTracks = const [],
    this.subtitleIndex = 0,
    this.onSubtitleChanged,
    super.key,
  });

  final Duration duration;
  final Duration position;
  final ValueChanged<Duration> onSeek;
  final VoidCallback onReturnToPicker;
  final double speed;
  final List<double> speeds;
  final ValueChanged<double>? onSpeedChanged;
  final bool danmakuEnabled;
  final ValueChanged<bool>? onDanmakuChanged;
  final VideoQuality? quality;
  final List<VideoQuality> qualities;
  final Future<void> Function(VideoQuality)? onQualityChanged;
  final VideoFitType videoFit;
  final ValueChanged<VideoFitType>? onVideoFitChanged;
  final bool vrEnabled;
  final ValueChanged<bool>? onVrChanged;
  final CinemaVideoFormat vrFormat;
  final ValueChanged<CinemaVideoFormat>? onVrFormatChanged;
  final bool spatialDanmakuEnabled;
  final ValueChanged<bool>? onSpatialDanmakuChanged;
  final bool aiDepthEnabled;
  final ValueChanged<bool>? onAiDepthChanged;
  final List<String> subtitleTracks;
  final int subtitleIndex;
  final Future<void> Function(int)? onSubtitleChanged;

  @override
  State<DreamProCinemaControls> createState() => _DreamProCinemaControlsState();
}

enum _CinemaControlsPage {
  transport,
  speeds,
  qualities,
  video,
  projection,
  stereo,
  subtitles,
}

class _DreamProCinemaControlsState extends State<DreamProCinemaControls> {
  double? _scrub;
  _CinemaControlsPage _page = .transport;
  bool _changingQuality = false;
  bool _changingSubtitle = false;

  void _show(_CinemaControlsPage page) => setState(() => _page = page);

  @override
  Widget build(BuildContext context) {
    final colors = ColorScheme.of(context);
    final max = widget.duration.inMilliseconds.toDouble();
    final canSeek = max > 0 && !_changingQuality;
    final current = (_scrub ?? widget.position.inMilliseconds.toDouble()).clamp(
      0.0,
      max,
    );
    final counter = Theme.of(context).textTheme.bodySmall?.copyWith(
      fontWeight: FontWeight.w600,
      fontFeatures: const [FontFeature.tabularFigures()],
      color: colors.onSurfaceVariant,
    );

    return Padding(
      padding: const EdgeInsets.all(8),
      child: CinemaControlSurface(
        child: Padding(
          padding: const EdgeInsets.symmetric(horizontal: 16),
          child: Column(
            mainAxisAlignment: MainAxisAlignment.center,
            children: [
              Row(
                children: [
                  Text(
                    DurationUtils.formatDuration(current ~/ 1000),
                    style: counter,
                  ),
                  Expanded(
                    child: SliderTheme(
                      data: SliderTheme.of(context).copyWith(
                        trackHeight: 4,
                        thumbShape: const RoundSliderThumbShape(
                          enabledThumbRadius: 8,
                        ),
                        overlayShape: const RoundSliderOverlayShape(
                          overlayRadius: 22,
                        ),
                      ),
                      child: Slider(
                        value: current,
                        max: max > 0 ? max : 1.0,
                        activeColor: colors.primary,
                        inactiveColor: colors.outlineVariant,
                        onChanged: canSeek
                            ? (value) => setState(() => _scrub = value)
                            : null,
                        onChangeEnd: canSeek
                            ? (value) {
                                setState(() => _scrub = null);
                                widget.onSeek(
                                  Duration(milliseconds: value.round()),
                                );
                              }
                            : null,
                        semanticFormatterCallback: (value) =>
                            DurationUtils.formatDuration(value ~/ 1000),
                      ),
                    ),
                  ),
                  Text(
                    DurationUtils.formatDuration(widget.duration.inSeconds),
                    style: counter,
                  ),
                ],
              ),
              Divider(height: 1, thickness: 0, color: colors.outlineVariant),
              ConstrainedBox(
                constraints: const BoxConstraints(minHeight: 48),
                child: AnimatedSwitcher(
                  duration: MediaQuery.disableAnimationsOf(context)
                      ? Duration.zero
                      : cinemaMotion,
                  switchInCurve: Curves.easeOutCubic,
                  switchOutCurve: Curves.easeIn,
                  layoutBuilder: (current, previous) => Stack(
                    alignment: Alignment.center,
                    children: [
                      for (final child in previous)
                        IgnorePointer(child: ExcludeSemantics(child: child)),
                      ?current,
                    ],
                  ),
                  child: KeyedSubtree(
                    key: ValueKey(_page),
                    child: switch (_page) {
                      .transport => FittedBox(
                        fit: BoxFit.scaleDown,
                        child: _transport(),
                      ),
                      .speeds => _speedChoices(),
                      .qualities => _qualityChoices(),
                      .video => _videoChoices(),
                      .projection => _projectionChoices(),
                      .stereo => _stereoChoices(),
                      .subtitles => _subtitleChoices(),
                    },
                  ),
                ),
              ),
            ],
          ),
        ),
      ),
    );
  }

  Widget _transport() => Row(
    key: const ValueKey('transport'),
    mainAxisSize: MainAxisSize.min,
    spacing: 8,
    children: [
      _button(
        Icons.arrow_back_ios_new_rounded,
        '返回选片',
        widget.onReturnToPicker,
      ),
      if (widget.onSpeedChanged != null && widget.speeds.isNotEmpty)
        _speedPicker(),
      if (widget.onDanmakuChanged case final toggle?)
        IconButton(
          tooltip: widget.danmakuEnabled ? '关闭弹幕' : '开启弹幕',
          isSelected: widget.danmakuEnabled,
          style: cinemaIconControlStyle(
            context,
            selected: widget.danmakuEnabled,
          ),
          icon: const Icon(CustomIcons.dm_off),
          selectedIcon: const Icon(CustomIcons.dm_on),
          onPressed: () => toggle(!widget.danmakuEnabled),
        ),
      if (widget.quality case final quality?)
        Tooltip(
          message: '画质',
          child: TextButton(
            style: _rateButtonStyle(false),
            onPressed:
                _changingQuality ||
                    _changingSubtitle ||
                    widget.onQualityChanged == null ||
                    widget.qualities.length < 2
                ? null
                : () => _show(.qualities),
            child: Text(quality.shortDesc),
          ),
        ),
      if (widget.onVideoFitChanged != null ||
          widget.onVrChanged != null ||
          widget.onSpatialDanmakuChanged != null)
        TextButton.icon(
          style: _rateButtonStyle(
            widget.vrEnabled || widget.spatialDanmakuEnabled,
          ),
          icon: const Icon(Icons.fit_screen_rounded),
          label: const Text('视频'),
          onPressed: _changingQuality ? null : () => _show(.video),
        ),
      if (widget.subtitleTracks.isNotEmpty && widget.onSubtitleChanged != null)
        _button(
          widget.subtitleIndex > 0
              ? Icons.closed_caption_rounded
              : Icons.closed_caption_disabled_outlined,
          '字幕',
          _changingQuality || _changingSubtitle
              ? null
              : () => _show(.subtitles),
        ),
      if (widget.onAiDepthChanged case final change?)
        Semantics(
          toggled: widget.aiDepthEnabled,
          child: TextButton.icon(
            style: _rateButtonStyle(widget.aiDepthEnabled),
            onPressed: () => change(!widget.aiDepthEnabled),
            icon: Icon(
              widget.aiDepthEnabled ? Icons.check : Icons.layers_outlined,
            ),
            label: const Text('AI 深度'),
          ),
        ),
    ],
  );

  String _rateLabel(double speed) =>
      '${speed == speed.roundToDouble() ? speed.toInt() : speed}×';

  Widget _speedPicker() => Tooltip(
    message: '倍速',
    child: TextButton.icon(
      onPressed: _changingQuality ? null : () => _show(.speeds),
      icon: const Icon(Icons.speed, size: 24),
      label: Text(_rateLabel(widget.speed)),
      style: _rateButtonStyle(widget.speed != 1),
    ),
  );

  ButtonStyle _rateButtonStyle(bool selected) =>
      cinemaControlStyle(context, selected: selected);

  Widget _speedChoices() => _choices(
    close: () => _show(.transport),
    choices: [
      for (final rate in widget.speeds)
        TextButton(
          onPressed: () {
            _show(.transport);
            widget.onSpeedChanged?.call(rate);
          },
          style: _rateButtonStyle(rate == widget.speed),
          child: Text(_rateLabel(rate)),
        ),
    ],
  );

  Widget _qualityChoices() => _choices(
    close: () => _show(.transport),
    choices: [
      for (final quality in widget.qualities)
        TextButton(
          onPressed: () => _selectQuality(quality),
          style: _rateButtonStyle(quality.code == widget.quality?.code),
          child: Text(quality.shortDesc),
        ),
    ],
  );

  Future<void> _selectQuality(VideoQuality quality) async {
    final change = widget.onQualityChanged;
    if (_changingQuality || _changingSubtitle || change == null) return;
    setState(() {
      _page = .transport;
      _changingQuality = quality.code != widget.quality?.code;
    });
    if (!_changingQuality) return;
    try {
      await change(quality);
    } finally {
      if (mounted) setState(() => _changingQuality = false);
    }
  }

  Widget _videoChoices() => _choices(
    close: () => _show(.transport),
    choices: [
      if (widget.onVrChanged != null)
        CinemaFeatureSwitch('B站 VR', widget.vrEnabled, widget.onVrChanged),
      if (widget.onSpatialDanmakuChanged != null)
        CinemaFeatureSwitch(
          '空间弹幕',
          widget.spatialDanmakuEnabled,
          widget.onSpatialDanmakuChanged,
        ),
      if (widget.vrEnabled && widget.onVrFormatChanged != null) ...[
        TextButton(
          style: _rateButtonStyle(true),
          onPressed: () => _show(.projection),
          child: Text(widget.vrFormat.$1.label),
        ),
        TextButton(
          style: _rateButtonStyle(true),
          onPressed: () => _show(.stereo),
          child: Text(widget.vrFormat.$2.label),
        ),
      ],
      if (!widget.vrEnabled && widget.onVideoFitChanged != null)
        for (final (mode, label) in const <(VideoFitType, String)>[
          (.contain, '完整显示'),
          (.cover, '裁剪填满'),
        ])
          TextButton(
            style: _rateButtonStyle(widget.videoFit == mode),
            onPressed: () {
              widget.onVideoFitChanged?.call(mode);
              _show(.transport);
            },
            child: Text(label),
          ),
    ],
  );

  Widget _projectionChoices() => _choices(
    close: () => _show(.video),
    backLabel: '返回视频',
    choices: [
      for (final projection in CinemaProjection.values)
        TextButton(
          style: _rateButtonStyle(projection == widget.vrFormat.$1),
          onPressed: () {
            widget.onVrFormatChanged?.call((projection, widget.vrFormat.$2));
            _show(.video);
          },
          child: Text(projection.label),
        ),
    ],
  );

  Widget _stereoChoices() => _choices(
    close: () => _show(.video),
    backLabel: '返回视频',
    choices: [
      for (final stereo in CinemaStereo.values)
        TextButton(
          style: _rateButtonStyle(stereo == widget.vrFormat.$2),
          onPressed: () {
            widget.onVrFormatChanged?.call((widget.vrFormat.$1, stereo));
            _show(.video);
          },
          child: Text(stereo.label),
        ),
    ],
  );

  Widget _subtitleChoices() {
    final labels = ['关闭字幕', ...widget.subtitleTracks];
    return _choices(
      close: () => _show(.transport),
      choices: [
        for (final (index, label) in labels.indexed)
          TextButton(
            style: _rateButtonStyle(index == widget.subtitleIndex),
            onPressed: () => _selectSubtitle(index),
            child: ConstrainedBox(
              constraints: const BoxConstraints(maxWidth: 180),
              child: Text(label, maxLines: 1, overflow: TextOverflow.ellipsis),
            ),
          ),
      ],
    );
  }

  Future<void> _selectSubtitle(int index) async {
    final change = widget.onSubtitleChanged;
    if (_changingSubtitle || _changingQuality || change == null) return;
    setState(() {
      _page = .transport;
      _changingSubtitle = index != widget.subtitleIndex;
    });
    if (!_changingSubtitle) return;
    try {
      await change(index);
    } finally {
      if (mounted) setState(() => _changingSubtitle = false);
    }
  }

  Widget _choices({
    required VoidCallback close,
    required List<Widget> choices,
    String backLabel = '返回播放控制',
  }) => Row(
    children: [
      _button(Icons.arrow_back_ios_new_rounded, backLabel, close),
      Expanded(
        child: Center(
          child: SingleChildScrollView(
            scrollDirection: Axis.horizontal,
            child: Row(
              mainAxisSize: MainAxisSize.min,
              spacing: 8,
              children: choices,
            ),
          ),
        ),
      ),
    ],
  );

  Widget _button(IconData icon, String label, VoidCallback? onPressed) =>
      IconButton(
        tooltip: label,
        style: cinemaIconControlStyle(context),
        onPressed: onPressed,
        iconSize: 24,
        icon: Icon(icon),
      );
}
