#include "TtsEngine.h"

#include <ArduinoJson.h>
#include <BoardConfig.h>
#include <Epub/Page.h>
#include <Epub/blocks/TextBlock.h>
#include <HalClock.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <I18n.h>
#include <I18nKeys.h>
#include <Logging.h>
#include <SecureHttpClient.h>
#include <WiFi.h>
#include <esp_heap_caps.h>

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <MetalioAudio.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

#include "TtsSettingsStore.h"
#include "TtsVoices.h"
#include "WifiCredentialStore.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO
#include "tts/OfflineVttsRunner.h"
#endif

namespace {
constexpr char kTtsCacheRoot[] = "/.crosspoint/tts_cache";

uint32_t fnv1a32(const std::string& s) {
  uint32_t h = 2166136261u;
  for (const unsigned char c : s) {
    h ^= c;
    h *= 16777619u;
  }
  return h;
}

std::string formatHex32(const uint32_t v) {
  char buf[9];
  snprintf(buf, sizeof(buf), "%08lx", static_cast<unsigned long>(v));
  return std::string(buf);
}

void ensureCacheDirs(const std::string& filePath) {
  size_t pos = 1;
  while ((pos = filePath.find('/', pos)) != std::string::npos) {
    Storage.mkdir(filePath.substr(0, pos).c_str());
    ++pos;
  }
}

uint32_t readLe32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

bool isValidWavFile(const std::string& path) {
  HalFile f = Storage.open(path.c_str());
  if (!f || f.isDirectory()) return false;
  const size_t fileSize = f.fileSize();
  if (fileSize <= 44) return false;
  uint8_t hdr[12] = {};
  if (f.read(hdr, 12) != 12) return false;
  if (memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) return false;

  size_t pos = 12;
  bool haveFmt = false;
  for (int i = 0; i < 16 && pos + 8 <= fileSize; ++i) {
    if (!f.seek(pos)) return false;
    uint8_t chunk[8] = {};
    if (f.read(chunk, 8) != 8) return false;
    const uint32_t sz = readLe32(chunk + 4);
    pos += 8;
    if (memcmp(chunk, "fmt ", 4) == 0) {
      if (sz < 16 || pos + 16 > fileSize) return false;
      haveFmt = true;
    } else if (memcmp(chunk, "data", 4) == 0) {
      return haveFmt && sz > 0 && fileSize >= pos + 4;
    }
    const size_t step = static_cast<size_t>(sz) + (sz & 1u);
    if (pos + step < pos || pos + step > fileSize) break;
    pos += step;
  }
  return false;
}

int parseChapterNumber(const char* name) {
  if (strncmp(name, "ch_", 3) != 0) return -1;
  int val = 0;
  const char* p = name + 3;
  if (*p == '\0') return -1;
  while (*p) {
    if (*p < '0' || *p > '9') return -1;
    val = val * 10 + (*p - '0');
    ++p;
  }
  return val;
}
}  // namespace

TtsEngine& TtsEngine::getInstance() {
  static TtsEngine instance;
  return instance;
}

std::string TtsEngine::hashStringHex(const std::string& input) {
  uint64_t h = 14695981039346656037ULL;
  for (const unsigned char c : input) {
    h ^= c;
    h *= 1099511628211ULL;
  }
  char buf[17];
  snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
  return std::string(buf);
}

std::string TtsEngine::deviceId() {
  uint8_t mac[6] = {};
  WiFi.macAddress(mac);
  char buf[16];
  snprintf(buf, sizeof(buf), "MT-%02X%02X%02X", mac[3], mac[4], mac[5]);
  return std::string(buf);
}

std::string TtsEngine::cachePathFor(const std::string& bookHash, const int spine, const int page) {
  return cachePathForChunk(bookHash, spine, page, 0);
}

std::string TtsEngine::cachePathForChunk(const std::string& bookHash, const int spine, const int page, const int chunk,
                                         const std::string& chunkText) {
  TTS_SETTINGS.ensureLoaded();
  const std::string cfgSig = TTS_SETTINGS.getVoice() + "|1.00|e" +
                             std::to_string(TTS_SETTINGS.getEmotionLevel()) + "|s" + TTS_SETTINGS.getSceneToneString() +
                             "|v" + TTS_SETTINGS.getVoiceVarianceString() + "|v2|" + chunkText;
  const std::string cfgHex = formatHex32(fnv1a32(cfgSig));
  char buf[160];
  snprintf(buf, sizeof(buf), "%s/%s/ch_%d/p%d_c%d_%s.wav", kTtsCacheRoot, bookHash.c_str(), spine, page,
           chunk < 0 ? 0 : chunk, cfgHex.c_str());
  return std::string(buf);
}

std::string TtsEngine::cachePathForChapterChunk(const std::string& bookHash, const int spine, const int chunkIdx,
                                                const std::string& chunkText) {
  TTS_SETTINGS.ensureLoaded();
  const std::string cfgSig = TTS_SETTINGS.getVoice() + "|1.00|e" +
                             std::to_string(TTS_SETTINGS.getEmotionLevel()) + "|s" + TTS_SETTINGS.getSceneToneString() +
                             "|v" + TTS_SETTINGS.getVoiceVarianceString() + "|v2|" + chunkText;
  const std::string h = formatHex32(fnv1a32(cfgSig));
  char buf[192];
  snprintf(buf, sizeof(buf), "%s/%s/ch_%d/c%d_%s.wav", kTtsCacheRoot, bookHash.c_str(), spine,
           chunkIdx < 0 ? 0 : chunkIdx, h.c_str());
  return std::string(buf);
}

std::string TtsEngine::cachePathForWholeChapterWav(const std::string& bookHash, const int spine) {
  TTS_SETTINGS.ensureLoaded();
  const std::string cfgSig = TTS_SETTINGS.getVoice() + "|1.00|e" +
                             std::to_string(TTS_SETTINGS.getEmotionLevel()) + "|s" + TTS_SETTINGS.getSceneToneString() +
                             "|v" + TTS_SETTINGS.getVoiceVarianceString() + "|v2_full";
  const std::string h = formatHex32(fnv1a32(cfgSig));
  char buf[192];
  snprintf(buf, sizeof(buf), "%s/%s/ch_%d/full_%s.wav", kTtsCacheRoot, bookHash.c_str(), spine, h.c_str());
  return std::string(buf);
}

std::string TtsEngine::cachePathForWholeChapterMap(const std::string& bookHash, const int spine) {
  TTS_SETTINGS.ensureLoaded();
  const std::string cfgSig = TTS_SETTINGS.getVoice() + "|1.00|e" +
                             std::to_string(TTS_SETTINGS.getEmotionLevel()) + "|s" + TTS_SETTINGS.getSceneToneString() +
                             "|v" + TTS_SETTINGS.getVoiceVarianceString() + "|v2_full";
  const std::string h = formatHex32(fnv1a32(cfgSig));
  char buf[192];
  snprintf(buf, sizeof(buf), "%s/%s/ch_%d/full_%s.map", kTtsCacheRoot, bookHash.c_str(), spine, h.c_str());
  return std::string(buf);
}

std::vector<TtsEngine::ChunkSpan> TtsEngine::splitTextSpans(const std::string& text, const size_t maxChars) {
  std::vector<ChunkSpan> out;
  if (text.empty()) return out;

  auto trimPush = [&](size_t s, size_t e) {
    while (s < e && (text[s] == ' ' || text[s] == '\t' || text[s] == '\r' || text[s] == '\n')) ++s;
    while (e > s && (text[e - 1] == ' ' || text[e - 1] == '\t' || text[e - 1] == '\r' || text[e - 1] == '\n')) --e;
    if (e > s) out.push_back(ChunkSpan{text.substr(s, e - s), s, e});
  };

  size_t totalCp = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) ++totalCp;
  }
  if (totalCp <= maxChars + 30) {
    trimPush(0, text.size());
    return out;
  }

  size_t pos = 0;
  const size_t n = text.size();
  while (pos < n) {
    while (pos < n && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n')) ++pos;
    if (pos >= n) break;

    size_t remCp = 0;
    for (size_t k = pos; k < n; ++k) {
      if ((static_cast<unsigned char>(text[k]) & 0xC0) != 0x80) ++remCp;
    }
    if (remCp <= maxChars + 30) {
      trimPush(pos, n);
      break;
    }

    size_t cp = 0;
    size_t strongBreak = 0;
    size_t softBreak = 0;
    size_t hardEnd = pos;
    size_t i = pos;
    while (i < n && cp < maxChars) {
      const unsigned char c = static_cast<unsigned char>(text[i]);
      if ((c & 0xC0) != 0x80) ++cp;
      ++i;
      while (i < n && (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) ++i;
      hardEnd = i;
      if (cp >= maxChars / 2) {
        const char prev = text[i - 1];
        const char next = (i < n) ? text[i] : ' ';
        if ((prev == '.' || prev == '!' || prev == '?' || prev == ';' || prev == ':' || prev == '\n') &&
            (next == ' ' || next == '\n' || next == '"' || next == '\'')) {
          strongBreak = (next == '"' || next == '\'') ? (i + 1) : i;
        } else if ((prev == ',' && next == ' ') || prev == ' ') {
          softBreak = i;
        }
      }
    }

    size_t splitAt = strongBreak > pos ? strongBreak : (softBreak > pos ? softBreak : hardEnd);
    if (splitAt <= pos) splitAt = hardEnd;
    trimPush(pos, splitAt);
    pos = splitAt;
  }
  return out;
}

std::vector<std::string> TtsEngine::splitTextChunks(const std::string& text, const size_t maxChars) {
  const auto spans = splitTextSpans(text, maxChars);
  std::vector<std::string> out;
  out.reserve(spans.size());
  for (const auto& s : spans) {
    out.push_back(s.text);
  }
  return out;
}

std::string TtsEngine::extractPageText(const Page& page) {
  std::string raw;
  raw.reserve(1024);
  for (const auto& el : page.elements) {
    if (!el || el->getTag() != TAG_PageLine) continue;
    const TextBlock* block = static_cast<const PageLine*>(el.get())->getBlock();
    if (!block) continue;
    const uint16_t wc = block->wordCount();
    for (uint16_t i = 0; i < wc; ++i) {
      const char* w = block->wordText(i);
      if (w && *w) {
        raw.append(w);
        if (i + 1 < wc && !block->wordContinues(i)) {
          raw.push_back(' ');
        }
      }
    }
    if (!raw.empty() && raw.back() != ' ') raw.push_back(' ');
  }
  std::string out;
  out.reserve(raw.size());
  bool prevSpace = true;
  for (const char c : raw) {
    const bool isSpace = (c == ' ' || c == '\t' || c == '\r' || c == '\n');
    if (isSpace) {
      if (!prevSpace) {
        out.push_back(' ');
        prevSpace = true;
      }
    } else {
      out.push_back(c);
      prevSpace = false;
    }
  }
  if (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

bool TtsEngine::ensureAudioRoute() {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const bool wantBt = TTS_SETTINGS.getOutputMode() == TtsSettingsStore::OUTPUT_BLUETOOTH;
  if (wantBt) {
    if (!freeink::metalio::setAudioMode(freeink::metalio::BtMode::BtTxMode2)) return false;
    const std::string& savedMac = TTS_SETTINGS.getBtDeviceMac();
    if (!savedMac.empty() && (!freeink::metalio::isBtConnected() || savedMac != freeink::metalio::connectedBtMac())) {
      freeink::metalio::connectBtDevice(savedMac.c_str(), 8000);
    }
    return true;
  }
  return freeink::metalio::setAudioMode(freeink::metalio::BtMode::SpeakerMode1);
#else
  return audio_.present();
#endif
}

bool TtsEngine::playTestBeep(const int hz, const int ms) {
  if (!ensureAudioRoute()) return false;
  struct ToneState {
    uint32_t phase = 0;
    uint32_t step = 0;
    uint32_t idx = 0;
    uint32_t total = 0;
    uint32_t fade = 0;
  };
  auto state = std::make_shared<ToneState>();
  const int clampedHz = std::clamp(hz, 200, 4000);
  const int clampedMs = std::clamp(ms, 50, 3000);
  state->step = static_cast<uint32_t>((static_cast<uint64_t>(clampedHz) << 32) / 16000u);
  state->total = static_cast<uint32_t>(clampedMs) * 16u;
  state->fade = std::min<uint32_t>(160u, state->total / 2u);
  audio_.setVolume(TTS_SETTINGS.getVolume());
  audio_.setSpeed(1.0f);
  return audio_.playPcmStream(
      [state](uint8_t* dst, size_t len) -> int {
        static constexpr int16_t kQuarterSine[17] = {0,     2352,  4682,  6967,  9184,  11313, 13334, 15226, 16971,
                                                     18552, 19955, 21166, 22173, 22967, 23539, 23884, 24000};
        const size_t maxSamples = len / sizeof(int16_t);
        if (maxSamples == 0 || state->idx >= state->total) return 0;
        const uint32_t rem = state->total - state->idx;
        const size_t count = rem < maxSamples ? rem : maxSamples;
        for (size_t i = 0; i < count; ++i) {
          const uint32_t q = state->phase >> 30;
          uint32_t pos = (state->phase >> 18) & 0xFFFu;
          if ((q & 1u) != 0) pos = 4096u - pos;
          const uint32_t idx = pos >> 8;
          const int32_t frac = static_cast<int32_t>(pos & 0xFFu);
          int32_t s = idx >= 16 ? kQuarterSine[16]
                                : kQuarterSine[idx] + ((kQuarterSine[idx + 1] - kQuarterSine[idx]) * frac) / 256;
          if (q >= 2) s = -s;
          if (state->idx < state->fade) {
            s = s * static_cast<int32_t>(state->idx) / static_cast<int32_t>(state->fade);
          } else if (state->total - state->idx < state->fade) {
            s = s * static_cast<int32_t>(state->total - state->idx) / static_cast<int32_t>(state->fade);
          }
          const uint16_t u = static_cast<uint16_t>(static_cast<int16_t>(s));
          dst[i * 2] = static_cast<uint8_t>(u & 0xFFu);
          dst[i * 2 + 1] = static_cast<uint8_t>(u >> 8);
          state->phase += state->step;
          ++state->idx;
        }
        return static_cast<int>(count * sizeof(int16_t));
      },
      16000, 1);
}

bool TtsEngine::playChapterEndChime() {
  if (!playTestBeep(660, 120)) return false;
  vTaskDelay(pdMS_TO_TICKS(130));
  return playTestBeep(880, 160);
}

void TtsEngine::setStatus(const Phase p, const std::string& text) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    statusText_ = text;
    phase_.store(p);
  }
  statusSeq_.fetch_add(1);
}

bool TtsEngine::isCacheValid(const std::string& path) const { return isValidWavFile(path); }

bool TtsEngine::isPageCached(const std::string& bookHash, const int spine, const int page,
                             const std::string& pageText) const {
  const auto chunks = splitTextChunks(pageText, 220);
  if (chunks.empty()) return false;
  return isValidWavFile(cachePathForChunk(bookHash, spine, page, 0, chunks[0]));
}

std::vector<TtsEngine::PageJob> TtsEngine::expandJobsToChunks(const std::string& bookHash,
                                                              const std::vector<PageJob>& pageJobs) const {
  std::vector<PageJob> expanded;
  expanded.reserve(pageJobs.size() * 2);
  for (const auto& pj : pageJobs) {
    const auto chunks = splitTextChunks(pj.text, 220);
    for (size_t c = 0; c < chunks.size(); ++c) {
      expanded.push_back(PageJob{pj.spine, pj.page, chunks[c],
                                 cachePathForChunk(bookHash, pj.spine, pj.page, static_cast<int>(c), chunks[c]),
                                 bookHash});
    }
  }
  return expanded;
}

std::string TtsEngine::prefetchDoneText() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return prefetchDoneText_;
}

