import 'package:PiliPlus/utils/dreampro_cinema.dart';
import 'package:flutter/cupertino.dart' show CupertinoTextField;
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';

void main() {
  Future<void> mount(WidgetTester tester, Widget child) async {
    tester.view.devicePixelRatio = 3.75;
    tester.view.physicalSize = const Size(3664, 2952);
    addTearDown(tester.view.reset);
    await tester.pumpWidget(
      MaterialApp(
        builder: (_, child) => DreamProCinemaFrame(child: child!),
        home: Scaffold(body: child),
      ),
    );
  }

  Future<void> tap(WidgetTester tester, Finder finder) async {
    await tester.tap(finder);
    await tester.pumpAndSettle();
  }

  Finder key(String label) =>
      find.descendant(of: find.byType(Dialog), matching: find.text(label));

  testWidgets('account uses Latin layout and the field formatter', (
    tester,
  ) async {
    final controller = TextEditingController();
    addTearDown(controller.dispose);
    final changes = <String>[];
    await mount(
      tester,
      TextField(
        controller: controller,
        keyboardType: TextInputType.emailAddress,
        inputFormatters: [FilteringTextInputFormatter.deny(RegExp(r'\s'))],
        onChanged: changes.add,
      ),
    );
    await tap(tester, find.byType(TextField));
    expect(key('q').hitTestable(), findsOneWidget);
    expect(
      tester.testTextInput.log.where((m) => m.method == 'TextInput.show'),
      isEmpty,
    );
    await tap(tester, key('a'));
    await tap(tester, find.byTooltip('空格'));
    await tap(tester, key('符号'));
    await tap(tester, key('@'));
    await tap(tester, key('完成'));
    expect(controller.text, 'a@');
    expect(changes, ['a@']);
  });

  testWidgets('password masks the draft and cancellation keeps the field', (
    tester,
  ) async {
    final controller = TextEditingController(text: 'keep');
    addTearDown(controller.dispose);
    await mount(
      tester,
      TextField(
        controller: controller,
        obscureText: true,
        keyboardType: TextInputType.visiblePassword,
      ),
    );
    await tap(tester, find.byType(TextField));
    expect(
      find.descendant(
        of: find.byType(Dialog),
        matching: find.textContaining('keep', findRichText: true),
      ),
      findsNothing,
    );
    expect(find.textContaining('••••', findRichText: true), findsWidgets);
    await tap(tester, find.byTooltip('清空输入'));
    await tap(tester, key('符号'));
    for (final symbol in r'!@#$%^&*()-_=+[]{}\|'.split('')) {
      expect(key(symbol).hitTestable(), findsOneWidget, reason: symbol);
    }
    await tap(tester, key('#'));
    await tap(tester, find.byTooltip('关闭键盘'));
    expect(controller.text, 'keep');
    await tap(tester, find.byType(TextField));
    await tap(tester, find.byTooltip('清空输入'));
    await tap(tester, key('q'));
    await tap(tester, find.byTooltip('空格'));
    await tap(tester, key('完成'));
    expect(controller.text, 'q ');
  });

  for (final type in [
    TextInputType.phone,
    TextInputType.number,
    const TextInputType.numberWithOptions(signed: true, decimal: true),
  ]) {
    testWidgets('numeric layout fits the atlas for $type', (tester) async {
      final controller = TextEditingController();
      addTearDown(controller.dispose);
      final digitsOnly = type == TextInputType.number;
      await mount(
        tester,
        TextField(
          controller: controller,
          keyboardType: type,
          maxLength: digitsOnly ? 2 : null,
          inputFormatters: [
            if (digitsOnly) FilteringTextInputFormatter.digitsOnly,
          ],
        ),
      );
      await tap(tester, find.byType(TextField));
      expect(key('q'), findsNothing);
      for (final digit in '1234567890'.split('')) {
        expect(key(digit).hitTestable(), findsOneWidget, reason: digit);
      }
      for (final digit in ['-', '1', '.', '2', '3']) {
        await tap(tester, key(digit));
      }
      await tap(tester, key('完成'));
      expect(controller.text, digitsOnly ? '12' : '-1.23');
    });
  }

  testWidgets('Cupertino field opens keyboard above its original dialog', (
    tester,
  ) async {
    final controller = TextEditingController(text: 'abc');
    addTearDown(controller.dispose);
    await mount(
      tester,
      Builder(
        builder: (context) => TextButton(
          onPressed: () => showDialog<void>(
            context: context,
            builder: (_) => Dialog(
              child: CupertinoTextField(
                controller: controller,
                keyboardType: TextInputType.url,
                maxLines: 3,
                textInputAction: TextInputAction.newline,
              ),
            ),
          ),
          child: const Text('编辑'),
        ),
      ),
    );
    await tap(tester, find.text('编辑'));
    await tap(tester, find.byType(CupertinoTextField));
    await tap(tester, find.byTooltip('光标左移'));
    await tap(tester, find.byTooltip('换行'));
    await tap(tester, key('完成'));
    expect(controller.text, 'ab\nc');
    expect(find.byType(CupertinoTextField), findsOneWidget);
    expect(find.byType(Dialog), findsOneWidget);
  });

  testWidgets('autofocus and selection work for formatted text forms', (
    tester,
  ) async {
    final controller = TextEditingController.fromValue(
      const TextEditingValue(
        text: 'abcd',
        selection: TextSelection(baseOffset: 1, extentOffset: 3),
      ),
    );
    addTearDown(controller.dispose);
    await mount(
      tester,
      TextFormField(
        autofocus: true,
        controller: controller,
        keyboardType: TextInputType.url,
      ),
    );
    await tester.pumpAndSettle();
    await tap(tester, key('q'));
    await tap(tester, key('完成'));
    expect(controller.text, 'aqd');
    expect(controller.selection, const TextSelection.collapsed(offset: 2));
  });

  testWidgets('read-only and disabled fields leave the keyboard hidden', (
    tester,
  ) async {
    await mount(
      tester,
      const Column(
        children: [
          TextField(readOnly: true),
          TextField(enabled: false),
          TextField(keyboardType: TextInputType.none),
        ],
      ),
    );
    for (var i = 0; i < 3; i++) {
      await tap(tester, find.byType(TextField).at(i));
      expect(find.byType(Dialog), findsNothing);
    }
  });
}
