#pragma once

#include <utility>
#include <vector>

#include "components/themes/lyra/LyraTheme.h"

class GfxRenderer;

namespace FlowerMetrics {
constexpr ThemeMetrics values = forPanel({.batteryWidth = 16,
                                          .batteryHeight = 12,
                                          .topPadding = 5,
                                          .batteryBarHeight = 40,
                                          .headerHeight = 84,
                                          .verticalSpacing = 16,
                                          .contentSidePadding = 28,
                                          .listRowHeight = 40,
                                          .listWithSubtitleRowHeight = 60,
                                          .menuRowHeight = 64,
                                          .menuSpacing = 8,
                                          .tabSpacing = 8,
                                          .tabBarHeight = 40,
                                          .scrollBarWidth = 4,
                                          .scrollBarRightOffset = 5,
                                          .homeTopPadding = 64,
                                          .homeCoverHeight = 380,
                                          .homeCoverTileHeight = 960,
                                          .homeRecentBooksCount = 5,
                                          .homeContinueReadingInMenu = false,
                                          .homeMenuTopOffset = 12,
                                          .buttonHintsHeight = 40,
                                          .sideButtonHintsWidth = 0,
                                          .progressBarHeight = 16,
                                          .progressBarMarginTop = 1,
                                          .statusBarHorizontalMargin = 5,
                                          .statusBarVerticalMargin = 19,
                                          .keyboardKeyWidth = 31,
                                          .keyboardKeyHeight = 50,
                                          .keyboardKeySpacing = 0,
                                          .keyboardCenteredText = true,
                                          .keyboardVerticalOffset = -7,
                                          .keyboardTextFieldWidthPercent = 85,
                                          .keyboardKeyCornerRadius = 6});
}

class FlowerTheme : public LyraTheme {
 public:
  static constexpr int kHeroCoverW = 260;
  static constexpr int kHeroCoverH = 380;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  static constexpr int kShelfCoverW = 196;
  static constexpr int kShelfCoverH = 240;
#else
  static constexpr int kShelfCoverW = 192;
  static constexpr int kShelfCoverH = 276;
#endif

  HomeNavigation getHomeNavigation() const override { return HomeNavigation::Carousel; }
  std::vector<std::pair<int, int>> getCoverThumbSizes(int /*coverHeight*/) const override {
    return {{kHeroCoverW, kHeroCoverH}, {kShelfCoverW, kShelfCoverH}};
  }

  void drawRecentBookCover(GfxRenderer& renderer, Rect rect, const std::vector<RecentBook>& recentBooks,
                           const int selectorIndex, bool& coverRendered, bool& coverBufferStored, bool& bufferRestored,
                           std::function<bool()> storeCoverBuffer) const override;
  void drawButtonMenu(GfxRenderer& renderer, Rect rect, int buttonCount, int selectedIndex,
                      const std::function<std::string(int index)>& buttonLabel,
                      const std::function<UIIcon(int index)>& rowIcon) const override;
};