void TtsEngine::installGaplessCallback() {
  audio_.setNextSourceCallback([this](freeink::AudioManager::WavSource& nextSource) -> bool {
    if (!active_.load() || stopRequested_.load()) return false;
    std::string nextPath;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (playlist_.empty() || playlistIdx_ + 1 >= playlist_.size()) return false;
      nextPath = playlist_[playlistIdx_ + 1].cachePath;
    }
    if (nextPath.empty()) return false;
    auto nextFile = std::make_shared<HalFile>(Storage.open(nextPath.c_str()));
    if (!(*nextFile) || nextFile->isDirectory() || nextFile->fileSize() <= 44) return false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!active_.load() || stopRequested_.load() || playlistIdx_ + 1 >= playlist_.size() ||
          playlist_[playlistIdx_ + 1].cachePath != nextPath) {
        return false;
      }
      const int prevSpine = playlist_[playlistIdx_].spine;
      ++playlistIdx_;
      const int curSpine = playlist_[playlistIdx_].spine;
      const int curPage = playlist_[playlistIdx_].page;
      const size_t curLocalStart = playlist_[playlistIdx_].localStart;
      const size_t curLocalEnd = playlist_[playlistIdx_].localEnd;
      readingSpine_ = curSpine;
      readingPage_ = curPage;
      if (!activeHighlight_.valid || activeHighlight_.spine != curSpine || activeHighlight_.page != curPage ||
          activeHighlight_.localStart != curLocalStart || activeHighlight_.localEnd != curLocalEnd) {
        activeHighlight_.spine = curSpine;
        activeHighlight_.page = curPage;
        activeHighlight_.localStart = curLocalStart;
        activeHighlight_.localEnd = curLocalEnd;
        activeHighlight_.seq++;
        activeHighlight_.valid = (curSpine >= 0 && curLocalEnd > curLocalStart);
      }
      if (curSpine != lastNotifiedSpine_ || curPage != lastNotifiedPage_) {
        navTargetSpine_ = curSpine;
        navTargetPage_ = curPage;
        hasNavTarget_ = true;
        if (curSpine != prevSpine) {
          crossedSpine_ = curSpine;
          hasChapterCrossed_ = true;
        }
        lastNotifiedSpine_ = curSpine;
        lastNotifiedPage_ = curPage;
      }
    }
    nextSource.read = [nextFile](uint8_t* dst, size_t len) -> int { return nextFile->read(dst, len); };
    nextSource.seek = [nextFile](size_t pos) -> bool { return nextFile->seek(pos); };
    return true;
  });
}

bool TtsEngine::startAudioFile(const std::string& path) {
  return startAudioFileAtOffset(path, 0, 0);
}

bool TtsEngine::startAudioFileAtOffset(const std::string& path, const size_t dataOffset, const uint32_t startMs) {
  for (int attempt = 0; attempt < 2; ++attempt) {
    auto file = std::make_shared<HalFile>(Storage.open(path.c_str()));
    if (!(*file) || file->isDirectory()) {
      LOG_ERR("TTS", "Cannot open audio file %s", path.c_str());
      return false;
    }
    const size_t fsize = file->fileSize();
    freeink::AudioManager::WavSource src;
    src.read = [file](uint8_t* dst, size_t len) -> int { return file->read(dst, len); };
    src.seek = [file](size_t pos) -> bool { return file->seek(pos); };
    audio_.setVolume(TTS_SETTINGS.getVolume());
    audio_.setSpeed(static_cast<float>(TTS_SETTINGS.getSpeedX100()) / 100.0f);
    if (audio_.playAtOffset(src, dataOffset, startMs, false)) {
      wasPlaying_ = true;
      return true;
    }
    LOG_ERR("TTS", "audio_.playAtOffset failed attempt %d/2 for %s (size=%u)", attempt + 1, path.c_str(),
            static_cast<unsigned>(fsize));
    if (attempt == 0) vTaskDelay(pdMS_TO_TICKS(60));
  }
  return false;
}

bool TtsEngine::parseAlignmentMapFile(const std::string& path, std::vector<AlignmentEntry>& out) const {
  out.clear();
  HalFile f = Storage.open(path.c_str());
  if (!f || f.isDirectory()) return false;
  const size_t sz = f.fileSize();
  if (sz == 0 || sz > 65536) return false;
  std::string buf(sz, '\0');
  const int rd = f.read(reinterpret_cast<uint8_t*>(&buf[0]), sz);
  f.close();
  if (rd <= 0) return false;
  buf.resize(static_cast<size_t>(rd));

  size_t pos = 0;
  while (pos < buf.size()) {
    size_t nl = buf.find('\n', pos);
    if (nl == std::string::npos) nl = buf.size();
    const std::string line = buf.substr(pos, nl - pos);
    pos = nl + 1;
    unsigned long sb = 0, eb = 0, ms = 0, off = 0;
    if (sscanf(line.c_str(), "%lu,%lu,%lu,%lu", &sb, &eb, &ms, &off) == 4) {
      out.push_back(AlignmentEntry{static_cast<size_t>(sb), static_cast<size_t>(eb),
                                   static_cast<uint32_t>(ms), static_cast<size_t>(off)});
    }
  }
  return !out.empty();
}

bool TtsEngine::startPlayback(const std::string& bookHash, const int currentSpine, std::vector<PageJob> jobs) {
  stop();
  audio_.setNextSourceCallback(nullptr);
  std::vector<PageJob> chunkJobs = expandJobsToChunks(bookHash, jobs);
  if (chunkJobs.empty()) {
    setStatus(Phase::Error, tr(STR_TTS_NO_TEXT_PAGE));
    return false;
  }

  pruneRollingChapters(bookHash, currentSpine);
  enforceMaxStorage(bookHash, currentSpine);

  if (!ensureAudioRoute()) {
    setStatus(Phase::Error, tr(STR_TTS_OPEN_FAILED));
    return false;
  }

  std::vector<std::string> firstPageChunks;
  const int firstSpine = chunkJobs[0].spine;
  const int firstPage = chunkJobs[0].page;
  for (const auto& cj : chunkJobs) {
    if (cj.spine == firstSpine && cj.page == firstPage) {
      firstPageChunks.push_back(cj.cachePath);
    } else {
      break;
    }
  }

  const std::string firstPath = chunkJobs[0].cachePath;
  bool firstCached = isValidWavFile(firstPath);
  if (firstCached) {
    if (!startAudioFile(firstPath)) {
      Storage.remove(firstPath.c_str());
      firstCached = false;
    }
  }

  std::vector<PageJob> missing;
  missing.reserve(chunkJobs.size());
  for (const auto& j : chunkJobs) {
    if (!isValidWavFile(j.cachePath)) missing.push_back(j);
  }

  if (!firstCached && TTS_SETTINGS.getServerUrl().empty()) {
    setStatus(Phase::Error, tr(STR_TTS_ERR_NO_KEY));
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(mutex_);
    activeFirstPath_ = firstPath;
    activePageChunks_ = std::move(firstPageChunks);
    activeChunkIdx_ = 0;
    activeBookHash_ = bookHash;
    activeSpine_ = currentSpine;
  }
  pageFinished_ = false;
  firstPageReady_ = false;
  active_ = true;

  if (firstCached) {
    waitingForFirstPage_ = false;
    setStatus(Phase::Playing, "");
  } else {
    waitingForFirstPage_ = true;
    if (WiFi.status() == WL_CONNECTED) {
      setStatus(Phase::LoadingAudio, tr(STR_TTS_DOWNLOADING_AUDIO));
    } else {
      setStatus(Phase::ConnectingWifi, tr(STR_TTS_DOWNLOADING_AUDIO));
    }
  }

  if (!missing.empty() && !TTS_SETTINGS.getServerUrl().empty()) {
    launchPrefetch(std::move(missing), firstCached ? std::string() : firstPath);
  }
  return true;
}

bool TtsEngine::advanceToPage(const std::string& bookHash, const int currentSpine, const int currentPage,
                              const std::string& currentPageText, std::vector<PageJob> fallbackJobs) {
  pruneRollingChapters(bookHash, currentSpine);
  enforceMaxStorage(bookHash, currentSpine);

  const auto chunks = splitTextChunks(currentPageText, 220);
  if (chunks.empty()) {
    setStatus(Phase::Error, tr(STR_TTS_NO_TEXT_PAGE));
    return false;
  }

  std::vector<std::string> pageChunkPaths;
  pageChunkPaths.reserve(chunks.size());
  for (size_t c = 0; c < chunks.size(); ++c) {
    pageChunkPaths.push_back(cachePathForChunk(bookHash, currentSpine, currentPage, static_cast<int>(c), chunks[c]));
  }

  const std::string& nextCachePath = pageChunkPaths[0];
  const bool cached = isValidWavFile(nextCachePath);
  const bool prefetchingNow = prefetching_.load();
  LOG_INF("TTS", "advanceToPage spine=%d page=%d chunks=%u cached=%d prefetching=%d", currentSpine, currentPage,
          static_cast<unsigned>(pageChunkPaths.size()), cached ? 1 : 0, prefetchingNow ? 1 : 0);

  if (!ensureAudioRoute()) {
    setStatus(Phase::Error, tr(STR_TTS_OPEN_FAILED));
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(mutex_);
    activePageChunks_ = pageChunkPaths;
    activeChunkIdx_ = 0;
    activeBookHash_ = bookHash;
    activeSpine_ = currentSpine;
  }

  if (cached) {
    if (startAudioFile(nextCachePath)) {
      {
        std::lock_guard<std::mutex> lock(mutex_);
        activeFirstPath_ = nextCachePath;
      }
      pageFinished_ = false;
      firstPageReady_ = false;
      waitingForFirstPage_ = false;
      active_ = true;
      if (!prefetching_.load() && !TTS_SETTINGS.getServerUrl().empty()) {
        std::vector<PageJob> expandedFallback =
            fallbackJobs.empty() ? expandJobsToChunks(bookHash, {PageJob{currentSpine, currentPage, currentPageText, ""}})
                                 : expandJobsToChunks(bookHash, fallbackJobs);
        std::vector<PageJob> missing;
        for (const auto& j : expandedFallback) {
          if (!isValidWavFile(j.cachePath)) missing.push_back(j);
        }
        if (!missing.empty()) {
          launchPrefetch(std::move(missing), std::string());
        }
      }
      setStatus(Phase::Playing, "");
      return true;
    }
    Storage.remove(nextCachePath.c_str());
  }

  bool queuedInFlight = false;
  if (prefetching_.load()) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& p : inFlightPaths_) {
      if (p == nextCachePath) {
        queuedInFlight = true;
        break;
      }
    }
    if (queuedInFlight) {
      activeFirstPath_ = nextCachePath;
    }
  }

  if (queuedInFlight) {
    pageFinished_ = false;
    firstPageReady_ = false;
    waitingForFirstPage_ = true;
    active_ = true;
    if (isValidWavFile(nextCachePath)) {
      waitingForFirstPage_ = false;
      if (startAudioFile(nextCachePath)) {
        setStatus(Phase::Playing, "");
        return true;
      }
      active_ = false;
      setStatus(Phase::Error, tr(STR_TTS_OPEN_FAILED));
      return false;
    }
    setStatus(Phase::LoadingAudio, tr(STR_TTS_DOWNLOADING_AUDIO));
    return true;
  }

  if (fallbackJobs.empty()) {
    fallbackJobs.push_back(PageJob{currentSpine, currentPage, currentPageText, ""});
  }
  return startPlayback(bookHash, currentSpine, std::move(fallbackJobs));
}

bool TtsEngine::prefetchOffline(const std::string& bookHash, const int currentSpine, std::vector<PageJob> jobs) {
  if (TTS_SETTINGS.getServerUrl().empty()) {
    setStatus(Phase::Error, tr(STR_TTS_ERR_NO_KEY));
    return false;
  }
  std::vector<PageJob> chunkJobs = expandJobsToChunks(bookHash, jobs);
  if (chunkJobs.empty()) {
    setStatus(Phase::Error, tr(STR_TTS_NO_TEXT_PAGE));
    return false;
  }
  stopPrefetchTask();
  pruneRollingChapters(bookHash, currentSpine);
  enforceMaxStorage(bookHash, currentSpine);

  std::vector<PageJob> missing;
  for (const auto& j : chunkJobs) {
    if (!isValidWavFile(j.cachePath)) missing.push_back(j);
  }
  if (missing.empty()) {
    setStatus(Phase::PrefetchDone, tr(STR_TTS_PREFETCH_DONE));
    return true;
  }
  if (WiFi.status() == WL_CONNECTED) {
    setStatus(Phase::Prefetching, tr(STR_TTS_PREFETCH_WAIT));
  } else {
    setStatus(Phase::ConnectingWifi, tr(STR_TTS_DOWNLOADING_AUDIO));
  }
  return launchPrefetch(std::move(missing), std::string());
}

std::vector<TtsEngine::PageJob> TtsEngine::buildChapterChunkJobs(const std::string& bookHash, const ChapterInput& chapter,
                                                               const size_t startChunkIdx, const size_t startOffset) const {
  std::vector<PageJob> jobs;
  const auto spans = splitTextSpans(chapter.text, 220);
  if (spans.empty() || startChunkIdx >= spans.size()) return jobs;
  jobs.reserve(spans.size() - startChunkIdx);
  for (size_t i = startChunkIdx; i < spans.size(); ++i) {
    const auto& sp = spans[i];
    const size_t textStart = std::max(sp.startByte, startOffset);
    if (textStart >= sp.endByte) continue;
    int targetPage = 0;
    if (!chapter.pageEndBytes.empty()) {
      targetPage = static_cast<int>(chapter.pageEndBytes.size()) - 1;
      for (size_t p = 0; p < chapter.pageEndBytes.size(); ++p) {
        if (chapter.pageEndBytes[p] > textStart) {
          targetPage = static_cast<int>(p);
          break;
        }
      }
    }
    PageJob j;
    j.spine = chapter.spine;
    j.page = targetPage;
    j.chunkIdx = static_cast<int>(i);
    j.text = sp.text.substr(textStart - sp.startByte);
    const size_t firstNonSpace = j.text.find_first_not_of(" \t\r\n");
    if (firstNonSpace != std::string::npos) j.text.erase(0, firstNonSpace);
    size_t pageBase = 0;
    if (targetPage > 0 && static_cast<size_t>(targetPage - 1) < chapter.pageEndBytes.size()) {
      pageBase = chapter.pageEndBytes[static_cast<size_t>(targetPage - 1)];
      if (pageBase < chapter.text.size() && chapter.text[pageBase] == ' ') ++pageBase;
    }
    const size_t adjStart = textStart + (firstNonSpace != std::string::npos ? firstNonSpace : 0);
    j.localStart = adjStart > pageBase ? (adjStart - pageBase) : 0;
    j.localEnd = sp.endByte > pageBase ? (sp.endByte - pageBase) : 0;
    j.cachePath = cachePathForChapterChunk(bookHash, chapter.spine, static_cast<int>(i), j.text);
    j.bookId = chapter.bookId;
    jobs.push_back(std::move(j));
  }
  return jobs;
}

