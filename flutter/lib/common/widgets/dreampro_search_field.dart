import 'package:PiliPlus/utils/dreampro_cinema.dart';
import 'package:material_ui/material_ui.dart';

class DreamProSearchField extends StatelessWidget {
  const DreamProSearchField({
    required this.controller,
    required this.focusNode,
    required this.decoration,
    required this.onSearch,
    this.onChanged,
    this.textAlignVertical,
    super.key,
  });

  final TextEditingController controller;
  final FocusNode focusNode;
  final InputDecoration decoration;
  final VoidCallback onSearch;
  final ValueChanged<String>? onChanged;
  final TextAlignVertical? textAlignVertical;

  @override
  Widget build(BuildContext context) => TextField(
    autofocus: !dreamProCinema,
    focusNode: focusNode,
    controller: controller,
    textInputAction: TextInputAction.search,
    textAlignVertical: textAlignVertical,
    decoration: decoration,
    onChanged: onChanged,
    onSubmitted: (_) => onSearch(),
  );
}
