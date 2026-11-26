#pragma once

#include <AudioManager.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

class Page;

class TtsEngine {
 public:
  enum class Phase : uint8_t { Idle, ConnectingWifi, LoadingAudio, Playing, Prefetching, PrefetchDone, Error };

  struct PageJob {
    int spine = 0;
    int page = 0;
    std::string text;
    std::string cachePath;
    std::string bookId;
    int chunkIdx = 0;
  };

  struct ChunkSpan {
    std::string text;
    size_t startByte = 0;
    size_t endByte = 0;
  };

  struct ChapterInput {
    int spine = 0;
    std::string bookId;
    std::string text;
    std::vector<size_t> pageEndBytes;
    int startPage = 0;
  };

  struct AlignmentEntry {
    size_t startByte = 0;
    size_t endByte = 0;
    uint32_t msStart = 0;
    size_t dataOffset = 0;
  };

  TtsEngine(const TtsEngine&) = delete;
  TtsEngine& operator=(const TtsEngine&) = delete;

  static TtsEngine& getInstance();

  freeink::AudioManager& audio() { return audio_; }

  static std::string extractPageText(const Page& page);
  static std::string hashStringHex(const std::string& input);
  static std::string deviceId();
  static std::string cachePathFor(const std::string& bookHash, int spine, int page);
  static std::string cachePathForChunk(const std::string& bookHash, int spine, int page, int chunk,
                                       const std::string& chunkText = "");
  static std::string cachePathForChapterChunk(const std::string& bookHash, int spine, int chunkIdx,
                                              const std::string& chunkText);
  static std::string cachePathForWholeChapterWav(const std::string& bookHash, int spine);
  static std::string cachePathForWholeChapterMap(const std::string& bookHash, int spine);
  static std::vector<std::string> splitTextChunks(const std::string& text, size_t maxChars = 220);
  static std::vector<ChunkSpan> splitTextSpans(const std::string& text, size_t maxChars = 220);

  // Ensures BH1098G is in the configured mode (Speaker Mode 1 or BT TX Mode 2) and reconnects
  // the saved Bluetooth headphone if needed.
  bool ensureAudioRoute();
  bool playTestBeep(int hz = 880, int ms = 400);
  bool playChapterEndChime();

  // Starts playback for jobs[0] (immediately if cached, else as soon as downloaded) and
  // prefetches any missing pages in `jobs` in one Wi-Fi burst, then turns Wi-Fi OFF.
  bool startPlayback(const std::string& bookHash, int currentSpine, std::vector<PageJob> jobs);

  // Chapter-level font-independent playback: chunks the whole chapter text, pre-buffers
  // initial chunks when uncached, and tracks byte offsets to emit page-turn targets asynchronously.
  bool startChapterPlayback(const std::string& bookHash, ChapterInput currentChapter,
                            std::vector<ChapterInput> upcomingChapters = {});

  // Advances playback seamlessly to currentPage without tearing down an active prefetch
  // burst that already has it queued; falls back to startPlayback() otherwise.
  bool advanceToPage(const std::string& bookHash, int currentSpine, int currentPage,
                     const std::string& currentPageText, std::vector<PageJob> fallbackJobs);

  // Downloads missing pages in `jobs` to SD cache without starting playback.
  bool prefetchOffline(const std::string& bookHash, int currentSpine, std::vector<PageJob> jobs);
  bool prefetchChaptersOffline(const std::string& bookHash, int currentSpine,
                               std::vector<ChapterInput> chapters);
  bool appendChapterToPlaylist(const std::string& bookHash, const ChapterInput& chapter);

  // Downloads & speaks a short test sentence using current settings.
  bool speakTestText(const std::string& text);

  void tick();
  bool takePageFinished();
  bool takeNavigationTarget(int& outSpine, int& outPage);
  bool takeChapterCrossed(int& outNewSpine);
  bool hasMoreInPlaylist() const;
  bool takeRefillCursor(int& outSpine, size_t& outNextChunkIdx);
  bool refillFromChapter(const std::string& bookHash, ChapterInput chapter, size_t startChunkIdx);
  void deferRefillRetry(uint32_t delayMs = 3000);
  void markPlaylistEof();
  bool takePreCookChapterSpine(int& outSpine);
  void deferPreCookRetry(uint32_t delayMs = 3000);
  bool preCookChapterOnServer(const std::string& bookHash, ChapterInput chapter);

  void stop();
  void setVolume(uint8_t vol);

  bool isActive() const { return active_.load(); }
  bool isPlaying() const { return audio_.isPlaying(); }
  bool isPrefetching() const { return prefetching_.load(); }
  Phase phase() const { return phase_.load(); }
  uint32_t statusSeq() const { return statusSeq_.load(); }
  uint32_t prefetchDoneSeq() const { return prefetchDoneSeq_.load(); }
  std::string statusText() const;
  std::string prefetchDoneText() const;
  bool isCacheValid(const std::string& path) const;
  bool isPageCached(const std::string& bookHash, int spine, int page, const std::string& pageText) const;