bool TtsEngine::startChapterPlayback(const std::string& bookHash, ChapterInput currentChapter,
                                     std::vector<ChapterInput> upcomingChapters) {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO
  if (const auto* offVoice = findOfflineVoice(TTS_SETTINGS.getVoice().c_str())) {
    if (!ensureAudioRoute()) {
      setStatus(Phase::Error, tr(STR_TTS_OPEN_FAILED));
      return false;
    }
    stopPrefetchTask();
    if (offlineRunner_) offlineRunner_->stop(audio_);
    audio_.stop();
    wasPlaying_ = false;
    pageFinished_ = false;
    audio_.setVolume(TTS_SETTINGS.getVolume());
    audio_.setSpeed(static_cast<float>(TTS_SETTINGS.getSpeedX100()) / 100.0f);
    setStatus(Phase::LoadingAudio, tr(STR_TTS_LOADING_OFFLINE));
    if (!offlineRunner_) offlineRunner_.reset(new (std::nothrow) OfflineVttsRunner());
    if (!offlineRunner_) {
      setStatus(Phase::Error, tr(STR_TTS_ERR_UNEXPECTED));
      return false;
    }
    const int curSpine = currentChapter.spine;
    const int curStartPage = currentChapter.startPage;
    std::vector<size_t> pageEndsCopy = currentChapter.pageEndBytes;
    std::string err;
    if (!offlineRunner_->startChapter(*offVoice, curSpine, std::move(currentChapter.text), pageEndsCopy, curStartPage,
                                      audio_, err)) {
      setStatus(Phase::Error, err.empty() ? tr(STR_TTS_OPEN_FAILED) : err);
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      playlist_.clear();
      playlistIdx_ = 0;
      wholeChapterMode_ = false;
      wholeChapterReady_ = false;
      offlineChapterMode_ = true;
      offlineSpine_ = curSpine;
      offlinePageEndBytes_ = std::move(pageEndsCopy);
      activeBookHash_ = bookHash;
      activeSpine_ = curSpine;
      readingSpine_ = curSpine;
      readingPage_ = curStartPage;
      lastNotifiedSpine_ = curSpine;
      lastNotifiedPage_ = curStartPage;
      hasNavTarget_ = false;
      hasChapterCrossed_ = false;
      refillRequested_ = false;
      playlistEof_ = false;
      activeHighlight_ = {};
    }
    active_ = true;
    stopRequested_ = false;
    wasPlaying_ = true;
    setStatus(Phase::Playing, "");
    return true;
  }
#endif
  if (TTS_SETTINGS.getServerUrl().empty()) {
    setStatus(Phase::Error, tr(STR_TTS_ERR_NO_KEY));
    return false;
  }
  if (!ensureAudioRoute()) {
    setStatus(Phase::Error, tr(STR_TTS_OPEN_FAILED));
    return false;
  }

  size_t startOffset = 0;
  if (currentChapter.startPage > 0 &&
      static_cast<size_t>(currentChapter.startPage - 1) < currentChapter.pageEndBytes.size()) {
    startOffset = currentChapter.pageEndBytes[static_cast<size_t>(currentChapter.startPage - 1)];
  }
  const int curSpine = currentChapter.spine;
  const int curStartPage = currentChapter.startPage;
  const std::string wholeWavPath = cachePathForWholeChapterWav(bookHash, curSpine);
  const std::string wholeMapPath = cachePathForWholeChapterMap(bookHash, curSpine);

  {
    std::vector<AlignmentEntry> cachedAlign;
    if (isValidWavFile(wholeWavPath) && parseAlignmentMapFile(wholeMapPath, cachedAlign)) {
      stopPrefetchTask();
      audio_.stop();
      wasPlaying_ = false;
      pageFinished_ = false;
      pruneRollingChapters(bookHash, curSpine);
      enforceMaxStorage(bookHash, curSpine);

      size_t seekOffset = 0;
      uint32_t seekMs = 0;
      for (const auto& al : cachedAlign) {
        if (al.endByte > startOffset) {
          seekOffset = al.dataOffset;
          seekMs = al.msStart;
          break;
        }
      }
      {
        std::lock_guard<std::mutex> lock(mutex_);
        playlist_.clear();
        playlistIdx_ = 0;
        wholeChapterMode_ = true;
        wholeChapterReady_ = false;
        wholeChapterSpine_ = curSpine;
        wholeChapterWavPath_ = wholeWavPath;
        wholeChapterStartOffset_ = seekOffset;
        wholeChapterStartMs_ = seekMs;
        wholeChapterDurationMs_ = cachedAlign.back().msStart + 5000u;
        chapterAlignment_ = std::move(cachedAlign);
        chapterPageEndBytes_ = std::move(currentChapter.pageEndBytes);
        activeBookHash_ = bookHash;
        activeSpine_ = curSpine;
        lastNotifiedSpine_ = curSpine;
        lastNotifiedPage_ = curStartPage;
        hasNavTarget_ = false;
        hasChapterCrossed_ = false;
        preCookSpinePending_ = curSpine + 1;
        nextPreCookRetryMs_ = 0;
        nextChapterDownloaded_ = false;
        nextChapterDownloadRequested_ = false;
      }
      active_ = true;
      stopRequested_ = false;
      audio_.setNextSourceCallback(nullptr);
      if (!startAudioFileAtOffset(wholeWavPath, seekOffset, seekMs)) {
        active_ = false;
        wholeChapterMode_ = false;
        setStatus(Phase::Error, tr(STR_TTS_OPEN_FAILED));
        return false;
      }
      setStatus(Phase::Playing, "");
      return true;
    }
  }

  size_t startIdx = 0;
  if (startOffset > 0) {
    const auto spans = splitTextSpans(currentChapter.text, 220);
    for (size_t i = 0; i < spans.size(); ++i) {
      if (spans[i].endByte > startOffset) {
        startIdx = i;
        break;
      }
    }
  }

  std::vector<PageJob> allJobs = buildChapterChunkJobs(bookHash, currentChapter, startIdx, startOffset);

  for (auto& up : upcomingChapters) {
    if (startOffset == 0 && allJobs.size() < 35) {
      auto upJobs = buildChapterChunkJobs(bookHash, up, 0);
      allJobs.insert(allJobs.end(), std::make_move_iterator(upJobs.begin()), std::make_move_iterator(upJobs.end()));
    }
    up.text.clear();
    up.text.shrink_to_fit();
    up.pageEndBytes.clear();
  }
  upcomingChapters.clear();
  upcomingChapters.shrink_to_fit();

  if (allJobs.size() > 40) {
    allJobs.resize(40);
  }
  if (allJobs.empty()) {
    setStatus(Phase::Error, tr(STR_TTS_NO_TEXT_CHAPTER));
    return false;
  }

  stopPrefetchTask();
  audio_.stop();
  wasPlaying_ = false;
  pageFinished_ = false;
  pruneRollingChapters(bookHash, curSpine);
  enforceMaxStorage(bookHash, curSpine);

  const size_t prebufCount = std::min<size_t>(4, allJobs.size());
  bool prebufCached = true;
  size_t readyCount = 0;
  size_t targetIdx = prebufCount - 1;
  for (size_t i = 0; i < prebufCount; ++i) {
    if (isValidWavFile(allJobs[i].cachePath)) {
      ++readyCount;
    } else {
      prebufCached = false;
      targetIdx = i;
    }
  }

  std::vector<PlaylistItem> newPlaylist;
  newPlaylist.reserve(allJobs.size());
  std::vector<PageJob> missing;
  for (auto& j : allJobs) {
    newPlaylist.push_back(PlaylistItem{j.spine, j.page, j.chunkIdx, j.cachePath, j.localStart, j.localEnd});
    if (!isValidWavFile(j.cachePath)) {
      missing.push_back(std::move(j));
    }
  }
  allJobs.clear();
  allJobs.shrink_to_fit();

  std::string firstPath;
  std::string targetPath;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    playlist_ = std::move(newPlaylist);
    playlistIdx_ = 0;
    tailSpine_ = playlist_.back().spine;
    tailNextChunkIdx_ = static_cast<size_t>(playlist_.back().chunkIdx) + 1;
    refillRequested_ = false;
    playlistEof_ = false;
    nextRefillRetryMs_ = 0;
    wholeChapterMode_ = false;
    wholeChapterReady_ = false;
    wholeChapterSpine_ = curSpine;
    wholeChapterWavPath_ = wholeWavPath;
    chapterPageEndBytes_ = std::move(currentChapter.pageEndBytes);
    preCookSpinePending_ = -1;
    nextPreCookRetryMs_ = 0;
    nextChapterDownloaded_ = false;
    nextChapterDownloadRequested_ = false;
    pendingWholeHandoff_ = false;
    pendingWholeMapPath_.clear();
    // The V2 server synthesizes from the beginning of its input. For a resume
    // without a whole-chapter WAV on the device, upload the remaining chunks only.
    pendingV2Text_.clear();
    if (startOffset == 0) pendingV2Text_ = std::move(currentChapter.text);
    pendingV2BookId_ = std::move(currentChapter.bookId);
    pendingV2Spine_ = curSpine;
    pendingV2StartOffset_ = startOffset;
    pendingV2StartChunkIdx_ = startIdx;
    pendingV2WavPath_ = wholeWavPath;
    pendingV2MapPath_ = wholeMapPath;
    activePageChunks_.clear();
    activeChunkIdx_ = 0;
    activeBookHash_ = bookHash;
    activeSpine_ = curSpine;
    readingSpine_ = curSpine;
    readingPage_ = curStartPage;
    lastNotifiedSpine_ = curSpine;
    lastNotifiedPage_ = curStartPage;
    hasNavTarget_ = false;
    hasChapterCrossed_ = false;
    prebufferStartIdx_ = 0;
    prebufferGoalCount_ = prebufCount;
    prebufferTargetIdx_ = targetIdx;
    activeFirstPath_ = playlist_[prebufferTargetIdx_].cachePath;
    firstPath = playlist_[0].cachePath;
    targetPath = activeFirstPath_;
  }

  active_ = true;
  stopRequested_ = false;
  installGaplessCallback();

  if (prebufCached) {
    waitingForPrebuffer_ = false;
    prebufferReady_ = false;
    waitingForFirstPage_ = false;
    firstPageReady_ = false;
    waitingForNextChunk_ = false;
    if (!startAudioFile(firstPath)) {
      active_ = false;
      setStatus(Phase::Error, tr(STR_TTS_OPEN_FAILED));
      return false;
    }
    {
      int hlSpine = -1;
      int hlPage = -1;
      size_t hlStart = 0;
      size_t hlEnd = 0;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!playlist_.empty()) {
          hlSpine = playlist_[0].spine;
          hlPage = playlist_[0].page;
          hlStart = playlist_[0].localStart;
          hlEnd = playlist_[0].localEnd;
        }
      }
      if (hlSpine >= 0) publishLocalHighlight(hlSpine, hlPage, hlStart, hlEnd);
    }
    setStatus(Phase::Playing, "");
    if (!missing.empty()) {
      launchPrefetch(std::move(missing), std::string());
    }
    return true;
  }

  waitingForPrebuffer_ = true;
  prebufferReady_ = false;
  waitingForFirstPage_ = true;
  firstPageReady_ = false;
  waitingForNextChunk_ = false;
  char prepMsg[64];
  snprintf(prepMsg, sizeof(prepMsg), tr(STR_TTS_PREBUFFER_PROGRESS), static_cast<unsigned>(readyCount),
           static_cast<unsigned>(prebufCount));
  setStatus(WiFi.status() == WL_CONNECTED ? Phase::LoadingAudio : Phase::ConnectingWifi, prepMsg);
  if (!launchPrefetch(std::move(missing), std::move(targetPath))) {
    LOG_ERR("TTS", "launchPrefetch failed (intFree=%u largest=%u)",
            static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
            static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    waitingForPrebuffer_ = false;
    waitingForFirstPage_ = false;
    active_ = false;
    setStatus(Phase::Error, tr(STR_TTS_ERR_UNEXPECTED));
    return false;
  }
  return true;
}

bool TtsEngine::prefetchChaptersOffline(const std::string& bookHash, const int currentSpine,
                                        std::vector<ChapterInput> chapters) {
  if (TTS_SETTINGS.getServerUrl().empty()) {
    setStatus(Phase::Error, tr(STR_TTS_ERR_NO_KEY));
    return false;
  }
  std::vector<PageJob> allJobs;
  for (auto& ch : chapters) {
    auto chJobs = buildChapterChunkJobs(bookHash, ch, 0);
    allJobs.insert(allJobs.end(), std::make_move_iterator(chJobs.begin()), std::make_move_iterator(chJobs.end()));
    ch.text.clear();
    ch.text.shrink_to_fit();
    ch.pageEndBytes.clear();
  }
  chapters.clear();
  chapters.shrink_to_fit();
  if (allJobs.empty()) {
    setStatus(Phase::Error, tr(STR_TTS_NO_TEXT_CHAPTER));
    return false;
  }
  stopPrefetchTask();
  pruneRollingChapters(bookHash, currentSpine);
  enforceMaxStorage(bookHash, currentSpine);

  std::vector<PageJob> missing;
  for (auto& j : allJobs) {
    if (!isValidWavFile(j.cachePath)) {
      missing.push_back(std::move(j));
      if (missing.size() >= 60) break;
    }
  }
  allJobs.clear();
  allJobs.shrink_to_fit();
  if (missing.empty()) {
    setStatus(Phase::PrefetchDone, tr(STR_TTS_PREFETCH_DONE));
    return true;
  }
  if (WiFi.status() == WL_CONNECTED) {
    setStatus(Phase::Prefetching, tr(STR_TTS_PREFETCH_WAIT));
  } else {
    setStatus(Phase::ConnectingWifi, tr(STR_TTS_DOWNLOADING_AUDIO));
  }
  return launchPrefetch(std::move(missing), std::string());
}

