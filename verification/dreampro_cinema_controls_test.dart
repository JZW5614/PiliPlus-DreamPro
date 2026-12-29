import 'dart:async';

import 'package:PiliPlus/models/common/video/base_quality.dart';
import 'package:PiliPlus/pages/home/widgets/dreampro_picker_controls.dart';
import 'package:PiliPlus/pages/video/widgets/dreampro_cinema_controls.dart';
import 'package:PiliPlus/plugin/pl_player/models/video_fit_type.dart';
import 'package:PiliPlus/utils/dreampro_cinema.dart';
import 'package:PiliPlus/utils/dreampro_cinema_style.dart';
import 'package:PiliPlus/utils/dreampro_video_projection.dart';
import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';

const _dpr = 3.75;
const _page = Size(3664, 1920);
const _atlas = Size(3664, 2952);
const _video = Key('video');
const _dock = Key('dock');
const _pointerChannel = 'dreampro/cinema_pointer';

void _viewport(WidgetTester tester, [Size size = _atlas]) {
  tester.view.devicePixelRatio = _dpr;
  tester.view.physicalSize = size;
  addTearDown(tester.view.reset);
}

Widget _app(Widget home) => MaterialApp(
  builder: (context, child) => DreamProCinemaFrame(
    pickerControls: const DreamProPickerControls(),
    child: child!,
  ),
  home: home,
);

Widget _videoBuilder(Rect viewport) =>
    const ColoredBox(key: _video, color: Colors.black);

