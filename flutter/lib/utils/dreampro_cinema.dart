import 'dart:async';

import 'package:PiliPlus/common/widgets/dreampro_keyboard.dart';
import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';

/// Enabled only when compiling the Dream Pro port's Flutter payload.
const dreamProCinema = bool.fromEnvironment('DREAMPRO_CINEMA');

/// Prefer API-provided HTTPS URLs reachable on the standard port.
String? dreamProHttpsStream(Iterable<String> urls) {
  String? mcdn;
  for (final url in urls) {
    final uri = Uri.tryParse(url);
    if (uri == null ||
        uri.scheme != 'https' ||
        uri.host.isEmpty ||
        uri.port != 443) {
      continue;
    }
    if (uri.queryParameters['os'] != 'mcdn') return url;
    mcdn ??= url;
  }
  return mcdn;
}

// BrowserProbe and projection_geometry.h use the same physical rows.
const _atlasWidth = 3664;
const _pageRows = 1920;
const _gapRows = 72;
const _dockRows = 480;
const _dockColumns = 3000;
const _danmakuRows = 480;
const _danmakuTop = _pageRows + _gapRows + _dockRows;
const _atlasRows = _danmakuTop + _danmakuRows;

/// Packs two independently laid out panels for the single Flutter producer.
class DreamProCinemaFrame extends StatefulWidget {
  const DreamProCinemaFrame({
    required this.child,
    this.pickerControls,
    super.key,
  });

  final Widget child;
  final Widget? pickerControls;

  static DreamProCinemaDock? dockOf(BuildContext context) =>
      context.dependOnInheritedWidgetOfExactType<_CinemaDock>()?.slot;

  @override
  State<DreamProCinemaFrame> createState() => _DreamProCinemaFrameState();
}

class _DreamProCinemaFrameState extends State<DreamProCinemaFrame> {
  final _slot = DreamProCinemaDock._();
  final _textInput = DreamProTextInputControl();
  final _pageKey = GlobalKey();
  final _dockKey = GlobalKey();
  String? _lastLayout;

  @override
  void initState() {
    super.initState();
    TextInput.setInputControl(_textInput);
  }

  String _physicalBounds(GlobalKey key, double dpr) {
    final box = key.currentContext?.findRenderObject() as RenderBox?;
    if (box == null || !box.hasSize) return 'none';
    final rect = (box.localToGlobal(Offset.zero) * dpr) & (box.size * dpr);
    return '(${rect.left},${rect.top})-(${rect.right},${rect.bottom})';
  }

  @override
  Widget build(BuildContext context) {
    final media = MediaQuery.of(context);
    final view = View.of(context);
    return LayoutBuilder(
      builder: (_, constraints) {
        final dpr = view.devicePixelRatio;
        final physical = view.physicalSize;
        final viewport = view.physicalConstraints;
        final layoutPixels = constraints.biggest * dpr;
        // The reported physical size can lag the constraints used for layout.
        final atlas =
            (layoutPixels.width - _atlasWidth).abs() < 0.5 &&
            (layoutPixels.height - _atlasRows).abs() < 0.5;
        _slot._setAvailable(atlas);
        final layout =
            'physical=${physical.width}x${physical.height} dpr=$dpr '
            'viewMin=${viewport.minWidth}x${viewport.minHeight} '
            'viewMax=${viewport.maxWidth}x${viewport.maxHeight} '
            'layoutPx=${layoutPixels.width}x${layoutPixels.height} atlas=$atlas';
        if (layout != _lastLayout) {
          _lastLayout = layout;
          WidgetsBinding.instance.addPostFrameCallback((_) {
            if (!mounted) return;
            debugPrint(
              'DreamPro cinema: $layout page=${_physicalBounds(_pageKey, dpr)} '
              'dock=${_physicalBounds(_dockKey, dpr)}',
            );
          });
        }
        return ColoredBox(
          color: const Color(0xff000000),
          child: Listener(
            onPointerDown: (event) {
              if (_slot._content.value == null || !atlas) return;
              final pixels = event.position * dpr;
              debugPrint(
                'DreamPro cinema: pointer physical=(${pixels.dx},${pixels.dy})',
              );
            },
            child: Stack(
              children: [
                Positioned.fill(
                  bottom: atlas ? (_atlasRows - _pageRows) / dpr : 0,
                  child: ClipRect(
                    key: _pageKey,
                    child: _CinemaDock(
                      slot: atlas ? _slot : null,
                      child: MediaQuery(
                        data: atlas
                            ? media.copyWith(
                                size: Size(_atlasWidth / dpr, _pageRows / dpr),
                              )
                            : media,
                        child: widget.child,
                      ),
                    ),
                  ),
                ),
                if (atlas)
                  Positioned(
                    left: 0,
                    right: 0,
                    top: _danmakuTop / dpr,
                    height: _danmakuRows / dpr,
                    child: IgnorePointer(
                      child: ClipRect(
                        child: ValueListenableBuilder<Widget? Function(Size)?>(
                          valueListenable: _slot._danmaku,
                          builder: (_, buildDanmaku, _) =>
                              buildDanmaku?.call(
                                Size(_atlasWidth / dpr, _danmakuRows / dpr),
                              ) ??
                              const SizedBox.shrink(),
                        ),
                      ),
                    ),
                  ),
                if (atlas)
                  Positioned(
                    left: (_atlasWidth - _dockColumns) / 2 / dpr,
                    top: (_pageRows + _gapRows) / dpr,
                    width: _dockColumns / dpr,
                    height: _dockRows / dpr,
                    child: ClipRect(
                      key: _dockKey,
                      child: LookupBoundary(
                        child: Overlay.wrap(
                          child: ValueListenableBuilder<Widget?>(
                            valueListenable: _slot._content,
                            builder: (_, controls, _) =>
                                controls ??
                                widget.pickerControls ??
                                const SizedBox.shrink(),
                          ),
                        ),
                      ),
                    ),
                  ),
              ],
            ),
          ),
        );
      },
    );
  }