bool TtsEngine::appendChapterToPlaylist(const std::string& bookHash, const ChapterInput& chapter) {
  auto jobs = buildChapterChunkJobs(bookHash, chapter, 0);
  if (jobs.empty()) return false;
  std::lock_guard<std::mutex> lock(mutex_);
  if (playlist_.empty()) return false;
  playlist_.reserve(playlist_.size() + jobs.size());
  for (auto& j : jobs) {
    playlist_.push_back(PlaylistItem{j.spine, j.page, j.chunkIdx, std::move(j.cachePath), j.localStart, j.localEnd});
  }
  tailSpine_ = playlist_.back().spine;
  tailNextChunkIdx_ = static_cast<size_t>(playlist_.back().chunkIdx) + 1;
  return true;
}

bool TtsEngine::takeRefillCursor(int& outSpine, size_t& outNextChunkIdx) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!active_.load() || prefetching_.load() || waitingForFirstPage_.load() || stopRequested_.load() ||
      playlistEof_ || refillRequested_ || playlist_.empty()) {
    return false;
  }
  if (nextRefillRetryMs_ != 0 && static_cast<long>(millis() - nextRefillRetryMs_) < 0) {
    return false;
  }
  const size_t remaining = (playlistIdx_ < playlist_.size()) ? (playlist_.size() - 1 - playlistIdx_) : 0;
  if (remaining > 12) return false;
  refillRequested_ = true;
  outSpine = tailSpine_;
  outNextChunkIdx = tailNextChunkIdx_;
  return true;
}

void TtsEngine::deferRefillRetry(const uint32_t delayMs) {
  std::lock_guard<std::mutex> lock(mutex_);
  refillRequested_ = false;
  nextRefillRetryMs_ = millis() + delayMs;
}

void TtsEngine::markPlaylistEof() {
  std::lock_guard<std::mutex> lock(mutex_);
  playlistEof_ = true;
  refillRequested_ = false;
}

bool TtsEngine::takePreCookChapterSpine(int& outSpine) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!active_.load() || prefetching_.load() || waitingForFirstPage_.load() || stopRequested_.load() ||
      preCookSpinePending_ < 0) {
    return false;
  }
  if (nextPreCookRetryMs_ != 0 && static_cast<long>(millis() - nextPreCookRetryMs_) < 0) {
    return false;
  }
  outSpine = preCookSpinePending_;
  preCookSpinePending_ = -1;
  return true;
}

void TtsEngine::deferPreCookRetry(const uint32_t delayMs) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (activeSpine_ >= 0) {
    preCookSpinePending_ = activeSpine_ + 1;
    nextPreCookRetryMs_ = millis() + delayMs;
  }
}

bool TtsEngine::preCookChapterOnServer(const std::string& bookHash, ChapterInput chapter) {
  if (TTS_SETTINGS.getServerUrl().empty() || chapter.text.empty() || prefetching_.load()) return false;
  struct PreCookArgs {
    TtsEngine* self;
    std::string bookHash;
    ChapterInput chapter;
  };
  auto* args = new (std::nothrow) PreCookArgs{this, bookHash, std::move(chapter)};
  if (!args) return false;
  prefetching_ = true;
  auto entry = [](void* raw) {
    auto* a = static_cast<PreCookArgs*>(raw);
    TtsEngine* self = a->self;
    const std::string bHash = std::move(a->bookHash);
    ChapterInput ch = std::move(a->chapter);
    delete a;

    HalPowerManager::Lock powerLock;
    bool broughtUpWifi = false;
    if (WiFi.status() != WL_CONNECTED) {
      auto& wifiStore = WifiCredentialStore::getInstance();
      if (wifiStore.getCredentials().empty()) wifiStore.loadFromFile();
      if (!wifiStore.getCredentials().empty()) {
        if (WiFi.getMode() != WIFI_STA) WiFi.mode(WIFI_STA);
        WiFi.setSleep(WIFI_PS_NONE);
        for (const auto& c : wifiStore.getCredentials()) {
          if (self->stopRequested_ || c.ssid.empty()) continue;
          WiFi.begin(c.ssid.c_str(), c.password.c_str());
          const unsigned long dl = millis() + 20000UL;
          while (millis() < dl && !self->stopRequested_) {
            if (WiFi.status() == WL_CONNECTED) {
              broughtUpWifi = true;
              break;
            }
            vTaskDelay(pdMS_TO_TICKS(150));
          }
          if (WiFi.status() == WL_CONNECTED) break;
        }
      }
    }

    if (WiFi.status() == WL_CONNECTED && !self->stopRequested_) {
      crosspoint::SecureHttpClient http;
      http.setTimeout(30000);
      http.setAllowInsecureFallback(true);
      http.addHeader("Content-Type", "application/json");
      http.addHeader("X-Device-Id", deviceId());
      const std::string apiKey = TTS_SETTINGS.getApiKey();
      if (!apiKey.empty()) http.addHeader("Authorization", "Bearer " + apiKey);

      // Synthesize at 1.00x on server; live pitch-preserving speed runs on-device via sonic.
      const char* speedBuf = "1.00";

      JsonDocument doc;
      doc["book_id"] = ch.bookId;
      doc["chapter_id"] = ch.spine;
      doc["voice"] = TTS_SETTINGS.getVoice();
      doc["speed"] = speedBuf;
      doc["emotion_level"] = static_cast<int>(TTS_SETTINGS.getEmotionLevel());
      doc["scene_tone"] = TTS_SETTINGS.getSceneToneString();
      doc["voice_variance"] = TTS_SETTINGS.getVoiceVarianceString();
      doc["format"] = "adpcm";
      doc["text"] = ch.text;
      ch.text.clear();
      ch.text.shrink_to_fit();

      std::string payload;
      serializeJson(doc, payload);
      std::string respBody;
      const int rc = http.post(TTS_SETTINGS.getServerUrl() + "/v2/chapters/prepare", payload,
                               [&](const uint8_t* d, size_t l) -> bool {
                                 if (respBody.size() + l < 4096) respBody.append(reinterpret_cast<const char*>(d), l);
                                 return true;
                               });
      http.close();
      if (rc == 200) {
        JsonDocument rdoc;
        if (!deserializeJson(rdoc, respBody) && rdoc["chapter_key"].is<const char*>()) {
          std::lock_guard<std::mutex> lock(self->mutex_);
          self->nextChapterKey_ = rdoc["chapter_key"].as<const char*>();
          self->nextChapterSpine_ = ch.spine;
          self->nextChapterWavPath_ = cachePathForWholeChapterWav(bHash, ch.spine);
          self->nextChapterMapPath_ = cachePathForWholeChapterMap(bHash, ch.spine);
          self->nextChapterDurationMs_ = rdoc["duration_ms"] | 0u;
          self->nextChapterPageEndBytes_ = std::move(ch.pageEndBytes);
          self->nextChapterDownloaded_ = false;
          self->nextChapterDownloadRequested_ = false;
          LOG_INF("TTS", "Pre-cooked Ch.%d on server key=%s", ch.spine, self->nextChapterKey_.c_str());
        }
      }
    }
    if (broughtUpWifi) {
      HalClock::wifiOff(/*skipNtpSync=*/true);
      WiFi.disconnect(false);
      WiFi.mode(WIFI_OFF);
    }
    self->prefetching_ = false;
    vTaskDelete(nullptr);
  };
  if (xTaskCreatePinnedToCore(entry, "tts_precook", 5120, args, 1, &prefetchTask_, 0) != pdPASS) {
    delete args;
    prefetching_ = false;
    return false;
  }
  return true;
}

bool TtsEngine::refillFromChapter(const std::string& bookHash, ChapterInput chapter, const size_t startChunkIdx) {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO
  if (offlineChapterMode_) {
    const auto* offVoice = findOfflineVoice(TTS_SETTINGS.getVoice().c_str());
    if (!offVoice || !offlineRunner_) return false;
    const int nextSpine = chapter.spine;
    std::vector<size_t> pageEndsCopy = chapter.pageEndBytes;
    std::string err;
    audio_.setVolume(TTS_SETTINGS.getVolume());
    audio_.setSpeed(static_cast<float>(TTS_SETTINGS.getSpeedX100()) / 100.0f);
    if (!offlineRunner_->startChapter(*offVoice, nextSpine, std::move(chapter.text), pageEndsCopy, 0, audio_, err)) {
      return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    offlineSpine_ = nextSpine;
    offlinePageEndBytes_ = std::move(pageEndsCopy);
    activeSpine_ = nextSpine;
    readingSpine_ = nextSpine;
    readingPage_ = 0;
    navTargetSpine_ = nextSpine;
    navTargetPage_ = 0;
    hasNavTarget_ = true;
    crossedSpine_ = nextSpine;
    hasChapterCrossed_ = true;
    lastNotifiedSpine_ = nextSpine;
    lastNotifiedPage_ = 0;
    refillRequested_ = false;
    playlistEof_ = false;
    wasPlaying_ = true;
    return true;
  }
#endif
  auto jobs = buildChapterChunkJobs(bookHash, chapter, startChunkIdx);
  chapter.text.clear();
  chapter.text.shrink_to_fit();
  chapter.pageEndBytes.clear();
  if (jobs.size() > 40) jobs.resize(40);
  if (jobs.empty()) return false;

  std::vector<PlaylistItem> added;
  added.reserve(jobs.size());
  std::vector<PageJob> missing;
  for (auto& j : jobs) {
    added.push_back(PlaylistItem{j.spine, j.page, j.chunkIdx, j.cachePath, j.localStart, j.localEnd});
    if (!isValidWavFile(j.cachePath)) {
      missing.push_back(std::move(j));
    }
  }
  jobs.clear();
  jobs.shrink_to_fit();

  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_.load() || stopRequested_.load()) {
      refillRequested_ = false;
      return false;
    }
    if (!waitingForPrebuffer_.load() && playlistIdx_ > 0 && playlistIdx_ < playlist_.size()) {
      playlist_.erase(playlist_.begin(), playlist_.begin() + playlistIdx_);
      playlistIdx_ = 0;
      prebufferStartIdx_ = 0;
    }
    playlist_.reserve(playlist_.size() + added.size());
    playlist_.insert(playlist_.end(), std::make_move_iterator(added.begin()), std::make_move_iterator(added.end()));
    tailSpine_ = playlist_.back().spine;
    tailNextChunkIdx_ = static_cast<size_t>(playlist_.back().chunkIdx) + 1;
    refillRequested_ = false;
    playlistEof_ = false;
    nextRefillRetryMs_ = 0;
    wholeChapterMode_ = false;
    wholeChapterReady_ = false;
    wholeChapterSpine_ = -1;
    chapterAlignment_.clear();
    chapterPageEndBytes_.clear();
    preCookSpinePending_ = -1;
    nextPreCookRetryMs_ = 0;
    nextChapterKey_.clear();
    nextChapterDownloaded_ = false;
    nextChapterDownloadRequested_ = false;
    pendingWholeHandoff_ = false;
    pendingWholeMapPath_.clear();
    pendingV2Text_.clear();
    pendingV2Text_.shrink_to_fit();
    activePageChunks_.clear();
  }

  if (!missing.empty() && !prefetching_.load()) {
    LOG_INF("TTS", "Rolling refill queued %u missing chunks (tail spine=%d chunk=%u)",
            static_cast<unsigned>(missing.size()), tailSpine_, static_cast<unsigned>(tailNextChunkIdx_));
    launchPrefetch(std::move(missing), std::string());
  }
  return true;
}

bool TtsEngine::takeNavigationTarget(int& outSpine, int& outPage) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!hasNavTarget_) return false;
  outSpine = navTargetSpine_;
  outPage = navTargetPage_;
  hasNavTarget_ = false;
  return true;
}

bool TtsEngine::takeChapterCrossed(int& outNewSpine) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!hasChapterCrossed_) return false;
  outNewSpine = crossedSpine_;
  hasChapterCrossed_ = false;
  return true;
}

bool TtsEngine::hasMoreInPlaylist() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return !playlist_.empty() && playlistIdx_ + 1 < playlist_.size();
}

bool TtsEngine::speakTestText(const std::string& text) {
  if (text.empty()) return false;
  PageJob job;
  job.spine = 0;
  job.page = 0;
  job.text = text;
  job.cachePath = std::string(kTtsCacheRoot) + "/test_" + formatHex32(fnv1a32(text + TTS_SETTINGS.getVoice())) + ".wav";
  return startPlayback("_test", 0, {job});
}

bool TtsEngine::playVoiceSample(const std::string& voice) {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO
  if (const auto* offVoice = findOfflineVoice(voice.c_str())) {
    stop();
    if (!ensureAudioRoute()) {
      setStatus(Phase::Error, tr(STR_TTS_OPEN_FAILED));
      return false;
    }
    audio_.setVolume(TTS_SETTINGS.getVolume());
    audio_.setSpeed(1.0f);
    if (!offlineRunner_) offlineRunner_.reset(new (std::nothrow) OfflineVttsRunner());
    if (!offlineRunner_) {
      setStatus(Phase::Error, tr(STR_TTS_ERR_UNEXPECTED));
      return false;
    }
    const char* sample = offVoice->isEnglishSample
                             ? "Hello, this is the offline reading voice on your e-reader."
                             : "Xin chào, đây là giọng đọc sách ngoại tuyến trên máy.";
    std::string err;
    if (!offlineRunner_->startSample(*offVoice, sample, audio_, err)) {
      setStatus(Phase::Error, err.empty() ? tr(STR_TTS_OPEN_FAILED) : err);
      return false;
    }
    return true;
  }
#endif
  const std::string path = "/.crosspoint/tts-voices/" + formatHex32(fnv1a32(voice)) + ".wav";
  if (!isValidWavFile(path)) {
    setStatus(Phase::Error, tr(STR_TTS_SAMPLE_MISSING));
    return false;
  }
  stop();
  if (!ensureAudioRoute() || !startAudioFile(path)) {
    setStatus(Phase::Error, tr(STR_TTS_OPEN_FAILED));
    return false;
  }
  return true;
}

bool TtsEngine::launchPrefetch(std::vector<PageJob> jobs, std::string firstPlayPath) {
  stopPrefetchTask();
  stopRequested_ = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    inFlightPaths_.clear();
    inFlightPaths_.reserve(jobs.size());
    for (const auto& j : jobs) {
      inFlightPaths_.push_back(j.cachePath);
    }
  }
  struct TaskArgs {
    TtsEngine* self;
    std::vector<PageJob> jobs;
    std::string firstPlayPath;
  };
  auto* args = new (std::nothrow) TaskArgs{this, std::move(jobs), std::move(firstPlayPath)};
  if (!args) {
    std::lock_guard<std::mutex> lock(mutex_);
    inFlightPaths_.clear();
    return false;
  }
  prefetching_ = true;
  if (xTaskCreatePinnedToCore(prefetchTaskEntry, "tts_prefetch", 6144, args, 2, &prefetchTask_, 0) != pdPASS) {
    LOG_ERR("TTS", "xTaskCreate tts_prefetch failed: intFree=%u largest=%u",
            static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
            static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    delete args;
    prefetching_ = false;
    prefetchTask_ = nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    inFlightPaths_.clear();
    return false;
  }
  return true;
}

