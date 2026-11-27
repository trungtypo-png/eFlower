#include "ReadingStatsBookDetailActivity.h"

#include <GfxRenderer.h>
#include <HalClock.h>
#include <I18n.h>
#include <Logging.h>
#include <Utf8.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <ctime>
#include <utility>

#include "MappedInputManager.h"
#include "ReadingSessionTracker.h"
#include "ReadingStats.h"
#include "activities/util/ConfirmationActivity.h"
#include "components/BookProgressPresentation.h"
#include "components/CardLayout.h"
#include "components/UITheme.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include "components/icons/metalioNav.h"
#include "components/themes/MetalioDashboard.h"
#include "components/themes/TapTargets.h"
#endif
#include "fontIds.h"

namespace {

using BookProgressPresentation::formatReadingDuration;

// "today", "yesterday", "N days ago", or "YYYY-MM-DD" beyond a month.
// Returns "—" when epoch is 0 or the clock isn't synced.
std::string formatDateOrRelative(time_t epoch) {
  // Same wording as everywhere else; this screen differs only in that an unknown date is worth
  // saying out loud in a table of dates, where on the home screen it is worth saying nothing.
  const std::string relative = BookProgressPresentation::formatLastRead(epoch);
  return relative.empty() ? std::string(tr(STR_READING_STATS_UNKNOWN)) : relative;
}

std::string formatPagesPerMin(uint32_t pages, uint32_t seconds) {
  if (seconds < 60 || pages == 0) {
    return tr(STR_READING_STATS_UNKNOWN);
  }
  const float ppm = (pages * 60.0f) / seconds;
  char buf[16];
  snprintf(buf, sizeof(buf), "%.1f", ppm);
  return buf;
}

uint32_t secondsForDayIn(const std::vector<DayBucket>& days, uint16_t dayIndex) {
  if (dayIndex == 0) return 0;
  auto it = std::lower_bound(days.begin(), days.end(), dayIndex,
                             [](const DayBucket& b, uint16_t v) { return b.dayIndex < v; });
  if (it != days.end() && it->dayIndex == dayIndex) return it->seconds;
  return 0;
}

}  // namespace

void ReadingStatsBookDetailActivity::onEnter() {
  Activity::onEnter();
  ReadingStatsStore::BookQuery query;
  if (READING_STATS.queryBook(docId, query) != ReadingStatsStore::ReadResult::Ok) query = {};
  {
    RenderLock lock(*this);
    query_ = std::move(query);
  }
  requestUpdate();
}

void ReadingStatsBookDetailActivity::loop() {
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
  if ((action == 1 || mappedInput.wasPressed(MappedInputManager::Button::Confirm)) && canRemove()) {
    confirmRemove();
  }
}

// Not while this book's session is still open (this screen opened from the reader's menu, or
// settings reached over an open book): the session lands in the store when the reader closes and
// would bring the entry straight back.
bool ReadingStatsBookDetailActivity::canRemove() const {
  if (!query_.found) return false;
  const auto& tracker = globalReadingSessionTracker();
  return !(tracker.isActive() && tracker.getDocId() == docId);
}

