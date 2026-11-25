#include "TtsEngine.h"

#include <ArduinoJson.h>
#include <BoardConfig.h>
#include <Epub/Page.h>
#include <Epub/blocks/TextBlock.h>
#include <HalClock.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <Logging.h>
#include <SecureHttpClient.h>
#include <WiFi.h>

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <MetalioAudio.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

#include "TtsSettingsStore.h"
#include "WifiCredentialStore.h"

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

bool isValidWavFile(const std::string& path) {
  HalFile f = Storage.open(path.c_str());
  if (!f || f.isDirectory() || f.fileSize() <= 44) return false;
  uint8_t hdr[12] = {};
  if (f.read(hdr, 12) != 12) return false;
  return memcmp(hdr, "RIFF", 4) == 0 && memcmp(hdr + 8, "WAVE", 4) == 0;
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

std::string TtsEngine::cachePathFor(const std::string& bookHash, const int spine, const int page) {
  TTS_SETTINGS.ensureLoaded();
  const std::string cfgSig = TTS_SETTINGS.getVoice() + "|" + TTS_SETTINGS.getSpeedString() + "|e" +
                             std::to_string(TTS_SETTINGS.getEmotionLevel()) + "|s" + TTS_SETTINGS.getSceneToneString() +
                             "|v" + TTS_SETTINGS.getVoiceVarianceString();
  const std::string cfgHex = formatHex32(fnv1a32(cfgSig));
  char buf[160];
  snprintf(buf, sizeof(buf), "%s/%s/ch_%d/p%d_%s.wav", kTtsCacheRoot, bookHash.c_str(), spine, page, cfgHex.c_str());
  return std::string(buf);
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

bool TtsEngine::startAudioFile(const std::string& path) {
  auto file = std::make_shared<HalFile>(Storage.open(path.c_str()));
  if (!(*file) || file->isDirectory()) return false;
  freeink::AudioManager::WavSource src;
  src.read = [file](uint8_t* dst, size_t len) -> int { return file->read(dst, len); };
  src.seek = [file](size_t pos) -> bool { return file->seek(pos); };
  audio_.setVolume(TTS_SETTINGS.getVolume());
  if (!audio_.play(src, false)) return false;
  wasPlaying_ = true;
  return true;
}

bool TtsEngine::startPlayback(const std::string& bookHash, const int currentSpine, std::vector<PageJob> jobs) {
  stop();
  if (jobs.empty()) return false;

  pruneRollingChapters(bookHash, currentSpine);
  enforceMaxStorage(bookHash, currentSpine);

  if (!ensureAudioRoute()) {
    std::lock_guard<std::mutex> lock(mutex_);
    statusText_ = "Audio route failed";
    return false;
  }

  std::vector<PageJob> missing;
  missing.reserve(jobs.size());
  for (const auto& j : jobs) {
    if (!isValidWavFile(j.cachePath)) missing.push_back(j);
  }

  const std::string firstPath = jobs[0].cachePath;
  const bool firstCached = isValidWavFile(firstPath);
  if (!firstCached && TTS_SETTINGS.getServerUrl().empty()) {
    std::lock_guard<std::mutex> lock(mutex_);
    statusText_ = "Set TTS Server URL in Settings";
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(mutex_);
    activeFirstPath_ = firstPath;
  }
  pageFinished_ = false;
  firstPageReady_ = false;
  active_ = true;

  if (firstCached) {
    waitingForFirstPage_ = false;
    if (!startAudioFile(firstPath)) {
      active_ = false;
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      statusText_ = missing.empty() ? "Playing (cached)" : "Playing + prefetching...";
    }
  } else {
    waitingForFirstPage_ = true;
    std::lock_guard<std::mutex> lock(mutex_);
    statusText_ = "Fetching TTS audio...";
  }

  if (!missing.empty() && !TTS_SETTINGS.getServerUrl().empty()) {
    launchPrefetch(std::move(missing), firstCached ? std::string() : firstPath);
  }
  return true;
}

bool TtsEngine::advanceToPage(const std::string& bookHash, const int currentSpine, const std::string& nextCachePath,
                              std::vector<PageJob> fallbackJobs) {
  pruneRollingChapters(bookHash, currentSpine);
  enforceMaxStorage(bookHash, currentSpine);

  if (!ensureAudioRoute()) {
    std::lock_guard<std::mutex> lock(mutex_);
    statusText_ = "Audio route failed";
    return false;
  }

  if (isValidWavFile(nextCachePath)) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      activeFirstPath_ = nextCachePath;
    }
    pageFinished_ = false;
    firstPageReady_ = false;
    waitingForFirstPage_ = false;
    active_ = true;
    if (!startAudioFile(nextCachePath)) {
      active_ = false;
      return false;
    }
    if (!prefetching_.load() && !TTS_SETTINGS.getServerUrl().empty()) {
      std::vector<PageJob> missing;
      for (const auto& j : fallbackJobs) {
        if (!isValidWavFile(j.cachePath)) missing.push_back(j);
      }
      if (!missing.empty()) {
        launchPrefetch(std::move(missing), std::string());
      }
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      statusText_ = prefetching_.load() ? "Playing + prefetching..." : "Playing (cached)";
    }
    return true;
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
      statusText_ = "Waiting for next page...";
    }
  }

  if (queuedInFlight) {
    pageFinished_ = false;
    firstPageReady_ = false;
    waitingForFirstPage_ = true;
    active_ = true;
    if (isValidWavFile(nextCachePath)) {
      waitingForFirstPage_ = false;
      if (!startAudioFile(nextCachePath)) {
        active_ = false;
        return false;
      }
      std::lock_guard<std::mutex> lock(mutex_);
      statusText_ = prefetching_.load() ? "Playing + prefetching..." : "Playing (cached)";
    }
    return true;
  }

  return startPlayback(bookHash, currentSpine, std::move(fallbackJobs));
}