void TtsEngine::prefetchTaskEntry(void* arg) {
  struct TaskArgs {
    TtsEngine* self;
    std::vector<PageJob> jobs;
    std::string firstPlayPath;
  };
  auto* args = static_cast<TaskArgs*>(arg);
  TtsEngine* self = args->self;
  std::vector<PageJob> jobs = std::move(args->jobs);
  delete args;
  self->runPrefetchTask(std::move(jobs));
  self->prefetchTask_ = nullptr;
  self->prefetching_ = false;
  vTaskDelete(nullptr);
}

void TtsEngine::runPrefetchTask(std::vector<PageJob> jobs) {
  HalPowerManager::Lock powerLock;
  bool broughtUpWifi = false;
  bool startedRadioAtEntry = false;

  auto ensureWifiConnected = [&]() -> int {
    if (WiFi.status() == WL_CONNECTED) return 1;
    auto& wifiStore = WifiCredentialStore::getInstance();
    if (wifiStore.getCredentials().empty()) {
      wifiStore.loadFromFile();
    }
    const auto& rawCreds = wifiStore.getCredentials();
    std::vector<const WifiCredential*> orderedCreds;
    orderedCreds.reserve(rawCreds.size());
    const std::string& lastSsid = wifiStore.getLastConnectedSsid();
    if (!lastSsid.empty()) {
      if (const auto* last = wifiStore.findCredential(lastSsid)) {
        orderedCreds.push_back(last);
      }
    }
    for (const auto& c : rawCreds) {
      if (!c.ssid.empty() && c.ssid != lastSsid) {
        orderedCreds.push_back(&c);
      }
    }
    if (orderedCreds.empty()) return -1;

    if (!waitingForPrebuffer_ && !active_) {
      setStatus(Phase::ConnectingWifi, tr(STR_TTS_DOWNLOADING_AUDIO));
    }
    if (WiFi.getMode() == WIFI_MODE_NULL) startedRadioAtEntry = true;
    bool connected = false;
    WiFi.persistent(false);
    if (WiFi.getMode() != WIFI_STA) {
      WiFi.mode(WIFI_STA);
    }
    WiFi.setSleep(WIFI_PS_NONE);
    for (const auto* cred : orderedCreds) {
      if (stopRequested_) break;
      LOG_INF("TTS", "Connecting Wi-Fi SSID: %s", cred->ssid.c_str());
      WiFi.begin(cred->ssid.c_str(), cred->password.c_str());
      const unsigned long deadline = millis() + 20000UL;
      while (millis() < deadline && !stopRequested_) {
        if (WiFi.status() == WL_CONNECTED) {
          connected = true;
          broughtUpWifi = true;
          break;
        }
        vTaskDelay(pdMS_TO_TICKS(150));
      }
      if (connected) break;
      LOG_INF("TTS", "Wi-Fi connect timeout/fail (%d) for %s", static_cast<int>(WiFi.status()), cred->ssid.c_str());
      WiFi.disconnect(false);
    }
    if (!connected) {
      if (startedRadioAtEntry) {
        WiFi.mode(WIFI_OFF);
      }
      return 0;
    }
    return 1;
  };

  const int wifiInit = ensureWifiConnected();
  if (wifiInit <= 0) {
    waitingForFirstPage_ = false;
    waitingForPrebuffer_ = false;
    waitingForNextChunk_ = false;
    active_ = audio_.isPlaying();
    setStatus(Phase::Error, wifiInit < 0 ? tr(STR_TTS_NO_WIFI) : tr(STR_TTS_ERR_WIFI_CONNECT));
    return;
  }

  WiFi.setSleep(WIFI_PS_NONE);
  const std::string baseUrl = TTS_SETTINGS.getServerUrl();
  const std::string apiKey = TTS_SETTINGS.getApiKey();
  const std::string voice = TTS_SETTINGS.getVoice();
  // Synthesize at 1.00x on server; live pitch-preserving speed runs on-device via sonic.
  const std::string rate = "+0%";
  const uint16_t speedX100 = 100;
  const uint8_t emotionLevel = TTS_SETTINGS.getEmotionLevel();
  const std::string sceneTone = TTS_SETTINGS.getSceneToneString();
  const std::string voiceVariance = TTS_SETTINGS.getVoiceVarianceString();

  crosspoint::SecureHttpClient http;
  http.setTimeout(90000);
  http.setAllowInsecureFallback(true);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Device-Id", deviceId());
  if (!apiKey.empty()) {
    http.addHeader("Authorization", "Bearer " + apiKey);
  }

  size_t doneCount = 0;
  int lastHttpStatus = 0;
  auto isTargetFirst = [&](const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    return path == activeFirstPath_;
  };
  auto markReadyIfTarget = [&](const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (waitingForFirstPage_ && activeFirstPath_ == path) {
      firstPageReady_ = true;
    }
  };
  auto removeInFlight = [&](const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    inFlightPaths_.erase(std::remove(inFlightPaths_.begin(), inFlightPaths_.end(), path), inFlightPaths_.end());
  };
  auto updatePrebufferProgress = [&]() -> bool {
    if (!waitingForFirstPage_ || !waitingForPrebuffer_) return false;
    std::vector<std::string> windowPaths;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (prebufferStartIdx_ < playlist_.size() && prebufferGoalCount_ > 0) {
        const size_t endIdx = std::min(prebufferStartIdx_ + prebufferGoalCount_, playlist_.size());
        windowPaths.reserve(endIdx - prebufferStartIdx_);
        for (size_t idx = prebufferStartIdx_; idx < endIdx; ++idx) {
          windowPaths.push_back(playlist_[idx].cachePath);
        }
      }
    }
    if (windowPaths.empty()) return false;
    size_t readyCount = 0;
    for (const auto& wp : windowPaths) {
      if (isValidWavFile(wp)) ++readyCount;
    }
    char msg[64];
    snprintf(msg, sizeof(msg), tr(STR_TTS_PREBUFFER_PROGRESS), static_cast<unsigned>(readyCount),
             static_cast<unsigned>(windowPaths.size()));
    setStatus(Phase::LoadingAudio, msg);
    if (readyCount >= windowPaths.size()) {
      std::lock_guard<std::mutex> lock(mutex_);
      if (waitingForFirstPage_ && waitingForPrebuffer_) {
        firstPageReady_ = true;
      }
    }
    return true;
  };

  std::string v2Text, v2BookId, v2WavPath, v2MapPath;
  int v2Spine = -1;
  size_t v2StartOffset = 0, v2StartChunk = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!pendingV2Text_.empty()) {
      v2Text = std::move(pendingV2Text_);
      v2BookId = std::move(pendingV2BookId_);
      v2Spine = pendingV2Spine_;
      v2StartOffset = pendingV2StartOffset_;
      v2StartChunk = pendingV2StartChunkIdx_;
      v2WavPath = std::move(pendingV2WavPath_);
      v2MapPath = std::move(pendingV2MapPath_);
      pendingV2Text_.clear();
      pendingV2Text_.shrink_to_fit();
    }
  }

  if (!v2Text.empty() && !stopRequested_) {
    char speedBuf[12];
    snprintf(speedBuf, sizeof(speedBuf), "%u.%02u", static_cast<unsigned>(speedX100 / 100),
             static_cast<unsigned>(speedX100 % 100));
    JsonDocument pdoc;
    pdoc["book_id"] = v2BookId;
    pdoc["chapter_id"] = v2Spine;
    pdoc["voice"] = voice;
    pdoc["rate"] = rate;
    pdoc["speed"] = speedBuf;
    pdoc["emotion_level"] = static_cast<int>(emotionLevel);
    pdoc["scene_tone"] = sceneTone;
    pdoc["voice_variance"] = voiceVariance;
    pdoc["format"] = "adpcm";
    pdoc["text"] = v2Text;
    v2Text.clear();
    v2Text.shrink_to_fit();
    std::string prepPayload;
    serializeJson(pdoc, prepPayload);

    std::string prepResp;
    const int prepRc = http.post(baseUrl + "/v2/chapters/prepare", prepPayload,
                                 [&](const uint8_t* d, size_t l) -> bool {
                                   if (prepResp.size() + l < 4096) prepResp.append(reinterpret_cast<const char*>(d), l);
                                   return !stopRequested_;
                                 });
    prepPayload.clear();
    prepPayload.shrink_to_fit();

    if (prepRc == 403) {
      TTS_SETTINGS.setAccountTier(TtsSettingsStore::TIER_FREE);
      TTS_SETTINGS.setOpenQuota(TTS_SETTINGS.getOpenQuotaLimit(), TTS_SETTINGS.getOpenQuotaLimit());
      TTS_SETTINGS.saveToFile();
      waitingForFirstPage_ = false;
      waitingForPrebuffer_ = false;
      waitingForNextChunk_ = false;
      active_ = false;
      setStatus(Phase::Error, tr(STR_TTS_ERR_QUOTA_403));
      http.close();
      if (broughtUpWifi) {
        HalClock::wifiOff(/*skipNtpSync=*/true);
        WiFi.disconnect(false);
        WiFi.mode(WIFI_OFF);
      }
      return;
    }
    if (prepRc == 401) {
      waitingForFirstPage_ = false;
      waitingForPrebuffer_ = false;
      waitingForNextChunk_ = false;
      active_ = false;
      setStatus(Phase::Error, tr(STR_TTS_ERR_NO_KEY));
      http.close();
      if (broughtUpWifi) {
        HalClock::wifiOff(/*skipNtpSync=*/true);
        WiFi.disconnect(false);
        WiFi.mode(WIFI_OFF);
      }
      return;
    }

    if (prepRc == 200) {
      JsonDocument rdoc;
      if (!deserializeJson(rdoc, prepResp) && rdoc["chapter_key"].is<const char*>()) {
        const std::string chKey = rdoc["chapter_key"].as<const char*>();
        std::string st = rdoc["status"] | "";
        size_t readySegs = rdoc["ready_segments"] | 0u;
        size_t totalSegs = rdoc["total_segments"] | 0u;
        uint32_t durMs = rdoc["duration_ms"] | 0u;

        auto fetchToSd = [&](const std::string& url, const std::string& dst, const bool wavCheck) -> bool {
          ensureCacheDirs(dst);
          const std::string tmp = dst + ".tmp";
          Storage.remove(tmp.c_str());
          HalFile f = Storage.open(tmp.c_str(), O_RDWR | O_CREAT | O_TRUNC);
          if (!f) return false;
          size_t total = 0;
          uint8_t four[4] = {};
          bool hdrOk = true;
          const int rc = http.get(url, [&](const uint8_t* d, size_t l) -> bool {
            if (stopRequested_) return false;
            if (wavCheck) {
              for (size_t i = 0; i < 4 && total + i < 4 && i < l; ++i) four[total + i] = d[i];
              if (total + l >= 4 && memcmp(four, "RIFF", 4) != 0) hdrOk = false;
            }
            total += l;
            return hdrOk && f.write(d, l) == l;
          });
          f.close();
          if (rc == 200 && hdrOk && total > (wavCheck ? 44u : 0u)) {
            Storage.remove(dst.c_str());
            return Storage.rename(tmp.c_str(), dst.c_str());
          }
          Storage.remove(tmp.c_str());
          return false;
        };

        bool useHybridSegs = false;
        while (st == "processing" && !stopRequested_) {
          char smsg[64];
          snprintf(smsg, sizeof(smsg), tr(STR_TTS_SERVER_SYNTH), static_cast<unsigned>(readySegs),
                   static_cast<unsigned>(totalSegs));
          setStatus(Phase::LoadingAudio, smsg);
          // Start downloading as soon as the requested segment exists. Playback still waits for its prebuffer.
          if (readySegs > v2StartChunk || (totalSegs > 0 && readySegs >= totalSegs)) {
            useHybridSegs = true;
            break;
          }
          for (int w = 0; w < 12 && !stopRequested_; ++w) vTaskDelay(pdMS_TO_TICKS(100));
          if (stopRequested_) break;
          std::string stResp;
          const int stRc = http.get(baseUrl + "/v2/chapters/" + chKey + "/status",
                                    [&](const uint8_t* d, size_t l) -> bool {
                                      if (stResp.size() + l < 2048) stResp.append(reinterpret_cast<const char*>(d), l);
                                      return !stopRequested_;
                                    });
          if (stRc == 200) {
            JsonDocument sdoc;
            if (!deserializeJson(sdoc, stResp)) {
              st = sdoc["status"] | "";
              readySegs = sdoc["ready_segments"] | 0u;
              totalSegs = sdoc["total_segments"] | totalSegs;
              durMs = sdoc["duration_ms"] | durMs;
            }
          }
        }

        if (st == "ready" && !useHybridSegs && !stopRequested_) {
          setStatus(Phase::LoadingAudio, tr(STR_TTS_DOWNLOADING_CHAPTER));
          const bool mOk = fetchToSd(baseUrl + "/v2/chapters/" + chKey + "/alignment.map", v2MapPath, false);
          const bool wOk = mOk && fetchToSd(baseUrl + "/v2/chapters/" + chKey + "/audio.wav", v2WavPath, true);
          std::vector<AlignmentEntry> aligns;
          if (wOk && parseAlignmentMapFile(v2MapPath, aligns)) {
            size_t seekOff = 0;
            uint32_t seekMs = 0;
            for (const auto& al : aligns) {
              if (al.endByte > v2StartOffset) {
                seekOff = al.dataOffset;
                seekMs = al.msStart;
                break;
              }
            }
            {
              std::lock_guard<std::mutex> lock(mutex_);
              playlist_.clear();
              playlistIdx_ = 0;
              inFlightPaths_.clear();
              waitingForFirstPage_ = false;
              waitingForPrebuffer_ = false;
              waitingForNextChunk_ = false;
              wholeChapterMode_ = true;
              wholeChapterSpine_ = v2Spine;
              wholeChapterWavPath_ = v2WavPath;
              wholeChapterStartOffset_ = seekOff;
              wholeChapterStartMs_ = seekMs;
              wholeChapterDurationMs_ = durMs > 0 ? durMs : (aligns.back().msStart + 5000u);
              chapterAlignment_ = std::move(aligns);
              preCookSpinePending_ = v2Spine + 1;
              wholeChapterReady_ = true;
            }
            http.close();
            if (broughtUpWifi) {
              HalClock::wifiOff(/*skipNtpSync=*/true);
              WiFi.disconnect(false);
              WiFi.mode(WIFI_OFF);
            }
            return;
          }
        }

        if (useHybridSegs && !stopRequested_) {
          bool preCookQueued = false;
          for (auto& job : jobs) {
            if (stopRequested_) break;
            if (!isValidWavFile(job.cachePath)) {
              while (!stopRequested_ && st == "processing" &&
                     static_cast<size_t>(job.chunkIdx) >= readySegs) {
                for (int w = 0; w < 8 && !stopRequested_; ++w) vTaskDelay(pdMS_TO_TICKS(100));
                std::string stResp;
                if (http.get(baseUrl + "/v2/chapters/" + chKey + "/status",
                             [&](const uint8_t* d, size_t l) -> bool {
                               if (stResp.size() + l < 2048) stResp.append(reinterpret_cast<const char*>(d), l);
                               return !stopRequested_;
                             }) == 200) {
                  JsonDocument sdoc;
                  if (!deserializeJson(sdoc, stResp)) {
                    st = sdoc["status"] | "";
                    readySegs = sdoc["ready_segments"] | readySegs;
                  }
                }
              }
              const std::string segUrl =
                  baseUrl + "/v2/chapters/" + chKey + "/seg/" + std::to_string(job.chunkIdx) + ".wav";
              if (fetchToSd(segUrl, job.cachePath, true)) {
                ++doneCount;
              } else if (!stopRequested_) {
                const bool mOk = fetchToSd(baseUrl + "/v2/chapters/" + chKey + "/alignment.map", v2MapPath, false);
                const bool wOk = mOk && fetchToSd(baseUrl + "/v2/chapters/" + chKey + "/audio.wav", v2WavPath, true);
                if (wOk) {
                  if (!firstPageReady_.load() && waitingForFirstPage_.load()) {
                    std::vector<AlignmentEntry> aligns;
                    if (parseAlignmentMapFile(v2MapPath, aligns)) {
                      size_t seekOff = 0;
                      uint32_t seekMs = 0;
                      for (const auto& al : aligns) {
                        if (al.endByte > v2StartOffset) {
                          seekOff = al.dataOffset;
                          seekMs = al.msStart;
                          break;
                        }
                      }
                      std::lock_guard<std::mutex> lock(mutex_);
                      playlist_.clear();
                      playlistIdx_ = 0;
                      inFlightPaths_.clear();
                      waitingForFirstPage_ = false;
                      waitingForPrebuffer_ = false;
                      waitingForNextChunk_ = false;
                      wholeChapterMode_ = true;
                      wholeChapterSpine_ = v2Spine;
                      wholeChapterWavPath_ = v2WavPath;
                      wholeChapterStartOffset_ = seekOff;
                      wholeChapterStartMs_ = seekMs;
                      wholeChapterDurationMs_ = durMs > 0 ? durMs : (aligns.back().msStart + 5000u);
                      chapterAlignment_ = std::move(aligns);
                      preCookSpinePending_ = v2Spine + 1;
                      wholeChapterReady_ = true;
                    }
                  } else {
                    std::lock_guard<std::mutex> lock(mutex_);
                    pendingWholeHandoff_ = true;
                    wholeChapterWavPath_ = v2WavPath;
                    pendingWholeMapPath_ = v2MapPath;
                    wholeChapterSpine_ = v2Spine;
                    wholeChapterDurationMs_ = durMs;
                    preCookSpinePending_ = v2Spine + 1;
                  }
                  break;
                }
              }
            } else {
              ++doneCount;
            }
            markReadyIfTarget(job.cachePath);
            updatePrebufferProgress();
            removeInFlight(job.cachePath);
            job.text.clear();
            job.text.shrink_to_fit();
            if (!preCookQueued && firstPageReady_.load()) {
              preCookQueued = true;
              std::lock_guard<std::mutex> lock(mutex_);
              preCookSpinePending_ = v2Spine + 1;
            }
          }
          {
            std::lock_guard<std::mutex> lock(mutex_);
            inFlightPaths_.clear();
          }
          http.close();
          if (broughtUpWifi) {
            HalClock::wifiOff(/*skipNtpSync=*/true);
            WiFi.disconnect(false);
            WiFi.mode(WIFI_OFF);
          }
          return;
        }
      }
    }
  }

  if (waitingForFirstPage_) {
    if (!updatePrebufferProgress()) {
      setStatus(Phase::LoadingAudio, tr(STR_TTS_DOWNLOADING_AUDIO));
    }
  }

  for (auto& job : jobs) {
    if (stopRequested_) break;
    if (job.text.empty()) {
      removeInFlight(job.cachePath);
      continue;
    }
    if (isValidWavFile(job.cachePath)) {
      markReadyIfTarget(job.cachePath);
      updatePrebufferProgress();
      ++doneCount;
      removeInFlight(job.cachePath);
      continue;
    }
    if (WiFi.status() != WL_CONNECTED && ensureWifiConnected() <= 0) {
      if (waitingForFirstPage_) {
        waitingForFirstPage_ = false;
        waitingForPrebuffer_ = false;
        waitingForNextChunk_ = false;
        active_ = audio_.isPlaying();
        setStatus(Phase::Error, tr(STR_TTS_ERR_WIFI_CONNECT));
      }
      break;
    }
    if (waitingForFirstPage_ && isTargetFirst(job.cachePath) && !waitingForPrebuffer_) {
      setStatus(Phase::LoadingAudio, tr(STR_TTS_DOWNLOADING_AUDIO));
    }

    ensureCacheDirs(job.cachePath);
    const std::string tmpPath = job.cachePath + ".tmp";
    Storage.remove(tmpPath.c_str());

    char speedBuf[12];
    snprintf(speedBuf, sizeof(speedBuf), "%u.%02u", static_cast<unsigned>(speedX100 / 100),
             static_cast<unsigned>(speedX100 % 100));

    JsonDocument doc;
    doc["text"] = job.text;
    doc["voice"] = voice;
    doc["rate"] = rate;
    doc["speed"] = speedBuf;
    doc["emotion_level"] = static_cast<int>(emotionLevel);
    doc["scene_tone"] = sceneTone;
    doc["voice_variance"] = voiceVariance;
    doc["format"] = "adpcm";
    if (!job.bookId.empty()) doc["book_id"] = job.bookId;
    doc["chapter_id"] = job.spine;
    std::string payload;
    serializeJson(doc, payload);

    size_t totalBytes = 0;
    bool headerOk = true;
    int status = -1;
    for (int attempt = 0; attempt < 3 && !stopRequested_; ++attempt) {
      HalFile outFile = Storage.open(tmpPath.c_str(), O_RDWR | O_CREAT | O_TRUNC);
      if (!outFile) {
        LOG_ERR("TTS", "Failed to open %s", tmpPath.c_str());
        break;
      }
      totalBytes = 0;
      headerOk = true;
      uint8_t firstFour[4] = {};
      status = http.post(baseUrl + "/tts", payload, [&](const uint8_t* data, size_t len) -> bool {
        if (stopRequested_) return false;
        if (len == 0) return true;
        for (size_t i = 0; i < 4 && totalBytes + i < 4 && i < len; ++i) {
          firstFour[totalBytes + i] = data[i];
        }
        totalBytes += len;
        if (totalBytes >= 4 && memcmp(firstFour, "RIFF", 4) != 0) {
          headerOk = false;
          // Drain error body cleanly so http.post() returns the real HTTP status (not ERR_ABORTED).
          return true;
        }
        if (!headerOk) return true;
        return outFile.write(data, len) == len;
      });
      outFile.close();
      if (status == 200 && headerOk && totalBytes > 44) break;
      Storage.remove(tmpPath.c_str());
      http.close();
      if (attempt < 2 && (status < 0 || status >= 500 || (status == 200 && !headerOk)) && !stopRequested_) {
        LOG_INF("TTS", "Retrying HTTP %d (%d/3) for %s", status, attempt + 1, job.cachePath.c_str());
        vTaskDelay(pdMS_TO_TICKS(attempt == 0 ? 600 : 1200));
        continue;
      }
      break;
    }

    if (status == 200 && headerOk && totalBytes > 44 && !stopRequested_) {
      Storage.remove(job.cachePath.c_str());
      if (Storage.rename(tmpPath.c_str(), job.cachePath.c_str())) {
        ++doneCount;
        markReadyIfTarget(job.cachePath);
        updatePrebufferProgress();
        if (!active_) {
          char msg[64];
          snprintf(msg, sizeof(msg), tr(STR_TTS_PREFETCH_PROGRESS), static_cast<unsigned>(doneCount),
                   static_cast<unsigned>(jobs.size()));
          {
            std::lock_guard<std::mutex> lock(mutex_);
            statusText_ = msg;
            phase_.store(Phase::Prefetching);
          }
          if (doneCount == 1 || doneCount == jobs.size() || (doneCount % 4 == 0)) {
            statusSeq_.fetch_add(1);
          }
        }
      } else {
        Storage.remove(tmpPath.c_str());
      }
    } else {
      Storage.remove(tmpPath.c_str());
      lastHttpStatus = status;
      LOG_ERR("TTS", "HTTP %d bytes=%u for %s", status, static_cast<unsigned>(totalBytes), job.cachePath.c_str());
      if (status == 403) {
        TTS_SETTINGS.setAccountTier(TtsSettingsStore::TIER_FREE);
        TTS_SETTINGS.setOpenQuota(TTS_SETTINGS.getOpenQuotaLimit(), TTS_SETTINGS.getOpenQuotaLimit());
        TTS_SETTINGS.saveToFile();
        waitingForFirstPage_ = false;
        waitingForPrebuffer_ = false;
        waitingForNextChunk_ = false;
        active_ = false;
        setStatus(Phase::Error, tr(STR_TTS_ERR_QUOTA_403));
        removeInFlight(job.cachePath);
        break;
      }
      if (status == 401) {
        waitingForFirstPage_ = false;
        waitingForPrebuffer_ = false;
        waitingForNextChunk_ = false;
        active_ = false;
        setStatus(Phase::Error, tr(STR_TTS_ERR_NO_KEY));
        removeInFlight(job.cachePath);
        break;
      }
      if (waitingForFirstPage_ && isTargetFirst(job.cachePath)) {
        char msg[64];
        if (status < 0) {
          snprintf(msg, sizeof(msg), tr(STR_TTS_ERR_SERVER), status);
        } else {
          snprintf(msg, sizeof(msg), tr(STR_TTS_ERR_SERVER), status);
        }
        waitingForFirstPage_ = false;
        waitingForPrebuffer_ = false;
        waitingForNextChunk_ = false;
        active_ = false;
        setStatus(Phase::Error, msg);
        removeInFlight(job.cachePath);
        break;
      }
    }
    removeInFlight(job.cachePath);
    job.text.clear();
    job.text.shrink_to_fit();
    vTaskDelay(pdMS_TO_TICKS(30));
  }

  {
    std::lock_guard<std::mutex> lock(mutex_);
    inFlightPaths_.clear();
  }
  if (waitingForFirstPage_ && !stopRequested_) {
    std::string targetPath;
    std::string fallbackPath;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (waitingForFirstPage_) {
        targetPath = activeFirstPath_;
        if (waitingForPrebuffer_ && prebufferStartIdx_ < playlist_.size()) {
          fallbackPath = playlist_[prebufferStartIdx_].cachePath;
        }
      }
    }
    if (!targetPath.empty() && isValidWavFile(targetPath)) {
      markReadyIfTarget(targetPath);
    } else if (!fallbackPath.empty() && isValidWavFile(fallbackPath)) {
      std::lock_guard<std::mutex> lock(mutex_);
      if (waitingForFirstPage_) firstPageReady_ = true;
    } else if (!targetPath.empty()) {
      LOG_ERR("TTS", "Prebuffer ended without target (lastHttp=%d, done=%u/%u)", lastHttpStatus,
              static_cast<unsigned>(doneCount), static_cast<unsigned>(jobs.size()));
      std::lock_guard<std::mutex> lock(mutex_);
      if (waitingForFirstPage_ && activeFirstPath_ == targetPath) {
        waitingForFirstPage_ = false;
        waitingForPrebuffer_ = false;
        waitingForNextChunk_ = false;
        active_ = false;
        if (lastHttpStatus != 0) {
          char msg[64];
          snprintf(msg, sizeof(msg), tr(STR_TTS_ERR_SERVER), lastHttpStatus);
          statusText_ = msg;
        } else {
          statusText_ = tr(STR_TTS_ERR_UNEXPECTED);
        }
        phase_.store(Phase::Error);
        statusSeq_.fetch_add(1);
      }
    }
  }
  if (!stopRequested_ && doneCount > 0 && !active_) {
    char msg[80];
    snprintf(msg, sizeof(msg), tr(STR_TTS_PREFETCH_DONE_COUNT), static_cast<unsigned>(doneCount),
             static_cast<unsigned>(jobs.size()));
    {
      std::lock_guard<std::mutex> lock(mutex_);
      prefetchDoneText_ = msg;
    }
    prefetchDoneSeq_.fetch_add(1);
    setStatus(Phase::PrefetchDone, msg);
  }
  http.close();
  if (broughtUpWifi) {
    HalClock::wifiOff(/*skipNtpSync=*/true);
    WiFi.disconnect(false);
    WiFi.mode(WIFI_OFF);
  }
}