  @override
  void dispose() {
    _textInput.dispose();
    TextInput.restorePlatformInputControl();
    _slot._dispose();
    super.dispose();
  }
}

class DreamProCinemaDock {
  DreamProCinemaDock._();
  final _content = ValueNotifier<Widget?>(null);
  final _danmaku = ValueNotifier<Widget? Function(Size)?>(null);
  static const _speedOn = 'dreampro/cinema_speed/start';
  static const _speedOff = 'dreampro/cinema_speed/stop';
  Future<void> Function(bool)? _onSpeedBoost;
  Future<void> Function(bool)? _activeSpeedBoost;
  Future<void> _speedChanges = Future.value();
  Object? _owner;
  bool _disposed = false;
  bool _available = false;
  String _mode = 'browse';

  void _setAvailable(bool available) {
    if (_available == available) return;
    _available = available;
    final messenger = ServicesBinding.instance.defaultBinaryMessenger;
    if (available) {
      messenger.setMessageHandler(_speedOn, (_) async {
        _setSpeedBoost(true);
        return null;
      });
      messenger.setMessageHandler(_speedOff, (_) async {
        _setSpeedBoost(false);
        return null;
      });
    } else {
      _setSpeedBoost(false);
      messenger.setMessageHandler(_speedOn, null);
      messenger.setMessageHandler(_speedOff, null);
    }
    _publishMode();
  }

  void _publishMode() {
    final mode = !_available
        ? 'browse'
        : (_owner == null ? 'picker' : 'playback');
    if (mode == _mode) return;
    _mode = mode;
    unawaited(
      ServicesBinding.instance.defaultBinaryMessenger.send(
        'dreampro/cinema_pointer/$mode',
        null,
      ),
    );
  }

  void _setSpeedBoost(bool held) {
    if (held == (_activeSpeedBoost != null)) return;
    final change = held ? _onSpeedBoost : _activeSpeedBoost;
    if (change == null) return;
    _activeSpeedBoost = held ? change : null;
    _speedChanges = _speedChanges.then((_) => change(held)).catchError((
      Object error,
      StackTrace stack,
    ) {
      FlutterError.reportError(
        FlutterErrorDetails(exception: error, stack: stack),
      );
    });
  }

  void present(
    Object owner,
    Widget child, {
    Future<void> Function(bool)? onSpeedBoost,
    Widget? Function(Size)? spatialDanmaku,
  }) {
    if (_disposed) return;
    if (!identical(_owner, owner) || onSpeedBoost == null)
      _setSpeedBoost(false);
    _owner = owner;
    _onSpeedBoost = onSpeedBoost;
    _content.value = child;
    _danmaku.value = spatialDanmaku;
    _publishMode();
  }

  void hide(Object owner) {
    if (_disposed || !identical(_owner, owner)) return;
    _setSpeedBoost(false);
    _onSpeedBoost = null;
    _owner = null;
    _content.value = null;
    _danmaku.value = null;
    _publishMode();
  }

  void _dispose() {
    _disposed = true;
    _setAvailable(false);
    _content.dispose();
    _danmaku.dispose();
  }
}

class _CinemaDock extends InheritedWidget {
  const _CinemaDock({required this.slot, required super.child});

  final DreamProCinemaDock? slot;

  @override
  bool updateShouldNotify(_CinemaDock oldWidget) => oldWidget.slot != slot;
}
