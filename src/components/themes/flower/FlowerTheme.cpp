#include "FlowerTheme.h"

#include <Bitmap.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalStorage.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <string>
#include <vector>

#include "ReadingSessionTracker.h"
#include "ReadingStats.h"
#include "RecentBooksStore.h"
#include "components/BookProgressPresentation.h"
#include "components/UITheme.h"
#include "components/icons/cover.h"
#include "components/themes/TapTargets.h"
#include "fontIds.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <FreeInkUIGfxRenderer.h>

#include "components/icons/metalioNav.h"
#include "components/themes/MetalioDashboard.h"
#include "components/themes/MetalioStyle.h"
#include "images/FlowerBootLogo.h"
#else
#include "components/icons/book.h"
#include "components/icons/ellipsis.h"
#include "components/icons/folder.h"
#include "components/icons/library.h"
#include "components/icons/recent.h"
#include "components/icons/settings2.h"
#include "components/icons/stats.h"
#include "components/icons/transfer.h"
#include "components/icons/weather32.h"
#endif

namespace {

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
constexpr int kDrawIconSize = MetalioNavIcons::iconSizeLg;
constexpr int kHeroCornerRadius = MetalioStyle::cardRadius;
constexpr int kShelfCornerRadius = 14;
constexpr int kNavBarHeight = 92;
constexpr int kNavBottomPad = 0;
#else
constexpr int kDrawIconSize = 44;
constexpr int kHeroCornerRadius = 18;
constexpr int kShelfCornerRadius = 12;
constexpr int kNavBarHeight = 84;
constexpr int kNavBottomPad = 10;
#endif

int lastFlowerSelectorIndex = -1;

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
namespace fui = freeink::ui;

fui::BitmapRef flowerIconFor(UIIcon icon) {
  switch (icon) {
    case UIIcon::Folder:
    case UIIcon::Library:
      return MetalioNavIcons::navLibrary;
    case UIIcon::Recent:
      return MetalioNavIcons::navRecent;
    case UIIcon::Stats:
      return MetalioNavIcons::navStats;
    case UIIcon::Ellipsis:
      return MetalioNavIcons::navMore;
    case UIIcon::Transfer:
      return MetalioNavIcons::navTransfer;
    case UIIcon::Settings:
      return MetalioNavIcons::navSettings;
    case UIIcon::Book:
      return MetalioNavIcons::navBookmark;
    case UIIcon::Weather:
      return MetalioNavIcons::navWeather;
    default:
      return {};
  }
}
#else
const uint8_t* flowerIconFor(UIIcon icon) {
  switch (icon) {
    case UIIcon::Folder:
      return FolderIcon;
    case UIIcon::Recent:
      return RecentIcon;
    case UIIcon::Stats:
      return StatsIcon;
    case UIIcon::Ellipsis:
      return EllipsisIcon;
    case UIIcon::Transfer:
      return TransferIcon;
    case UIIcon::Settings:
      return Settings2Icon;
    case UIIcon::Book:
      return BookIcon;
    case UIIcon::Library:
      return LibraryIcon;
    case UIIcon::Weather:
      return Weather32Icon;
    default:
      return nullptr;
  }
}
#endif

#if !FREEINK_DEVICE_METALIO_EINK4_PLUS
// Draws a 32x32 1-bit icon (stored portrait-transposed, 0 = ink) scaled cleanly to dstSize x dstSize.
void drawScaledIcon32(GfxRenderer& renderer, const uint8_t* bitmap, int dstX, int dstY, int dstSize, bool inverted) {
  if (!bitmap || dstSize <= 0) return;
  constexpr int kSrcIconSize = 32;
  constexpr int srcStride = kSrcIconSize / 8;
  for (int dy = 0; dy < dstSize; ++dy) {
    const int srcCol = (dy * kSrcIconSize) / dstSize;
    for (int dx = 0; dx < dstSize; ++dx) {
      const int sx = (dx * kSrcIconSize) / dstSize;
      const int srcRow = (kSrcIconSize - 1) - sx;
      const uint8_t byte = bitmap[srcRow * srcStride + (srcCol >> 3)];
      const bool ink = ((byte >> (7 - (srcCol & 7))) & 1) == 0;
      if (ink) {
        renderer.drawPixel(dstX + dx, dstY + dy, !inverted);
      }
    }
  }
}
#endif

void maskRoundedCorners(GfxRenderer& renderer, int x, int y, int w, int h, int radius, bool fillBlack = false) {
  for (int dy = 0; dy < radius; ++dy) {
    for (int dx = 0; dx < radius; ++dx) {
      const int ex = radius - 1 - dx;
      const int ey = radius - 1 - dy;
      if (ex * ex + ey * ey > (radius - 1) * (radius - 1)) {
        renderer.drawPixel(x + dx, y + dy, fillBlack);
        renderer.drawPixel(x + dx, y + h - 1 - dy, fillBlack);
        renderer.drawPixel(x + w - 1 - dx, y + dy, fillBlack);
        renderer.drawPixel(x + w - 1 - dx, y + h - 1 - dy, fillBlack);
      }
    }
  }
}

// Cover draw: scales down (never upscales) into (w x h) and outputs the exact drawn rectangle.
bool drawBookCoverImage(GfxRenderer& renderer, const RecentBook& book, int x, int y, int w, int h, int thumbW,
                        int thumbH, bool& anyPending, Rect& drawnOut, bool bottomAlign = false,
                        bool fitWhole = false) {
  if (book.coverBmpPath.empty()) return false;
  const std::string primaryPath = UITheme::getCoverThumbPath(book.coverBmpPath, thumbW, thumbH);
  const std::string fallbackPath = UITheme::getCoverThumbPath(
      book.coverBmpPath, thumbW == FlowerTheme::kHeroCoverW ? FlowerTheme::kShelfCoverW : FlowerTheme::kHeroCoverW,
      thumbH == FlowerTheme::kHeroCoverH ? FlowerTheme::kShelfCoverH : FlowerTheme::kHeroCoverH);

  FsFile file;
  bool opened = Storage.openFileForRead("HOME", primaryPath, file);
  if (!opened) opened = Storage.openFileForRead("HOME", fallbackPath, file);
  if (!opened) {
    anyPending = true;
    return false;
  }

  bool drawn = false;
  Bitmap bitmap(file);
  if (bitmap.parseHeaders() == BmpReaderError::Ok &&
      !UITheme::isCoverPlaceholderBmp(bitmap.getWidth(), bitmap.getHeight())) {
    const float bmpRatio = static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
    const float tileRatio = static_cast<float>(w) / static_cast<float>(h);
    const float cropX = (!fitWhole && bmpRatio > tileRatio) ? (1.0f - tileRatio / bmpRatio) : 0.0f;
    const float cropY = (!fitWhole && bmpRatio < tileRatio) ? (1.0f - bmpRatio / tileRatio) : 0.0f;
    const int cropPixX = static_cast<int>(std::floor(bitmap.getWidth() * cropX / 2.0f));
    const int cropPixY = static_cast<int>(std::floor(bitmap.getHeight() * cropY / 2.0f));
    const int renderW = std::max(1, bitmap.getWidth() - 2 * cropPixX);
    const int renderH = std::max(1, bitmap.getHeight() - 2 * cropPixY);
    const float scale = std::min(1.0f, std::min(static_cast<float>(w) / renderW, static_cast<float>(h) / renderH));
    const int drawnW = (scale < 1.0f) ? std::max(1, static_cast<int>(renderW * scale)) : renderW;
    const int drawnH = (scale < 1.0f) ? std::max(1, static_cast<int>(renderH * scale)) : renderH;
    const int drawnX = x + (w - drawnW) / 2;
    const int drawnY = bottomAlign ? (y + h - drawnH) : (y + (h - drawnH) / 2);
    renderer.fillRect(drawnX, drawnY, drawnW, drawnH, false);
    renderer.drawBitmap(bitmap, drawnX, drawnY, drawnW, drawnH, cropX, cropY);
    drawnOut = Rect{drawnX, drawnY, drawnW, drawnH};
    drawn = true;
  }
  file.close();
  return drawn;
}

void drawCoverPlaceholder(GfxRenderer& renderer, const RecentBook& book, int x, int y, int w, int h, int radius,
                          bool pending, bool onDarkBg = false) {
  renderer.fillRect(x, y, w, h, false);
  if (pending) {
    const char* loading = tr(STR_LOADING);
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, loading);
    const int th = renderer.getLineHeight(SMALL_FONT_ID);
    renderer.drawText(SMALL_FONT_ID, x + (w - tw) / 2, y + (h - th) / 2, loading, true);
  } else {
    const int pad = 10;
    const auto lines = renderer.wrappedText(SMALL_FONT_ID, book.title.c_str(), std::max(24, w - pad * 2), 3,
                                            EpdFontFamily::BOLD);
    const int lineH = renderer.getLineHeight(SMALL_FONT_ID);
    int ty = y + std::max(14, (h - static_cast<int>(lines.size()) * lineH) / 2);
    for (const auto& line : lines) {
      const int lw = renderer.getTextWidth(SMALL_FONT_ID, line.c_str(), EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, x + (w - lw) / 2, ty, line.c_str(), true, EpdFontFamily::BOLD);
      ty += lineH;
    }
  }
  if (radius > 0) maskRoundedCorners(renderer, x, y, w, h, radius, onDarkBg);
}