bool TtsEngine::prefetchOffline(const std::string& bookHash, const int currentSpine, std::vector<PageJob> jobs) {
  if (TTS_SETTINGS.getServerUrl().empty() || jobs.empty()) return false;
  stopPrefetchTask();
  pruneRollingChapters(bookHash, currentSpine);
  enforceMaxStorage(bookHash, currentSpine);

  std::vector<PageJob> missing;
  for (const auto& j : jobs) {
    if (!isValidWavFile(j.cachePath)) missing.push_back(j);
  }
  if (missing.empty()) {
    std::lock_guard<std::mutex> lock(mutex_);
    statusText_ = "Already cached";
    return true;
  }
  return launchPrefetch(std::move(missing), std::string());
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
  if (xTaskCreatePinnedToCore(prefetchTaskEntry, "tts_prefetch", 8192, args, 2, &prefetchTask_, 0) != pdPASS) {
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
  if (WiFi.status() != WL_CONNECTED) {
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
    if (orderedCreds.empty()) {
      std::lock_guard<std::mutex> lock(mutex_);
      statusText_ = "No saved Wi-Fi";
      waitingForFirstPage_ = false;
      active_ = audio_.isPlaying();
      return;
    }

    const bool startedRadio = WiFi.getMode() == WIFI_MODE_NULL;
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
      const unsigned long deadline = millis() + 15000UL;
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
      if (startedRadio) {
        WiFi.mode(WIFI_OFF);
      }
      std::lock_guard<std::mutex> lock(mutex_);
      statusText_ = "Wi-Fi connect failed";
      waitingForFirstPage_ = false;
      active_ = audio_.isPlaying();
      return;
    }
  }

  WiFi.setSleep(WIFI_PS_NONE);
  const std::string baseUrl = TTS_SETTINGS.getServerUrl();
  const std::string apiKey = TTS_SETTINGS.getApiKey();
  const std::string voice = TTS_SETTINGS.getVoice();
  const std::string rate = TTS_SETTINGS.getRateString();
  const uint16_t speedX100 = TTS_SETTINGS.getSpeedX100();
  const uint8_t emotionLevel = TTS_SETTINGS.getEmotionLevel();
  const std::string sceneTone = TTS_SETTINGS.getSceneToneString();
  const std::string voiceVariance = TTS_SETTINGS.getVoiceVarianceString();

  crosspoint::SecureHttpClient http;
  http.setTimeout(45000);
  http.setAllowInsecureFallback(true);
  http.addHeader("Content-Type", "application/json");
  if (!apiKey.empty()) {
    http.addHeader("Authorization", "Bearer " + apiKey);
  }

  size_t doneCount = 0;
  auto isTargetFirst = [&](const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    return path == activeFirstPath_;
  };
  for (const auto& job : jobs) {
    if (stopRequested_) break;
    if (job.text.empty()) continue;
    if (isValidWavFile(job.cachePath)) {
      if (waitingForFirstPage_ && isTargetFirst(job.cachePath)) firstPageReady_ = true;
      ++doneCount;
      continue;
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
      if (attempt < 2 && (status < 0 || status >= 500 || !headerOk) && !stopRequested_) {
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
        if (waitingForFirstPage_ && isTargetFirst(job.cachePath)) {
          firstPageReady_ = true;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        char msg[48];
        snprintf(msg, sizeof(msg), "Cached %u/%u", static_cast<unsigned>(doneCount),
                 static_cast<unsigned>(jobs.size()));
        statusText_ = msg;
      } else {
        Storage.remove(tmpPath.c_str());
      }
    } else {
      Storage.remove(tmpPath.c_str());
      LOG_ERR("TTS", "HTTP %d bytes=%u for %s", status, static_cast<unsigned>(totalBytes), job.cachePath.c_str());
      if (waitingForFirstPage_ && isTargetFirst(job.cachePath)) {
        std::lock_guard<std::mutex> lock(mutex_);
        char msg[48];
        snprintf(msg, sizeof(msg), "TTS HTTP error (%d)", status);
        statusText_ = msg;
        waitingForFirstPage_ = false;
        active_ = false;
        break;
      }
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
}

void TtsEngine::tick() {
  if (firstPageReady_.exchange(false)) {
    waitingForFirstPage_ = false;
    if (!stopRequested_ && active_) {
      std::string pathToPlay;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        pathToPlay = activeFirstPath_;
      }
      if (!startAudioFile(pathToPlay)) {
        active_ = false;
        std::lock_guard<std::mutex> lock(mutex_);
        statusText_ = "Audio decode error";
      } else {
        std::lock_guard<std::mutex> lock(mutex_);
        statusText_ = prefetching_ ? "Playing + prefetching..." : "Playing";
      }
    }
  }

  const bool nowPlaying = audio_.isPlaying();
  if (wasPlaying_ && !nowPlaying && active_ && !waitingForFirstPage_ && !stopRequested_) {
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
  active_ = false;
  waitingForFirstPage_ = false;
  firstPageReady_ = false;
  pageFinished_ = false;
  audio_.stop();
  wasPlaying_ = false;
  std::lock_guard<std::mutex> lock(mutex_);
  statusText_ = "Stopped";
}

void TtsEngine::setVolume(const uint8_t vol) {
  TTS_SETTINGS.setVolume(vol);
  audio_.setVolume(TTS_SETTINGS.getVolume());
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
