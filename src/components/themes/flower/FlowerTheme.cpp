#include "FlowerTheme.h"

#include <Bitmap.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalStorage.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "ReadingSessionTracker.h"
#include "ReadingStats.h"
#include "RecentBooksStore.h"
#include "components/BookProgressPresentation.h"
#include "components/UITheme.h"
#include "components/icons/book.h"
#include "components/icons/cover.h"
#include "components/icons/ellipsis.h"
#include "components/icons/folder.h"
#include "components/icons/library.h"
#include "components/icons/recent.h"
#include "components/icons/settings2.h"
#include "components/icons/stats.h"
#include "components/icons/transfer.h"
#include "components/icons/weather32.h"
#include "components/themes/TapTargets.h"
#include "fontIds.h"

namespace {

constexpr int kSrcIconSize = 32;
constexpr int kDrawIconSize = 44;  // larger icon-only bottom nav
constexpr int kNavBarHeight = 84;
constexpr int kNavBottomPad = 10;
constexpr int kShelfCornerRadius = 12;
constexpr int kHeroCornerRadius = 18;

int lastFlowerSelectorIndex = -1;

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

// Draws a 32x32 1-bit icon (stored portrait-transposed, 0 = ink) scaled cleanly to dstSize x dstSize.
void drawScaledIcon32(GfxRenderer& renderer, const uint8_t* bitmap, int dstX, int dstY, int dstSize, bool inverted) {
  if (!bitmap || dstSize <= 0) return;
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

// Cover-fill draw: fills the entire (w x h) box without leaving blank margins.
bool drawBookCoverImage(GfxRenderer& renderer, const RecentBook& book, int x, int y, int w, int h, int thumbW,
                        int thumbH, bool& anyPending) {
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
    const float cropX = (bmpRatio > tileRatio) ? (1.0f - tileRatio / bmpRatio) : 0.0f;
    const float cropY = (bmpRatio < tileRatio) ? (1.0f - bmpRatio / tileRatio) : 0.0f;
    renderer.fillRect(x, y, w, h, false);
    renderer.drawBitmap(bitmap, x, y, w, h, cropX, cropY);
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
  std::string wpmStr;
};

HomeStatsData loadHomeStats() {
  HomeStatsData out{"0m", "0 days", "--"};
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
  if (streak == 1) {
    std::snprintf(streakBuf, sizeof(streakBuf), "1 day");
  } else {
    std::snprintf(streakBuf, sizeof(streakBuf), "%u days", static_cast<unsigned>(streak));
  }
  out.streakStr = streakBuf;

  // Prefer calibrated EMA WPM (idle-filtered, 50..800 WPM clamped, alpha=0.25).
  // Fall back to summary estimate only when within realistic reading range (50..800 WPM).
  const uint16_t emaWpm = ReadingSessionTracker::getCalibratedWpm();
  if (emaWpm >= 50 && emaWpm <= 800) {
    char wpmBuf[16];
    std::snprintf(wpmBuf, sizeof(wpmBuf), "%u", static_cast<unsigned>(emaWpm));
    out.wpmStr = wpmBuf;
  } else if (summary.totalSeconds >= 60 && summary.totalPagesTurned > 0) {
    const uint64_t words = static_cast<uint64_t>(summary.totalPagesTurned) * 130ULL;
    const uint32_t wpm = static_cast<uint32_t>((words * 60ULL) / summary.totalSeconds);
    if (wpm >= 50 && wpm <= 800) {
      char wpmBuf[16];
      std::snprintf(wpmBuf, sizeof(wpmBuf), "%u", static_cast<unsigned>(wpm));
      out.wpmStr = wpmBuf;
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
  const int sidePad = 28;

  if (recentBooks.empty()) {
    TapTargets::Recorder::Builder empty;
    TapTargets::homeCovers().record(empty);
    const char* emptyMsg = tr(STR_NO_RECENT_BOOKS);
    const int tw = renderer.getTextWidth(UI_12_FONT_ID, emptyMsg);
    renderer.drawText(UI_12_FONT_ID, (screenW - tw) / 2, rect.y + 180, emptyMsg, true);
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

  // =========================================================================
  // Vertical layout metrics: distribute available space evenly across sections
  // =========================================================================
  const int navTop = screenH - kNavBottomPad - kNavBarHeight;
  const int dividerY = navTop - 10;

  const int shelfHeadingH = renderer.getLineHeight(UI_12_FONT_ID);
  const int titleH = renderer.getLineHeight(UI_10_FONT_ID);
  const int authorH = renderer.getLineHeight(SMALL_FONT_ID);
  const int shelfGap = 24;
  const int gridCardW = (screenW - sidePad * 2 - shelfGap * 2) / 3;
  const int naturalGridCardH = (gridCardW * kShelfCoverH) / kShelfCoverW;
  const int shelfHeadingToCoverGap = 20;
  const int labelBlockH = 12 + titleH * 2 + 4 + authorH;
  const int recentBlockH = shelfHeadingH + shelfHeadingToCoverGap + naturalGridCardH + labelBlockH;
  const int statsBandH = 92;

  const int cardH = std::min(364, screenH * 30 / 100);
  const int totalAvail = dividerY - rect.y;
  const int totalContent = cardH + statsBandH + recentBlockH;
  const int slack = std::max(0, totalAvail - totalContent);

  const int topPad = std::clamp(slack * 14 / 100, 8, 28);
  const int bottomPad = std::clamp(slack * 18 / 100, 12, 34);
  const int interGap = std::max(16, (slack - topPad - bottomPad) / 2);

  // =========================================================================
  // 1. Dark Reading Hero Card
  // =========================================================================
  const int cardX = sidePad;
  const int cardY = rect.y + topPad;
  const int cardW = screenW - sidePad * 2;

  renderer.fillRoundedRect(cardX, cardY, cardW, cardH, kHeroCornerRadius, Color::Black);
  renderer.drawRoundedRect(cardX + 3, cardY + 3, cardW - 6, cardH - 6, 1, kHeroCornerRadius - 2, false);

  const int innerPad = 22;
  const int coverH = cardH - innerPad * 2;
  const int coverW = coverH * 65 / 100;
  const int coverX = cardX + innerPad;
  const int coverY = cardY + innerPad;

  bool heroPending = false;
  const bool heroHasCover =
      drawBookCoverImage(renderer, centerBook, coverX, coverY, coverW, coverH, kHeroCoverW, kHeroCoverH, heroPending);
  if (!heroHasCover) {
    if (heroPending) anyPending = true;
    drawCoverPlaceholder(renderer, centerBook, coverX, coverY, coverW, coverH, 0, heroPending, true);
  }
  renderer.drawRect(coverX - 1, coverY - 1, coverW + 2, coverH + 2, false);

  const int infoX = coverX + coverW + 24;
  const int infoRight = cardX + cardW - innerPad;
  const int infoW = std::max(80, infoRight - infoX);
  int iy = coverY + 2;

  renderer.drawText(UI_10_FONT_ID, infoX, iy, "Reading", false);
  iy += renderer.getLineHeight(UI_10_FONT_ID) + 6;

  const auto titleLines =
      renderer.wrappedText(UI_12_FONT_ID, centerBook.title.c_str(), infoW, 2, EpdFontFamily::BOLD);
  const int titleLineH = renderer.getLineHeight(UI_12_FONT_ID);
  for (const auto& line : titleLines) {
    renderer.drawText(UI_12_FONT_ID, infoX, iy, line.c_str(), false, EpdFontFamily::BOLD);
    iy += titleLineH;
  }
  iy += 4;

  if (!centerBook.author.empty()) {
    const std::string authorStr = renderer.truncatedText(UI_10_FONT_ID, centerBook.author.c_str(), infoW);
    renderer.drawText(UI_10_FONT_ID, infoX, iy, authorStr.c_str(), false);
    iy += renderer.getLineHeight(UI_10_FONT_ID) + 4;
  }

  const std::string subtitleRaw =
      !centerBook.series.empty() ? centerBook.series : BookProgressPresentation::historyLine(centerBook);
  if (!subtitleRaw.empty()) {
    const std::string subStr = renderer.truncatedText(SMALL_FONT_ID, subtitleRaw.c_str(), infoW);
    renderer.drawText(SMALL_FONT_ID, infoX, iy, subStr.c_str(), false);
  }

  // Bottom action row inside hero card: white "Resume" pill.
  const int resumeH = 48;
  const int resumeY = coverY + coverH - resumeH;
  const char* resumeLabel = "Resume";
  const int resumeTextW = renderer.getTextWidth(UI_12_FONT_ID, resumeLabel, EpdFontFamily::BOLD);
  const int resumeTextH = renderer.getLineHeight(UI_12_FONT_ID);
  const int resumeW = std::max(152, resumeTextW + 52);
  renderer.fillRoundedRect(infoX, resumeY, resumeW, resumeH, resumeH / 2, Color::White);
  renderer.drawText(UI_12_FONT_ID, infoX + (resumeW - resumeTextW) / 2, resumeY + (resumeH - resumeTextH) / 2,
                    resumeLabel, true, EpdFontFamily::BOLD);

  const int rawProgress = BookProgressPresentation::readPercent(centerBook);
  const int clampedProgress = std::clamp(rawProgress, 0, 100);

  // Progress bar + bold white percentage directly above Resume.
  char pctBuf[8];
  std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", clampedProgress);
  const int pctW = renderer.getTextWidth(UI_12_FONT_ID, pctBuf, EpdFontFamily::BOLD);
  const int pctH = renderer.getLineHeight(UI_12_FONT_ID);
  const int barRowY = resumeY - 26 - pctH / 2;
  const int barH = 10;
  const int barY = barRowY + (pctH - barH) / 2;
  const int barW = std::max(40, infoW - pctW - 16);

  renderer.drawRoundedRect(infoX, barY, barW, barH, 1, barH / 2, false);
  const int fillW = (barW * clampedProgress) / 100;
  if (fillW >= barH) {
    renderer.fillRoundedRect(infoX, barY, fillW, barH, barH / 2, Color::White);
  } else if (fillW > 0) {
    renderer.fillRect(infoX + 2, barY + 2, fillW, barH - 4, false);
  }
  renderer.drawText(UI_12_FONT_ID, infoX + barW + 16, barRowY, pctBuf, false, EpdFontFamily::BOLD);

  // =========================================================================
  // 2. Reading Stats Strip: Today | Streak | WPM (above Recent Books)
  // =========================================================================
  TapTargets::Recorder::Builder targets;
  targets.add(cardX, cardY, cardW, cardH, centerIdx);

  const int statsTopY = cardY + cardH + interGap;
  const HomeStatsData stats = loadHomeStats();
  const char* colLabels[3] = {"Today", "Streak", "WPM"};
  const std::string colValues[3] = {stats.todayStr, stats.streakStr, stats.wpmStr};

  const int stripW = screenW - sidePad * 2;
  const int colW = stripW / 3;
  const int lblH = renderer.getLineHeight(UI_10_FONT_ID);
  const int valH = renderer.getLineHeight(UI_10_FONT_ID);
  const int contentH = lblH + 10 + valH;
  const int lblY = statsTopY + (statsBandH - contentH) / 2;
  const int valY = lblY + lblH + 10;

  for (int c = 0; c < 3; ++c) {
    const int colX = sidePad + c * colW;
    const int lw = renderer.getTextWidth(UI_10_FONT_ID, colLabels[c]);
    renderer.drawText(UI_10_FONT_ID, colX + (colW - lw) / 2, lblY, colLabels[c], true);

    const std::string valTrunc =
        renderer.truncatedText(UI_10_FONT_ID, colValues[c].c_str(), colW - 12, EpdFontFamily::BOLD);
    const int vw = renderer.getTextWidth(UI_10_FONT_ID, valTrunc.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, colX + (colW - vw) / 2, valY, valTrunc.c_str(), true, EpdFontFamily::BOLD);

    if (c > 0) {
      renderer.drawLine(colX, statsTopY + 14, colX, statsTopY + statsBandH - 14, true);
    }
  }

  // =========================================================================
  // 3. Balanced "Recent Books" 3-Column Grid (zero bottom white gap)
  // =========================================================================
  const int shelfHeadingY = statsTopY + statsBandH + interGap;

  renderer.drawText(UI_12_FONT_ID, sidePad, shelfHeadingY, tr(STR_MENU_RECENT_BOOKS), true, EpdFontFamily::BOLD);
  if (bookCount > 1) {
    constexpr int kDotR = 4;
    constexpr int kDotGap = 10;
    const int dotsW = bookCount * (kDotR * 2) + (bookCount - 1) * kDotGap;
    int dx = screenW - sidePad - dotsW;
    const int dy = shelfHeadingY + (shelfHeadingH - kDotR * 2) / 2;
    for (int i = 0; i < bookCount; ++i) {
      if (i == centerIdx) {
        renderer.fillRoundedRect(dx, dy, kDotR * 2, kDotR * 2, kDotR, Color::Black);
      } else {
        renderer.drawRoundedRect(dx, dy, kDotR * 2, kDotR * 2, 1, kDotR, true);
      }
      dx += kDotR * 2 + kDotGap;
    }
  }

  const int shelfCoverY = shelfHeadingY + shelfHeadingH + shelfHeadingToCoverGap;
  const int availableShelfH = dividerY - shelfCoverY - labelBlockH - bottomPad;

  if (availableShelfH >= 120) {
    const int shelfCount = std::min(3, bookCount);
    // Match the exact thumbnail aspect ratio (kShelfCoverW x kShelfCoverH) so the BMP fills edge-to-edge.
    const int gridCardH = std::min(availableShelfH, naturalGridCardH);

    for (int s = 0; s < shelfCount; ++s) {
      const int bIdx = (bookCount > 3) ? (centerIdx + 1 + s) % bookCount : s;
      const RecentBook& shelfBook = recentBooks[bIdx];
      const int cx = sidePad + s * (gridCardW + shelfGap);

      bool shelfPending = false;
      const bool ok = drawBookCoverImage(renderer, shelfBook, cx, shelfCoverY, gridCardW, gridCardH, kShelfCoverW,
                                         kShelfCoverH, shelfPending);
      if (!ok) {
        if (shelfPending) anyPending = true;
        drawCoverPlaceholder(renderer, shelfBook, cx, shelfCoverY, gridCardW, gridCardH, kShelfCornerRadius,
                             shelfPending);
      } else {
        maskRoundedCorners(renderer, cx, shelfCoverY, gridCardW, gridCardH, kShelfCornerRadius);
      }
      renderer.drawRoundedRect(cx, shelfCoverY, gridCardW, gridCardH, 2, kShelfCornerRadius, true);

      const auto lines = renderer.wrappedText(UI_10_FONT_ID, shelfBook.title.c_str(), gridCardW - 4, 2,
                                              EpdFontFamily::BOLD);
      int ly = shelfCoverY + gridCardH + 10;
      for (const auto& line : lines) {
        const int lw = renderer.getTextWidth(UI_10_FONT_ID, line.c_str(), EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, cx + (gridCardW - lw) / 2, ly, line.c_str(), true, EpdFontFamily::BOLD);
        ly += titleH;
      }
      if (!shelfBook.author.empty()) {
        const std::string authStr = renderer.truncatedText(SMALL_FONT_ID, shelfBook.author.c_str(), gridCardW - 4);
        const int aw = renderer.getTextWidth(SMALL_FONT_ID, authStr.c_str());
        renderer.drawText(SMALL_FONT_ID, cx + (gridCardW - aw) / 2, ly + 3, authStr.c_str(), true);
      }

      targets.add(cx, shelfCoverY, gridCardW, gridCardH + labelBlockH, bIdx);
    }
  }

  // Hairline divider above the icon-only bottom navigation bar.
  renderer.drawLine(sidePad, dividerY, screenW - sidePad, dividerY, true);

  TapTargets::homeCovers().record(targets);
  if (!anyPending) coverRendered = true;
}

void FlowerTheme::drawButtonMenu(GfxRenderer& renderer, Rect /*rect*/, int buttonCount, int selectedIndex,
                                 const std::function<std::string(int index)>& /*buttonLabel*/,
                                 const std::function<UIIcon(int index)>& rowIcon) const {
  if (buttonCount <= 0) return;

  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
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
      renderer.fillRoundedRect(iconX - 12, iconY - 10, kDrawIconSize + 24, kDrawIconSize + 20, 10, Color::Black);
    }

    if (const uint8_t* bmp = rowIcon ? flowerIconFor(rowIcon(i)) : nullptr) {
      drawScaledIcon32(renderer, bmp, iconX, iconY, kDrawIconSize, selected);
    }

    targets.add(tx, navTop, tileW, kNavBarHeight, i);
  }
  TapTargets::homeMenu().record(targets);
}