void ReadingStatsBookDetailActivity::confirmRemove() {
  const std::string title = query_.book.title.empty() ? docId : query_.book.title;
  startActivityForResult(
      std::make_unique<ConfirmationActivity>(renderer, mappedInput, tr(STR_READING_STATS_REMOVE_BOOK), title),
      [this](const ActivityResult& res) {
        if (res.isCancelled) {
          requestUpdate();
          return;
        }
        if (READING_STATS.removeBook(docId) != ReadingStatsStore::WriteResult::Done) {
          LOG_ERR("RST", "remove failed doc=%s", docId.c_str());
          requestUpdate();
          return;
        }
        // Nothing left to show; the list underneath rebuilds when it regains the screen.
        finish();
      });
}

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
void ReadingStatsBookDetailActivity::renderMetalio() {
  constexpr int inset = MetalioStyle::sideInset;
  constexpr int gap = 16;
  constexpr int pad = 20;
  const int width = renderer.getScreenWidth() - 2 * inset;
  const int left = inset;
  const int right = inset + width;
  const int screenBottom = renderer.getScreenHeight();
  const int footerY = screenBottom - 80;
  const BookReadingStats* book = query_.found ? &query_.book : nullptr;
  const std::string headerTitle = (book && !book->title.empty()) ? book->title : docId;
  int y = MetalioDashboard::header(renderer, headerTitle.c_str());

  TapTargets::Recorder::Builder targets;
  if (mappedInput.hasTouch() && mappedInput.touchEventsEnabled()) {
    if (canRemove()) {
      const int half = (width - gap) / 2;
      const Rect back{inset, footerY, half, 56};
      MetalioDashboard::action(renderer, back, tr(STR_BACK), false, &MetalioNavIcons::backSm);
      targets.add(back.x, back.y, back.width, back.height, 0);
      const Rect rem{inset + half + gap, footerY, width - half - gap, 56};
      MetalioDashboard::action(renderer, rem, tr(STR_REMOVE), true);
      targets.add(rem.x, rem.y, rem.width, rem.height, 1);
    } else {
      const Rect back{inset, footerY, width, 56};
      MetalioDashboard::action(renderer, back, tr(STR_BACK), false, &MetalioNavIcons::backSm);
      targets.add(back.x, back.y, back.width, back.height, 0);
    }
  } else {
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), canRemove() ? tr(STR_REMOVE) : "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  TapTargets::screenActions().record(targets);

  if (!book) {
    renderer.drawText(FIT_BODY_FONT_ID, left, y + 16, tr(STR_READING_STATS_NO_DATA), true, EpdFontFamily::BOLD);
    return;
  }

  y += 6;
  if (!book->author.empty()) {
    const auto auth = renderer.truncatedText(SERIF_14_FONT_ID, book->author.c_str(), width, EpdFontFamily::ITALIC);
    renderer.drawText(SERIF_14_FONT_ID, left, y, auth.c_str(), true, EpdFontFamily::ITALIC);
    y += renderer.getLineHeight(SERIF_14_FONT_ID) + 18;
  }

  // 1. 2x2 Big-Number Summary Matrix
  const std::string avgValue = book->sessions > 0 ? formatReadingDuration(book->totalSeconds / book->sessions)
                                                  : std::string(tr(STR_READING_STATS_UNKNOWN));
  char pctBuf[8];
  snprintf(pctBuf, sizeof(pctBuf), "%u%%", book->progress);
  const std::array<std::pair<StrId, std::string>, 4> cells{{
      {StrId::STR_READING_STATS_SESSIONS, std::to_string(book->sessions)},
      {StrId::STR_READING_STATS_PAGES, std::to_string(book->pagesTurned)},
      {StrId::STR_READING_STATS_AVG_SESSION, avgValue},
      {StrId::STR_READING_STATS_PROGRESS, std::string(pctBuf)},
  }};
  constexpr int cellRowH = 104;
  const int colW = width / 2;
  renderer.fillRectDither(left, y + cellRowH, width, 1, Color::DarkGray);
  renderer.fillRectDither(left + colW, y + 6, 1, cellRowH * 2 - 12, Color::DarkGray);
  const int lblH = renderer.getLineHeight(FIT_SMALL_FONT_ID);
  for (size_t i = 0; i < cells.size(); ++i) {
    const int col = static_cast<int>(i % 2);
    const int row = static_cast<int>(i / 2);
    const int cx = left + col * colW + (col == 0 ? 0 : 18);
    const int cy = y + row * cellRowH + 14;
    const auto lbl = renderer.truncatedText(FIT_SMALL_FONT_ID, I18N.get(cells[i].first), colW - 20);
    renderer.drawText(FIT_SMALL_FONT_ID, cx, cy, lbl.c_str());
    renderer.drawTextScaled(FIT_TITLE_FONT_ID, cx, cy + lblH + 8, cells[i].second.c_str(), true, EpdFontFamily::BOLD,
                            1.35f);
  }
  y += cellRowH * 2 + 18;
  renderer.fillRectDither(left, y, width, 1, Color::DarkGray);
  y += 22;

  // 2. Open Key-Value Rows: Time & History
  auto drawKV = [&](const char* k, const std::string& v) {
    const int lh = renderer.getLineHeight(FIT_BODY_FONT_ID);
    const int vw = renderer.getTextWidth(FIT_BODY_FONT_ID, v.c_str(), EpdFontFamily::BOLD);
    const auto kt = renderer.truncatedText(FIT_BODY_FONT_ID, k, width - vw - 16);
    renderer.drawText(FIT_BODY_FONT_ID, left, y, kt.c_str());
    renderer.drawText(FIT_BODY_FONT_ID, right - vw, y, v.c_str(), true, EpdFontFamily::BOLD);
    y += lh + 18;
    renderer.fillRectDither(left, y - 9, width, 1, Color::DarkGray);
  };

  drawKV(tr(STR_READING_STATS_TOTAL_TIME), formatReadingDuration(book->totalSeconds));
  drawKV(tr(STR_READING_STATS_PAGES_PER_MIN), formatPagesPerMin(book->pagesTurned, book->totalSeconds));
  if (book->progress < 100) {
    const float remainingPercent = 100.0f - static_cast<float>(book->progress);
    const float own = ReadingStatsStore::ownSecondsPerPercent(book->totalSeconds, book->progress);
    const uint32_t etaSeconds =
        ReadingStatsStore::etaSeconds(own > 0.0f ? own : query_.pooledPace, remainingPercent);
    drawKV(tr(STR_READING_STATS_ETA),
           etaSeconds > 0 ? formatReadingDuration(etaSeconds) : std::string(tr(STR_READING_STATS_UNKNOWN)));
  }
  drawKV(tr(STR_READING_STATS_FIRST_READ), formatDateOrRelative(book->firstReadEpoch));
  drawKV(tr(STR_READING_STATS_LAST_READ), formatDateOrRelative(book->lastReadEpoch));
  if (book->finishedCount > 0) {
    std::string val = formatDateOrRelative(book->lastFinishedEpoch);
    if (book->finishedCount > 1) {
      char buf[16];
      snprintf(buf, sizeof(buf), "%ux — ", book->finishedCount);
      val = std::string(buf) + val;
    }
    drawKV(tr(STR_READING_STATS_FINISHED), val);
  }
  y += 18;

  // 3. Single Bordered 30-day Chart Card
  const uint16_t today = currentLocalDayIndex();
  constexpr int chartH = 160;
  if (today != 0 && !book->days.empty() && y + chartH <= footerY - 16) {
    MetalioDashboard::card(renderer, Rect{inset, y, width, chartH});
    const int cLeft = left + pad;
    const int cRight = right - pad;
    MetalioDashboard::drawEditorialTitle(renderer, cLeft, y + 16, tr(STR_READING_STATS_LAST_30D), cRight - cLeft - 80,
                                         FIT_BODY_FONT_ID, SERIF_16_FONT_ID);
    std::array<uint32_t, 30> days{};
    uint32_t peak = 0;
    for (size_t i = 0; i < days.size(); ++i) {
      const int d = today - static_cast<int>(days.size() - 1 - i);
      if (d > 0) days[i] = secondsForDayIn(book->days, static_cast<uint16_t>(d));
      if (days[i] > peak) peak = days[i];
    }
    if (peak > 0) {
      const auto peakLabel = formatReadingDuration(peak);
      const int pw = renderer.getTextWidth(FIT_SMALL_FONT_ID, peakLabel.c_str());
      renderer.drawText(FIT_SMALL_FONT_ID, cRight - pw, y + 18, peakLabel.c_str());
    }
    const int barPitch = (cRight - cLeft) / static_cast<int>(days.size());
    const int chartSpan = barPitch * static_cast<int>(days.size()) - 4;
    const int chartX = cLeft + std::max(0, (cRight - cLeft - chartSpan) / 2);
    const int bottom = y + chartH - pad;
    renderer.fillRectDither(chartX, bottom, chartSpan, 1, Color::DarkGray);
    if (peak > 0) {
      for (size_t i = 0; i < days.size(); ++i) {
        if (days[i] == 0) continue;
        const int h = std::max<uint64_t>(2, static_cast<uint64_t>(days[i]) * 76 / peak);
        renderer.fillRoundedRect(chartX + static_cast<int>(i) * barPitch, bottom - h, barPitch - 4, h, 2,
                                 i + 1 == days.size() ? Color::Black : Color::DarkGray);
      }
    }
  }
}
#endif