void TtsEngine::tick() {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO
  if (offlineChapterMode_) {
    if (!active_.load() || stopRequested_.load()) return;
    if (audio_.isPaused()) return;
    if (offlineRunner_) {
      const auto hl = offlineRunner_->currentHighlight();
      if (hl.valid) {
        publishChapterHighlight(hl.spine, hl.startByte, hl.endByte, offlinePageEndBytes_);
        std::lock_guard<std::mutex> lock(mutex_);
        if (hl.page != lastNotifiedPage_ || hl.spine != lastNotifiedSpine_) {
          navTargetSpine_ = hl.spine;
          navTargetPage_ = hl.page;
          hasNavTarget_ = true;
          lastNotifiedSpine_ = hl.spine;
          lastNotifiedPage_ = hl.page;
        }
      }
      if (offlineRunner_->takeChapterFinished()) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (playlistEof_) {
          offlineChapterMode_ = false;
          active_ = false;
          setStatus(Phase::Idle, "");
        } else if (!refillRequested_) {
          refillRequested_ = true;
          tailSpine_ = offlineSpine_ + 1;
          tailNextChunkIdx_ = 0;
        }
      }
    }
    return;
  }
#endif
  if (audio_.isPaused()) return;

  if (wholeChapterReady_.exchange(false) && !stopRequested_ && active_) {
    if (!startAudioFileAtOffset(wholeChapterWavPath_, wholeChapterStartOffset_, wholeChapterStartMs_)) {
      active_ = false;
      wholeChapterMode_ = false;
      setStatus(Phase::Error, tr(STR_TTS_OPEN_FAILED));
      return;
    }
    setStatus(Phase::Playing, "");
  }

  if (wholeChapterMode_ && active_ && !stopRequested_ && audio_.isPlaying()) {
    const uint32_t ms = audio_.playedMs();
    size_t bytePos = 0;
    size_t byteEnd = 0;
    bool foundAlign = false;
    int hlSpine = -1;
    std::vector<size_t> hlPageEnds;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      for (const auto& al : chapterAlignment_) {
        if (al.msStart <= ms) {
          bytePos = al.startByte;
          byteEnd = al.endByte;
          foundAlign = true;
        } else {
          break;
        }
      }
      if (foundAlign && !chapterPageEndBytes_.empty()) {
        hlSpine = wholeChapterSpine_;
        hlPageEnds = chapterPageEndBytes_;
        int targetPage = static_cast<int>(chapterPageEndBytes_.size()) - 1;
        for (size_t p = 0; p < chapterPageEndBytes_.size(); ++p) {
          if (chapterPageEndBytes_[p] > bytePos) {
            targetPage = static_cast<int>(p);
            break;
          }
        }
        if (targetPage != lastNotifiedPage_ || wholeChapterSpine_ != lastNotifiedSpine_) {
          navTargetSpine_ = wholeChapterSpine_;
          navTargetPage_ = targetPage;
          hasNavTarget_ = true;
          lastNotifiedSpine_ = wholeChapterSpine_;
          lastNotifiedPage_ = targetPage;
        }
      }
    }
    if (foundAlign && hlSpine >= 0) {
      publishChapterHighlight(hlSpine, bytePos, byteEnd, hlPageEnds);
    }
    if (wholeChapterDurationMs_ > 0 && ms + 60000u >= wholeChapterDurationMs_ && !nextChapterKey_.empty() &&
        !nextChapterDownloadRequested_ && !prefetching_.load()) {
      nextChapterDownloadRequested_ = true;
      struct DlArgs {
        TtsEngine* self;
        std::string key;
        std::string wavPath;
        std::string mapPath;
      };
      auto* dl = new (std::nothrow) DlArgs{this, nextChapterKey_, nextChapterWavPath_, nextChapterMapPath_};
      if (dl) {
        prefetching_ = true;
        auto dlEntry = [](void* raw) {
          auto* a = static_cast<DlArgs*>(raw);
          TtsEngine* self = a->self;
          const std::string key = std::move(a->key);
          const std::string wPath = std::move(a->wavPath);
          const std::string mPath = std::move(a->mapPath);
          delete a;
          HalPowerManager::Lock powerLock;
          bool broughtUpWifi = false;
          if (WiFi.status() != WL_CONNECTED) {
            auto& wifiStore = WifiCredentialStore::getInstance();
            if (wifiStore.getCredentials().empty()) wifiStore.loadFromFile();
            if (!wifiStore.getCredentials().empty()) {
              if (WiFi.getMode() != WIFI_STA) WiFi.mode(WIFI_STA);
              WiFi.setSleep(WIFI_PS_NONE);
              for (const auto& c : wifiStore.getCredentials()) {
                if (self->stopRequested_ || c.ssid.empty()) continue;
                WiFi.begin(c.ssid.c_str(), c.password.c_str());
                const unsigned long deadline = millis() + 20000UL;
                while (millis() < deadline && !self->stopRequested_) {
                  if (WiFi.status() == WL_CONNECTED) {
                    broughtUpWifi = true;
                    break;
                  }
                  vTaskDelay(pdMS_TO_TICKS(150));
                }
                if (WiFi.status() == WL_CONNECTED) break;
              }
            }
          }
          if (WiFi.status() == WL_CONNECTED && !self->stopRequested_) {
            crosspoint::SecureHttpClient http;
            http.setTimeout(60000);
            http.setAllowInsecureFallback(true);
            const std::string apiKey = TTS_SETTINGS.getApiKey();
            if (!apiKey.empty()) http.addHeader("Authorization", "Bearer " + apiKey);
            http.addHeader("X-Device-Id", deviceId());
            const std::string base = TTS_SETTINGS.getServerUrl();
            auto fetchTo = [&](const std::string& url, const std::string& dst, const bool wavCheck) -> bool {
              ensureCacheDirs(dst);
              const std::string tmp = dst + ".tmp";
              HalFile f = Storage.open(tmp.c_str(), O_RDWR | O_CREAT | O_TRUNC);
              if (!f) return false;
              size_t total = 0;
              uint8_t four[4] = {};
              bool hdrOk = true;
              const int rc = http.get(url, [&](const uint8_t* d, size_t l) -> bool {
                if (self->stopRequested_) return false;
                if (wavCheck) {
                  for (size_t i = 0; i < 4 && total + i < 4 && i < l; ++i) four[total + i] = d[i];
                  if (total + l >= 4 && memcmp(four, "RIFF", 4) != 0) hdrOk = false;
                }
                total += l;
                return hdrOk && f.write(d, l) == l;
              });
              f.close();
              if (rc == 200 && hdrOk && total > 0) {
                Storage.remove(dst.c_str());
                return Storage.rename(tmp.c_str(), dst.c_str());
              }
              Storage.remove(tmp.c_str());
              return false;
            };
            const bool mOk = fetchTo(base + "/v2/chapters/" + key + "/alignment.map", mPath, false);
            const bool wOk = mOk && fetchTo(base + "/v2/chapters/" + key + "/audio.wav", wPath, true);
            http.close();
            if (wOk) {
              std::lock_guard<std::mutex> lock(self->mutex_);
              self->nextChapterDownloaded_ = true;
              LOG_INF("TTS", "Downloaded pre-cooked Ch.%d to SD", self->nextChapterSpine_);
            }
          }
          if (broughtUpWifi) {
            HalClock::wifiOff(/*skipNtpSync=*/true);
            WiFi.disconnect(false);
            WiFi.mode(WIFI_OFF);
          }
          self->prefetching_ = false;
          vTaskDelete(nullptr);
        };
        if (xTaskCreatePinnedToCore(dlEntry, "tts_v2dl", 5120, dl, 1, &prefetchTask_, 0) != pdPASS) {
          delete dl;
          prefetching_ = false;
        }
      }
    }
  }

  std::string pathToPlay;
  bool emitNavAfterStart = false;
  bool emitCrossAfterStart = false;
  int nextSpine = -1;
  int nextPage = -1;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (waitingForFirstPage_ && firstPageReady_) {
      firstPageReady_ = false;
      waitingForFirstPage_ = false;
      if (waitingForPrebuffer_) {
        waitingForPrebuffer_ = false;
        if (!playlist_.empty() && prebufferStartIdx_ < playlist_.size()) {
          pathToPlay = isValidWavFile(playlist_[prebufferStartIdx_].cachePath) ? playlist_[prebufferStartIdx_].cachePath
                                                                              : activeFirstPath_;
        } else {
          pathToPlay = activeFirstPath_;
        }
        if (waitingForNextChunk_ && playlistIdx_ < playlist_.size()) {
          waitingForNextChunk_ = false;
          const auto& cur = playlist_[playlistIdx_];
          if (cur.spine != lastNotifiedSpine_ || cur.page != lastNotifiedPage_) {
            nextSpine = cur.spine;
            nextPage = cur.page;
            emitNavAfterStart = true;
            if (cur.spine != lastNotifiedSpine_) emitCrossAfterStart = true;
            lastNotifiedSpine_ = cur.spine;
            lastNotifiedPage_ = cur.page;
          }
        }
      } else {
        pathToPlay = activeFirstPath_;
        if (waitingForNextChunk_ && playlistIdx_ < playlist_.size()) {
          waitingForNextChunk_ = false;
          const auto& cur = playlist_[playlistIdx_];
          if (cur.spine != lastNotifiedSpine_ || cur.page != lastNotifiedPage_) {
            nextSpine = cur.spine;
            nextPage = cur.page;
            emitNavAfterStart = true;
            if (cur.spine != lastNotifiedSpine_) emitCrossAfterStart = true;
            lastNotifiedSpine_ = cur.spine;
            lastNotifiedPage_ = cur.page;
          }
        }
      }
    }
  }
  if (!pathToPlay.empty() && !stopRequested_ && active_) {
    if (!startAudioFile(pathToPlay)) {
      active_ = false;
      setStatus(Phase::Error, tr(STR_TTS_OPEN_FAILED));
    } else {
      setStatus(Phase::Playing, "");
      int hlSpine = -1;
      int hlPage = -1;
      size_t hlStart = 0;
      size_t hlEnd = 0;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (playlistIdx_ < playlist_.size()) {
          hlSpine = playlist_[playlistIdx_].spine;
          hlPage = playlist_[playlistIdx_].page;
          hlStart = playlist_[playlistIdx_].localStart;
          hlEnd = playlist_[playlistIdx_].localEnd;
        }
        if (emitNavAfterStart) {
          navTargetSpine_ = nextSpine;
          navTargetPage_ = nextPage;
          hasNavTarget_ = true;
          if (emitCrossAfterStart) {
            crossedSpine_ = nextSpine;
            hasChapterCrossed_ = true;
          }
        }
      }
      if (hlSpine >= 0) publishLocalHighlight(hlSpine, hlPage, hlStart, hlEnd);
    }
  }

  if (active_ && waitingForFirstPage_ && !prefetching_.load() && !firstPageReady_.load() && !stopRequested_) {
    std::string pathToCheck;
    std::string fallbackPath;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      pathToCheck = activeFirstPath_;
      if (waitingForPrebuffer_ && prebufferStartIdx_ < playlist_.size()) {
        fallbackPath = playlist_[prebufferStartIdx_].cachePath;
      }
    }
    if (!pathToCheck.empty() && isValidWavFile(pathToCheck)) {
      firstPageReady_ = true;
    } else if (!fallbackPath.empty() && isValidWavFile(fallbackPath)) {
      firstPageReady_ = true;
    } else {
      waitingForFirstPage_ = false;
      waitingForPrebuffer_ = false;
      waitingForNextChunk_ = false;
      active_ = false;
      setStatus(Phase::Error, tr(STR_TTS_ERR_UNEXPECTED));
    }
  }

  const bool nowPlaying = audio_.isPlaying();
  if (wasPlaying_ && !nowPlaying && active_ && !waitingForFirstPage_ && !stopRequested_) {
    if (wholeChapterMode_) {
      std::string nextWav;
      std::string nextMap;
      int nextSp = -1;
      std::vector<size_t> nextPages;
      uint32_t nextDur = 0;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (nextChapterDownloaded_ && nextChapterSpine_ == wholeChapterSpine_ + 1 &&
            isValidWavFile(nextChapterWavPath_)) {
          nextWav = nextChapterWavPath_;
          nextMap = nextChapterMapPath_;
          nextSp = nextChapterSpine_;
          nextPages = std::move(nextChapterPageEndBytes_);
          nextDur = nextChapterDurationMs_;
          nextChapterDownloaded_ = false;
          nextChapterDownloadRequested_ = false;
          nextChapterKey_.clear();
        }
      }
      std::vector<AlignmentEntry> nextAlign;
      if (!nextWav.empty() && parseAlignmentMapFile(nextMap, nextAlign) && startAudioFileAtOffset(nextWav, 0, 0)) {
        std::lock_guard<std::mutex> lock(mutex_);
        wholeChapterSpine_ = nextSp;
        activeSpine_ = nextSp;
        wholeChapterWavPath_ = nextWav;
        wholeChapterDurationMs_ = nextDur > 0 ? nextDur : (nextAlign.back().msStart + 5000u);
        chapterAlignment_ = std::move(nextAlign);
        chapterPageEndBytes_ = std::move(nextPages);
        navTargetSpine_ = nextSp;
        navTargetPage_ = 0;
        hasNavTarget_ = true;
        crossedSpine_ = nextSp;
        hasChapterCrossed_ = true;
        lastNotifiedSpine_ = nextSp;
        lastNotifiedPage_ = 0;
        preCookSpinePending_ = nextSp + 1;
        nextPreCookRetryMs_ = 0;
        wasPlaying_ = true;
        return;
      }
      wholeChapterMode_ = false;
      pageFinished_ = true;
      active_ = false;
      wasPlaying_ = nowPlaying;
      return;
    }

    bool usePlaylist = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      usePlaylist = !playlist_.empty();
    }

    if (usePlaylist) {
      std::string nextPath;
      int curSpine = -1;
      int curPage = -1;
      int prevSpine = -1;
      size_t curLocalStart = 0;
      size_t curLocalEnd = 0;
      bool hasNext = false;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (playlistIdx_ < playlist_.size()) prevSpine = playlist_[playlistIdx_].spine;
        if (playlistIdx_ + 1 < playlist_.size()) {
          ++playlistIdx_;
          nextPath = playlist_[playlistIdx_].cachePath;
          curSpine = playlist_[playlistIdx_].spine;
          curPage = playlist_[playlistIdx_].page;
          curLocalStart = playlist_[playlistIdx_].localStart;
          curLocalEnd = playlist_[playlistIdx_].localEnd;
          hasNext = true;
        }
      }
      if (hasNext) {
        if (isValidWavFile(nextPath) && startAudioFile(nextPath)) {
          publishLocalHighlight(curSpine, curPage, curLocalStart, curLocalEnd);
          std::lock_guard<std::mutex> lock(mutex_);
          if (curSpine != lastNotifiedSpine_ || curPage != lastNotifiedPage_) {
            navTargetSpine_ = curSpine;
            navTargetPage_ = curPage;
            hasNavTarget_ = true;
            if (prevSpine >= 0 && curSpine != prevSpine) {
              crossedSpine_ = curSpine;
              hasChapterCrossed_ = true;
            }
            lastNotifiedSpine_ = curSpine;
            lastNotifiedPage_ = curPage;
          }
          wasPlaying_ = true;
          return;
        }
        bool inFlight = false;
        size_t rebufGoal = 1;
        size_t rebufReady = 0;
        if (prefetching_.load()) {
          std::lock_guard<std::mutex> lock(mutex_);
          for (const auto& p : inFlightPaths_) {
            if (p == nextPath) {
              inFlight = true;
              break;
            }
          }
          if (inFlight) {
            const size_t rebufEnd = std::min<size_t>(playlistIdx_ + 3, playlist_.size());
            size_t targetIdx = playlistIdx_;
            for (size_t idx = playlistIdx_; idx < rebufEnd; ++idx) {
              const std::string& candPath = playlist_[idx].cachePath;
              for (const auto& ip : inFlightPaths_) {
                if (ip == candPath) {
                  targetIdx = idx;
                  break;
                }
              }
            }
            prebufferStartIdx_ = playlistIdx_;
            prebufferGoalCount_ = rebufEnd - playlistIdx_;
            prebufferTargetIdx_ = targetIdx;
            rebufGoal = prebufferGoalCount_;
            activeFirstPath_ = playlist_[targetIdx].cachePath;
            firstPageReady_ = false;
            waitingForPrebuffer_ = true;
            waitingForFirstPage_ = true;
            waitingForNextChunk_ = true;
          }
        }
        if (inFlight) {
          size_t endIdx = 0;
          std::vector<std::string> checkPaths;
          {
            std::lock_guard<std::mutex> lock(mutex_);
            endIdx = std::min(prebufferStartIdx_ + prebufferGoalCount_, playlist_.size());
            for (size_t idx = prebufferStartIdx_; idx < endIdx; ++idx) {
              checkPaths.push_back(playlist_[idx].cachePath);
            }
          }
          for (const auto& cp : checkPaths) {
            if (isValidWavFile(cp)) ++rebufReady;
          }
          char msg[64];
          snprintf(msg, sizeof(msg), tr(STR_TTS_PREBUFFER_PROGRESS), static_cast<unsigned>(rebufReady),
                   static_cast<unsigned>(rebufGoal));
          setStatus(Phase::LoadingAudio, msg);
          if (rebufReady >= rebufGoal) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (waitingForFirstPage_ && waitingForPrebuffer_) {
              firstPageReady_ = true;
            }
          }
          wasPlaying_ = false;
          return;
        }
      }
      bool tryWholeHandoff = false;
      std::string hwWav, hwMap;
      int hwChunkIdx = 0;
      int hwSpine = -1;
      uint32_t hwDur = 0;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pendingWholeHandoff_ && playlistIdx_ < playlist_.size() && isValidWavFile(wholeChapterWavPath_)) {
          tryWholeHandoff = true;
          pendingWholeHandoff_ = false;
          hwWav = wholeChapterWavPath_;
          hwMap = pendingWholeMapPath_;
          hwChunkIdx = playlist_[playlistIdx_].chunkIdx;
          hwSpine = wholeChapterSpine_;
          hwDur = wholeChapterDurationMs_;
        }
      }
      if (tryWholeHandoff) {
        std::vector<AlignmentEntry> aligns;
        if (parseAlignmentMapFile(hwMap, aligns)) {
          const size_t idx =
              std::min<size_t>(static_cast<size_t>(std::max(0, hwChunkIdx)), aligns.size() - 1);
          const size_t seekOff = aligns[idx].dataOffset;
          const uint32_t seekMs = aligns[idx].msStart;
          if (startAudioFileAtOffset(hwWav, seekOff, seekMs)) {
            std::lock_guard<std::mutex> lock(mutex_);
            playlist_.clear();
            playlistIdx_ = 0;
            wholeChapterMode_ = true;
            wholeChapterSpine_ = hwSpine;
            wholeChapterDurationMs_ = hwDur > 0 ? hwDur : (aligns.back().msStart + 5000u);
            chapterAlignment_ = std::move(aligns);
            wasPlaying_ = true;
            return;
          }
        }
      }
      {
        std::lock_guard<std::mutex> lock(mutex_);
        playlist_.clear();
        playlistIdx_ = 0;
      }
      pageFinished_ = true;
      active_ = false;
      wasPlaying_ = nowPlaying;
      return;
    }
    std::string nextChunkPath;
    bool hasNextChunk = false;
    size_t chunkDisplayIdx = 0;
    size_t chunkTotal = 0;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (activeChunkIdx_ + 1 < activePageChunks_.size()) {
        ++activeChunkIdx_;
        nextChunkPath = activePageChunks_[activeChunkIdx_];
        hasNextChunk = true;
        chunkDisplayIdx = activeChunkIdx_ + 1;
        chunkTotal = activePageChunks_.size();
      } else {
        chunkTotal = activePageChunks_.size();
      }
    }

    if (hasNextChunk) {
      LOG_INF("TTS", "Advancing chunk %u/%u: %s", static_cast<unsigned>(chunkDisplayIdx),
              static_cast<unsigned>(chunkTotal), nextChunkPath.c_str());
      if (isValidWavFile(nextChunkPath) && startAudioFile(nextChunkPath)) {
        wasPlaying_ = true;
        return;
      }
      bool inFlight = false;
      if (prefetching_.load()) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& p : inFlightPaths_) {
          if (p == nextChunkPath) {
            inFlight = true;
            break;
          }
        }
        if (inFlight) {
          activeFirstPath_ = nextChunkPath;
          firstPageReady_ = false;
          waitingForFirstPage_ = true;
        }
      }
      if (inFlight) {
        setStatus(Phase::LoadingAudio, tr(STR_TTS_DOWNLOADING_AUDIO));
        if (isValidWavFile(nextChunkPath)) {
          std::lock_guard<std::mutex> lock(mutex_);
          if (waitingForFirstPage_ && activeFirstPath_ == nextChunkPath) {
            firstPageReady_ = true;
          }
        }
        wasPlaying_ = false;
        return;
      }
      // Chunk missing & not in flight: try any remaining cached chunk, else finish page cleanly.
      bool startedLater = false;
      while (true) {
        std::string cand;
        {
          std::lock_guard<std::mutex> lock(mutex_);
          if (activeChunkIdx_ + 1 < activePageChunks_.size()) {
            ++activeChunkIdx_;
            cand = activePageChunks_[activeChunkIdx_];
          }
        }
        if (cand.empty()) break;
        if (isValidWavFile(cand) && startAudioFile(cand)) {
          startedLater = true;
          break;
        }
      }
      if (startedLater) {
        wasPlaying_ = true;
        return;
      }
    }

    LOG_INF("TTS", "Page audio finished (all %u chunks)", static_cast<unsigned>(chunkTotal));
    pageFinished_ = true;
    active_ = false;
  }
  wasPlaying_ = nowPlaying;
}

bool TtsEngine::takePageFinished() { return pageFinished_.exchange(false); }

void TtsEngine::stopPrefetchTask() {
  stopRequested_ = true;
  for (int i = 0; i < 300 && prefetching_.load(); ++i) {
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void TtsEngine::stop() {
  stopPrefetchTask();
#if FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO
  if (offlineRunner_) offlineRunner_->stop(audio_);
#endif
  audio_.setNextSourceCallback(nullptr);
  active_ = false;
  waitingForFirstPage_ = false;
  waitingForPrebuffer_ = false;
  prebufferReady_ = false;
  waitingForNextChunk_ = false;
  firstPageReady_ = false;
  pageFinished_ = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    playlist_.clear();
    playlistIdx_ = 0;
    tailSpine_ = -1;
    tailNextChunkIdx_ = 0;
    refillRequested_ = false;
    playlistEof_ = false;
    nextRefillRetryMs_ = 0;
    wholeChapterMode_ = false;
    wholeChapterReady_ = false;
    wholeChapterSpine_ = -1;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO
    offlineChapterMode_ = false;
    offlineSpine_ = -1;
    offlinePageEndBytes_.clear();
#endif
    activeHighlight_ = {};
    readingSpine_ = -1;
    readingPage_ = -1;
    chapterAlignment_.clear();
    chapterPageEndBytes_.clear();
    preCookSpinePending_ = -1;
    nextPreCookRetryMs_ = 0;
    nextChapterKey_.clear();
    nextChapterDownloaded_ = false;
    nextChapterDownloadRequested_ = false;
    pendingWholeHandoff_ = false;
    pendingWholeMapPath_.clear();
    pendingV2Text_.clear();
    pendingV2Text_.shrink_to_fit();
    activePageChunks_.clear();
    hasNavTarget_ = false;
    hasChapterCrossed_ = false;
  }
  audio_.stop();
  wasPlaying_ = false;
  setStatus(Phase::Idle, tr(STR_TTS_CANCELLED));
}

void TtsEngine::pause() {
  if (!active_.load()) return;
  audio_.setPaused(true);
  setStatus(Phase::Paused, "Đã tạm dừng");
}

void TtsEngine::resume() {
  if (!active_.load()) return;
  audio_.setPaused(false);
  setStatus(Phase::Playing, "Đang đọc...");
}

void TtsEngine::togglePause() {
  if (!active_.load()) return;
  if (audio_.isPaused()) {
    resume();
  } else {
    pause();
  }
}

void TtsEngine::setVolume(const uint8_t vol) {
  TTS_SETTINGS.setVolume(vol);
  audio_.setVolume(TTS_SETTINGS.getVolume());
}

void TtsEngine::setSpeedX100(const uint16_t speedX100) {
  TTS_SETTINGS.setSpeedX100(speedX100);
  audio_.setSpeed(static_cast<float>(TTS_SETTINGS.getSpeedX100()) / 100.0f);
}

TtsEngine::~TtsEngine() = default;

void TtsEngine::publishChapterHighlight(const int spine, const size_t chStartByte, const size_t chEndByte,
                                        const std::vector<size_t>& pageEndBytes) {
  int targetPage = pageEndBytes.empty() ? 0 : static_cast<int>(pageEndBytes.size()) - 1;
  for (size_t p = 0; p < pageEndBytes.size(); ++p) {
    if (pageEndBytes[p] > chStartByte) {
      targetPage = static_cast<int>(p);
      break;
    }
  }
  size_t pageBase = 0;
  if (targetPage > 0 && static_cast<size_t>(targetPage - 1) < pageEndBytes.size()) {
    pageBase = pageEndBytes[static_cast<size_t>(targetPage - 1)] + 1;
  }
  const size_t localStart = chStartByte > pageBase ? (chStartByte - pageBase) : 0;
  const size_t localEnd = chEndByte > pageBase ? (chEndByte - pageBase) : 0;
  publishLocalHighlight(spine, targetPage, localStart, localEnd);
}

void TtsEngine::publishLocalHighlight(const int spine, const int page, const size_t localStart,
                                      const size_t localEnd) {
  std::lock_guard<std::mutex> lock(mutex_);
  readingSpine_ = spine;
  readingPage_ = page;
  if (activeHighlight_.valid && activeHighlight_.spine == spine && activeHighlight_.page == page &&
      activeHighlight_.localStart == localStart && activeHighlight_.localEnd == localEnd) {
    return;
  }
  activeHighlight_.spine = spine;
  activeHighlight_.page = page;
  activeHighlight_.localStart = localStart;
  activeHighlight_.localEnd = localEnd;
  activeHighlight_.seq++;
  activeHighlight_.valid = (spine >= 0 && localEnd > localStart);
}

TtsEngine::ActiveHighlight TtsEngine::activeHighlight() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return activeHighlight_;
}

