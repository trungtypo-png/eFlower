#include "TtsSettingsStore.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <JsonFile.h>

#include <algorithm>
#include <cstdio>

namespace {
constexpr char kQReaderUrl[] = "https://trungtypo.com/blog/eflower-metalio-4-plus/qreadertts";
}  // namespace

TtsSettingsStore::TtsSettingsStore() : serverUrl(kQReaderUrl) {}

TtsSettingsStore& TtsSettingsStore::getInstance() {
  static TtsSettingsStore instance;
  return instance;
}

void TtsSettingsStore::setServerUrl(const std::string& url) {
  serverUrl = url;
  while (!serverUrl.empty() && serverUrl.back() == '/') {
    serverUrl.pop_back();
  }
  if (serverUrl.empty() || serverUrl == "http://161.118.212.31:8765") serverUrl = kQReaderUrl;
}

void TtsSettingsStore::setRatePercent(const int8_t pct) {
  ratePercent = std::clamp<int8_t>(pct, -50, 100);
  speedX100 = static_cast<uint16_t>(std::clamp<int>(100 + ratePercent, 50, 200));
}

std::string TtsSettingsStore::getRateString() const {
  char buf[12];
  snprintf(buf, sizeof(buf), "%+d%%", static_cast<int>(ratePercent));
  return std::string(buf);
}

void TtsSettingsStore::setSpeedX100(const uint16_t val) {
  speedX100 = std::clamp<uint16_t>(val, 50, 200);
  ratePercent = static_cast<int8_t>(static_cast<int>(speedX100) - 100);
}

std::string TtsSettingsStore::getSpeedString() const {
  char buf[16];
  snprintf(buf, sizeof(buf), "%u.%02ux", static_cast<unsigned>(speedX100 / 100),
           static_cast<unsigned>(speedX100 % 100));
  return std::string(buf);
}

void TtsSettingsStore::setEmotionLevel(const uint8_t level) { emotionLevel = (level == 2 || level == 3) ? level : 0; }

void TtsSettingsStore::cycleEmotionLevel() {
  if (emotionLevel == 0) {
    emotionLevel = 2;
  } else if (emotionLevel == 2) {
    emotionLevel = 3;
  } else {
    emotionLevel = 0;
  }
}

const char* TtsSettingsStore::getEmotionLabel() const {
  if (emotionLevel == 2) return "LEVEL 2";
  if (emotionLevel == 3) return "LEVEL 3";
  return "OFF";
}

void TtsSettingsStore::setSceneToneX100(const uint16_t val) { sceneToneX100 = std::clamp<uint16_t>(val, 0, 200); }

std::string TtsSettingsStore::getSceneToneString() const {
  char buf[16];
  snprintf(buf, sizeof(buf), "%u.%u", static_cast<unsigned>(sceneToneX100 / 100),
           static_cast<unsigned>((sceneToneX100 % 100) / 10));
  return std::string(buf);
}

void TtsSettingsStore::setVoiceVarianceX100(const uint16_t val) {
  voiceVarianceX100 = std::clamp<uint16_t>(val, 0, 200);
}

std::string TtsSettingsStore::getVoiceVarianceString() const {
  char buf[16];
  snprintf(buf, sizeof(buf), "%u.%u", static_cast<unsigned>(voiceVarianceX100 / 100),
           static_cast<unsigned>((voiceVarianceX100 % 100) / 10));
  return std::string(buf);
}

void TtsSettingsStore::setVolume(const uint8_t vol) { volume = std::min<uint8_t>(vol, 100); }

void TtsSettingsStore::setBtDevice(const std::string& mac, const std::string& name) {
  btDeviceMac = mac;
  btDeviceName = name;
}

void TtsSettingsStore::clearBtDevice() {
  btDeviceMac.clear();
  btDeviceName.clear();
}

void TtsSettingsStore::setKeepRollingChapters(const uint8_t count) {
  keepRollingChapters = std::clamp<uint8_t>(count, 1, 5);
}

void TtsSettingsStore::setMaxStorageMb(const uint16_t mb) { maxStorageMb = std::clamp<uint16_t>(mb, 20, 2048); }

void TtsSettingsStore::setAccountTier(const uint8_t tier) {
  accountTier = (tier == TIER_OPEN) ? TIER_OPEN : TIER_FREE;
}

void TtsSettingsStore::setAccountTierFromString(const char* s) {
  if (!s) {
    accountTier = TIER_FREE;
    return;
  }
  if (strcmp(s, "open") == 0 || strcmp(s, "OPEN") == 0 || strcmp(s, "pro") == 0 || strcmp(s, "PRO") == 0) {
    accountTier = TIER_OPEN;
  } else {
    accountTier = TIER_FREE;
  }
}

void TtsSettingsStore::setOpenQuota(const uint8_t used, const uint8_t limit) {
  openQuotaLimit = limit > 0 ? limit : 3;
  openQuotaUsed = std::min<uint8_t>(used, openQuotaLimit);
}

void TtsSettingsStore::ensureLoaded() {
  if (loaded) return;
  loaded = true;
  loadFromFile();
}

