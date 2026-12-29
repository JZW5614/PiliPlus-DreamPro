import 'dart:async';

import 'package:PiliPlus/pages/home/widgets/dreampro_picker_controls.dart';
import 'package:PiliPlus/pages/video/widgets/dreampro_cinema_controls.dart';
import 'package:PiliPlus/utils/dreampro_cinema.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  testWidgets('picker dock hands off to playback and restores on return', (
    tester,
  ) async {
    tester.view.devicePixelRatio = 3.75;
    tester.view.physicalSize = const Size(3664, 2952);
    addTearDown(tester.view.reset);
    final navigator = GlobalKey<NavigatorState>();
    final pointerModes = <String>[];
    final speeds = <bool>[];
    final start = Completer<void>();
    final messenger = tester.binding.defaultBinaryMessenger;
    Future<void> stick(bool held) async {
      await tester.binding.defaultBinaryMessenger.handlePlatformMessage(
        'dreampro/cinema_speed/${held ? 'start' : 'stop'}',
        null,
        (_) {},
      );
      await tester.pump();
    }

    for (final mode in ['picker', 'playback', 'browse']) {
      messenger.setMockMessageHandler('dreampro/cinema_pointer/$mode', (
        _,
      ) async {
        pointerModes.add(mode);
        return null;
      });
    }
    await tester.pumpWidget(
      MaterialApp(
        navigatorKey: navigator,
        builder: (_, child) => DreamProCinemaFrame(
          pickerControls: const DreamProPickerControls(),
          child: child!,
        ),
        home: const SizedBox.expand(key: Key('picker')),
      ),
    );
    await tester.pumpAndSettle();
    final clearDisplay = find.text('清晰显示');
    final scenes = ['黑幕', '影院', '夜空', '灰度透视'].map(find.text);
    expect(pointerModes.last, 'picker');
    expect(find.text('设置'), findsNothing);
    expect(find.text('场景'), findsNothing);
    expect(clearDisplay, findsNothing);
    for (final scene in scenes) {
      expect(scene.hitTestable(), findsOneWidget);
    }
    expect(
      tester.getRect(scenes.first).top,
      greaterThan(tester.getRect(find.byKey(const Key('picker'))).bottom),
    );
    await stick(true);
    expect(speeds, isEmpty);

    for (final page in ['历史记录', '我的', '动态', '通知']) {
      unawaited(
        navigator.currentState!.push<void>(
          MaterialPageRoute(builder: (_) => Scaffold(body: Text(page))),
        ),
      );
      await tester.pumpAndSettle();
      expect(find.text(page), findsOneWidget);
      for (final scene in scenes) {
        expect(scene.hitTestable(), findsOneWidget);
      }
      expect(pointerModes, ['picker']);
      navigator.currentState!.pop();
      await tester.pumpAndSettle();
    }

    unawaited(
      navigator.currentState!.push<void>(
        MaterialPageRoute(
          builder: (_) => DreamProCinemaSurface(
            enabled: true,
            videoBuilder: (_) => const ColoredBox(color: Colors.black),
            onSkip: (_) {},
            onSpeedBoost: (held) async {
              speeds.add(held);
              if (held) await start.future;
            },
            controls: DreamProCinemaControls(
              duration: const Duration(minutes: 1),
              position: Duration.zero,
              onSeek: (_) {},
              onReturnToPicker: () {},
              onVideoFitChanged: (_) {},
            ),
          ),
        ),
      ),
    );
    await tester.pumpAndSettle();
    expect(clearDisplay, findsNothing);
    for (final scene in scenes) {
      expect(scene, findsNothing);
    }
    expect(pointerModes.last, 'playback');
    await stick(true);
    await stick(true);
    await stick(false);
    expect(speeds, [true]);
    start.complete();
    await tester.pump();
    expect(speeds, [true, false]);
    await stick(true);
    expect(speeds, [true, false, true]);
    await tester.tap(find.text('视频'));
    await tester.pumpAndSettle();
    expect(clearDisplay, findsNothing);
    expect(find.text('场景'), findsNothing);

    navigator.currentState!.pop();
    await tester.pumpAndSettle();
    expect(clearDisplay, findsNothing);
    for (final scene in scenes) {
      expect(scene.hitTestable(), findsOneWidget);
    }
    expect(pointerModes.last, 'picker');
    expect(speeds, [true, false, true, false]);
    expect(tester.takeException(), isNull);
    await tester.pumpWidget(const SizedBox.shrink());
    await tester.pumpAndSettle();
  }, skip: !dreamProCinema);

  testWidgets('refresh is beside the cards and accepts one request at a time', (
    tester,
  ) async {
    final request = Completer<void>();
    var calls = 0;
    await tester.pumpWidget(
      MaterialApp(
        home: DreamProPickerRefresh(
          onRefresh: () {
            calls++;
            return request.future;
          },
          child: const SizedBox.expand(key: Key('cards')),
        ),
      ),
    );
    final button = find.byType(IconButton);
    final cards = find.byKey(const Key('cards'));
    expect(
      tester.getRect(button).left,
      greaterThanOrEqualTo(tester.getRect(cards).right),
    );
    await tester.tap(button);
    await tester.tap(button);
    await tester.pump();
    expect(calls, 1);
    expect(find.byType(CircularProgressIndicator), findsOneWidget);
    request.complete();
    await tester.pumpAndSettle();
    expect(find.byTooltip('刷新推荐'), findsOneWidget);
    expect(tester.takeException(), isNull);
  });
}
