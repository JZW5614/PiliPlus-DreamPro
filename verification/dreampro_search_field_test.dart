import 'dart:convert';

import 'package:PiliPlus/common/widgets/dreampro_keyboard.dart';
import 'package:PiliPlus/common/widgets/dreampro_search_field.dart';
import 'package:PiliPlus/utils/dreampro_cinema.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';

void main() {
  for (final constrained in [false, true]) {
    final layout = constrained ? 'constrained' : 'full';
    testWidgets('cinema search composes Chinese in the $layout viewport', (
      tester,
    ) async {
      tester.view.devicePixelRatio = 3.75;
      tester.view.physicalSize = const Size(3664, 2952);
      addTearDown(tester.view.reset);
      final messenger = tester.binding.defaultBinaryMessenger;
      messenger.setMockMessageHandler('flutter/assets', (data) async {
        final name = utf8.decode(data!.buffer.asUint8List());
        if (name != dreamProPinyinAsset) return null;
        return ByteData.sublistView(
          utf8.encode('ni\t你\t尼\nnihao\t你好\nhao\t好\n'),
        );
      });
      final controller = TextEditingController();
      final focusNode = FocusNode();
      final changes = <String>[];
      final searches = <String>[];
      await tester.pumpWidget(
        MaterialApp(
          builder: (_, child) => DreamProCinemaFrame(
            child: constrained
                ? Center(child: SizedBox(width: 500, height: 270, child: child))
                : child!,
          ),
          home: Material(
            child: DreamProSearchField(
              controller: controller,
              focusNode: focusNode,
              decoration: const InputDecoration(hintText: '关键字'),
              onChanged: changes.add,
              onSearch: () => searches.add(controller.text),
            ),
          ),
        ),
      );
      final field = find.byType(TextField);
      expect(tester.widget<TextField>(field).readOnly, isFalse);
      await tester.tap(field);
      await tester.pumpAndSettle();
      expect(find.byType(Dialog), findsOneWidget);
      for (final letter in 'abcdefghijklmnopqrstuvwxyz'.split('')) {
        expect(find.text(letter).hitTestable(), findsOneWidget, reason: letter);
      }
      for (final letter in 'nihao'.split('')) {
        await tester.tap(find.text(letter));
        await tester.pumpAndSettle();
      }
      if (constrained) {
        expect(find.text('nihao│', findRichText: true), findsOneWidget);
        await tester.pumpWidget(const SizedBox.shrink());
        controller.dispose();
        focusNode.dispose();
        return;
      }
      await tester.tap(find.text('你好'));
      await tester.pumpAndSettle();
      await tester.tap(find.text('搜索'));
      await tester.pumpAndSettle();
      expect(changes, ['你好']);
      expect(searches, ['你好']);
      await tester.tap(field);
      await tester.pumpAndSettle();
      await tester.tap(find.byTooltip('清空输入'));
      await tester.pumpAndSettle();
      await tester.tap(find.text('ABC'));
      await tester.pumpAndSettle();
      await tester.tap(find.byTooltip('大写'));
      await tester.pumpAndSettle();
      await tester.tap(find.text('B'));
      await tester.tap(find.text('V'));
      await tester.pumpAndSettle();
      await tester.tap(find.text('123'));
      await tester.pumpAndSettle();
      await tester.tap(find.text('1'));
      await tester.pumpAndSettle();
      await tester.tap(find.text('搜索'));
      await tester.pumpAndSettle();
      expect(searches, ['你好', 'BV1']);
      await tester.tap(field);
      await tester.pumpAndSettle();
      await tester.tap(find.byTooltip('关闭键盘'));
      await tester.pumpAndSettle();
      expect(searches, ['你好', 'BV1']);
      await tester.pumpWidget(const SizedBox.shrink());
      controller.dispose();
      focusNode.dispose();
    }, skip: !dreamProCinema);
  }
}
