import 'dart:async';

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

const dreamProPinyinAsset = 'dreampro/pinyin.tsv';

class DreamProTextInputControl with TextInputControl {
  TextInputClient? _client;
  TextInputConfiguration? _configuration;
  DialogRoute<TextEditingValue>? _route;
  bool _showScheduled = false;
  bool _disposed = false;

  @override
  void attach(TextInputClient client, TextInputConfiguration configuration) {
    if (!identical(_client, client)) _close();
    _client = client;
    _configuration = configuration;
  }

  @override
  void updateConfig(TextInputConfiguration configuration) {
    _configuration = configuration;
  }

  @override
  void detach(TextInputClient client) {
    if (!identical(_client, client)) return;
    _client = null;
    _configuration = null;
    _close();
  }

  @override
  void hide() => _close();

  void dispose() {
    _disposed = true;
    _client = null;
    _close();
  }

  void _close() {
    final route = _route;
    if (route == null) return;
    _route = null;
    // A field can detach during build, or while its own route is being removed.
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (route.isActive) route.navigator?.removeRoute(route);
    });
    WidgetsBinding.instance.ensureVisualUpdate();
  }

  @override
  void show() {
    if (_disposed || _showScheduled || _route != null) return;
    _showScheduled = true;
    WidgetsBinding.instance.addPostFrameCallback((_) {
      _showScheduled = false;
      if (!_disposed && _route == null) unawaited(_open());
    });
    WidgetsBinding.instance.ensureVisualUpdate();
  }

  Future<void> _open() async {
    final client = _client;
    final configuration = _configuration;
    if (client == null ||
        client is! State ||
        !(client as State).mounted ||
        configuration == null ||
        configuration.readOnly ||
        configuration.inputType == TextInputType.none) {
      return;
    }
    final context = (client as State).context;
    if (ModalRoute.isCurrentOf(context) == false) return;
    final navigator = Navigator.maybeOf(context);
    final initial = client.currentTextEditingValue;
    if (navigator == null || initial == null) return;

    final route = DialogRoute<TextEditingValue>(
      context: context,
      themes: InheritedTheme.capture(from: context, to: navigator.context),
      // Keep the text connection attached to the field behind the dialog.
      requestFocus: false,
      builder: (_) => ExcludeFocus(
        child: _PinyinKeyboard(initialValue: initial, config: configuration),
      ),
    );
    _route = route;
    final result = await navigator.push(route);
    if (!identical(_route, route)) return;
    _route = null;
    if (result == null ||
        !identical(_client, client) ||
        client.currentTextEditingValue?.text != initial.text) {
      return;
    }
    TextInput.updateEditingValue(result);
    if (identical(_client, client) &&
        configuration.inputAction != TextInputAction.newline) {
      client.performAction(configuration.inputAction);
    }
  }
}

typedef _Candidate = ({String text, int consumed});

enum _KeyboardMode { pinyin, latin, numbers, symbols }

class _PinyinKeyboard extends StatefulWidget {
  const _PinyinKeyboard({required this.initialValue, required this.config});

  final TextEditingValue initialValue;
  final TextInputConfiguration config;

  @override
  State<_PinyinKeyboard> createState() => _PinyinKeyboardState();
}

class _PinyinKeyboardState extends State<_PinyinKeyboard> {
  static Future<Map<String, List<String>>>? _cachedDictionary;
  static const _pageSize = 6;
  late final Future<Map<String, List<String>>> _dictionary =
      _cachedDictionary ??= _loadDictionary();
  late TextEditingValue _value = _initialValue();
  late _KeyboardMode _mode = _initialMode();
  String _pinyin = '';
  bool _uppercase = false;
  int _page = 0;

  TextEditingValue _initialValue() {
    final value = widget.initialValue;
    final selection = value.selection;
    return value.copyWith(
      selection: selection.isValid && selection.end <= value.text.length
          ? selection
          : TextSelection.collapsed(offset: value.text.length),
      composing: TextRange.empty,
    );
  }