struct HomeStatsData {
  std::string todayStr;
  std::string streakStr;
  uint16_t wpm = 0;
};

HomeStatsData loadHomeStats() {
  HomeStatsData out{"0m", "0 days"};
  ReadingStatsStore::Summary summary;
  if (READING_STATS.querySummary(summary, false) != ReadingStatsStore::ReadResult::Ok) {
    return out;
  }

  const time_t now = HalClock::now();
  const uint16_t today = localDayIndexFromEpoch(now);
  const uint32_t todaySec = (today > 0) ? ReadingStatsStore::secondsOn(summary.globalDays, today) : 0;
  if (todaySec == 0) {
    out.todayStr = "0m";
  } else if (todaySec < 60) {
    out.todayStr = "< 1 min";
  } else {
    out.todayStr = BookProgressPresentation::formatReadingDuration(todaySec);
  }

  const uint16_t streak = (today > 0) ? ReadingStatsStore::currentStreakIn(summary.globalDays, today) : 0;
  char streakBuf[24];
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (I18N.getLanguage() == Language::VI) {
    std::snprintf(streakBuf, sizeof(streakBuf), "%u ngày", static_cast<unsigned>(streak));
  } else if (streak == 1) {
    std::snprintf(streakBuf, sizeof(streakBuf), "1 day");
  } else {
    std::snprintf(streakBuf, sizeof(streakBuf), "%u days", static_cast<unsigned>(streak));
  }
#else
  if (streak == 1) {
    std::snprintf(streakBuf, sizeof(streakBuf), "1 day");
  } else {
    std::snprintf(streakBuf, sizeof(streakBuf), "%u days", static_cast<unsigned>(streak));
  }
#endif
  out.streakStr = streakBuf;

  // Prefer calibrated EMA WPM (idle-filtered, 50..800 WPM clamped, alpha=0.25).
  // Fall back to summary estimate only when within realistic reading range (50..800 WPM).
  const uint16_t emaWpm = ReadingSessionTracker::getCalibratedWpm();
  if (emaWpm >= 50 && emaWpm <= 800) {
    out.wpm = emaWpm;
  } else if (summary.totalSeconds >= 60 && summary.totalPagesTurned > 0) {
    const uint64_t words = static_cast<uint64_t>(summary.totalPagesTurned) * 130ULL;
    const uint32_t wpm = static_cast<uint32_t>((words * 60ULL) / summary.totalSeconds);
    if (wpm >= 50 && wpm <= 800) {
      out.wpm = static_cast<uint16_t>(wpm);
    }
  }
  return out;
}

}  // namespace

