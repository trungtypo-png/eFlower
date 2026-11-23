#include "ReadingSessionTracker.h"

#include <Arduino.h>  // millis()
#include <HalClock.h>
#include <HalStorage.h>
#include <Logging.h>

#include <cstdio>
#include <cstdlib>

#include "ReadingStats.h"

namespace {
constexpr char kWpmCachePath[] = "/.crosspoint/wpm.txt";
constexpr uint32_t kDefaultWordsPerPage = 130;
constexpr uint32_t kMinValidWpm = 50;
constexpr uint32_t kMaxValidWpm = 800;
constexpr uint32_t kEmaAlphaPct = 25;  // alpha = 0.25

uint16_t gCachedEmaWpm = 0;
bool gCachedEmaLoaded = false;

uint16_t loadPersistedWpm() {
  if (gCachedEmaLoaded) return gCachedEmaWpm;
  gCachedEmaLoaded = true;
  if (!Storage.exists(kWpmCachePath)) return 0;
  const String s = Storage.readFile(kWpmCachePath);
  const long v = std::strtol(s.c_str(), nullptr, 10);
  if (v >= static_cast<long>(kMinValidWpm) && v <= static_cast<long>(kMaxValidWpm)) {
    gCachedEmaWpm = static_cast<uint16_t>(v);
  }
  return gCachedEmaWpm;
}

void savePersistedWpm(const uint16_t wpm) {
  gCachedEmaWpm = wpm;
  gCachedEmaLoaded = true;
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(wpm));
  Storage.writeFile(kWpmCachePath, buf);
}
}  // namespace

uint16_t ReadingSessionTracker::getCalibratedWpm() { return loadPersistedWpm(); }

ReadingSessionTracker& globalReadingSessionTracker() {
  static ReadingSessionTracker instance;
  return instance;
}

void ReadingSessionTracker::flushIdleSinceLastActivity() {
  if (!active) return;
  const uint32_t now = millis();
  const uint32_t delta = now - lastActivityMs;  // unsigned wrap is fine
  // Cap idle gaps. A user idle for an hour shouldn't get credited for it.
  const uint32_t capped = delta > MAX_IDLE_MS ? MAX_IDLE_MS : delta;
  accumulatedMs += capped;
  lastActivityMs = now;
}

void ReadingSessionTracker::begin(const std::string& docId_, const std::string& title_, const std::string& author_) {
  if (active) {
    // Don't lose data from a previous session that wasn't explicitly closed.
    end();
  }
  active = true;
  docId = docId_;
  title = title_;
  author = author_;
  walltimeStartEpoch = HalClock::isSynced() ? static_cast<int64_t>(HalClock::now()) : 0;
  lastActivityMs = millis();
  accumulatedMs = 0;
  pagesTurnedThisSession = 0;
  wpmWordsThisSession = 0;
  wpmMsThisSession = 0;
  wpmPagesThisSession = 0;
  lastKnownProgress = 0;
  carriedSeconds = 0;
  carriedPages = 0;
  LOG_DBG("RST", "Session begin doc=%s sync=%d", docId.c_str(), HalClock::isSynced() ? 1 : 0);
}

void ReadingSessionTracker::onPageTurn(const uint16_t pageWords) {
  if (!active) return;
  const uint32_t dwellMs = millis() - lastActivityMs;
  flushIdleSinceLastActivity();
  // Step 1 (Time Filtering & Clamping): ignore rapid skimming (< 4 s) and idle/AFK gaps (> MAX_IDLE_MS).
  if (dwellMs >= 4000) {
    pagesTurnedThisSession += 1;
    if (dwellMs <= MAX_IDLE_MS) {
      const uint32_t words = pageWords > 0 ? pageWords : kDefaultWordsPerPage;
      const uint64_t pageWpm = (static_cast<uint64_t>(words) * 60000ULL) / dwellMs;
      if (pageWpm >= kMinValidWpm && pageWpm <= kMaxValidWpm) {
        wpmWordsThisSession += words;
        wpmMsThisSession += dwellMs;
        wpmPagesThisSession += 1;
      }
    }
  }
  cutAtMidnight();
}