  _KeyboardMode _initialMode() {
    final type = widget.config.inputType;
    if (type == TextInputType.phone ||
        type.index == TextInputType.number.index ||
        type == TextInputType.datetime) {
      return _KeyboardMode.numbers;
    }
    if (widget.config.obscureText ||
        type == TextInputType.visiblePassword ||
        type == TextInputType.emailAddress ||
        type == TextInputType.url) {
      return _KeyboardMode.latin;
    }
    return _KeyboardMode.pinyin;
  }

  static Future<Map<String, List<String>>> _loadDictionary() async {
    try {
      final source = await rootBundle.loadString(dreamProPinyinAsset);
      return {
        for (final line in source.split('\n'))
          if (line.contains('\t'))
            line.substring(0, line.indexOf('\t')): line
                .substring(line.indexOf('\t') + 1)
                .split('\t'),
      };
    } catch (_) {
      _cachedDictionary = null;
      rethrow;
    }
  }

  Iterable<_Candidate> _candidates(
    Map<String, List<String>> dictionary,
    String input,
  ) sync* {
    for (var length = input.length; length > 0; length--) {
      final words = dictionary[input.substring(0, length)];
      if (words == null) continue;
      yield* words.map((word) => (text: word, consumed: length));
    }
  }

  void _replace(String text, [TextRange? range]) {
    final selection = range ?? _value.selection;
    _value = TextEditingValue(
      text: _value.text.replaceRange(selection.start, selection.end, text),
      selection: TextSelection.collapsed(offset: selection.start + text.length),
    );
  }

  void _type(String key) => setState(() {
    if (_mode == _KeyboardMode.pinyin) {
      if (_pinyin.length < 32) _pinyin += key;
      _page = 0;
    } else {
      _replace(key);
    }
  });

  void _choose(_Candidate value) => setState(() {
    _replace(value.text);
    _pinyin = _pinyin.substring(value.consumed);
    _page = 0;
  });

  void _backspace() => setState(() {
    if (_pinyin.isNotEmpty) {
      _pinyin = _pinyin.substring(0, _pinyin.length - 1);
      _page = 0;
    } else if (!_value.selection.isCollapsed) {
      _replace('');
    } else if (_value.selection.start > 0) {
      final end = _value.selection.start;
      final character = _value.text.substring(0, end).characters.last;
      _replace('', TextRange(start: end - character.length, end: end));
    }
  });

  void _commitPinyin(Map<String, List<String>> dictionary) {
    if (_pinyin.isEmpty) return;
    final query = StringBuffer();
    var remaining = _pinyin;
    while (remaining.isNotEmpty) {
      final candidate = _candidates(dictionary, remaining).firstOrNull;
      if (candidate == null) {
        query.write(remaining);
        break;
      }
      query.write(candidate.text);
      remaining = remaining.substring(candidate.consumed);
    }
    _replace(query.toString());
    _pinyin = '';
    _page = 0;
  }

  void _moveCursor(bool forward, Map<String, List<String>> dictionary) {
    setState(() {
      _commitPinyin(dictionary);
      final selection = _value.selection;
      var offset = forward ? selection.end : selection.start;
      if (selection.isCollapsed) {
        if (forward && offset < _value.text.length) {
          offset += _value.text.substring(offset).characters.first.length;
        } else if (!forward && offset > 0) {
          offset -= _value.text.substring(0, offset).characters.last.length;
        }
      }
      _value = _value.copyWith(
        selection: TextSelection.collapsed(offset: offset),
      );
    });
  }

  void _finish(Map<String, List<String>> dictionary) {
    _commitPinyin(dictionary);
    final text = _value.text.trim();
    if (widget.config.inputAction == TextInputAction.search &&
        text != _value.text) {
      _value = TextEditingValue(
        text: text,
        selection: TextSelection.collapsed(offset: text.length),
      );
    }
    Navigator.pop(context, _value);
  }

