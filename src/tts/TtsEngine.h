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
  static std::vector<std::string> splitTextChunks(const std::string& text, size_t maxChars = 220);

  // Ensures BH1098G is in the configured mode (Speaker Mode 1 or BT TX Mode 2) and reconnects
  // the saved Bluetooth headphone if needed.
  bool ensureAudioRoute();
  bool playTestBeep(int hz = 880, int ms = 400);
  bool playChapterEndChime();

  // Starts playback for jobs[0] (immediately if cached, else as soon as downloaded) and
  // prefetches any missing pages in `jobs` in one Wi-Fi burst, then turns Wi-Fi OFF.
  bool startPlayback(const std::string& bookHash, int currentSpine, std::vector<PageJob> jobs);

  // Advances playback seamlessly to currentPage without tearing down an active prefetch
  // burst that already has it queued; falls back to startPlayback() otherwise.
  bool advanceToPage(const std::string& bookHash, int currentSpine, int currentPage,
                     const std::string& currentPageText, std::vector<PageJob> fallbackJobs);

  // Downloads missing pages in `jobs` to SD cache without starting playback.
  bool prefetchOffline(const std::string& bookHash, int currentSpine, std::vector<PageJob> jobs);

  // Downloads & speaks a short test sentence using current settings.
  bool speakTestText(const std::string& text);

  void tick();
  bool takePageFinished();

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
  std::vector<PageJob> expandJobsToChunks(const std::string& bookHash, const std::vector<PageJob>& pageJobs) const;
  std::vector<std::string> inFlightPaths_;
  std::string statusText_;
  std::string prefetchDoneText_;
};