// The store files a session under the day it began. The first page turn of a new day ends the session there and starts
// another, so each day keeps what was read on it, and a streak the day it was read on. One write, once a night. Idea
// from CrossInk e7760b58 (Julia Nguyen), which keeps dated arrays for this; a session is already a dated record here.
void ReadingSessionTracker::cutAtMidnight() {
  if (walltimeStartEpoch == 0 || !HalClock::isSynced()) return;
  const auto now = static_cast<time_t>(HalClock::now());
  if (localDayIndexFromEpoch(now) <= localDayIndexFromEpoch(static_cast<time_t>(walltimeStartEpoch))) return;

  const std::string book = docId;
  const std::string bookTitle = title;
  const std::string bookAuthor = author;
  const uint8_t progress = lastKnownProgress;
  const uint32_t seconds = getLiveSeconds();
  const uint32_t pages = getLivePages();
  end();
  begin(book, bookTitle, bookAuthor);
  lastKnownProgress = progress;
  carriedSeconds = seconds;
  carriedPages = pages;
}

void ReadingSessionTracker::updateProgress(uint8_t progress) {
  if (!active) return;
  lastKnownProgress = progress;
}

void ReadingSessionTracker::markFinished() {
  if (!active) return;
  const int64_t walltime = HalClock::isSynced() ? static_cast<int64_t>(HalClock::now()) : 0;
  const auto result = READING_STATS.markFinished(docId, title, author, static_cast<time_t>(walltime));
  if (result != ReadingStatsStore::WriteResult::Done) {
    LOG_ERR("RST", "markFinished not recorded (%u) doc=%s wall=%lld", static_cast<unsigned>(result), docId.c_str(),
            (long long)walltime);
  }
  LOG_DBG("RST", "Marked finished doc=%s wall=%lld", docId.c_str(), (long long)walltime);
}

void ReadingSessionTracker::end() {
  if (!active) return;
  // Final idle flush so we credit the time between the last page turn and now,
  // capped at MAX_IDLE_MS just like all the other gaps.
  flushIdleSinceLastActivity();

  const uint32_t seconds = static_cast<uint32_t>(accumulatedMs / 1000);
  // Prefer the walltime captured at begin(); if HalClock has only just become
  // synced, fall back to "now" as the lastReadEpoch.
  int64_t walltime = walltimeStartEpoch;
  if (walltime == 0 && HalClock::isSynced()) {
    walltime = static_cast<int64_t>(HalClock::now());
  }

  LOG_DBG("RST", "Session end doc=%s secs=%u pages=%u prog=%u wall=%lld", docId.c_str(), seconds,
          pagesTurnedThisSession, lastKnownProgress, (long long)walltime);

  if (!docId.empty()) {
    // One book and the global figures, written in place copy-on-write: ~10 KB of heap whatever the history holds.
    const auto result = READING_STATS.recordSession(docId, title, author, seconds, pagesTurnedThisSession,
                                                    lastKnownProgress, static_cast<time_t>(walltime));
    if (result != ReadingStatsStore::WriteResult::Done) {
      LOG_ERR("RST", "Session not recorded (%u) doc=%s secs=%u pages=%u wall=%lld", static_cast<unsigned>(result),
              docId.c_str(), seconds, pagesTurnedThisSession, (long long)walltime);
    }
  }

  // Step 4 (EMA Moving Average across sessions, alpha = 0.25):
  // Require at least 2 valid reading pages and >= 15 s of clean reading time.
  if (wpmPagesThisSession >= 2 && wpmMsThisSession >= 15000ULL && wpmWordsThisSession > 0) {
    const uint32_t sessionWpm = static_cast<uint32_t>((wpmWordsThisSession * 60000ULL) / wpmMsThisSession);
    if (sessionWpm >= kMinValidWpm && sessionWpm <= kMaxValidWpm) {
      const uint16_t prevWpm = loadPersistedWpm();
      const uint16_t nextWpm =
          prevWpm > 0
              ? static_cast<uint16_t>((sessionWpm * kEmaAlphaPct + prevWpm * (100u - kEmaAlphaPct) + 50u) / 100u)
              : static_cast<uint16_t>(sessionWpm);
      savePersistedWpm(nextWpm);
      LOG_DBG("RST", "EMA WPM updated: session=%u prev=%u -> %u", sessionWpm, prevWpm, nextWpm);
    }
  }

  active = false;
  docId.clear();
  title.clear();
  author.clear();
  walltimeStartEpoch = 0;
  lastActivityMs = 0;
  accumulatedMs = 0;
  pagesTurnedThisSession = 0;
  wpmWordsThisSession = 0;
  wpmMsThisSession = 0;
  wpmPagesThisSession = 0;
  lastKnownProgress = 0;
}

uint32_t ReadingSessionTracker::getLiveSeconds() const {
  if (!active) return 0;
  // Best-effort live readout — does not mutate state, so it does not include
  // the in-flight idle gap. Good enough for "you've been reading for X".
  return carriedSeconds + static_cast<uint32_t>(accumulatedMs / 1000);
}