  Widget _key(String label, VoidCallback action, {double width = 49}) =>
      SizedBox(
        width: width,
        height: 43,
        child: FilledButton.tonal(
          style: FilledButton.styleFrom(
            padding: EdgeInsets.zero,
            shape: RoundedRectangleBorder(
              borderRadius: BorderRadius.circular(8),
            ),
          ),
          onPressed: action,
          child: Text(label, maxLines: 1),
        ),
      );

  Widget _row(String keys, {double width = 49}) => Row(
    mainAxisAlignment: MainAxisAlignment.center,
    spacing: 5,
    children: [
      for (final key in keys.split(''))
        _key(key, () => _type(key), width: width),
    ],
  );

  @override
  Widget build(BuildContext context) => Dialog(
    insetPadding: const EdgeInsets.symmetric(horizontal: 24, vertical: 16),
    child: FittedBox(
      fit: BoxFit.scaleDown,
      clipBehavior: Clip.hardEdge,
      child: _buildKeyboard(),
    ),
  );

  Widget _buildKeyboard() {
    return SizedBox(
      width: 620,
      child: Padding(
        padding: const EdgeInsets.all(18),
        child: FutureBuilder(
          future: _dictionary,
          builder: (context, snapshot) {
            final dictionary = snapshot.data ?? const <String, List<String>>{};
            final candidates = _candidates(dictionary, _pinyin).toList();
            final rows = switch (_mode) {
              _KeyboardMode.numbers => ['123', '456', '789', '+0.-'],
              _KeyboardMode.symbols => [
                r'!@#$%^&*()',
                r'-_=+[]{}\|',
                ''';:'",.<>/?''',
                '`~',
              ],
              _KeyboardMode.latin when _uppercase => [
                'QWERTYUIOP',
                'ASDFGHJKL',
                'ZXCVBNM',
              ],
              _ => ['qwertyuiop', 'asdfghjkl', 'zxcvbnm'],
            };
            final search = widget.config.inputAction == TextInputAction.search;
            final selection = _value.selection;
            final colors = Theme.of(context).colorScheme;
            return Column(
              mainAxisSize: MainAxisSize.min,
              spacing: 6,
              children: [
                Row(
                  children: [
                    Expanded(
                      child: SingleChildScrollView(
                        scrollDirection: Axis.horizontal,
                        reverse: true,
                        child: Text.rich(
                          TextSpan(
                            text: _preview(
                              _value.text.substring(0, selection.start),
                            ),
                            children: [
                              if (!selection.isCollapsed && _pinyin.isEmpty)
                                TextSpan(
                                  text: _preview(
                                    selection.textInside(_value.text),
                                  ),
                                  style: TextStyle(
                                    backgroundColor: colors.primaryContainer,
                                  ),
                                ),
                              TextSpan(
                                text: _preview(_pinyin),
                                style: TextStyle(
                                  color: colors.primary,
                                  decoration: TextDecoration.underline,
                                ),
                              ),
                              if (selection.isCollapsed)
                                TextSpan(
                                  text: '│',
                                  style: TextStyle(color: colors.primary),
                                ),
                              TextSpan(
                                text: _preview(
                                  selection.textAfter(_value.text),
                                ),
                              ),
                            ],
                          ),
                          style: Theme.of(context).textTheme.titleLarge,
                          maxLines: 1,
                        ),
                      ),
                    ),
                    IconButton(
                      tooltip: '清空输入',
                      onPressed: () => setState(() {
                        _value = const TextEditingValue(
                          selection: TextSelection.collapsed(offset: 0),
                        );
                        _pinyin = '';
                        _page = 0;
                      }),
                      icon: const Icon(Icons.clear_all),
                    ),
                    IconButton(
                      tooltip: '关闭键盘',
                      onPressed: () => Navigator.pop(context),
                      icon: const Icon(Icons.close),
                    ),
                  ],
                ),
                if (_mode == _KeyboardMode.pinyin)
                  SizedBox(
                    height: 48,
                    child: Row(
                      children: [
                        IconButton(
                          tooltip: '上一页候选',
                          onPressed: _page == 0
                              ? null
                              : () => setState(() => _page--),
                          icon: const Icon(Icons.chevron_left),
                        ),
                        Expanded(
                          child: snapshot.hasError
                              ? const Text('拼音词库加载失败')
                              : Row(
                                  children: [
                                    for (final value
                                        in candidates
                                            .skip(_page * _pageSize)
                                            .take(_pageSize))
                                      Expanded(
                                        child: TextButton(
                                          onPressed: () => _choose(value),
                                          child: Text(
                                            value.text,
                                            maxLines: 1,
                                            overflow: TextOverflow.ellipsis,
                                          ),
                                        ),
                                      ),
                                  ],
                                ),
                        ),
                        IconButton(
                          tooltip: '下一页候选',
                          onPressed: (_page + 1) * _pageSize < candidates.length
                              ? () => setState(() => _page++)
                              : null,
                          icon: const Icon(Icons.chevron_right),
                        ),
                      ],
                    ),
                  ),
                for (final keys in rows)
                  _row(keys, width: _mode == _KeyboardMode.numbers ? 88 : 49),
                Wrap(
                  alignment: WrapAlignment.center,
                  spacing: 5,
                  runSpacing: 4,
                  children: [
                    SegmentedButton<_KeyboardMode>(
                      showSelectedIcon: false,
                      segments: const [
                        ButtonSegment(
                          value: _KeyboardMode.pinyin,
                          label: Text('拼音'),
                        ),
                        ButtonSegment(
                          value: _KeyboardMode.latin,
                          label: Text('ABC'),
                        ),
                        ButtonSegment(
                          value: _KeyboardMode.numbers,
                          label: Text('123'),
                        ),
                        ButtonSegment(
                          value: _KeyboardMode.symbols,
                          label: Text('符号'),
                        ),
                      ],
                      selected: {_mode},
                      onSelectionChanged: (selection) => setState(() {
                        _commitPinyin(dictionary);
                        _mode = selection.single;
                      }),
                    ),
                    if (_mode == _KeyboardMode.latin)
                      IconButton(
                        tooltip: _uppercase ? '小写' : '大写',
                        onPressed: () =>
                            setState(() => _uppercase = !_uppercase),
                        icon: const Icon(Icons.arrow_upward),
                      ),
                    IconButton(
                      tooltip: '光标左移',
                      onPressed: () => _moveCursor(false, dictionary),
                      icon: const Icon(Icons.chevron_left),
                    ),
                    IconButton(
                      tooltip: '光标右移',
                      onPressed: () => _moveCursor(true, dictionary),
                      icon: const Icon(Icons.chevron_right),
                    ),
                    IconButton(
                      tooltip: '空格',
                      onPressed: () {
                        if (candidates.isNotEmpty) {
                          _choose(candidates.first);
                        } else {
                          setState(() {
                            _commitPinyin(dictionary);
                            _replace(' ');
                          });
                        }
                      },
                      icon: const Icon(Icons.space_bar),
                    ),
                    if (widget.config.inputAction == TextInputAction.newline)
                      IconButton(
                        tooltip: '换行',
                        onPressed: () => setState(() {
                          _commitPinyin(dictionary);
                          _replace('\n');
                        }),
                        icon: const Icon(Icons.keyboard_return),
                      ),
                    IconButton(
                      tooltip: '退格',
                      onPressed: _backspace,
                      icon: const Icon(Icons.backspace_outlined),
                    ),
                    FilledButton.icon(
                      onPressed:
                          search &&
                              _value.text.trim().isEmpty &&
                              _pinyin.isEmpty
                          ? null
                          : () => _finish(dictionary),
                      icon: Icon(search ? Icons.search : Icons.check),
                      label: Text(search ? '搜索' : '完成'),
                    ),
                  ],
                ),
              ],
            );
          },
        ),
      ),
    );
  }

  String _preview(String text) => widget.config.obscureText
      ? '•' * text.characters.length
      : text.replaceAll('\n', '↵');
}
