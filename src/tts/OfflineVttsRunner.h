#pragma once

#include <AudioManager.h>
#include <BoardConfig.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "tts/TtsVoices.h"

#if FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO

class OfflineVttsRunner {
 public:
  struct HighlightSpan {
    int spine = -1;
    int page = -1;
    size_t startByte = 0;
    size_t endByte = 0;
    uint32_t seq = 0;
    bool valid = false;
  };

  OfflineVttsRunner() = default;
  ~OfflineVttsRunner();

  OfflineVttsRunner(const OfflineVttsRunner&) = delete;
  OfflineVttsRunner& operator=(const OfflineVttsRunner&) = delete;

  bool startChapter(const OfflineVttsVoiceInfo& voice, int spine, std::string text,
                    std::vector<size_t> pageEndBytes, int startPage, freeink::AudioManager& audio,
                    std::string& errOut);

  bool startSample(const OfflineVttsVoiceInfo& voice, const char* text, freeink::AudioManager& audio,
                   std::string& errOut);

  void stop(freeink::AudioManager& audio);

  bool isActive() const { return active_.load(); }
  bool isRunning() const { return active_.load() || synthAlive_.load(); }
  HighlightSpan currentHighlight() const;
  bool takeChapterFinished();

 private:
  struct SentenceChunk {
    size_t startByte = 0;
    size_t endByte = 0;
    int page = 0;
  };

  struct SentenceMarker {
    uint64_t sampleOffset = 0;
    int spine = -1;
    int page = 0;
    size_t startByte = 0;
    size_t endByte = 0;
  };

  bool loadModelAndInit(const OfflineVttsVoiceInfo& voice, std::string& errOut);
  void releaseResources();
  bool startAudioStream(freeink::AudioManager& audio);

  static void synthTaskEntry(void* arg);
  void synthLoop();

  static int onIdsStatic(const int32_t* ids, int n, void* user);
  static int onPcmStatic(const float* pcm, long n, void* user);
  int onIds(const int32_t* ids, int n);
  int onPcm(const float* pcm, long n);

  bool pushResampledPcm(const float* pcm, long n);
  bool pushSilence16k(size_t samples);
  bool pushRingSamples(const int16_t* samples, size_t count);
  int popAudioBytes(uint8_t* dst, size_t len);

  static std::vector<SentenceChunk> buildSentenceChunks(const std::string& text,
                                                        const std::vector<size_t>& pageEndBytes, int startPage,
                                                        int spineFallbackPage);

  struct EngineState;
  EngineState* eng_ = nullptr;

  uint8_t* modelBuf_ = nullptr;
  size_t modelBytes_ = 0;
  uint8_t* lexBuf_ = nullptr;
  size_t lexBytes_ = 0;
  uint8_t* runtimeBuf_ = nullptr;
  size_t runtimeBytes_ = 0;
  uint8_t* arenaBuf_ = nullptr;
  size_t arenaBytes_ = 0;
  uint8_t* fastScratch_ = nullptr;
  int16_t* ringBuf_ = nullptr;

  size_t ringHead_ = 0;
  size_t ringTail_ = 0;
  size_t ringCount_ = 0;
  uint64_t producedSamples_ = 0;
  uint64_t consumedSamples_ = 0;

  // Resampler state (model sample_rate -> 16000 Hz)
  double resamplePos_ = 0.0;
  double resampleStep_ = 1.0;
  float prevSample_ = 0.0f;
  bool havePrevSample_ = false;
  float gainLinear_ = 1.0f;
  float lengthScale_ = 1.0f;
  bool firstChunkPending_ = true;
  int chunkCountInUtterance_ = 0;

  int spine_ = -1;
  std::string chapterText_;
  std::vector<SentenceChunk> sentences_;
  std::deque<SentenceMarker> markers_;

  mutable std::mutex ringMutex_;
  mutable std::mutex hlMutex_;
  HighlightSpan activeHl_;

  TaskHandle_t synthTask_ = nullptr;
  std::atomic<bool> active_{false};
  std::atomic<bool> synthAlive_{false};
  std::atomic<bool> synthDone_{false};
  std::atomic<bool> synthFailed_{false};
  std::atomic<bool> stopRequested_{false};
  std::atomic<bool> chapterFinished_{false};
  bool parInitialized_ = false;
};

#endif  // FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO
