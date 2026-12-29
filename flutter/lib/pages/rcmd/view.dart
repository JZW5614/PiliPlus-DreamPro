import 'package:PiliPlus/common/skeleton/video_card_v.dart';
import 'package:PiliPlus/common/sliver_single_child_delegate.dart';
import 'package:PiliPlus/common/style.dart';
import 'package:PiliPlus/common/widgets/flutter/refresh_indicator.dart';
import 'package:PiliPlus/common/widgets/loading_widget/http_error.dart';
import 'package:PiliPlus/common/widgets/video_card/video_card_v.dart';
import 'package:PiliPlus/http/loading_state.dart';
import 'package:PiliPlus/pages/home/widgets/dreampro_picker_controls.dart';
import 'package:PiliPlus/pages/rcmd/controller.dart';
import 'package:PiliPlus/utils/dreampro_cinema.dart';
import 'package:PiliPlus/utils/dreampro_cinema_style.dart';
import 'package:PiliPlus/utils/grid.dart';
import 'package:PiliPlus/utils/storage_pref.dart';
import 'package:get/get.dart';
import 'package:material_ui/material_ui.dart';

class RcmdPage extends StatefulWidget {
  const RcmdPage({super.key});

  @override
  State<RcmdPage> createState() => _RcmdPageState();
}

class _RcmdPageState extends State<RcmdPage>
    with AutomaticKeepAliveClientMixin {
  final controller = Get.put(RcmdController());
  static const _cinemaTop = 6.0;
  static const _cinemaBottom = 10.0;
  static const _cinemaSpacing = 8.0;

  @override
  bool get wantKeepAlive => true;

  @override
  Widget build(BuildContext context) {
    super.build(context);
    final colorScheme = ColorScheme.of(context);
    final cards = Container(
      clipBehavior: .hardEdge,
      margin: const .symmetric(
        horizontal: dreamProCinema ? 16 : Style.safeSpace,
      ),
      decoration: const BoxDecoration(borderRadius: Style.mdRadius),
      child: refreshIndicator(
        onRefresh: controller.onRefresh,
        child: CustomScrollView(
          controller: controller.scrollController,
          physics: const AlwaysScrollableScrollPhysics(),
          slivers: [
            SliverPadding(
              padding: const .only(
                top: dreamProCinema ? _cinemaTop : Style.cardSpace,
                bottom: dreamProCinema ? _cinemaBottom : 100,
              ),
              sliver: dreamProCinema
                  ? SliverLayoutBuilder(
                      builder: (_, constraints) {
                        final height =
                            (constraints.viewportMainAxisExtent -
                                _cinemaTop -
                                _cinemaBottom -
                                2 * _cinemaSpacing) /
                            3;
                        return _sliver(
                          colorScheme,
                          SliverGridDelegateWithFixedCrossAxisCount(
                            crossAxisCount: 4,
                            crossAxisSpacing: 10,
                            mainAxisSpacing: _cinemaSpacing,
                            mainAxisExtent: height.clamp(
                              100.0,
                              double.infinity,
                            ),
                          ),
                        );
                      },
                    )
                  : _sliver(colorScheme, gridDelegate),
            ),
          ],
        ),
      ),
    );
    if (!dreamProCinema) return cards;
    return DreamProPickerRefresh(
      onRefresh: () async {
        await controller.refreshFromPicker();
        final scroll = controller.scrollController;
        if (mounted && scroll.hasClients) {
          scroll.jumpTo(scroll.position.minScrollExtent);
        }
      },
      child: cards,
    );
  }

  late final gridDelegate = SliverGridDelegateWithExtentAndRatio(
    mainAxisSpacing: Style.cardSpace,
    crossAxisSpacing: Style.cardSpace,
    maxCrossAxisExtent: Pref.recommendCardWidth,
    childAspectRatio: Style.aspectRatio,
    mainAxisExtent: MediaQuery.textScalerOf(context).scale(90),
  );

  Widget _sliver(ColorScheme colorScheme, SliverGridDelegate delegate) => Obx(
    () => _buildBody(colorScheme, controller.loadingState.value, delegate),
  );

  Widget _buildBody(
    ColorScheme colorScheme,
    LoadingState<List<dynamic>?> loadingState,
    SliverGridDelegate delegate,
  ) {
    return switch (loadingState) {
      Loading() => _buildSkeleton(delegate),
      Success(:final response) =>
        response != null && response.isNotEmpty
            ? SliverGrid.builder(
                gridDelegate: delegate,
                itemBuilder: (context, index) {
                  if (index == response.length - 1) {
                    controller.onLoadMore();
                  }
                  if (controller.lastRefreshAt != null) {
                    if (controller.lastRefreshAt == index) {
                      return GestureDetector(
                        onTap: () => controller
                          ..animateToTop()
                          ..onRefresh(),
                        child: Card(
                          child: Container(
                            alignment: Alignment.center,
                            padding: const .symmetric(horizontal: 10),
                            child: Text(
                              '上次看到这里\n点击刷新',
                              textAlign: .center,
                              style: TextStyle(
                                color: colorScheme.onSurfaceVariant,
                              ),
                            ),
                          ),
                        ),
                      );
                    }
                    final actualIndex = index > controller.lastRefreshAt!
                        ? index - 1
                        : index;
                    return VideoCardV(
                      videoItem: response[actualIndex],
                      cinema: dreamProCinema,
                      onRemove: () {
                        if (controller.lastRefreshAt != null &&
                            actualIndex < controller.lastRefreshAt!) {
                          controller.lastRefreshAt =
                              controller.lastRefreshAt! - 1;
                        }
                        controller.loadingState
                          ..value.data!.removeAt(actualIndex)
                          ..refresh();
                      },
                    );
                  } else {
                    return VideoCardV(
                      videoItem: response[index],
                      cinema: dreamProCinema,
                      onRemove: () => controller.loadingState
                        ..value.data!.removeAt(index)
                        ..refresh(),
                    );
                  }
                },
                itemCount: controller.lastRefreshAt != null
                    ? response.length + 1
                    : response.length,
              )
            : HttpError(onReload: controller.onReload),
      Error(:final errMsg) => HttpError(
        errMsg: errMsg,
        onReload: controller.onReload,
      ),
    };
  }

  Widget _buildSkeleton(SliverGridDelegate delegate) => SliverGrid(
    gridDelegate: delegate,
    delegate: const SliverSingleChildDelegate(
      count: dreamProCinema ? 12 : 10,
      child: dreamProCinema ? _CinemaCardPlaceholder() : VideoCardVSkeleton(),
    ),
  );
}

class _CinemaCardPlaceholder extends StatelessWidget {
  const _CinemaCardPlaceholder();

  @override
  Widget build(BuildContext context) => const DecoratedBox(
    decoration: BoxDecoration(
      color: cinemaOutline,
      borderRadius: BorderRadius.all(Radius.circular(8)),
    ),
  );
}