void main() {
  testWidgets('only buttons have glass edges at double text scale', (
    tester,
  ) async {
    _viewport(tester);
    final theme = ThemeData.light();
    var taps = 0;
    Widget app(Widget home) => MaterialApp(
      theme: theme,
      builder: (context, child) => MediaQuery(
        data: MediaQuery.of(context).copyWith(textScaler: TextScaler.linear(2)),
        child: DreamProCinemaFrame(
          pickerControls: const DreamProPickerControls(),
          child: child!,
        ),
      ),
      home: home,
    );
    await tester.pumpWidget(app(const SizedBox.expand()));
    await tester.pumpAndSettle();
    expect(find.text('灰度透视').hitTestable(), findsOneWidget);
    final pickerSurface = find.byType(CinemaControlSurface);
    final pickerEdges = find.descendant(
      of: pickerSurface,
      matching: find.byType(CinemaButtonEdge),
    );
    expect(pickerEdges, findsNWidgets(4));
    for (final edge in pickerEdges.evaluate()) {
      expect(edge.findAncestorWidgetOfExactType<TextButton>(), isNotNull);
    }
    expect(
      tester
          .widget<Material>(
            find
                .descendant(of: pickerSurface, matching: find.byType(Material))
                .first,
          )
          .color,
      theme.colorScheme.surface,
    );

    await tester.pumpWidget(
      app(
        DreamProCinemaSurface(
          enabled: true,
          videoBuilder: _videoBuilder,
          onSkip: (_) {},
          controls: DreamProCinemaControls(
            duration: const Duration(minutes: 2),
            position: const Duration(seconds: 42),
            onSeek: (_) {},
            onReturnToPicker: () => taps++,
            speed: 1,
            speeds: const [1, 1.5, 2],
            onSpeedChanged: (_) {},
          ),
        ),
      ),
    );
    await tester.pumpAndSettle();
    final play = find.byTooltip('返回选片');
    expect(
      find.descendant(of: play, matching: find.byType(CinemaButtonEdge)),
      findsOneWidget,
    );
    await tester.tap(play);
    expect(taps, 1);
    expect(tester.takeException(), isNull);
  });

  testWidgets('the viewport follows video proportions and resets for loading', (
    tester,
  ) async {
    _viewport(tester);
    final id = ValueNotifier<int?>(null);
    final texture = ValueNotifier<Rect?>(null);
    const channel = 'dreampro/cinema_viewport/';
    final sent = <String>[];
    final messenger = tester.binding.defaultBinaryMessenger;
    for (final bounds in [
      '1292/0/2372/1920',
      '0/579/3664/1341',
      '126/0/3538/1920',
      'full',
    ]) {
      messenger.setMockMessageHandler('$channel$bounds', (_) async {
        sent.add(bounds);
        return null;
      });
    }
    Widget playback(VideoFitType fit) => _app(
      DreamProCinemaSurface(
        enabled: true,
        videoBuilder: _videoBuilder,
        controls: const SizedBox.shrink(),
        onSkip: (_) {},
        textureId: id,
        textureRect: texture,
        videoFit: fit,
      ),
    );
    await tester.pumpWidget(playback(.contain));
    await tester.pumpAndSettle();
    final video = find.byKey(_video);
    expect(tester.getRect(video), Offset.zero & (_page / _dpr));
    expect(sent, isEmpty);

    id.value = 42;
    texture.value = const Rect.fromLTWH(0, 0, 1080, 1920);
    await tester.pumpAndSettle();
    expect(tester.getRect(video).width, closeTo(1080 / _dpr, 0.01));
    expect(tester.getRect(video).height, closeTo(1920 / _dpr, 0.01));
    expect(sent.last, '1292/0/2372/1920');

    texture.value = const Rect.fromLTWH(0, 0, 4800, 1000);
    await tester.pumpAndSettle();
    expect(tester.getRect(video).width, closeTo(3664 / _dpr, 0.01));
    expect(tester.getRect(video).height, closeTo(762 / _dpr, 0.01));
    expect(sent.last, '0/579/3664/1341');

    texture.value = const Rect.fromLTWH(0, 0, 1920, 1080);
    await tester.pumpAndSettle();
    expect(tester.getRect(video).width, closeTo(3412 / _dpr, 0.01));
    expect(tester.getRect(video).height, closeTo(1920 / _dpr, 0.01));
    expect(sent.last, '126/0/3538/1920');

    await tester.pumpWidget(playback(.cover));
    await tester.pumpAndSettle();
    expect(tester.getRect(video), Offset.zero & (_page / _dpr));
    expect(sent.last, 'full');

    await tester.pumpWidget(playback(.contain));
    await tester.pumpAndSettle();
    id.value = null;
    await tester.pumpAndSettle();
    expect(tester.getRect(video), Offset.zero & (_page / _dpr));
    expect(sent, [
      '1292/0/2372/1920',
      '0/579/3664/1341',
      '126/0/3538/1920',
      'full',
      '126/0/3538/1920',
      'full',
    ]);
    await tester.pumpWidget(const SizedBox.shrink());
    await tester.pumpAndSettle();
    id.dispose();
    texture.dispose();
  });

  testWidgets(
    'playback dock exposes AI depth alongside picture and subtitles',
    (tester) async {
      _viewport(tester);
      var fit = VideoFitType.contain;
      var aiDepth = false;
      final selectedTracks = <int>[];
      await tester.pumpWidget(
        _app(
          DreamProCinemaSurface(
            enabled: true,
            videoBuilder: _videoBuilder,
            onSkip: (_) {},
            controls: StatefulBuilder(
              builder: (_, update) => DreamProCinemaControls(
                key: _dock,
                duration: const Duration(minutes: 2),
                position: const Duration(seconds: 42),
                onSeek: (_) {},
                onReturnToPicker: () {},
                speed: 1.75,
                speeds: const [1, 1.75],
                onSpeedChanged: (_) {},
                onDanmakuChanged: (_) {},
                quality: VideoQuality.hdrVivid,
                qualities: const [VideoQuality.hdrVivid, VideoQuality.super4K],
                onQualityChanged: (_) async {},
                videoFit: fit,
                onVideoFitChanged: (value) => update(() => fit = value),
                aiDepthEnabled: aiDepth,
                onAiDepthChanged: (value) => update(() => aiDepth = value),
                subtitleIndex: selectedTracks.lastOrNull ?? 0,
                subtitleTracks: const ['简体中文', 'English'],
                onSubtitleChanged: (index) async {
                  update(() => selectedTracks.add(index));
                },
              ),
            ),
          ),
        ),
      );
      final video = find.byKey(_video);
      final original = tester.getRect(video);
      await tester.pumpAndSettle();
      final depth = find.text('AI 深度');
      expect(find.text('清晰显示'), findsNothing);
      expect(find.text('场景'), findsNothing);
      expect(find.byTooltip('场景与透视'), findsNothing);
      expect(tester.getRect(depth).top, greaterThan(original.bottom));
      expect(aiDepth, isFalse);
      await tester.tap(depth);
      await tester.pumpAndSettle();
      expect(aiDepth, isTrue);
      await tester.tap(depth);
      await tester.pumpAndSettle();
      expect(aiDepth, isFalse);
      await tester.tap(find.text('视频'));
      await tester.pumpAndSettle();
      expect(depth, findsNothing);
      expect(find.text('清晰显示'), findsNothing);
      final cover = find.text('裁剪填满');
      expect(tester.getRect(cover).top, greaterThan(original.bottom));
      await tester.tap(cover);
      await tester.pumpAndSettle();
      expect(fit, VideoFitType.cover);
      await tester.tap(find.text('视频'));
      await tester.pumpAndSettle();
      await tester.tap(find.text('完整显示'));
      await tester.pumpAndSettle();
      expect(fit, VideoFitType.contain);
      await tester.tap(find.byTooltip('字幕'));
      await tester.pumpAndSettle();
      await tester.tap(find.text('English'));
      await tester.pumpAndSettle();
      await tester.tap(find.byTooltip('字幕'));
      await tester.pumpAndSettle();
      await tester.tap(find.text('关闭字幕'));
      await tester.pumpAndSettle();
      expect(selectedTracks, [2, 0]);
      expect(tester.getRect(video), original);
      expect(tester.takeException(), isNull);
    },
  );

  test('depth region matches fitted video in physical atlas coordinates', () {
    final viewport = _page / _dpr;
    expect(
      cinemaDepthRect(
        const Size(1920, 1080),
        viewport,
        _dpr,
        VideoFitType.contain,
      ),
      const Rect.fromLTRB(126, 0, 3538, 1920),
    );
    expect(
      cinemaDepthRect(
        const Size(1080, 1920),
        viewport,
        _dpr,
        VideoFitType.cover,
      ),
      Offset.zero & _page,
    );
    expect(
      cinemaDepthRect(
        const Size(1920, 800),
        viewport,
        _dpr,
        VideoFitType.contain,
      ),
      const Rect.fromLTRB(0, 197, 3664, 1723),
    );
  });

  testWidgets('danmaku and quality controls fit the independent dock', (
    tester,
  ) async {
    _viewport(tester);
    final pending = Completer<void>();
    var showDanmaku = false;
    var quality = VideoQuality.high1080;
    await tester.pumpWidget(
      _app(
        DreamProCinemaSurface(
          enabled: true,
          videoBuilder: _videoBuilder,
          onSkip: (_) {},
          controls: StatefulBuilder(
            builder: (_, update) => DreamProCinemaControls(
              key: _dock,
              duration: const Duration(minutes: 2),
              position: const Duration(seconds: 42),
              onSeek: (_) {},
              onReturnToPicker: () {},
              speeds: const [1, 1.5],
              onSpeedChanged: (_) {},
              danmakuEnabled: showDanmaku,
              onDanmakuChanged: (value) => update(() => showDanmaku = value),
              quality: quality,
              qualities: VideoQuality.values
                  .where((value) => value != VideoQuality.super8k)
                  .toList(),
              onQualityChanged: (value) async {
                update(() => quality = value);
                await pending.future;
              },
            ),
          ),
        ),
      ),
    );
    final videoRect = tester.getRect(find.byKey(_video));
    await tester.pumpAndSettle();
    await tester.tap(find.byTooltip('开启弹幕'));
    await tester.pumpAndSettle();
    expect(showDanmaku, isTrue);
    await tester.tap(find.byTooltip('关闭弹幕'));
    await tester.pumpAndSettle();
    expect(showDanmaku, isFalse);
    await tester.tap(find.byTooltip('画质'));
    await tester.pumpAndSettle();
    final qualityButton = find.text('4K');
    expect(tester.getRect(qualityButton).top, greaterThan(videoRect.bottom));
    await tester.tap(qualityButton);
    await tester.pumpAndSettle();
    expect(quality, VideoQuality.super4K);
    expect(tester.widget<Slider>(find.byType(Slider)).onChanged, isNull);
    pending.complete();
    await tester.pumpAndSettle();
    expect(tester.widget<Slider>(find.byType(Slider)).onChanged, isNotNull);
    expect(tester.getRect(find.byKey(_video)), videoRect);
    expect(tester.takeException(), isNull);
  });

  test('clamps every seek to the playable range', () {
    const end = Duration(milliseconds: 12500);
    expect(cinemaSeekTarget(-dreamProSeekStep, end), Duration.zero);
    expect(cinemaSeekTarget(end + dreamProSeekStep, end), end);
    expect(cinemaSeekTarget(dreamProSeekStep, end), dreamProSeekStep);
  });

  testWidgets('dock is below the original video and disappears on return', (
    tester,
  ) async {
    WidgetController.hitTestWarningShouldBeFatal = true;
    addTearDown(() => WidgetController.hitTestWarningShouldBeFatal = false);
    _viewport(tester);
    final seeks = <Duration>[];
    final skips = <int>[];
    final speeds = <double>[];
    final pointerModes = <String>[];
    for (final mode in ['picker', 'playback']) {
      tester.binding.defaultBinaryMessenger.setMockMessageHandler(
        '$_pointerChannel/$mode',
        (_) async {
          pointerModes.add(mode);
          return null;
        },
      );
    }
    await tester.pumpWidget(
      _app(
        Builder(
          builder: (context) => TextButton(
            child: const Text('选片'),
            onPressed: () => Navigator.of(context).push<void>(
              MaterialPageRoute(
                builder: (context) => DreamProCinemaSurface(
                  enabled: true,
                  videoBuilder: _videoBuilder,
                  onSkip: skips.add,
                  controls: StatefulBuilder(
                    builder: (_, setControlsState) => DreamProCinemaControls(
                      key: _dock,
                      duration: const Duration(minutes: 2),
                      position: const Duration(seconds: 42),
                      onSeek: seeks.add,
                      onReturnToPicker: () => Navigator.of(context).pop(),
                      speed: speeds.isEmpty ? 1 : speeds.last,
                      speeds: const [0.5, 0.75, 1, 1.25, 1.5, 1.75, 2, 3],
                      onSpeedChanged: (rate) =>
                          setControlsState(() => speeds.add(rate)),
                    ),
                  ),
                ),
              ),
            ),
          ),
        ),
      ),
    );
    await tester.tap(find.text('选片'));
    await tester.pumpAndSettle();
    final screen = find.byKey(_video);
    final dock = find.byKey(_dock);
    final slider = find.byType(Slider);
    final videoElement = tester.element(screen);
    final videoRect = tester.getRect(screen);
    expect(videoRect.size, _page / _dpr);
    expect(MediaQuery.sizeOf(videoElement), _page / _dpr);
    expect(dock, findsOneWidget);
    expect(pointerModes, ['picker', 'playback']);
    expect(tester.element(screen), same(videoElement));
    expect(tester.getRect(screen), videoRect);
    final dockRect = tester.getRect(dock);
    expect(dockRect.top - videoRect.bottom, closeTo(72 / _dpr, 0.01));
    expect(dockRect.bottom, closeTo(2472 / _dpr, 0.01));
    expect(dockRect.center.dx, closeTo(videoRect.center.dx, 0.01));
    expect(dockRect.width, lessThan(videoRect.width));
    expect(find.textContaining('沉浸'), findsNothing);

    expect(find.byTooltip('暂停'), findsNothing);
    expect(find.byTooltip('播放'), findsNothing);
    expect(find.byTooltip('快退 10 秒'), findsNothing);
    expect(find.byTooltip('快进 10 秒'), findsNothing);

    await tester.tapAt(tester.getCenter(slider));
    expect(seeks.single.inSeconds, inInclusiveRange(59, 60));
    final gesture = await tester.startGesture(tester.getCenter(slider));
    await gesture.moveBy(const Offset(110, 0));
    await tester.pump(const Duration(seconds: 8));
    expect(dock, findsOneWidget);
    expect(seeks, hasLength(1));
    await gesture.up();
    expect(seeks.last, greaterThan(seeks.first));

    await tester.tap(find.byTooltip('倍速'));
    await tester.pumpAndSettle();
    final selected = find.text('1.5×');
    expect(find.text('3×'), findsOneWidget);
    expect(tester.getTopLeft(selected).dy, greaterThan(videoRect.bottom));
    await tester.tap(selected);
    await tester.pumpAndSettle();
    expect(speeds, [1.5]);
    expect(tester.getRect(screen), videoRect);
    await tester.pump(const Duration(seconds: 8));
    await tester.pumpAndSettle();
    expect(dock, findsOneWidget);
    expect(pointerModes.last, 'playback');
    expect(tester.element(screen), same(videoElement));

    await tester.tap(find.byTooltip('返回选片'));
    await tester.pumpAndSettle();
    expect(find.text('选片'), findsOneWidget);
    expect(dock, findsNothing);
    expect(pointerModes, ['picker', 'playback', 'picker']);
  });

  testWidgets('horizontal scroll seeks, vertical does not and disable hides', (
    tester,
  ) async {
    _viewport(tester);
    final directions = <int>[];
    Widget app(bool enabled) => _app(
      DreamProCinemaSurface(
        enabled: enabled,
        videoBuilder: _videoBuilder,
        onSkip: directions.add,
        controls: const ColoredBox(key: _dock, color: Colors.grey),
      ),
    );

    void scroll(Offset delta) => tester.binding.handlePointerEvent(
      PointerScrollEvent(
        kind: PointerDeviceKind.mouse,
        position: const Offset(400, 252),
        scrollDelta: delta,
      ),
    );

    await tester.pumpWidget(app(false));
    scroll(const Offset(50, 0));
    expect(directions, isEmpty);
    await tester.pumpWidget(app(true));
    scroll(const Offset(0, -50));
    expect(directions, isEmpty);
    scroll(const Offset(-50, 0));
    scroll(const Offset(50, 0));
    await tester.pump();
    expect(directions, [-1, 1]);
    await tester.pumpAndSettle();
    expect(find.byKey(_dock), findsOneWidget);
    await tester.pumpWidget(app(false));
    await tester.pumpAndSettle();
    expect(find.byKey(_dock), findsNothing);
    await tester.pumpWidget(app(true));
    await tester.pumpAndSettle();
    expect(find.byKey(_dock), findsOneWidget);
  });

  testWidgets('picker scene choices send the selected mode', (tester) async {
    _viewport(tester);
    final messenger = tester.binding.defaultBinaryMessenger;
    final sent = <String>[];
    for (final mode in ['theater', 'stars', 'dark']) {
      messenger.setMockMessageHandler('dreampro/cinema_scene/$mode', (_) async {
        sent.add(mode);
        return null;
      });
    }
    await tester.pumpWidget(_app(const SizedBox.expand()));
    await tester.pumpAndSettle();
    expect(find.text('灰度透视').hitTestable(), findsOneWidget);
    for (final label in ['影院', '夜空', '黑幕']) {
      await tester.tap(find.text(label));
      await tester.pumpAndSettle();
    }
    expect(sent, ['theater', 'stars', 'dark']);
    expect(find.text('灰度透视').hitTestable(), findsOneWidget);
    expect(find.text('场景'), findsNothing);
    expect(find.text('清晰显示'), findsNothing);
    await tester.pumpWidget(const SizedBox.shrink());
    await tester.pumpAndSettle();
  });

  testWidgets('unextended view keeps its full original viewport', (
    tester,
  ) async {
    _viewport(tester, _page);
    await tester.pumpWidget(
      _app(
        DreamProCinemaSurface(
          enabled: true,
          videoBuilder: _videoBuilder,
          onSkip: (_) {},
          controls: const ColoredBox(key: _dock, color: Colors.grey),
        ),
      ),
    );
    final screen = find.byKey(_video);
    await tester.tap(screen);
    await tester.pumpAndSettle();
    expect(tester.getSize(screen), _page / _dpr);
    expect(find.byKey(_dock), findsNothing);
  });

  test('uses the active part format and falls back to stereo for VR180', () {
    expect(cinemaVideoFormat('DeoVR 沉浸式 VR 视频'), (
      CinemaProjection.vr180,
      CinemaStereo.sbs,
    ));
    expect(cinemaVideoFormat('VR180 SBS', part: 'VR360 单眼'), (
      CinemaProjection.vr360,
      CinemaStereo.mono,
    ));
    expect(cinemaVideoFormat('VR180 鱼眼 half'), (
      CinemaProjection.fisheye180,
      CinemaStereo.sbs,
    ));
    expect(cinemaVideoFormat('VR180 全高清'), (
      CinemaProjection.vr180,
      CinemaStereo.sbs,
    ));
  });

  test('detects BV1KEVB6QEBs and explicit stereo layouts', () {
    expect(cinemaVideoFormat('DeoVR 沉浸式VR视频 8K高清视频 180分频 VR眼镜视频 3D视频'), (
      CinemaProjection.vr180,
      CinemaStereo.sbs,
    ));
    expect(cinemaVideoFormat('VR 360 上下分屏'), (
      CinemaProjection.vr360,
      CinemaStereo.overUnder,
    ));
    expect(cinemaVideoFormat('VR360 mono'), (
      CinemaProjection.vr360,
      CinemaStereo.mono,
    ));
    expect(cinemaVideoFormat('VR180 right-left'), (
      CinemaProjection.vr180,
      CinemaStereo.reversedSbs,
    ));
  });

  testWidgets('picker light switch publishes its state', (tester) async {
    _viewport(tester);
    final sent = <String>[];
    final messenger = tester.binding.defaultBinaryMessenger;
    for (final mode in ['on', 'off']) {
      messenger.setMockMessageHandler('dreampro/cinema_scene/ambient/$mode', (
        _,
      ) async {
        sent.add(mode);
        return null;
      });
    }
    await tester.pumpWidget(_app(const SizedBox.expand()));
    await tester.pumpAndSettle();
    final toggle = find.text('动态光效').hitTestable();
    await tester.tap(toggle);
    await tester.pumpAndSettle();
    await tester.tap(toggle);
    await tester.pumpAndSettle();
    expect(sent, ['on', 'off']);
  });

  testWidgets(
    'top-level video switches and projection fit the dock at double text scale',
    (tester) async {
      _viewport(tester);
      var vr = false;
      var spatial = false;
      CinemaVideoFormat format = (CinemaProjection.vr180, CinemaStereo.sbs);
      await tester.pumpWidget(
        _app(
          DreamProCinemaSurface(
            enabled: true,
            videoBuilder: _videoBuilder,
            onSkip: (_) {},
            controls: MediaQuery(
              data: const MediaQueryData(textScaler: TextScaler.linear(2)),
              child: StatefulBuilder(
                builder: (_, update) => DreamProCinemaControls(
                  duration: const Duration(minutes: 2),
                  position: Duration.zero,
                  onSeek: (_) {},
                  onReturnToPicker: () {},
                  onVideoFitChanged: (_) {},
                  vrEnabled: vr,
                  onVrChanged: (value) => update(() => vr = value),
                  vrFormat: format,
                  onVrFormatChanged: (value) => update(() => format = value),
                  spatialDanmakuEnabled: spatial,
                  onSpatialDanmakuChanged: (value) =>
                      update(() => spatial = value),
                ),
              ),
            ),
          ),
        ),
      );
      await tester.pumpAndSettle();
      for (final label in ['VR 模式', '空间弹幕']) {
        final control = find.text(label).hitTestable();
        expect(control, findsOneWidget, reason: label);
        await tester.tap(control);
        await tester.pumpAndSettle();
      }
      await tester.tap(find.text('视频').hitTestable());
      await tester.pumpAndSettle();
      expect(find.text('VR 模式'), findsNothing);
      expect(find.text('空间弹幕'), findsNothing);
      for (final label in [
        'VR180',
        'VR360',
        '左右眼',
        '上下眼',
      ]) {
        final control = find.text(label).hitTestable();
        expect(control, findsOneWidget, reason: label);
        await tester.tap(control);
        await tester.pumpAndSettle();
      }
      expect(vr, isTrue);
      expect(spatial, isTrue);
      expect(format, (CinemaProjection.vr360, CinemaStereo.overUnder));
      expect(tester.takeException(), isNull);
    },
  );

  testWidgets(
    'playback publishes effects only for a ready video and clears on texture loss',
    (tester) async {
      _viewport(tester);
      final id = ValueNotifier<int?>(null);
      final rect = ValueNotifier<Rect?>(const Rect.fromLTWH(0, 0, 8192, 4096));
      final effects = <int>[];
      for (final value in [0, 23]) {
        tester.binding.defaultBinaryMessenger.setMockMessageHandler(
          'dreampro/cinema_effects/$value',
          (_) async {
            effects.add(value);
            return null;
          },
        );
      }
      const danmaku = Key('spatial-danmaku');
      await tester.pumpWidget(
        _app(
          DreamProCinemaSurface(
            enabled: true,
            videoBuilder: _videoBuilder,
            controls: const SizedBox.shrink(),
            onSkip: (_) {},
            textureId: id,
            textureRect: rect,
            vrFormat: (CinemaProjection.vr180, CinemaStereo.sbs),
            spatialDanmaku: (_) => const SizedBox.expand(key: danmaku),
            videoFit: .cover,
          ),
        ),
      );
      await tester.pumpAndSettle();
      expect(effects, isEmpty);
      id.value = 1;
      await tester.pumpAndSettle();
      expect(effects, [23]);
      final videoRect = tester.getRect(find.byKey(_video));
      expect(videoRect.width / videoRect.height, closeTo(2, 0.01));
      expect(
        tester.getTopLeft(find.byKey(danmaku)).dy,
        closeTo(2472 / _dpr, 0.01),
      );
      id.value = null;
      await tester.pumpAndSettle();
      expect(effects, [23, 0]);
      await tester.pumpWidget(const SizedBox.shrink());
      await tester.pumpAndSettle();
      id.dispose();
      rect.dispose();
    },
  );
}
