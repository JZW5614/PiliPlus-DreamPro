import 'dart:async';

import 'package:PiliPlus/utils/dreampro_cinema_style.dart';
import 'package:PiliPlus/utils/permission_handler.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

class DreamProPickerControls extends StatelessWidget {
  const DreamProPickerControls({super.key});

  Widget _sceneChoices() => ValueListenableBuilder<String>(
    valueListenable: _CinemaScene.status,
    builder: (context, status, _) {
      final message = switch (status) {
        'requesting' => '等待相机权限',
        'denied' => '相机权限未开启',
        'unavailable' => '透视暂不可用',
        _ => null,
      };
      return SingleChildScrollView(
        scrollDirection: Axis.horizontal,
        child: Row(
          mainAxisSize: MainAxisSize.min,
          spacing: 8,
          children: [
            for (final (mode, label) in const [
              ('dark', '黑幕'),
              ('theater', '影院'),
              ('stars', '夜空'),
              ('room', '灰度透视'),
            ])
              Semantics(
                selected: status == mode,
                child: TextButton(
                  style: cinemaControlStyle(context, selected: status == mode),
                  onPressed: status == 'requesting'
                      ? null
                      : () => unawaited(_CinemaScene.select(mode)),
                  child: Text(label),
                ),
              ),
            if (message != null)
              Text(
                message,
                style: Theme.of(context).textTheme.bodySmall
                    ?.copyWith(color: ColorScheme.of(context).onSurfaceVariant),
              ),
            const SizedBox(width: 8),
            ValueListenableBuilder<bool>(
              valueListenable: _CinemaScene.ambient,
              builder: (_, value, _) =>
                  CinemaFeatureSwitch('动态光效', value, _CinemaScene.setAmbient),
            ),
          ],
        ),
      );
    },
  );

  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.all(8),
    child: CinemaControlSurface(child: Center(child: _sceneChoices())),
  );
}

class _CinemaScene {
  static const _channel = 'dreampro/cinema_scene';
  static final status = ValueNotifier<String>('dark');
  static final ambient = ValueNotifier<bool>(false);
  static String _selected = 'dark';
  static bool _listening = false;

  static void setAmbient(bool enabled) {
    ambient.value = enabled;
    unawaited(
      ServicesBinding.instance.defaultBinaryMessenger.send(
        '$_channel/ambient/${enabled ? 'on' : 'off'}',
        null,
      ),
    );
  }

  static Future<void> select(String mode) async {
    final messenger = ServicesBinding.instance.defaultBinaryMessenger;
    if (!_listening) {
      _listening = true;
      messenger.setMessageHandler('$_channel/unavailable', (_) async {
        if (_selected == 'room') {
          _selected = 'dark';
          status.value = 'unavailable';
        }
        return null;
      });
    }
    if (mode == 'room') {
      status.value = 'requesting';
      try {
        if (!(await Permission.camera.request()).isGranted) {
          status.value = 'denied';
          return;
        }
      } on PlatformException {
        status.value = 'denied';
        return;
      }
    }
    _selected = mode;
    status.value = mode;
    await messenger.send('$_channel/$mode', null);
  }
}

class DreamProPickerRefresh extends StatefulWidget {
  const DreamProPickerRefresh({
    required this.onRefresh,
    required this.child,
    super.key,
  });

  final Future<void> Function() onRefresh;
  final Widget child;

  @override
  State<DreamProPickerRefresh> createState() => _DreamProPickerRefreshState();
}

class _DreamProPickerRefreshState extends State<DreamProPickerRefresh> {
  bool _refreshing = false;

  Future<void> _refresh() async {
    if (_refreshing) return;
    setState(() => _refreshing = true);
    try {
      await widget.onRefresh();
    } finally {
      if (mounted) setState(() => _refreshing = false);
    }
  }

  @override
  Widget build(BuildContext context) => Row(
    children: [
      Expanded(child: widget.child),
      Padding(
        padding: const EdgeInsets.only(right: 12),
        child: IconButton(
          tooltip: _refreshing ? '正在刷新推荐' : '刷新推荐',
          style: cinemaIconControlStyle(context, selected: true),
          onPressed: _refreshing ? null : _refresh,
          constraints: const BoxConstraints.tightFor(width: 48, height: 48),
          icon: _refreshing
              ? const SizedBox.square(
                  dimension: 22,
                  child: CircularProgressIndicator(
                    color: cinemaAccent,
                    strokeWidth: 2,
                  ),
                )
              : const Icon(Icons.refresh_rounded, size: 28),
        ),
      ),
    ],
  );
}