  size_t clearCache();
  uint64_t cacheUsageBytes() const;

 private:
  TtsEngine() = default;

  void setStatus(Phase p, const std::string& text);
  bool startAudioFile(const std::string& path);
  bool startAudioFileAtOffset(const std::string& path, size_t dataOffset, uint32_t startMs);
  void installGaplessCallback();
  bool parseAlignmentMapFile(const std::string& path, std::vector<AlignmentEntry>& out) const;
  bool launchPrefetch(std::vector<PageJob> jobs, std::string firstPlayPath);
  void stopPrefetchTask();
  static void prefetchTaskEntry(void* arg);
  void runPrefetchTask(std::vector<PageJob> jobs);

  static void pruneRollingChapters(const std::string& bookHash, int currentSpine);
  static void enforceMaxStorage(const std::string& activeBookHash, int activeSpine);
  static bool removeDirRecursive(const std::string& path);
  static uint64_t dirSizeBytes(const std::string& path);

  freeink::AudioManager audio_;
  mutable std::mutex mutex_;
  TaskHandle_t prefetchTask_ = nullptr;

  std::atomic<bool> active_{false};
  std::atomic<bool> prefetching_{false};
  std::atomic<bool> stopRequested_{false};
  std::atomic<bool> pageFinished_{false};
  std::atomic<bool> waitingForFirstPage_{false};
  std::atomic<bool> firstPageReady_{false};
  std::atomic<Phase> phase_{Phase::Idle};
  std::atomic<uint32_t> statusSeq_{0};
  std::atomic<uint32_t> prefetchDoneSeq_{0};
  bool wasPlaying_ = false;

  std::string activeFirstPath_;
  std::vector<std::string> activePageChunks_;
  size_t activeChunkIdx_ = 0;
  std::string activeBookHash_;
  int activeSpine_ = 0;
  struct PlaylistItem {
    int spine = 0;
    int page = 0;
    int chunkIdx = 0;
    std::string cachePath;
  };
  std::vector<PlaylistItem> playlist_;
  size_t playlistIdx_ = 0;
  int tailSpine_ = -1;
  size_t tailNextChunkIdx_ = 0;
  bool refillRequested_ = false;
  bool playlistEof_ = false;
  unsigned long nextRefillRetryMs_ = 0;

  // v2 Server-side whole-chapter playback & next-chapter pre-cook state
  bool wholeChapterMode_ = false;
  std::atomic<bool> wholeChapterReady_{false};
  int wholeChapterSpine_ = -1;
  std::string wholeChapterWavPath_;
  size_t wholeChapterStartOffset_ = 0;
  uint32_t wholeChapterStartMs_ = 0;
  uint32_t wholeChapterDurationMs_ = 0;
  std::vector<AlignmentEntry> chapterAlignment_;
  std::vector<size_t> chapterPageEndBytes_;
  int preCookSpinePending_ = -1;
  unsigned long nextPreCookRetryMs_ = 0;
  std::string nextChapterKey_;
  int nextChapterSpine_ = -1;
  std::string nextChapterWavPath_;
  std::string nextChapterMapPath_;
  uint32_t nextChapterDurationMs_ = 0;
  std::vector<size_t> nextChapterPageEndBytes_;
  bool nextChapterDownloaded_ = false;
  bool nextChapterDownloadRequested_ = false;
  bool pendingWholeHandoff_ = false;
  std::string pendingWholeMapPath_;
  std::string pendingV2Text_;
  std::string pendingV2BookId_;
  int pendingV2Spine_ = -1;
  size_t pendingV2StartOffset_ = 0;
  size_t pendingV2StartChunkIdx_ = 0;
  std::string pendingV2WavPath_;
  std::string pendingV2MapPath_;
  size_t prebufferStartIdx_ = 0;
  size_t prebufferGoalCount_ = 0;
  size_t prebufferTargetIdx_ = 0;
  std::atomic<bool> waitingForPrebuffer_{false};
  std::atomic<bool> prebufferReady_{false};
  std::atomic<bool> waitingForNextChunk_{false};
  int lastNotifiedSpine_ = -1;
  int lastNotifiedPage_ = -1;
  int navTargetSpine_ = -1;
  int navTargetPage_ = -1;
  bool hasNavTarget_ = false;
  int crossedSpine_ = -1;
  bool hasChapterCrossed_ = false;
  std::vector<PageJob> expandJobsToChunks(const std::string& bookHash, const std::vector<PageJob>& pageJobs) const;
  std::vector<PageJob> buildChapterChunkJobs(const std::string& bookHash, const ChapterInput& chapter,
                                             size_t startChunkIdx = 0) const;
  std::vector<std::string> inFlightPaths_;
  std::string statusText_;
  std::string prefetchDoneText_;
};