void FlowerTheme::drawRecentBookCover(GfxRenderer& renderer, Rect rect, const std::vector<RecentBook>& recentBooks,
                                      const int selectorIndex, bool& coverRendered, bool& coverBufferStored,
                                      bool& bufferRestored, std::function<bool()> storeCoverBuffer) const {
  (void)coverBufferStored;
  (void)bufferRestored;
  (void)storeCoverBuffer;

  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const int sidePad = MetalioStyle::sideInset;
  const int dividerY = screenH - kNavBarHeight;
#else
  const int sidePad = 28;
  const int navTop = screenH - kNavBottomPad - kNavBarHeight;
  const int dividerY = navTop - 10;
#endif

  if (recentBooks.empty()) {
    TapTargets::Recorder::Builder empty;
    TapTargets::homeCovers().record(empty);
    const char* emptyMsg = tr(STR_NO_RECENT_BOOKS);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
    constexpr int logoW = FlowerBootLogo::bitmap.width;
    constexpr int logoH = FlowerBootLogo::bitmap.height;
    const int msgH = renderer.getLineHeight(UI_10_FONT_ID);
    const int blockH = logoH + 18 + msgH;
    const int blockY = rect.y + std::max(24, (dividerY - rect.y - blockH) / 2);
    fui::GfxRendererTarget target(renderer);
    target.bitmap({static_cast<int16_t>((screenW - logoW) / 2), static_cast<int16_t>(blockY),
                   static_cast<int16_t>(logoW), static_cast<int16_t>(logoH)},
                  FlowerBootLogo::bitmap, fui::BitmapMode::Center, MetalioStyle::ink);
    const int tw = renderer.getTextWidth(UI_10_FONT_ID, emptyMsg);
    renderer.drawText(UI_10_FONT_ID, (screenW - tw) / 2, blockY + logoH + 18, emptyMsg, true);
    renderer.drawLine(0, dividerY, screenW - 1, dividerY, true);
#else
    const int tw = renderer.getTextWidth(UI_12_FONT_ID, emptyMsg);
    renderer.drawText(UI_12_FONT_ID, (screenW - tw) / 2, rect.y + 180, emptyMsg, true);
#endif
    coverRendered = true;
    return;
  }

  const int bookCount = static_cast<int>(recentBooks.size());
  const bool inCarouselRow = (selectorIndex < bookCount);
  int centerIdx = inCarouselRow ? selectorIndex : (lastFlowerSelectorIndex >= 0 ? lastFlowerSelectorIndex : 0);
  if (centerIdx >= bookCount) centerIdx = bookCount - 1;
  lastFlowerSelectorIndex = centerIdx;

  const RecentBook& centerBook = recentBooks[centerIdx];
  bool anyPending = false;

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  // =========================================================================
  // Option C: Swiss 2+1 Editorial Grid (Hero 2 cols + Flower/Stats Rail 1 col)
  // =========================================================================
  (void)inCarouselRow;
  constexpr int colW = 196;
  constexpr int gutter = 24;
  constexpr int leftColX = sidePad;
  constexpr int leftColW = colW * 2 + gutter;             // 416px
  constexpr int railX = sidePad + leftColW + gutter;      // 464px
  constexpr int railW = colW;                             // 196px
  constexpr int vRuleX = sidePad + leftColW + gutter / 2; // 452px

  const int shelfHeadingH = renderer.getLineHeight(UI_12_FONT_ID);
  const int sTitleH = renderer.getLineHeight(SMALL_FONT_ID);
  const int sAuthorH = renderer.getLineHeight(SMALL_FONT_ID);
  constexpr int shelfHeadingToCoverGap = 14;
  const int labelBlockH = 10 + sTitleH * 2 + 2 + sAuthorH;
  const int recentBlockH = shelfHeadingH + shelfHeadingToCoverGap + kShelfCoverH + labelBlockH;
  const int recentTopY = dividerY - 16 - recentBlockH;
  const int horizRuleY = recentTopY - 20;
  const int topY = 54;
  const int blockBottom = horizRuleY - 18;

  // Vertical 1px divider separating Col 1+2 and Col 3, joining horizRuleY cleanly
  renderer.fillRectDither(vRuleX, topY, 1, std::max(1, horizRuleY - topY), Color::DarkGray);

  // --- Col 1+2: Large Hero Cover + Centered Title/Author/Time + Progress + Resume ---
  const auto titleLines =
      renderer.wrappedText(UI_12_FONT_ID, centerBook.title.c_str(), leftColW - 16, 2, EpdFontFamily::BOLD);
  const int titleLineH = renderer.getLineHeight(UI_12_FONT_ID);
  const int titleBlockH = static_cast<int>(titleLines.size()) * titleLineH;
  const int authorLineH = renderer.getLineHeight(SERIF_14_FONT_ID);
  const int authorH = centerBook.author.empty() ? 0 : (6 + authorLineH);
  const std::string historyStr = BookProgressPresentation::historyLine(centerBook);
  const int histLineH = renderer.getLineHeight(SMALL_FONT_ID);
  const int histH = historyStr.empty() ? 0 : (8 + histLineH);
  const int pctH = renderer.getLineHeight(UI_10_FONT_ID);
  constexpr int resumeH = 44;
  const int metaH = 14 + titleBlockH + authorH + histH + 14 + pctH + 14 + resumeH;

  const int maxCovH = std::clamp((blockBottom - topY) - metaH, 180, kHeroCoverH);
  const int covW = std::min(kHeroCoverW, maxCovH * kHeroCoverW / kHeroCoverH);
  const int covX = leftColX + (leftColW - covW) / 2;
  const int heroTotalH = maxCovH + metaH;
  const int covY = topY + std::max(0, (blockBottom - topY - heroTotalH) / 2);

  bool heroPending = false;
  Rect heroDrawn{covX, covY, covW, maxCovH};
  const bool heroHasCover = drawBookCoverImage(renderer, centerBook, covX, covY, covW, maxCovH, kHeroCoverW,
                                               kHeroCoverH, heroPending, heroDrawn, false, true);
  if (!heroHasCover) {
    if (heroPending) anyPending = true;
    drawCoverPlaceholder(renderer, centerBook, covX, covY, covW, maxCovH, 4, heroPending, false);
    heroDrawn = Rect{covX, covY, covW, maxCovH};
  }
  MetalioDashboard::maskAndFrameCover(renderer, heroDrawn);

  int iy = covY + maxCovH + 14;
  for (const auto& line : titleLines) {
    const int lw = renderer.getTextWidth(UI_12_FONT_ID, line.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(UI_12_FONT_ID, leftColX + (leftColW - lw) / 2, iy, line.c_str(), true, EpdFontFamily::BOLD);
    iy += titleLineH;
  }

  if (!centerBook.author.empty()) {
    iy += 6;
    const std::string authorStr = renderer.truncatedText(SERIF_14_FONT_ID, centerBook.author.c_str(), leftColW - 16,
                                                         EpdFontFamily::ITALIC);
    const int aw = renderer.getTextWidth(SERIF_14_FONT_ID, authorStr.c_str(), EpdFontFamily::ITALIC);
    renderer.drawText(SERIF_14_FONT_ID, leftColX + (leftColW - aw) / 2, iy, authorStr.c_str(), true,
                      EpdFontFamily::ITALIC);
    iy += authorLineH;
  }

  if (!historyStr.empty()) {
    iy += 8;
    const std::string subStr = renderer.truncatedText(SMALL_FONT_ID, historyStr.c_str(), leftColW - 16);
    const int sw = renderer.getTextWidth(SMALL_FONT_ID, subStr.c_str());
    renderer.drawText(SMALL_FONT_ID, leftColX + (leftColW - sw) / 2, iy, subStr.c_str(), true);
    iy += histLineH;
  }

  const int rawProgress = BookProgressPresentation::readPercent(centerBook);
  const int clampedProgress = std::clamp(rawProgress, 0, 100);
  const int barRowY = iy + 14;
  const int resumeY = barRowY + pctH + 14;
  constexpr int resumeW = 192;
  const int resumeX = leftColX + (leftColW - resumeW) / 2;

  char pctBuf[8];
  std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", clampedProgress);
  const int pctW = renderer.getTextWidth(UI_10_FONT_ID, pctBuf, EpdFontFamily::BOLD);
  constexpr int barH = 7;
  const int barGroupW = std::min(320, leftColW - 24);
  const int barW = std::max(80, barGroupW - pctW - 12);
  const int barX = leftColX + (leftColW - (barW + 12 + pctW)) / 2;
  const int barY = barRowY + (pctH - barH) / 2;
  renderer.drawRoundedRect(barX, barY, barW, barH, 1, barH / 2, true);
  const int fillW = (barW * clampedProgress) / 100;
  if (fillW >= barH) {
    renderer.fillRoundedRect(barX, barY, fillW, barH, barH / 2, Color::Black);
  } else if (fillW > 2) {
    renderer.fillRect(barX + 1, barY + 1, fillW - 1, barH - 2, true);
  }
  renderer.drawText(UI_10_FONT_ID, barX + barW + 12, barRowY, pctBuf, true, EpdFontFamily::BOLD);

  const char* resumeLabel = tr(STR_RESUME);
  const int resumeTextW = renderer.getTextWidth(UI_10_FONT_ID, resumeLabel, EpdFontFamily::BOLD);
  const int resumeTextH = renderer.getLineHeight(UI_10_FONT_ID);
  renderer.fillRoundedRect(resumeX, resumeY, resumeW, resumeH, 8, Color::Black);
  renderer.drawText(UI_10_FONT_ID, resumeX + (resumeW - resumeTextW) / 2, resumeY + (resumeH - resumeTextH) / 2,
                    resumeLabel, false, EpdFontFamily::BOLD);

  TapTargets::Recorder::Builder targets;
  targets.add(leftColX, topY, leftColW, blockBottom - topY, centerIdx);

  // --- Col 3: Native 112x176 Flower + Bauhaus/Serif Wordmark + Stacked Big Stats ---
  fui::GfxRendererTarget uiTarget(renderer);
  constexpr int flW = FlowerBootLogo::bitmap.width;
  constexpr int flH = FlowerBootLogo::bitmap.height;
  uiTarget.bitmap({static_cast<int16_t>(railX + (railW - flW) / 2), static_cast<int16_t>(topY),
                   static_cast<int16_t>(flW), static_cast<int16_t>(flH)},
                  FlowerBootLogo::bitmap, fui::BitmapMode::Center, MetalioStyle::ink);

  constexpr int wmW = FlowerBootLogo::wordmarkHome.width;
  constexpr int wmH = FlowerBootLogo::wordmarkHome.height;
  const int wmY = topY + flH + 10;
  uiTarget.bitmap({static_cast<int16_t>(railX + (railW - wmW) / 2), static_cast<int16_t>(wmY),
                   static_cast<int16_t>(wmW), static_cast<int16_t>(wmH)},
                  FlowerBootLogo::wordmarkHome, fui::BitmapMode::Center, MetalioStyle::ink);

  const int wmRuleY = wmY + wmH + 16;
  const int railRuleW = (screenW - sidePad) - vRuleX;
  renderer.fillRectDither(vRuleX, wmRuleY, railRuleW, 1, Color::DarkGray);

  const HomeStatsData stats = loadHomeStats();
  const int statsTop = wmRuleY + 1;
  const int statsH = std::max(180, horizRuleY - statsTop);
  {
    TapTargets::Recorder::Builder statActions;
    statActions.add(railX, statsTop, railW, statsH, 1);
    TapTargets::screenActions().record(statActions);
  }

  const char* tierLabel = nullptr;
  if (stats.wpm > 0) {
    const bool vi = I18N.getLanguage() == Language::VI;
    if (stats.wpm < 150) tierLabel = vi ? "Cơ bản" : "Beginner";
    else if (stats.wpm < 200) tierLabel = vi ? "Thư giãn" : "Casual";
    else if (stats.wpm < 300) tierLabel = vi ? "Thành thạo" : "Fluent";
    else if (stats.wpm <= 450) tierLabel = vi ? "Nhanh" : "Fast";
    else tierLabel = vi ? "Chuyên gia" : "Expert";
  }

  const char* railLabels[3] = {tr(STR_EFLOWER_TODAY), tr(STR_READING_STATS_STREAK), "WPM"};
  const std::string railVals[3] = {stats.todayStr, stats.streakStr, stats.wpm ? std::to_string(stats.wpm) : "--"};
  const int lblH = renderer.getLineHeight(SMALL_FONT_ID);
  const int tierH = renderer.getLineHeight(SERIF_14_FONT_ID);

  float vScale[3];
  int valH[3];
  int contentH[3];
  int totalContentH = 0;
  for (int b = 0; b < 3; ++b) {
    vScale[b] = (b == 2 && stats.wpm > 0) ? 1.4f : 1.28f;
    valH[b] = static_cast<int>(renderer.getLineHeight(UI_12_FONT_ID) * vScale[b]);
    const bool hasTier = (b == 2 && tierLabel != nullptr);
    contentH[b] = lblH + 8 + valH[b] + (hasTier ? (8 + tierH) : 0);
    totalContentH += contentH[b];
  }
  const int slack = std::max(0, statsH - totalContentH);
  const int bandH[3] = {contentH[0] + slack / 3, contentH[1] + slack / 3,
                        statsH - (contentH[0] + slack / 3) - (contentH[1] + slack / 3)};

  int by = statsTop;
  for (int b = 0; b < 3; ++b) {
    const bool hasTier = (b == 2 && tierLabel != nullptr);
    const int cy = by + std::max(2, (bandH[b] - contentH[b]) / 2);

    const int lw = renderer.getTextWidth(SMALL_FONT_ID, railLabels[b]);
    renderer.drawText(SMALL_FONT_ID, railX + (railW - lw) / 2, cy, railLabels[b], true);

    const int vw = renderer.getTextWidthScaled(UI_12_FONT_ID, railVals[b].c_str(), EpdFontFamily::BOLD, vScale[b]);
    if (vw <= railW - 8) {
      renderer.drawTextScaled(UI_12_FONT_ID, railX + (railW - vw) / 2, cy + lblH + 8, railVals[b].c_str(), true,
                              EpdFontFamily::BOLD, vScale[b]);
    } else {
      const auto trunc = renderer.truncatedText(UI_12_FONT_ID, railVals[b].c_str(), railW - 8, EpdFontFamily::BOLD);
      const int tw = renderer.getTextWidth(UI_12_FONT_ID, trunc.c_str(), EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, railX + (railW - tw) / 2, cy + lblH + 8, trunc.c_str(), true,
                        EpdFontFamily::BOLD);
    }

    if (hasTier) {
      const int tw = renderer.getTextWidth(SERIF_14_FONT_ID, tierLabel, EpdFontFamily::ITALIC);
      renderer.drawText(SERIF_14_FONT_ID, railX + (railW - tw) / 2, cy + lblH + 8 + valH[b] + 8, tierLabel, true,
                        EpdFontFamily::ITALIC);
    }
    by += bandH[b];
    if (b < 2) {
      renderer.fillRectDither(vRuleX, by, railRuleW, 1, Color::DarkGray);
    }
  }

  // Horizontal 1px divider above Recent Books
  renderer.fillRectDither(sidePad, horizRuleY, screenW - sidePad * 2, 1, Color::DarkGray);

  // --- Recent Books (aligned to the exact 3 columns: 24, 242, 460) ---
  MetalioDashboard::drawEditorialTitle(renderer, sidePad, recentTopY, tr(STR_MENU_RECENT_BOOKS),
                                       screenW - sidePad * 2);
  const int shelfCoverY = recentTopY + shelfHeadingH + shelfHeadingToCoverGap;
  const int shelfCount = std::min(3, bookCount);
  for (int s = 0; s < shelfCount; ++s) {
    const int bIdx = (bookCount > 3) ? (centerIdx + 1 + s) % bookCount : s;
    const RecentBook& shelfBook = recentBooks[bIdx];
    const int cx = sidePad + s * (colW + gutter);
    const int imgW = std::min(colW, kShelfCoverW);
    const int imgX = cx + (colW - imgW) / 2;
    const int imgY = shelfCoverY;
    const int imgH = kShelfCoverH;

    bool shelfPending = false;
    Rect shelfDrawn{imgX, imgY, imgW, imgH};
    const bool ok = drawBookCoverImage(renderer, shelfBook, imgX, imgY, imgW, imgH, kShelfCoverW, kShelfCoverH,
                                       shelfPending, shelfDrawn, true, true);
    if (!ok) {
      if (shelfPending) anyPending = true;
      drawCoverPlaceholder(renderer, shelfBook, imgX, imgY, imgW, imgH, 4, shelfPending);
      shelfDrawn = Rect{imgX, imgY, imgW, imgH};
    }
    MetalioDashboard::maskAndFrameCover(renderer, shelfDrawn);

    const auto lines = renderer.wrappedText(SMALL_FONT_ID, shelfBook.title.c_str(), colW - 8, 2, EpdFontFamily::BOLD);
    int ly = imgY + imgH + 10;
    for (const auto& line : lines) {
      const int lw = renderer.getTextWidth(SMALL_FONT_ID, line.c_str(), EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, cx + (colW - lw) / 2, ly, line.c_str(), true, EpdFontFamily::BOLD);
      ly += sTitleH;
    }
    if (!shelfBook.author.empty()) {
      const std::string authStr = renderer.truncatedText(SMALL_FONT_ID, shelfBook.author.c_str(), colW - 8);
      const int aw = renderer.getTextWidth(SMALL_FONT_ID, authStr.c_str());
      renderer.drawText(SMALL_FONT_ID, cx + (colW - aw) / 2, ly + 2, authStr.c_str(), true);
    }
    targets.add(cx, shelfCoverY, colW, imgH + labelBlockH, bIdx);
  }
#else
  // =========================================================================
  // Vertical layout metrics: distribute available space evenly across sections
  // =========================================================================
  const int shelfHeadingH = renderer.getLineHeight(UI_12_FONT_ID);
  const int titleH = renderer.getLineHeight(UI_10_FONT_ID);
  const int authorH = renderer.getLineHeight(SMALL_FONT_ID);
  const int shelfGap = 24;
  const int gridCardW = (screenW - sidePad * 2 - shelfGap * 2) / 3;
  const int naturalGridCardH = (gridCardW * kShelfCoverH) / kShelfCoverW;
  const int shelfHeadingToCoverGap = 20;
  const int labelBlockH = 12 + titleH * 2 + 4 + authorH;
  const int recentBlockH = shelfHeadingH + shelfHeadingToCoverGap + naturalGridCardH + labelBlockH;
  constexpr int statsBandH = 92;

  const int cardH = std::min(364, screenH * 30 / 100);
  const int totalAvail = dividerY - rect.y;
  const int totalContent = cardH + statsBandH + recentBlockH;
  const int slack = std::max(0, totalAvail - totalContent);

  const int topPad = std::clamp(slack * 14 / 100, 8, 24);
  const int bottomPad = std::clamp(slack * 18 / 100, 12, 28);
  const int interGap = std::max(16, (slack - topPad - bottomPad) / 2);

  // =========================================================================
  // 1. Reading Hero
  // =========================================================================
  const int cardX = sidePad;
  const int cardY = rect.y + topPad;
  const int cardW = screenW - sidePad * 2;

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  constexpr bool lightHero = true;
  (void)inCarouselRow;
  const int innerPad = 0;
  const int coverVPad = 8;
#else
  constexpr bool lightHero = false;
  renderer.fillRoundedRect(cardX, cardY, cardW, cardH, kHeroCornerRadius, Color::Black);
  renderer.drawRoundedRect(cardX + 3, cardY + 3, cardW - 6, cardH - 6, 1, kHeroCornerRadius - 2, false);
  const int innerPad = 22;
  const int coverVPad = innerPad;
#endif
  const int coverH = cardH - coverVPad * 2;
  const int coverW = lightHero ? std::min(kHeroCoverW, coverH * 68 / 100) : (coverH * 65 / 100);
  const int coverX = cardX + innerPad;
  const int coverY = cardY + coverVPad;

  bool heroPending = false;
  Rect heroDrawn{coverX, coverY, coverW, coverH};
  const bool heroHasCover = drawBookCoverImage(renderer, centerBook, coverX, coverY, coverW, coverH, kHeroCoverW,
                                               kHeroCoverH, heroPending, heroDrawn, false);
  if (!heroHasCover) {
    if (heroPending) anyPending = true;
    drawCoverPlaceholder(renderer, centerBook, coverX, coverY, coverW, coverH, lightHero ? 4 : 8, heroPending,
                         !lightHero);
    heroDrawn = Rect{coverX, coverY, coverW, coverH};
  }
  if (lightHero) {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
    MetalioDashboard::maskAndFrameCover(renderer, heroDrawn);
#else
    maskRoundedCorners(renderer, heroDrawn.x, heroDrawn.y, heroDrawn.width, heroDrawn.height, 4);
    renderer.drawRoundedRect(heroDrawn.x - 1, heroDrawn.y - 1, heroDrawn.width + 2, heroDrawn.height + 2, 1, 4, true);
#endif
  } else {
    renderer.drawRect(heroDrawn.x - 1, heroDrawn.y - 1, heroDrawn.width + 2, heroDrawn.height + 2, false);
  }

  const int infoX = coverX + coverW + 24;
  const int infoRight = cardX + cardW - innerPad;
  const int infoW = std::max(80, infoRight - infoX);
  int iy = coverY + 2;

  renderer.drawText(lightHero ? SMALL_FONT_ID : UI_10_FONT_ID, infoX, iy,
                    lightHero ? tr(STR_EFLOWER_READING) : "Reading", lightHero,
                    lightHero ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
  iy += renderer.getLineHeight(lightHero ? SMALL_FONT_ID : UI_10_FONT_ID) + (lightHero ? 8 : 6);

  const auto titleLines =
      renderer.wrappedText(UI_12_FONT_ID, centerBook.title.c_str(), infoW, 2, EpdFontFamily::BOLD);
  const int titleLineH = renderer.getLineHeight(UI_12_FONT_ID);
  for (const auto& line : titleLines) {
    renderer.drawText(UI_12_FONT_ID, infoX, iy, line.c_str(), lightHero, EpdFontFamily::BOLD);
    iy += titleLineH;
  }
  iy += lightHero ? 8 : 4;

  if (!centerBook.author.empty()) {
    const int authorFont = lightHero ? SMALL_FONT_ID : UI_10_FONT_ID;
    const std::string authorStr = renderer.truncatedText(authorFont, centerBook.author.c_str(), infoW);
    renderer.drawText(authorFont, infoX, iy, authorStr.c_str(), lightHero);
    iy += renderer.getLineHeight(authorFont) + (lightHero ? 6 : 4);
  }

  const std::string subtitleRaw =
      !centerBook.series.empty() ? centerBook.series : BookProgressPresentation::historyLine(centerBook);
  if (!subtitleRaw.empty()) {
    const std::string subStr = renderer.truncatedText(SMALL_FONT_ID, subtitleRaw.c_str(), infoW);
    renderer.drawText(SMALL_FONT_ID, infoX, iy, subStr.c_str(), lightHero);
  }

  // Bottom action row inside hero card: Primary Black CTA button on eFlower, white pill on dark hero.
  const int resumeH = lightHero ? 44 : 48;
  const int resumeY = coverY + coverH - resumeH;
  const char* resumeLabel = lightHero ? tr(STR_RESUME) : "Resume";
  const int resumeFont = lightHero ? UI_10_FONT_ID : UI_12_FONT_ID;
  const int resumeTextW = renderer.getTextWidth(resumeFont, resumeLabel, EpdFontFamily::BOLD);
  const int resumeTextH = renderer.getLineHeight(resumeFont);
  const int resumeW = std::max(156, resumeTextW + 52);
  const int resumeR = lightHero ? 8 : (resumeH / 2);
  renderer.fillRoundedRect(infoX, resumeY, resumeW, resumeH, resumeR, lightHero ? Color::Black : Color::White);
  renderer.drawText(resumeFont, infoX + (resumeW - resumeTextW) / 2, resumeY + (resumeH - resumeTextH) / 2,
                    resumeLabel, !lightHero, EpdFontFamily::BOLD);

  const int rawProgress = BookProgressPresentation::readPercent(centerBook);
  const int clampedProgress = std::clamp(rawProgress, 0, 100);

  // Progress bar + bold percentage directly above Resume.
  char pctBuf[8];
  std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", clampedProgress);
  const int pctFont = lightHero ? UI_10_FONT_ID : UI_12_FONT_ID;
  const int pctW = renderer.getTextWidth(pctFont, pctBuf, EpdFontFamily::BOLD);
  const int pctH = renderer.getLineHeight(pctFont);
  const int barRowY = resumeY - 22 - pctH / 2;
  const int barH = lightHero ? 6 : 8;
  const int barY = barRowY + (pctH - barH) / 2;
  const int barW = std::max(40, infoW - pctW - 14);

  renderer.drawRoundedRect(infoX, barY, barW, barH, 1, barH / 2, lightHero);
  const int fillW = (barW * clampedProgress) / 100;
  if (fillW >= barH) {
    renderer.fillRoundedRect(infoX, barY, fillW, barH, barH / 2, lightHero ? Color::Black : Color::White);
  } else if (fillW > 2) {
    renderer.fillRect(infoX + 1, barY + 1, fillW - 1, barH - 2, lightHero);
  }
  renderer.drawText(pctFont, infoX + barW + 14, barRowY, pctBuf, lightHero, EpdFontFamily::BOLD);

  // =========================================================================
  // 2. Reading Stats Strip: Editorial inset hairlines (Today | Streak | WPM)
  // =========================================================================
  TapTargets::Recorder::Builder targets;
  targets.add(cardX, cardY, cardW, cardH, centerIdx);

  const int statsTopY = cardY + cardH + interGap;
  const HomeStatsData stats = loadHomeStats();
  const char* colLabels[3] = {lightHero ? tr(STR_EFLOWER_TODAY) : "Today",
                             lightHero ? tr(STR_READING_STATS_STREAK) : "Streak", "WPM"};
  const std::string colValues[3] = {stats.todayStr, stats.streakStr, stats.wpm ? std::to_string(stats.wpm) : "--"};

  const int stripW = screenW - sidePad * 2;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  renderer.fillRectDither(sidePad, statsTopY, stripW, 1, Color::DarkGray);
  renderer.fillRectDither(sidePad, statsTopY + statsBandH - 1, stripW, 1, Color::DarkGray);
  {
    TapTargets::Recorder::Builder statActions;
    statActions.add(sidePad, statsTopY, stripW, statsBandH, 1);
    TapTargets::screenActions().record(statActions);
  }
  int wpmLevel = 0;
  if (stats.wpm > 0) {
    if (stats.wpm < 150) wpmLevel = 1;
    else if (stats.wpm < 200) wpmLevel = 2;
    else if (stats.wpm < 300) wpmLevel = 3;
    else if (stats.wpm <= 450) wpmLevel = 4;
    else wpmLevel = 5;
  }
#endif
  const int colW = stripW / 3;
  const int lblH = renderer.getLineHeight(SMALL_FONT_ID);
  const int valH = renderer.getLineHeight(UI_12_FONT_ID);
  const int labelGap = 4;
  const int contentH = lblH + labelGap + valH;
  const int lblY = statsTopY + std::max(0, (statsBandH - contentH) / 2);
  const int valY = lblY + lblH + labelGap;

  for (int c = 0; c < 3; ++c) {
    const int colX = sidePad + c * colW;
    const int lw = renderer.getTextWidth(SMALL_FONT_ID, colLabels[c]);
    renderer.drawText(SMALL_FONT_ID, colX + (colW - lw) / 2, lblY, colLabels[c], true);

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
    if (c == 2 && wpmLevel > 0) {
      const std::string numStr = std::to_string(stats.wpm);
      const std::string lvStr = " Lv." + std::to_string(wpmLevel);
      const int numW = renderer.getTextWidth(UI_12_FONT_ID, numStr.c_str(), EpdFontFamily::BOLD);
      const int lvW = renderer.getTextWidth(SMALL_FONT_ID, lvStr.c_str(), EpdFontFamily::BOLD);
      const int totalW = numW + lvW;
      const int startX = colX + (colW - totalW) / 2;
      const int lvY = valY + renderer.getFontAscenderSize(UI_12_FONT_ID) - renderer.getFontAscenderSize(SMALL_FONT_ID);
      renderer.drawText(UI_12_FONT_ID, startX, valY, numStr.c_str(), true, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, startX + numW, lvY, lvStr.c_str(), true, EpdFontFamily::BOLD);
    } else
#endif
    {
      const std::string valTrunc =
          renderer.truncatedText(UI_12_FONT_ID, colValues[c].c_str(), colW - 16, EpdFontFamily::BOLD);
      const int vw = renderer.getTextWidth(UI_12_FONT_ID, valTrunc.c_str(), EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, colX + (colW - vw) / 2, valY, valTrunc.c_str(), true, EpdFontFamily::BOLD);
    }

    if (c > 0) {
      renderer.fillRectDither(colX, statsTopY + 18, 1, statsBandH - 36, Color::DarkGray);
    }
  }

  // =========================================================================
  // 3. Balanced "Recent Books" 3-Column Grid
  // =========================================================================
  const int shelfHeadingY = statsTopY + statsBandH + interGap;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const int shelfHeadFont = UI_10_FONT_ID;
#else
  const int shelfHeadFont = UI_12_FONT_ID;
#endif
  renderer.drawText(shelfHeadFont, sidePad, shelfHeadingY, tr(STR_MENU_RECENT_BOOKS), true, EpdFontFamily::BOLD);
#if !FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (bookCount > 1) {
    constexpr int kDotH = 6;
    constexpr int kActivePillW = 18;
    constexpr int kDotGap = 7;
    const int dotsW = kActivePillW + (bookCount - 1) * kDotH + (bookCount - 1) * kDotGap;
    int dx = screenW - sidePad - dotsW;
    const int dy = shelfHeadingY + (shelfHeadingH - kDotH) / 2;
    for (int i = 0; i < bookCount; ++i) {
      if (i == centerIdx) {
        renderer.fillRoundedRect(dx, dy, kActivePillW, kDotH, kDotH / 2, Color::Black);
        dx += kActivePillW + kDotGap;
      } else {
        renderer.drawRoundedRect(dx, dy, kDotH, kDotH, 1, kDotH / 2, true);
        dx += kDotH + kDotGap;
      }
    }
  }
#endif

  const int shelfCoverY = shelfHeadingY + shelfHeadingH + shelfHeadingToCoverGap;
  const int availableShelfH = dividerY - shelfCoverY - labelBlockH - bottomPad;

  if (availableShelfH >= 120) {
    const int shelfCount = std::min(3, bookCount);
    const int gridCardH = std::min(availableShelfH, naturalGridCardH);

    for (int s = 0; s < shelfCount; ++s) {
      const int bIdx = (bookCount > 3) ? (centerIdx + 1 + s) % bookCount : s;
      const RecentBook& shelfBook = recentBooks[bIdx];
      const int cx = sidePad + s * (gridCardW + shelfGap);

      const int imgW = FREEINK_DEVICE_METALIO_EINK4_PLUS ? std::min(gridCardW, kShelfCoverW) : gridCardW;
      const int imgX = cx + (gridCardW - imgW) / 2;
      const int imgY = shelfCoverY;
      const int imgH = gridCardH;

      bool shelfPending = false;
      Rect shelfDrawn{imgX, imgY, imgW, imgH};
      const bool ok = drawBookCoverImage(renderer, shelfBook, imgX, imgY, imgW, imgH, kShelfCoverW, kShelfCoverH,
                                         shelfPending, shelfDrawn, true, FREEINK_DEVICE_METALIO_EINK4_PLUS);
      if (!ok) {
        if (shelfPending) anyPending = true;
        drawCoverPlaceholder(renderer, shelfBook, imgX, imgY, imgW, imgH, 4, shelfPending);
        shelfDrawn = Rect{imgX, imgY, imgW, imgH};
      }
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
      MetalioDashboard::maskAndFrameCover(renderer, shelfDrawn);
#else
      if (ok) maskRoundedCorners(renderer, shelfDrawn.x, shelfDrawn.y, shelfDrawn.width, shelfDrawn.height, 4);
      renderer.drawRoundedRect(shelfDrawn.x, shelfDrawn.y, shelfDrawn.width, shelfDrawn.height, 1, 4, true);
#endif

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
      const int shelfTitleFont = SMALL_FONT_ID;
#else
      const int shelfTitleFont = UI_10_FONT_ID;
#endif
      const auto lines =
          renderer.wrappedText(shelfTitleFont, shelfBook.title.c_str(), imgW - 4, 2, EpdFontFamily::BOLD);
      int ly = imgY + imgH + 10;
      for (const auto& line : lines) {
        const int lw = renderer.getTextWidth(shelfTitleFont, line.c_str(), EpdFontFamily::BOLD);
        renderer.drawText(shelfTitleFont, cx + (gridCardW - lw) / 2, ly, line.c_str(), true, EpdFontFamily::BOLD);
        ly += titleH;
      }
      if (!shelfBook.author.empty()) {
        const std::string authStr = renderer.truncatedText(SMALL_FONT_ID, shelfBook.author.c_str(), imgW - 4);
        const int aw = renderer.getTextWidth(SMALL_FONT_ID, authStr.c_str());
        renderer.drawText(SMALL_FONT_ID, cx + (gridCardW - aw) / 2, ly + 2, authStr.c_str(), true);
      }

      targets.add(cx, shelfCoverY, gridCardW, imgH + labelBlockH, bIdx);
    }
  }
#endif

  // Crisp full-width hairline divider above the bottom navigation dock.
  renderer.drawLine(0, dividerY, screenW - 1, dividerY, true);

  TapTargets::homeCovers().record(targets);
  if (!anyPending) coverRendered = true;
}

void FlowerTheme::drawButtonMenu(GfxRenderer& renderer, Rect /*rect*/, int buttonCount, int selectedIndex,
                                 const std::function<std::string(int index)>& /*buttonLabel*/,
                                 const std::function<UIIcon(int index)>& rowIcon) const {
  if (buttonCount <= 0) return;

  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const int sidePad = MetalioStyle::sideInset;
  const int dockTop = screenH - kNavBarHeight + 1;
  const int dockH = screenH - dockTop;
  const int availW = screenW - sidePad * 2;
  renderer.fillRect(0, dockTop, screenW, dockH, false);

  fui::GfxRendererTarget target(renderer);
  TapTargets::Recorder::Builder targets;
  for (int i = 0; i < buttonCount; ++i) {
    const int tx0 = sidePad + (i * availW + buttonCount / 2) / buttonCount;
    const int tx1 = sidePad + ((i + 1) * availW + buttonCount / 2) / buttonCount;
    const int tw = tx1 - tx0;
    const bool selected = (i == selectedIndex);
    const int iconX = tx0 + (tw - kDrawIconSize) / 2;
    const int iconY = dockTop + (dockH - kDrawIconSize) / 2;

    if (selected) {
      const int pillW = std::min(tw - 8, kDrawIconSize + 28);
      const int pillH = kDrawIconSize + 14;
      const fui::Rect pill{static_cast<int16_t>(tx0 + (tw - pillW) / 2),
                           static_cast<int16_t>(dockTop + (dockH - pillH) / 2),
                           static_cast<int16_t>(pillW), static_cast<int16_t>(pillH)};
      target.fill(pill, MetalioStyle::ink, MetalioStyle::pillRadius);
    }

    if (rowIcon) {
      target.bitmap({static_cast<int16_t>(iconX), static_cast<int16_t>(iconY), kDrawIconSize, kDrawIconSize},
                    flowerIconFor(rowIcon(i)), fui::BitmapMode::Center,
                    selected ? MetalioStyle::paper : MetalioStyle::ink);
    }

    targets.add(tx0, dockTop, tw, dockH, i);
  }
  TapTargets::homeMenu().record(targets);
#else
  const int sidePad = 20;
  const int navTop = screenH - kNavBottomPad - kNavBarHeight;
  const int tileW = (screenW - sidePad * 2) / buttonCount;

  renderer.fillRect(0, navTop, screenW, screenH - navTop, false);

  TapTargets::Recorder::Builder targets;
  for (int i = 0; i < buttonCount; ++i) {
    const int tx = sidePad + i * tileW;
    const bool selected = (i == selectedIndex);
    const int iconX = tx + (tileW - kDrawIconSize) / 2;
    const int iconY = navTop + (kNavBarHeight - kDrawIconSize) / 2;

    if (selected) {
      renderer.fillRoundedRect(iconX - 12, iconY - 10, kDrawIconSize + 24, kDrawIconSize + 20, 10,
                               Color::Black);
    }

    if (rowIcon) {
      drawScaledIcon32(renderer, flowerIconFor(rowIcon(i)), iconX, iconY, kDrawIconSize, selected);
    }

    targets.add(tx, navTop, tileW, kNavBarHeight, i);
  }
  TapTargets::homeMenu().record(targets);
#endif
}