bool TtsSettingsStore::loadFromFile() {
  loaded = true;
  if (!Storage.exists(FILE_PATH)) return false;
  HalFile file = Storage.open(FILE_PATH);
  if (!file) return false;
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, file);
  file.close();
  if (err) return false;
  if (doc["serverUrl"].is<const char*>()) setServerUrl(doc["serverUrl"].as<const char*>());
  if (doc["apiKey"].is<const char*>()) apiKey = doc["apiKey"].as<const char*>();
  if (doc["voice"].is<const char*>()) setVoice(doc["voice"].as<const char*>());
  if (doc["ratePercent"].is<int>()) setRatePercent(static_cast<int8_t>(doc["ratePercent"].as<int>()));
  if (doc["speedX100"].is<int>()) setSpeedX100(static_cast<uint16_t>(doc["speedX100"].as<int>()));
  if (doc["emotionLevel"].is<int>()) setEmotionLevel(static_cast<uint8_t>(doc["emotionLevel"].as<int>()));
  if (doc["sceneToneX100"].is<int>()) setSceneToneX100(static_cast<uint16_t>(doc["sceneToneX100"].as<int>()));
  if (doc["voiceVarianceX100"].is<int>()) {
    setVoiceVarianceX100(static_cast<uint16_t>(doc["voiceVarianceX100"].as<int>()));
  }
  if (doc["volume"].is<int>()) setVolume(static_cast<uint8_t>(doc["volume"].as<int>()));
  if (doc["outputMode"].is<int>()) setOutputMode(static_cast<uint8_t>(doc["outputMode"].as<int>()));
  if (doc["btDeviceMac"].is<const char*>()) btDeviceMac = doc["btDeviceMac"].as<const char*>();
  if (doc["btDeviceName"].is<const char*>()) btDeviceName = doc["btDeviceName"].as<const char*>();
  if (doc["autoPageTurn"].is<bool>()) autoPageTurn = doc["autoPageTurn"].as<bool>();
  if (doc["announceChapterEnd"].is<bool>()) announceChapterEnd = doc["announceChapterEnd"].as<bool>();
  if (doc["autoPrefetchChapter"].is<bool>()) autoPrefetchChapter = doc["autoPrefetchChapter"].as<bool>();
  if (doc["aiKeyForTts"].is<bool>()) aiKeyForTts = doc["aiKeyForTts"].as<bool>();
  if (doc["keepRollingChapters"].is<int>()) {
    setKeepRollingChapters(static_cast<uint8_t>(doc["keepRollingChapters"].as<int>()));
  }
  if (doc["maxStorageMb"].is<int>()) setMaxStorageMb(static_cast<uint16_t>(doc["maxStorageMb"].as<int>()));
  if (doc["accountTier"].is<const char*>()) setAccountTierFromString(doc["accountTier"].as<const char*>());
  if (doc["openQuotaUsed"].is<int>() || doc["openQuotaLimit"].is<int>()) {
    const uint8_t u = doc["openQuotaUsed"].is<int>() ? static_cast<uint8_t>(std::max(0, doc["openQuotaUsed"].as<int>()))
                                                     : openQuotaUsed;
    const uint8_t l = doc["openQuotaLimit"].is<int>()
                          ? static_cast<uint8_t>(std::max(1, doc["openQuotaLimit"].as<int>()))
                          : openQuotaLimit;
    setOpenQuota(u, l);
  }
  return true;
}

bool TtsSettingsStore::saveToFile() const {
  Storage.mkdir("/.crosspoint");
  JsonDocument doc;
  doc["serverUrl"] = serverUrl;
  doc["apiKey"] = apiKey;
  doc["voice"] = voice;
  doc["ratePercent"] = static_cast<int>(ratePercent);
  doc["speedX100"] = static_cast<int>(speedX100);
  doc["emotionLevel"] = static_cast<int>(emotionLevel);
  doc["sceneToneX100"] = static_cast<int>(sceneToneX100);
  doc["voiceVarianceX100"] = static_cast<int>(voiceVarianceX100);
  doc["volume"] = static_cast<int>(volume);
  doc["outputMode"] = static_cast<int>(outputMode);
  doc["btDeviceMac"] = btDeviceMac;
  doc["btDeviceName"] = btDeviceName;
  doc["autoPageTurn"] = autoPageTurn;
  doc["announceChapterEnd"] = announceChapterEnd;
  doc["autoPrefetchChapter"] = autoPrefetchChapter;
  doc["aiKeyForTts"] = aiKeyForTts;
  doc["keepRollingChapters"] = static_cast<int>(keepRollingChapters);
  doc["maxStorageMb"] = static_cast<int>(maxStorageMb);
  doc["accountTier"] = (accountTier == TIER_OPEN) ? "open" : "free";
  doc["openQuotaUsed"] = static_cast<int>(openQuotaUsed);
  doc["openQuotaLimit"] = static_cast<int>(openQuotaLimit);
  return JsonFile::save("TTS", FILE_PATH, doc);
}