bool TtsEngine::readingPosition(int& outSpine, int& outPage) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (readingSpine_ < 0 || readingPage_ < 0) return false;
  outSpine = readingSpine_;
  outPage = readingPage_;
  return true;
}

bool TtsEngine::isBtConnected() const {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  return freeink::metalio::isBtConnected();
#else
  return false;
#endif
}

std::string TtsEngine::statusText() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return statusText_;
}

bool TtsEngine::removeDirRecursive(const std::string& path) {
  HalFile dir = Storage.open(path.c_str());
  if (!dir || !dir.isDirectory()) return Storage.remove(path.c_str());
  std::vector<std::string> children;
  char name[128];
  while (true) {
    HalFile entry = dir.openNextFile();
    if (!entry) break;
    if (entry.getName(name, sizeof(name)) > 0 && name[0] != '\0') {
      children.push_back(path + "/" + name);
    }
    entry.close();
  }
  dir.close();
  for (const auto& child : children) {
    removeDirRecursive(child);
  }
  return Storage.rmdir(path.c_str());
}

uint64_t TtsEngine::dirSizeBytes(const std::string& path) {
  HalFile dir = Storage.open(path.c_str());
  if (!dir) return 0;
  if (!dir.isDirectory()) return dir.fileSize();
  uint64_t total = 0;
  char name[128];
  while (true) {
    HalFile entry = dir.openNextFile();
    if (!entry) break;
    const bool isDir = entry.isDirectory();
    const size_t sz = isDir ? 0 : entry.fileSize();
    const size_t nlen = entry.getName(name, sizeof(name));
    entry.close();
    if (isDir && nlen > 0) {
      total += dirSizeBytes(path + "/" + name);
    } else {
      total += sz;
    }
  }
  dir.close();
  return total;
}

uint64_t TtsEngine::cacheUsageBytes() const { return dirSizeBytes(kTtsCacheRoot); }

size_t TtsEngine::clearCache() {
  stop();
  HalFile root = Storage.open(kTtsCacheRoot);
  if (!root || !root.isDirectory()) return 0;
  std::vector<std::string> children;
  char name[128];
  while (true) {
    HalFile entry = root.openNextFile();
    if (!entry) break;
    if (entry.getName(name, sizeof(name)) > 0) children.push_back(std::string(kTtsCacheRoot) + "/" + name);
    entry.close();
  }
  root.close();
  size_t removed = 0;
  for (const auto& c : children) {
    if (removeDirRecursive(c)) ++removed;
  }
  return removed;
}

void TtsEngine::pruneRollingChapters(const std::string& bookHash, const int currentSpine) {
  const std::string bookDir = std::string(kTtsCacheRoot) + "/" + bookHash;
  HalFile dir = Storage.open(bookDir.c_str());
  if (!dir || !dir.isDirectory()) return;
  const int keepCount = TTS_SETTINGS.getKeepRollingChapters();
  std::vector<std::string> toDelete;
  char name[128];
  while (true) {
    HalFile entry = dir.openNextFile();
    if (!entry) break;
    const bool isDir = entry.isDirectory();
    const size_t nlen = entry.getName(name, sizeof(name));
    entry.close();
    if (isDir && nlen > 0) {
      const int ch = parseChapterNumber(name);
      if (ch >= 0 && (ch < currentSpine || ch >= currentSpine + keepCount)) {
        toDelete.push_back(bookDir + "/" + name);
      }
    }
  }
  dir.close();
  for (const auto& p : toDelete) {
    LOG_INF("TTS", "Auto-pruning chapter cache %s", p.c_str());
    removeDirRecursive(p);
  }
}

void TtsEngine::enforceMaxStorage(const std::string& activeBookHash, const int activeSpine) {
  const uint64_t limitBytes = static_cast<uint64_t>(TTS_SETTINGS.getMaxStorageMb()) * 1024ULL * 1024ULL;
  uint64_t total = dirSizeBytes(kTtsCacheRoot);
  if (total <= limitBytes) return;

  HalFile root = Storage.open(kTtsCacheRoot);
  if (!root || !root.isDirectory()) return;
  std::vector<std::string> otherBooks;
  char name[128];
  while (true) {
    HalFile entry = root.openNextFile();
    if (!entry) break;
    const size_t nlen = entry.getName(name, sizeof(name));
    entry.close();
    if (nlen > 0 && activeBookHash != name) {
      otherBooks.push_back(std::string(kTtsCacheRoot) + "/" + name);
    }
  }
  root.close();
  for (const auto& b : otherBooks) {
    if (total <= limitBytes) break;
    const uint64_t sz = dirSizeBytes(b);
    if (removeDirRecursive(b)) total = total > sz ? total - sz : 0;
  }

  if (total > limitBytes) {
    const std::string activeCh = "ch_" + std::to_string(activeSpine);
    const std::string bookDir = std::string(kTtsCacheRoot) + "/" + activeBookHash;
    HalFile dir = Storage.open(bookDir.c_str());
    if (dir && dir.isDirectory()) {
      std::vector<std::string> otherChapters;
      while (true) {
        HalFile entry = dir.openNextFile();
        if (!entry) break;
        const size_t nlen = entry.getName(name, sizeof(name));
        entry.close();
        if (nlen > 0 && activeCh != name) otherChapters.push_back(bookDir + "/" + name);
      }
      dir.close();
      for (const auto& ch : otherChapters) {
        if (total <= limitBytes) break;
        const uint64_t sz = dirSizeBytes(ch);
        if (removeDirRecursive(ch)) total = total > sz ? total - sz : 0;
      }
    }
  }
}