void ReadingStatsBookDetailActivity::render(RenderLock&&) {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  renderer.clearScreen();
  renderMetalio();
  renderer.displayBuffer();
  return;
#endif
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect contentRect = UITheme::getContentRect(renderer, /*hasBottomHints=*/true, /*hasSideHints=*/false);
  const BookReadingStats* book = query_.found ? &query_.book : nullptr;

  renderer.clearScreen();

  // Header — title (truncated) and author. Title fallback to docId so we
  // still produce a usable screen if the book's metadata was never recorded.
  std::string headerTitle = (book && !book->title.empty()) ? book->title : docId;
  {
    constexpr size_t kMaxChars = 28;
    const auto* p = reinterpret_cast<const unsigned char*>(headerTitle.c_str());
    const auto* start = p;
    size_t chars = 0;
    while (*p != 0 && chars < kMaxChars) {
      utf8NextCodepoint(&p);
      ++chars;
    }
    if (*p != 0) {
      headerTitle.resize(static_cast<size_t>(p - start));
      headerTitle += "…";
    }
  }
  GUI.drawHeader(renderer,
                 Rect{contentRect.x, contentRect.y + metrics.topPadding, contentRect.width, metrics.headerHeight},
                 headerTitle.c_str(), book && !book->author.empty() ? book->author.c_str() : nullptr);

  // Above the line Base keeps for the author subtitle. The cards are not cut to it; the optional
  // last one is left out when it would run past it (see the sparkline below).
  const Rect body = UITheme::getBodyRect(renderer, /*hasBottomHints=*/true, /*hasSideHints=*/false,
                                         book ? book->author.c_str() : nullptr);
  const int bodyBottom = body.y + body.height;
  CardLayout::Config cfg;
  cfg.outerMarginX = metrics.verticalSpacing * 2;
  CardLayout layout(renderer, contentRect, body.y, cfg);

  if (!book) {
    // No history for this book: opened from the reader's menu before its
    // first session has been recorded, or the history failed to load.
    // Show a placeholder rather than crash on a null deref.
    layout.card(nullptr, [](CardLayout::Body& b) { b.centeredMessage(tr(STR_READING_STATS_NO_DATA)); });
  } else {
    // ---- Summary card: 4-cell grid (sessions / pages / avg / progress) ----
    const std::string avgValue = book->sessions > 0 ? formatReadingDuration(book->totalSeconds / book->sessions)
                                                    : std::string(tr(STR_READING_STATS_UNKNOWN));
    char pctBuf[8];
    snprintf(pctBuf, sizeof(pctBuf), "%u%%", book->progress);
    const std::string pctStr(pctBuf);
    layout.card(nullptr, [&](CardLayout::Body& b) {
      b.statGrid({{{std::to_string(book->sessions), tr(STR_READING_STATS_SESSIONS)},
                   {std::to_string(book->pagesTurned), tr(STR_READING_STATS_PAGES)},
                   {avgValue, tr(STR_READING_STATS_AVG_SESSION)},
                   {pctStr, tr(STR_READING_STATS_PROGRESS)}}});
    });

    // ---- Time card ----
    layout.card(tr(STR_READING_STATS_TOTAL_TIME), [&](CardLayout::Body& b) {
      b.rowLR(tr(STR_READING_STATS_TOTAL_TIME), formatReadingDuration(book->totalSeconds));
      b.rowLR(tr(STR_READING_STATS_PAGES_PER_MIN), formatPagesPerMin(book->pagesTurned, book->totalSeconds));
      // Time-to-finish estimate based on the user's pace. We display it on the
      // detail screen so the reader sees the projection even when not actively
      // reading the book; the reader's status bar can pick this up live.
      if (book->progress < 100) {
        const float remainingPercent = 100.0f - static_cast<float>(book->progress);
        const float own = ReadingStatsStore::ownSecondsPerPercent(book->totalSeconds, book->progress);
        const uint32_t etaSeconds =
            ReadingStatsStore::etaSeconds(own > 0.0f ? own : query_.pooledPace, remainingPercent);
        b.rowLR(tr(STR_READING_STATS_ETA),
                etaSeconds > 0 ? formatReadingDuration(etaSeconds) : std::string(tr(STR_READING_STATS_UNKNOWN)));
      }
    });

    // ---- History card ----
    layout.card(tr(STR_READING_STATS_HISTORY), [&](CardLayout::Body& b) {
      b.rowLR(tr(STR_READING_STATS_FIRST_READ), formatDateOrRelative(book->firstReadEpoch));
      b.rowLR(tr(STR_READING_STATS_LAST_READ), formatDateOrRelative(book->lastReadEpoch));
      if (book->finishedCount > 0) {
        // Pretty-print as just the date for a single finish, or "Nx — date"
        // for re-reads so the count and recency are both visible.
        std::string val = formatDateOrRelative(book->lastFinishedEpoch);
        if (book->finishedCount > 1) {
          char buf[16];
          snprintf(buf, sizeof(buf), "%ux — ", book->finishedCount);
          val = std::string(buf) + val;
        }
        b.rowLR(tr(STR_READING_STATS_FINISHED), val);
      }
    });

    // ---- Per-book sparkline (only when clock-anchored data exists, and it fits above the body's
    // foot: in landscape the cards above already take the height) ----
    constexpr int kSparkHeight = 32;
    const uint16_t today = currentLocalDayIndex();
    const bool sparkFits = layout.cursorY() + layout.cardHeight(true, kSparkHeight + 2) <= bodyBottom;
    if (today != 0 && !book->days.empty() && sparkFits) {
      layout.card(tr(STR_READING_STATS_LAST_30D), [&](CardLayout::Body& b) {
        constexpr int kSparkDays = 30;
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
          const uint32_t s = secondsForDayIn(book->days, d);
          if (s > maxSeconds) maxSeconds = s;
        }

        renderer.drawLine(sparkOriginX, sparkOriginY + kSparkHeight, sparkOriginX + totalSpan,
                          sparkOriginY + kSparkHeight, true);
        for (int i = 0; i < kSparkDays; ++i) {
          const uint16_t d = (today > static_cast<uint16_t>(kSparkDays - 1 - i))
                                 ? static_cast<uint16_t>(today - (kSparkDays - 1 - i))
                                 : 0;
          const uint32_t s = secondsForDayIn(book->days, d);
          const int barX = sparkOriginX + i * (barWidth + kBarGap);
          const int h = s == 0 ? 1 : std::max<int>(2, (s * kSparkHeight) / maxSeconds);
          renderer.fillRect(barX, sparkOriginY + kSparkHeight - h, barWidth, h, true);
        }
        b.advance(kSparkHeight + 2);
      });
    }
  }

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), canRemove() ? tr(STR_REMOVE) : "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  renderer.displayBuffer();
}
