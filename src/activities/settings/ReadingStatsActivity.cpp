#include "ReadingStatsActivity.h"

#include <Arduino.h>  // millis()
#include <GfxRenderer.h>
#include <I18n.h>
#include <Utf8.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <iterator>
#include <utility>
#include <vector>

#include "MappedInputManager.h"
#include "ReadingSessionTracker.h"
#include "ReadingStats.h"
#include "ReadingStatsBookDetailActivity.h"
#include "ReadingStatsBookListActivity.h"
#include "components/BookProgressPresentation.h"
#include "components/CardLayout.h"
#include "components/UITheme.h"
#include "components/themes/MetalioStyle.h"
#include "components/themes/PanelMetrics.h"
#include "fontIds.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include "components/icons/metalioNav.h"
#include "components/themes/MetalioDashboard.h"
#include "components/themes/TapTargets.h"
#endif

namespace {

// "1h 23m" / "23m 45s" / "12s" — compact so a long row fits on the X3.
using BookProgressPresentation::formatReadingDuration;

// Pages per minute, rounded to 1 decimal. Returns "—" when there's not enough
// data (fewer than a minute total) so we don't display "120.0 ppm" when only
// a handful of seconds have been recorded.
std::string formatPagesPerMin(uint32_t pages, uint32_t seconds) {
  if (seconds < 60 || pages == 0) {
    return tr(STR_READING_STATS_UNKNOWN);
  }
  const float ppm = (pages * 60.0f) / seconds;
  char buf[16];
  snprintf(buf, sizeof(buf), "%.1f", ppm);
  return buf;
}

}  // namespace

void ReadingStatsActivity::loadSummary() {
  ReadingStatsStore::Summary summary;
  std::vector<BookReadingStats> top;
  const bool ok = READING_STATS.querySummary(summary, /*withIndex=*/true) == ReadingStatsStore::ReadResult::Ok;
  if (ok) {
    const size_t shown = std::min<size_t>(summary.byTime.size(), 3);
    if (READING_STATS.queryBooksAt(summary.byTime, 0, shown, summary.seq, top) != ReadingStatsStore::ReadResult::Ok) {
      top.clear();
    }
    for (BookReadingStats& book : top) book.days.clear();  // the card shows title and time only
    std::vector<ReadingStatsStore::IndexEntry>().swap(summary.byTime);
  }
  RenderLock lock(*this);
  summary_ = std::move(summary);
  topBooks_ = std::move(top);
}

void ReadingStatsActivity::onEnter() {
  Activity::onEnter();
  loadSummary();
  requestUpdate();
}

void ReadingStatsActivity::loop() {
  int action = -1;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  int x = 0;
  int y = 0;
  if (mappedInput.wasScreenTapped(x, y)) action = TapTargets::screenActions().hitTest(x, y);
#endif
  if (action == 0 || mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  // Confirm opens the all-books list when there's anything to drill into.
  // Suppressed when the store is empty so the button hint never lies.
  if ((action == 1 || mappedInput.wasPressed(MappedInputManager::Button::Confirm)) && summary_.bookCount > 0) {
    startActivityForResult(std::make_unique<ReadingStatsBookListActivity>(renderer, mappedInput),
                           [this](const ActivityResult&) {
                             // The list may have removed books.
                             loadSummary();
                             requestUpdate();
                           });
    return;
  }
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (action >= 10 && action < 10 + static_cast<int>(topBooks_.size())) {
    startActivityForResult(
        std::make_unique<ReadingStatsBookDetailActivity>(renderer, mappedInput, topBooks_[action - 10].docId),
        [this](const ActivityResult&) {
          loadSummary();
          requestUpdate();
        });
    return;
  }
#endif
  // If a reading session happens to be live, tick at most once per second so
  // "this session" moves visibly without hammering the e-ink panel.
  if (globalReadingSessionTracker().isActive()) {
    const uint32_t now = millis();
    constexpr uint32_t refreshInterval = FREEINK_DEVICE_METALIO_EINK4_PLUS ? 15000 : 1000;
    if (now - lastLiveRefreshMs >= refreshInterval) {
      lastLiveRefreshMs = now;
      requestUpdate();
    }
  }
}

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
void ReadingStatsActivity::renderMetalio() {
  constexpr int inset = MetalioStyle::sideInset;
  constexpr int gap = 16;
  constexpr int pad = 20;
  const int width = renderer.getScreenWidth() - 2 * inset;
  const int left = inset;
  const int right = inset + width;
  const int screenBottom = renderer.getScreenHeight();
  const int footerY = screenBottom - 80;
  int y = MetalioDashboard::header(renderer, tr(STR_READING_STATS));
  const auto drawRight = [&](const int font, const int atY, const char* text,
                             const EpdFontFamily::Style style = EpdFontFamily::REGULAR) {
    renderer.drawText(font, right - renderer.getTextWidth(font, text, style), atY, text, true, style);
  };

  TapTargets::Recorder::Builder targets;
  const bool touch = mappedInput.hasTouch() && mappedInput.touchEventsEnabled();
  if (touch) {
    const int half = (width - gap) / 2;
    const Rect back{inset, footerY, half, 56};
    MetalioDashboard::action(renderer, back, tr(STR_BACK), false, &MetalioNavIcons::backSm);
    targets.add(back.x, back.y, back.width, back.height, 0);
    if (summary_.bookCount > 0) {
      const Rect allBooks{inset + half + gap, footerY, width - half - gap, 56};
      MetalioDashboard::action(renderer, allBooks, tr(STR_READING_STATS_BOOK_LIST), true);
      targets.add(allBooks.x, allBooks.y, allBooks.width, allBooks.height, 1);
    }
  } else {
    const auto labels = mappedInput.mapLabels(tr(STR_BACK),
        summary_.bookCount > 0 ? tr(STR_READING_STATS_BOOK_LIST) : "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }

  const uint16_t today = currentLocalDayIndex();
  const bool hasHistory = today != 0 && !summary_.globalDays.empty();
  const std::string unknown = tr(STR_READING_STATS_UNKNOWN);
  if (summary_.totalSeconds == 0 && !globalReadingSessionTracker().isActive()) {
    TapTargets::screenActions().record(targets);
    renderer.drawText(FIT_BODY_FONT_ID, left, y + 16, tr(STR_READING_STATS_NO_DATA), true, EpdFontFamily::BOLD);
    return;
  }

  // 1. Open Hero Summary Band
  y += 8;
  auto& tracker = globalReadingSessionTracker();
  renderer.drawText(FIT_SMALL_FONT_ID, left, y, tr(STR_READING_STATS_TOTAL_TIME), true, EpdFontFamily::BOLD);
  drawRight(FIT_SMALL_FONT_ID, y, tr(STR_EFLOWER_TODAY), EpdFontFamily::BOLD);
  const int eyebrowH = renderer.getLineHeight(FIT_SMALL_FONT_ID);
  const auto total = formatReadingDuration(summary_.totalSeconds);
  const int heroNumY = y + eyebrowH + 8;
  renderer.drawTextScaled(FIT_TITLE_FONT_ID, left, heroNumY, total.c_str(), true, EpdFontFamily::BOLD, 1.85f);
  const auto todayTime = hasHistory ? formatReadingDuration(ReadingStatsStore::secondsOn(summary_.globalDays, today))
                                   : unknown;
  MetalioDashboard::drawScaledRight(renderer, right, heroNumY + 4, FIT_TITLE_FONT_ID, todayTime.c_str(), 1.35f);
  int heroBottom = heroNumY + static_cast<int>(renderer.getLineHeight(FIT_TITLE_FONT_ID) * 1.85f);
  if (summary_.finishedBookCount > 0) {
    const auto finishedLabel = std::string(tr(STR_EFLOWER_FINISHED_BOOKS)) + "  " +
                               std::to_string(summary_.finishedBookCount);
    drawRight(FIT_SMALL_FONT_ID, heroBottom + 4, finishedLabel.c_str());
    heroBottom += renderer.getLineHeight(FIT_SMALL_FONT_ID) + 6;
  }
  y = heroBottom + 20;
  renderer.fillRectDither(left, y, width, 1, Color::DarkGray);
  y += 20;

  if (tracker.isActive()) {
    renderer.drawText(FIT_BODY_FONT_ID, left, y, tr(STR_READING_STATS_CURRENT_SESSION), true, EpdFontFamily::BOLD);
    const auto session = formatReadingDuration(tracker.getLiveSeconds()) + "  ·  " +
                         std::to_string(tracker.getLivePages()) + " " + tr(STR_READING_STATS_PAGES);
    drawRight(FIT_SMALL_FONT_ID, y + 2, session.c_str());
    y += renderer.getLineHeight(FIT_BODY_FONT_ID) + 14;
    renderer.fillRectDither(left, y, width, 1, Color::DarkGray);
    y += 14;
  }

  // 2. Open 3x2 Architectural Metrics Matrix
  const std::array<std::pair<StrId, std::string>, 6> metrics{{
      {StrId::STR_READING_STATS_STREAK,
       hasHistory ? std::to_string(ReadingStatsStore::currentStreakIn(summary_.globalDays, today)) : unknown},
      {StrId::STR_READING_STATS_LONGEST,
       hasHistory ? std::to_string(ReadingStatsStore::longestStreakIn(summary_.globalDays, summary_.longestStreak))
                  : unknown},
      {StrId::STR_READING_STATS_BOOKS, std::to_string(summary_.bookCount)},
      {StrId::STR_READING_STATS_PAGES, std::to_string(summary_.totalPagesTurned)},
      {StrId::STR_READING_STATS_SESSIONS, std::to_string(summary_.totalSessions)},
      {StrId::STR_READING_STATS_PAGES_PER_MIN,
       formatPagesPerMin(summary_.totalPagesTurned, summary_.totalSeconds)},
  }};
  constexpr int metricRowH = 112;
  const int metricGridH = metricRowH * 2;
  const int colW = width / 3;
  renderer.fillRectDither(left, y + metricRowH, width, 1, Color::DarkGray);
  renderer.fillRectDither(left + colW, y + 6, 1, metricGridH - 12, Color::DarkGray);
  renderer.fillRectDither(left + colW * 2, y + 6, 1, metricGridH - 12, Color::DarkGray);
  for (size_t i = 0; i < metrics.size(); ++i) {
    const int column = static_cast<int>(i % 3);
    const int row = static_cast<int>(i / 3);
    const int x = left + column * colW + (column == 0 ? 0 : 14);
    const int top = y + row * metricRowH + 14;
    const int cellW = colW - (column == 0 ? 12 : 20);
    const auto& [label, value] = metrics[i];
    const auto name = renderer.truncatedText(FIT_SMALL_FONT_ID, I18N.get(label), cellW);
    renderer.drawText(FIT_SMALL_FONT_ID, x, top, name.c_str());
    renderer.drawTextScaled(FIT_TITLE_FONT_ID, x, top + eyebrowH + 10, value.c_str(), true, EpdFontFamily::BOLD, 1.35f);
  }
  y += metricGridH + 18;
  renderer.fillRectDither(left, y, width, 1, Color::DarkGray);
  y += 24;

  // 3. Single Centerpiece Chart Card: Last 30 Days
  if (hasHistory) {
    constexpr int chartHeight = 168;
    MetalioDashboard::card(renderer, Rect{inset, y, width, chartHeight});
    const int cLeft = left + pad;
    const int cRight = right - pad;
    MetalioDashboard::drawEditorialTitle(renderer, cLeft, y + 18, tr(STR_READING_STATS_LAST_30D), cRight - cLeft - 80,
                                         FIT_BODY_FONT_ID, SERIF_16_FONT_ID);
    std::array<uint32_t, 30> days{};
    for (size_t i = 0; i < days.size(); ++i) {
      const int day = today - (static_cast<int>(days.size() - 1 - i));
      if (day > 0) days[i] = ReadingStatsStore::secondsOn(summary_.globalDays, static_cast<uint16_t>(day));
    }
    const auto peak = *std::max_element(days.begin(), days.end());
    const auto peakLabel = formatReadingDuration(peak);
    const int peakW = renderer.getTextWidth(FIT_SMALL_FONT_ID, peakLabel.c_str());
    renderer.drawText(FIT_SMALL_FONT_ID, cRight - peakW, y + 21, peakLabel.c_str());
    const int barPitch = (cRight - cLeft) / static_cast<int>(days.size());
    const int chartSpan = barPitch * static_cast<int>(days.size()) - 4;
    const int chartX = cLeft + std::max(0, (cRight - cLeft - chartSpan) / 2);
    const int bottom = y + chartHeight - pad;
    renderer.fillRectDither(chartX, bottom, chartSpan, 1, Color::DarkGray);
    if (peak > 0) {
      for (size_t i = 0; i < days.size(); ++i) {
        if (days[i] == 0) continue;
        const int h = std::max<uint64_t>(2, static_cast<uint64_t>(days[i]) * 86 / peak);
        renderer.fillRoundedRect(chartX + static_cast<int>(i) * barPitch, bottom - h, barPitch - 4, h, 2,
                                 i + 1 == days.size() ? Color::Black : Color::DarkGray);
      }
    }
    y += chartHeight + 26;
  }

  // 4. Open Top Books List (underline heading + hairline-separated rows)
  constexpr int bookHeight = 56;
  const int secHeadH = renderer.getLineHeight(FIT_BODY_FONT_ID) + 12;
  const int books = std::min(static_cast<int>(topBooks_.size()), (footerY - 16 - y - secHeadH) / bookHeight);
  if (books > 0) {
    MetalioDashboard::drawEditorialTitle(renderer, left, y, tr(STR_READING_STATS_TOP_BOOKS), width, FIT_BODY_FONT_ID,
                                         SERIF_16_FONT_ID);
    renderer.fillRect(left, y + renderer.getLineHeight(FIT_BODY_FONT_ID) + 5, width, 1, true);
    y += secHeadH;
    for (int i = 0; i < books; ++i) {
      const auto& book = topBooks_[i];
      const int rowY = y + i * bookHeight;
      if (i > 0) renderer.fillRectDither(left, rowY, width, 1, Color::DarkGray);
      const auto time = formatReadingDuration(book.totalSeconds);
      const int valueWidth = renderer.getTextWidth(FIT_SMALL_FONT_ID, time.c_str());
      const auto& name = book.title.empty() ? book.docId : book.title;
      const auto text = renderer.truncatedText(FIT_BODY_FONT_ID, name.c_str(), width - valueWidth - gap);
      const int textY = rowY + (bookHeight - renderer.getLineHeight(FIT_BODY_FONT_ID)) / 2;
      renderer.drawText(FIT_BODY_FONT_ID, left, textY, text.c_str());
      drawRight(FIT_SMALL_FONT_ID, rowY + (bookHeight - renderer.getLineHeight(FIT_SMALL_FONT_ID)) / 2, time.c_str());
      if (touch) targets.add(left, rowY, width, bookHeight, 10 + i);
    }
  }
  TapTargets::screenActions().record(targets);
}
#endif

void ReadingStatsActivity::render(RenderLock&&) {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  renderer.clearScreen();
  renderMetalio();
  renderer.displayBuffer();
#else
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect contentRect = UITheme::getContentRect(renderer, /*hasBottomHints=*/true, /*hasSideHints=*/false);

  renderer.clearScreen();

  GUI.drawHeader(renderer,
                 Rect{contentRect.x, contentRect.y + metrics.topPadding, contentRect.width, metrics.headerHeight},
                 tr(STR_READING_STATS), nullptr);

  const int startY = contentRect.y + metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;
  CardLayout::Config cfg;
  cfg.outerMarginX = PanelMetrics::capped(metrics.verticalSpacing * 2, 4);
  CardLayout layout(renderer, contentRect, startY, cfg);

  auto& tracker = globalReadingSessionTracker();

  // ---- Live session card ----
  if (tracker.isActive()) {
    layout.card(tr(STR_READING_STATS_CURRENT_SESSION), [&](CardLayout::Body& b) {
      b.rowLR(tr(STR_READING_STATS_TOTAL_TIME), formatReadingDuration(tracker.getLiveSeconds()));
      b.rowLR(tr(STR_READING_STATS_PAGES), std::to_string(tracker.getLivePages()));
    });
  }

  // ---- All-time card ----
  layout.card(tr(STR_READING_STATS_TOTAL_TIME), [&](CardLayout::Body& b) {
    if (summary_.totalSeconds == 0) {
      b.centeredMessage(tr(STR_READING_STATS_NO_DATA));
      return;
    }

    // 4-cell stat grid: sessions / books / current streak / longest streak.
    // Streaks read "—" when the clock has never been wall-anchored.
    const uint16_t today = currentLocalDayIndex();
    const bool haveStreak = today != 0 && !summary_.globalDays.empty();
    const std::string curStreak = haveStreak
                                      ? std::to_string(ReadingStatsStore::currentStreakIn(summary_.globalDays, today))
                                      : std::string(tr(STR_READING_STATS_UNKNOWN));
    const std::string maxStreak =
        haveStreak ? std::to_string(ReadingStatsStore::longestStreakIn(summary_.globalDays, summary_.longestStreak))
                   : std::string(tr(STR_READING_STATS_UNKNOWN));
    b.statGrid({{{std::to_string(summary_.totalSessions), tr(STR_READING_STATS_SESSIONS)},
                 {std::to_string(summary_.bookCount), tr(STR_READING_STATS_BOOKS)},
                 {curStreak, tr(STR_READING_STATS_STREAK)},
                 {maxStreak, tr(STR_READING_STATS_LONGEST)}}});

    b.rowLR(tr(STR_READING_STATS_TOTAL_TIME), formatReadingDuration(summary_.totalSeconds));
    b.rowLR(tr(STR_READING_STATS_PAGES), std::to_string(summary_.totalPagesTurned));
    b.rowLR(tr(STR_READING_STATS_PAGES_PER_MIN), formatPagesPerMin(summary_.totalPagesTurned, summary_.totalSeconds));
    // Only show the finished row once the user has actually finished a book —
    // otherwise it's just clutter saying "0".
    if (summary_.finishedBookCount > 0) {
      b.rowLR(tr(STR_READING_STATS_FINISHED), std::to_string(summary_.finishedBookCount));
    }
  });

  // ---- 30-day sparkline card ----
  const uint16_t today = currentLocalDayIndex();
  if (today != 0 && !summary_.globalDays.empty()) {
    layout.card(tr(STR_READING_STATS_LAST_30D), [&](CardLayout::Body& b) {
      constexpr int kSparkDays = 30;
      constexpr int kSparkHeight = 32;
      constexpr int kBarGap = 1;
      const int innerWidth = b.innerWidth();
      const int innerLeft = b.innerLeft();
      const int barWidth = std::max(2, (innerWidth - (kSparkDays - 1) * kBarGap) / kSparkDays);
      const int totalSpan = barWidth * kSparkDays + kBarGap * (kSparkDays - 1);
      const int sparkOriginX = innerLeft + (innerWidth - totalSpan) / 2;
      const int sparkOriginY = b.currentY();

      uint32_t maxSeconds = 1;
      for (int i = 0; i < kSparkDays; ++i) {
        const uint16_t d = (today > static_cast<uint16_t>(kSparkDays - 1 - i))
                               ? static_cast<uint16_t>(today - (kSparkDays - 1 - i))
                               : 0;
        const uint32_t s = ReadingStatsStore::secondsOn(summary_.globalDays, d);
        if (s > maxSeconds) maxSeconds = s;
      }

      renderer.drawLine(sparkOriginX, sparkOriginY + kSparkHeight, sparkOriginX + totalSpan,
                        sparkOriginY + kSparkHeight, true);
      for (int i = 0; i < kSparkDays; ++i) {
        const uint16_t d = (today > static_cast<uint16_t>(kSparkDays - 1 - i))
                               ? static_cast<uint16_t>(today - (kSparkDays - 1 - i))
                               : 0;
        const uint32_t s = ReadingStatsStore::secondsOn(summary_.globalDays, d);
        const int barX = sparkOriginX + i * (barWidth + kBarGap);
        const int h = s == 0 ? 1 : std::max<int>(2, (s * kSparkHeight) / maxSeconds);
        renderer.fillRect(barX, sparkOriginY + kSparkHeight - h, barWidth, h, true);
      }
      b.advance(kSparkHeight + 2);
    });
  }

  // ---- Top books card ----
  if (!topBooks_.empty()) {
    layout.card(tr(STR_READING_STATS_TOP_BOOKS), [&](CardLayout::Body& b) {
      const int ellipsisWidth = renderer.getTextWidth(UI_10_FONT_ID, "…");
      constexpr int kTitleGap = 8;
      const int innerLeft = b.innerLeft();
      const int innerRight = b.innerRight();
      // The cards do not page, so the list stops where the screen does.
      const int bottom = contentRect.y + contentRect.height - metrics.verticalSpacing - cfg.innerPadY;
      for (const auto& bk : topBooks_) {
        if (b.currentY() + b.rowStep() > bottom) break;
        const std::string time = formatReadingDuration(bk.totalSeconds);
        const int timeWidth = renderer.getTextWidth(UI_10_FONT_ID, time.c_str());
        renderer.drawText(UI_10_FONT_ID, innerRight - timeWidth, b.currentY(), time.c_str());

        std::string label = bk.title.empty() ? bk.docId : bk.title;
        const int maxLabelWidth = (innerRight - timeWidth - kTitleGap) - innerLeft;
        if (maxLabelWidth > 0 && renderer.getTextWidth(UI_10_FONT_ID, label.c_str()) > maxLabelWidth) {
          while (!label.empty() &&
                 renderer.getTextWidth(UI_10_FONT_ID, label.c_str()) + ellipsisWidth > maxLabelWidth) {
            utf8RemoveLastChar(label);
          }
          label += "…";
        }
        renderer.drawText(UI_10_FONT_ID, innerLeft, b.currentY(), label.c_str(), true, EpdFontFamily::BOLD);
        b.advance(b.rowStep());
      }
    });
  }

  const char* btn2 = summary_.bookCount == 0 ? "" : tr(STR_READING_STATS_BOOK_LIST);
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), btn2, "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  renderer.displayBuffer();
#endif
}
