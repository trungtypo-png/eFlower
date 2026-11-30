#include "tts/OfflineVttsRunner.h"

#if FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO

#include <FreeInkDisplay.h>
#include <HalStorage.h>
#include <I18n.h>
#include <I18nKeys.h>
#include <Logging.h>
#include <esp_heap_caps.h>
#include <vtts.h>
#include <vtts_lex.h>
#include <vtts_par.h>
#include <vtts_runtime.h>
#include <vtts_text.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr const char* kLexiconPath = "/voices/lex_en.bin";
constexpr size_t kLoadIoBytes = 4096;
constexpr size_t kRingSamples = 96000;  // 6 seconds @ 16 kHz mono (192 KB PSRAM)
constexpr size_t kFastScratchBytes = 40 * 1024;
constexpr size_t kMinInternalFree = 48 * 1024;
constexpr uint32_t kSynthStackBytes = 20 * 1024;
constexpr int kChunkFrames = 128;
constexpr int kFirstChunkFrames = 12;

uint8_t* allocPsramAligned(const size_t bytes) {
  return static_cast<uint8_t*>(heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

uint8_t* allocInternalAligned(const size_t bytes) {
  return static_cast<uint8_t*>(heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

bool loadSdFileToPsram(const char* path, uint8_t*& outBuf, size_t& outBytes) {
  HalFile file = Storage.open(path);
  if (!file || file.isDirectory()) return false;
  const size_t sz = static_cast<size_t>(file.fileSize());
  if (sz == 0) return false;
  uint8_t* buf = allocPsramAligned(sz);
  if (!buf) return false;
  uint8_t* io = allocInternalAligned(kLoadIoBytes);
  if (!io) {
    heap_caps_free(buf);
    return false;
  }
  size_t done = 0;
  bool ok = true;
  while (done < sz) {
    const size_t want = std::min(kLoadIoBytes, sz - done);
    const int n = file.read(io, want);
    if (n <= 0) {
      ok = false;
      break;
    }
    memcpy(buf + done, io, static_cast<size_t>(n));
    done += static_cast<size_t>(n);
  }
  heap_caps_free(io);
  if (!ok) {
    heap_caps_free(buf);
    return false;
  }
  outBuf = buf;
  outBytes = sz;
  return true;
}

bool isSentenceEndChar(const char c) {
  return c == '.' || c == '!' || c == '?' || c == ';' || c == '\n';
}

bool isUtf8Ellipsis(const std::string& s, const size_t i) {
  return i + 2 < s.size() && static_cast<uint8_t>(s[i]) == 0xE2 && static_cast<uint8_t>(s[i + 1]) == 0x80 &&
         static_cast<uint8_t>(s[i + 2]) == 0xA6;
}
}  // namespace

struct OfflineVttsRunner::EngineState {
  vtts_model model{};
  vtts_lex lex{};
  vtts_text_opts options{};
  vtts_text_ws workspace{};
};

OfflineVttsRunner::~OfflineVttsRunner() {
  if (synthTask_ || eng_) {
    stopRequested_ = true;
    for (int i = 0; i < 300 && synthAlive_.load(); ++i) vTaskDelay(pdMS_TO_TICKS(10));
    releaseResources();
  }
}

std::vector<OfflineVttsRunner::SentenceChunk> OfflineVttsRunner::buildSentenceChunks(
    const std::string& text, const std::vector<size_t>& pageEndBytes, const int startPage,
    const int spineFallbackPage) {
  std::vector<SentenceChunk> out;
  if (text.empty()) return out;

  size_t pos = 0;
  if (startPage > 0 && static_cast<size_t>(startPage - 1) < pageEndBytes.size()) {
    pos = pageEndBytes[startPage - 1];
    if (pos < text.size() && text[pos] == ' ') ++pos;
  }

  auto pageForByte = [&](const size_t b) -> int {
    for (size_t p = 0; p < pageEndBytes.size(); ++p) {
      if (pageEndBytes[p] > b) return static_cast<int>(p);
    }
    return pageEndBytes.empty() ? spineFallbackPage : static_cast<int>(pageEndBytes.size() - 1);
  };

  constexpr size_t kMinChunk = 70;
  constexpr size_t kMaxChunk = 240;

  while (pos < text.size()) {
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n')) {
      ++pos;
    }
    if (pos >= text.size()) break;

    const size_t limit = std::min(text.size(), pos + kMaxChunk);
    size_t split = limit;
    size_t lastSpace = 0;
    for (size_t i = pos; i < limit; ++i) {
      const char c = text[i];
      if (c == ' ' || c == '\t') lastSpace = i;
      if (isSentenceEndChar(c) && (i - pos >= kMinChunk || c == '\n')) {
        split = i + 1;
        break;
      }
      if (isUtf8Ellipsis(text, i) && i - pos >= kMinChunk) {
        split = i + 3;
        break;
      }
    }
    if (split == limit && limit < text.size()) {
      if (lastSpace > pos) {
        split = lastSpace;
      } else {
        while (split > pos && (static_cast<uint8_t>(text[split]) & 0xC0) == 0x80) --split;
      }
    }
    if (split <= pos) split = std::min(text.size(), pos + 1);

    size_t endTrim = split;
    while (endTrim > pos &&
           (text[endTrim - 1] == ' ' || text[endTrim - 1] == '\t' || text[endTrim - 1] == '\r' ||
            text[endTrim - 1] == '\n')) {
      --endTrim;
    }
    if (endTrim > pos) {
      out.push_back({pos, endTrim, pageForByte(pos)});
    }
    pos = split;
  }
  return out;
}

bool OfflineVttsRunner::loadModelAndInit(const OfflineVttsVoiceInfo& voice, std::string& errOut) {
  releaseResources();

  if (!Storage.exists(voice.filePath)) {
    errOut = tr(STR_TTS_ERR_VOICE_MISSING);
    return false;
  }
  if (voice.needsLex && !Storage.exists(kLexiconPath)) {
    errOut = tr(STR_TTS_ERR_LEX_MISSING);
    return false;
  }

  eng_ = reinterpret_cast<EngineState*>(allocPsramAligned(sizeof(EngineState)));
  ringBuf_ = reinterpret_cast<int16_t*>(allocPsramAligned(kRingSamples * sizeof(int16_t)));
  if (!eng_ || !ringBuf_) {
    errOut = tr(STR_TTS_ERR_UNEXPECTED);
    releaseResources();
    return false;
  }
  memset(eng_, 0, sizeof(EngineState));

  if (!loadSdFileToPsram(voice.filePath, modelBuf_, modelBytes_)) {
    errOut = tr(STR_TTS_ERR_VOICE_MISSING);
    releaseResources();
    return false;
  }

  if (voice.needsLex) {
    if (!loadSdFileToPsram(kLexiconPath, lexBuf_, lexBytes_) ||
        vtts_lex_init(&eng_->lex, lexBuf_, lexBytes_) != 0) {
      errOut = tr(STR_TTS_ERR_LEX_MISSING);
      releaseResources();
      return false;
    }
  }

  runtimeBytes_ = vtts_runtime_bytes();
  if (runtimeBytes_ == 0 || (runtimeBuf_ = allocPsramAligned(runtimeBytes_)) == nullptr ||
      vtts_runtime_bind(runtimeBuf_, runtimeBytes_) != 0) {
    errOut = tr(STR_TTS_ERR_UNEXPECTED);
    releaseResources();
    return false;
  }

  if (vtts_init(&eng_->model, modelBuf_, modelBytes_) != 0 || eng_->model.sample_rate <= 0) {
    errOut = tr(STR_TTS_ERR_FORMAT);
    releaseResources();
    return false;
  }

  vtts_lang lang = VTTS_LANG_VI;
  if (vtts_text_lang_for(vtts_token_set(&eng_->model), voice.mode, &lang) != 0) {
    errOut = tr(STR_TTS_ERR_FORMAT);
    releaseResources();
    return false;
  }
  eng_->options.lang = lang;
  eng_->options.lex = voice.needsLex ? &eng_->lex : nullptr;

  arenaBytes_ = vtts_stream_arena_bytes(&eng_->model, VTTS_TEXT_MAX_IDS, kChunkFrames);
  if (arenaBytes_ == 0 || (arenaBuf_ = allocPsramAligned(arenaBytes_)) == nullptr) {
    errOut = tr(STR_TTS_ERR_UNEXPECTED);
    releaseResources();
    return false;
  }

  if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >= kFastScratchBytes + kMinInternalFree) {
    fastScratch_ = allocInternalAligned(kFastScratchBytes);
    if (fastScratch_) vtts_set_fast_scratch(fastScratch_, kFastScratchBytes);
  }

  parInitialized_ = (vtts_par_init() == 0);
  vtts_par_enable(parInitialized_ ? 1 : 0);
  freeink::setPanelBusyCallback([](bool busy) { vtts_par_set_paused(busy ? 1 : 0); });

  gainLinear_ = powf(10.0f, voice.gainDb / 20.0f);
  lengthScale_ = voice.calibration;
  resampleStep_ = static_cast<double>(eng_->model.sample_rate) / 16000.0;
  resamplePos_ = 0.0;
  prevSample_ = 0.0f;
  havePrevSample_ = false;
  ringHead_ = 0;
  ringTail_ = 0;
  ringCount_ = 0;
  producedSamples_ = 0;
  consumedSamples_ = 0;
  markers_.clear();
  {
    std::lock_guard<std::mutex> lk(hlMutex_);
    activeHl_ = {};
  }

  LOG_INF("VTTS", "Loaded %s (%u B), sr=%d, arena=%u B, par=%d, fast=%d", voice.id,
          static_cast<unsigned>(modelBytes_), eng_->model.sample_rate, static_cast<unsigned>(arenaBytes_),
          parInitialized_ ? 1 : 0, fastScratch_ ? 1 : 0);
  return true;
}

void OfflineVttsRunner::releaseResources() {
  vtts_set_fast_scratch(nullptr, 0);
  if (parInitialized_) {
    vtts_par_deinit();
    parInitialized_ = false;
  }
  vtts_runtime_bind(nullptr, 0);
  if (fastScratch_) {
    heap_caps_free(fastScratch_);
    fastScratch_ = nullptr;
  }
  if (arenaBuf_) {
    heap_caps_free(arenaBuf_);
    arenaBuf_ = nullptr;
  }
  arenaBytes_ = 0;
  if (runtimeBuf_) {
    heap_caps_free(runtimeBuf_);
    runtimeBuf_ = nullptr;
  }
  runtimeBytes_ = 0;
  if (lexBuf_) {
    heap_caps_free(lexBuf_);
    lexBuf_ = nullptr;
  }
  lexBytes_ = 0;
  if (modelBuf_) {
    heap_caps_free(modelBuf_);
    modelBuf_ = nullptr;
  }
  modelBytes_ = 0;
  if (ringBuf_) {
    heap_caps_free(ringBuf_);
    ringBuf_ = nullptr;
  }
  if (eng_) {
    heap_caps_free(eng_);
    eng_ = nullptr;
  }
  chapterText_.clear();
  chapterText_.shrink_to_fit();
  sentences_.clear();
  markers_.clear();
}

bool OfflineVttsRunner::startChapter(const OfflineVttsVoiceInfo& voice, const int spine, std::string text,
                                     std::vector<size_t> pageEndBytes, const int startPage,
                                     freeink::AudioManager& audio, std::string& errOut) {
  stop(audio);
  if (!loadModelAndInit(voice, errOut)) return false;

  spine_ = spine;
  chapterText_ = std::move(text);
  sentences_ = buildSentenceChunks(chapterText_, pageEndBytes, startPage, startPage);
  if (sentences_.empty()) {
    releaseResources();
    errOut = tr(STR_TTS_NO_TEXT_CHAPTER);
    return false;
  }

  stopRequested_ = false;
  synthDone_ = false;
  synthFailed_ = false;
  chapterFinished_ = false;
  active_ = true;
  synthAlive_ = true;

  // ESP32-S31: synthesis task MUST run on Core 0 so vtts_par_freertos worker stays on Core 1 (PIE SIMD).
  // Stack is in PSRAM, so synthLoop() never touches SD/Flash/NVS.
  if (xTaskCreatePinnedToCoreWithCaps(synthTaskEntry, "vtts_syn", kSynthStackBytes, this, 4, &synthTask_, 0,
                                      MALLOC_CAP_SPIRAM) != pdPASS) {
    synthAlive_ = false;
    active_ = false;
    releaseResources();
    errOut = tr(STR_TTS_ERR_UNEXPECTED);
    return false;
  }

  if (!startAudioStream(audio)) {
    stop(audio);
    errOut = tr(STR_TTS_OPEN_FAILED);
    return false;
  }
  return true;
}

bool OfflineVttsRunner::startSample(const OfflineVttsVoiceInfo& voice, const char* text, freeink::AudioManager& audio,
                                    std::string& errOut) {
  std::vector<size_t> ends{text ? strlen(text) : 0};
  return startChapter(voice, -1, text ? std::string(text) : std::string(), std::move(ends), 0, audio, errOut);
}

bool OfflineVttsRunner::startAudioStream(freeink::AudioManager& audio) {
  return audio.playPcmStream(
      [this](uint8_t* dst, const size_t len) -> int { return popAudioBytes(dst, len); }, 16000, 1);
}

void OfflineVttsRunner::stop(freeink::AudioManager& audio) {
  stopRequested_ = true;
  active_ = false;
  audio.stop();
  for (int i = 0; i < 300 && synthAlive_.load(); ++i) {
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  synthTask_ = nullptr;
  releaseResources();
}

OfflineVttsRunner::HighlightSpan OfflineVttsRunner::currentHighlight() const {
  std::lock_guard<std::mutex> lk(hlMutex_);
  return activeHl_;
}

bool OfflineVttsRunner::takeChapterFinished() { return chapterFinished_.exchange(false); }

void OfflineVttsRunner::synthTaskEntry(void* arg) { static_cast<OfflineVttsRunner*>(arg)->synthLoop(); }

void OfflineVttsRunner::synthLoop() {
  for (size_t i = 0; i < sentences_.size() && !stopRequested_.load(); ++i) {
    const auto& s = sentences_[i];
    if (s.endByte <= s.startByte) continue;
    const std::string sub = chapterText_.substr(s.startByte, s.endByte - s.startByte);
    {
      std::lock_guard<std::mutex> lk(ringMutex_);
      markers_.push_back({producedSamples_, spine_, s.page, s.startByte, s.endByte});
    }
    chunkCountInUtterance_ = 0;
    firstChunkPending_ = true;
    const int rc = vtts_text_to_ids_ex(sub.c_str(), &eng_->workspace, &eng_->options, onIdsStatic, this);
    if (rc < 0 && !stopRequested_.load()) {
      LOG_ERR("VTTS", "vtts_text_to_ids_ex failed: %d", rc);
      synthFailed_ = true;
      break;
    }
    if (!stopRequested_.load() && i + 1 < sentences_.size()) {
      pushSilence16k(16000 * 180 / 1000);
    }
  }
  synthDone_ = true;
  synthAlive_ = false;
  vTaskDelete(nullptr);
}

int OfflineVttsRunner::onIdsStatic(const int32_t* ids, const int n, void* user) {
  return static_cast<OfflineVttsRunner*>(user)->onIds(ids, n);
}

int OfflineVttsRunner::onPcmStatic(const float* pcm, const long n, void* user) {
  return static_cast<OfflineVttsRunner*>(user)->onPcm(pcm, n);
}

int OfflineVttsRunner::onIds(const int32_t* ids, const int n) {
  if (stopRequested_.load()) return 1;
  if (chunkCountInUtterance_++ > 0) {
    if (!pushSilence16k(16000 * VTTS_CHUNK_GAP_MS / 1000)) return 1;
  }
  const int first = firstChunkPending_ ? kFirstChunkFrames : kChunkFrames;
  firstChunkPending_ = false;
  const long res = vtts_synthesize_stream_ex(&eng_->model, ids, n, lengthScale_, first, kChunkFrames, onPcmStatic, this,
                                             arenaBuf_, arenaBytes_);
  if (res < 0 && !stopRequested_.load()) {
    LOG_ERR("VTTS", "vtts_synthesize_stream_ex failed: %ld", res);
    return 1;
  }
  return stopRequested_.load() ? 1 : 0;
}

int OfflineVttsRunner::onPcm(const float* pcm, const long n) {
  if (stopRequested_.load()) return 1;
  if (!pushResampledPcm(pcm, n)) return 1;
  vTaskDelay(1);
  return stopRequested_.load() ? 1 : 0;
}

bool OfflineVttsRunner::pushResampledPcm(const float* pcm, const long n) {
  if (n <= 0 || !pcm) return true;
  int16_t outBuf[256];
  size_t outCount = 0;

  auto flushOut = [&]() -> bool {
    if (outCount == 0) return true;
    const bool ok = pushRingSamples(outBuf, outCount);
    outCount = 0;
    return ok;
  };

  auto emitFloat = [&](const float f) -> bool {
    const float scaled = f * gainLinear_ * 32767.0f;
    const int32_t v = static_cast<int32_t>(std::lroundf(scaled));
    outBuf[outCount++] = static_cast<int16_t>(std::clamp<int32_t>(v, -32768, 32767));
    if (outCount == 256) return flushOut();
    return true;
  };

  while (resamplePos_ < static_cast<double>(n)) {
    const long idx = static_cast<long>(std::floor(resamplePos_));
    const double frac = resamplePos_ - static_cast<double>(idx);
    float s0 = 0.0f;
    float s1 = 0.0f;
    if (idx < 0) {
      s0 = havePrevSample_ ? prevSample_ : pcm[0];
      s1 = pcm[0];
    } else {
      s0 = pcm[idx];
      s1 = (idx + 1 < n) ? pcm[idx + 1] : pcm[idx];
    }
    const float interp = s0 + static_cast<float>(frac) * (s1 - s0);
    if (!emitFloat(interp)) return false;
    resamplePos_ += resampleStep_;
  }
  resamplePos_ -= static_cast<double>(n);
  prevSample_ = pcm[n - 1];
  havePrevSample_ = true;
  return flushOut();
}

bool OfflineVttsRunner::pushSilence16k(size_t samples) {
  int16_t zeros[256] = {};
  while (samples > 0 && !stopRequested_.load()) {
    const size_t n = std::min<size_t>(samples, 256);
    if (!pushRingSamples(zeros, n)) return false;
    samples -= n;
  }
  return !stopRequested_.load();
}

bool OfflineVttsRunner::pushRingSamples(const int16_t* samples, size_t count) {
  size_t offset = 0;
  while (offset < count && !stopRequested_.load()) {
    size_t pushed = 0;
    {
      std::lock_guard<std::mutex> lk(ringMutex_);
      const size_t freeSpace = kRingSamples - ringCount_;
      pushed = std::min(count - offset, freeSpace);
      for (size_t i = 0; i < pushed; ++i) {
        ringBuf_[ringHead_] = samples[offset + i];
        ringHead_ = (ringHead_ + 1) % kRingSamples;
      }
      ringCount_ += pushed;
      producedSamples_ += pushed;
    }
    offset += pushed;
    if (offset < count) vTaskDelay(pdMS_TO_TICKS(15));
  }
  return !stopRequested_.load();
}

int OfflineVttsRunner::popAudioBytes(uint8_t* dst, const size_t len) {
  if (stopRequested_.load()) return 0;
  const size_t maxSamples = len / sizeof(int16_t);
  if (maxSamples == 0) return 0;

  auto* out = reinterpret_cast<int16_t*>(dst);
  for (int wait = 0; wait < 40; ++wait) {
    if (stopRequested_.load()) return 0;
    size_t popped = 0;
    uint64_t newConsumed = 0;
    bool updateHl = false;
    SentenceMarker matched{};
    bool done = false;
    {
      std::lock_guard<std::mutex> lk(ringMutex_);
      popped = std::min(maxSamples, ringCount_);
      for (size_t i = 0; i < popped; ++i) {
        out[i] = ringBuf_[ringTail_];
        ringTail_ = (ringTail_ + 1) % kRingSamples;
      }
      ringCount_ -= popped;
      consumedSamples_ += popped;
      newConsumed = consumedSamples_;
      while (!markers_.empty() && markers_.front().sampleOffset <= newConsumed) {
        matched = markers_.front();
        markers_.pop_front();
        updateHl = true;
      }
      done = synthDone_.load() && ringCount_ == 0;
    }
    if (updateHl) {
      std::lock_guard<std::mutex> hk(hlMutex_);
      activeHl_.spine = matched.spine;
      activeHl_.page = matched.page;
      activeHl_.startByte = matched.startByte;
      activeHl_.endByte = matched.endByte;
      activeHl_.seq++;
      activeHl_.valid = (matched.spine >= 0);
    }
    if (popped > 0) return static_cast<int>(popped * sizeof(int16_t));
    if (done) {
      active_ = false;
      if (!synthFailed_.load() && spine_ >= 0) chapterFinished_ = true;
      return 0;
    }
    vTaskDelay(pdMS_TO_TICKS(15));
  }
  // Underrun guard: emit brief silence while synthTask catches up instead of terminating AudioManager.
  const size_t pad = std::min<size_t>(maxSamples, 128);
  memset(out, 0, pad * sizeof(int16_t));
  return static_cast<int>(pad * sizeof(int16_t));
}

#endif  // FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO
