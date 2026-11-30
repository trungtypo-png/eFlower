#pragma once

#include <cstdint>
#include <string>

class TtsSettingsStore {
 public:
  enum OutputMode : uint8_t { OUTPUT_SPEAKER = 0, OUTPUT_BLUETOOTH = 1 };
  enum AccountTier : uint8_t { TIER_FREE = 0, TIER_OPEN = 1 };

  static constexpr char FILE_PATH[] = "/.crosspoint/tts_settings.json";

  TtsSettingsStore(const TtsSettingsStore&) = delete;
  TtsSettingsStore& operator=(const TtsSettingsStore&) = delete;

  static TtsSettingsStore& getInstance();

  bool loadFromFile();
  void ensureLoaded();
  bool saveToFile() const;

  const std::string& getServerUrl() const { return serverUrl; }
  void setServerUrl(const std::string& url);

  const std::string& getApiKey() const { return apiKey; }
  void setApiKey(const std::string& key) { apiKey = key; }

  const std::string& getVoice() const { return voice; }
  void setVoice(const std::string& v) {
    voice = (v.empty() || v == "vi-VN-HoaiMyNeural" || v == "vi-VN-NamMinhNeural") ? "vtts:vi-s" : v;
  }

  int8_t getRatePercent() const { return ratePercent; }
  void setRatePercent(int8_t pct);
  std::string getRateString() const;

  uint16_t getSpeedX100() const { return speedX100; }
  void setSpeedX100(uint16_t val);
  std::string getSpeedString() const;

  uint8_t getEmotionLevel() const { return emotionLevel; }
  void setEmotionLevel(uint8_t level);
  void cycleEmotionLevel();
  const char* getEmotionLabel() const;

  uint16_t getSceneToneX100() const { return sceneToneX100; }
  void setSceneToneX100(uint16_t val);
  std::string getSceneToneString() const;

  uint16_t getVoiceVarianceX100() const { return voiceVarianceX100; }
  void setVoiceVarianceX100(uint16_t val);
  std::string getVoiceVarianceString() const;

  bool getAnnounceChapterEnd() const { return announceChapterEnd; }
  void setAnnounceChapterEnd(bool enabled) { announceChapterEnd = enabled; }

  bool getAutoPrefetchChapter() const { return autoPrefetchChapter; }
  void setAutoPrefetchChapter(bool enabled) { autoPrefetchChapter = enabled; }

  bool getAiKeyForTts() const { return aiKeyForTts; }
  void setAiKeyForTts(bool enabled) { aiKeyForTts = enabled; }

  uint8_t getVolume() const { return volume; }
  void setVolume(uint8_t vol);

  uint8_t getOutputMode() const { return outputMode; }
  void setOutputMode(uint8_t mode) { outputMode = mode == OUTPUT_BLUETOOTH ? OUTPUT_BLUETOOTH : OUTPUT_SPEAKER; }

  const std::string& getBtDeviceMac() const { return btDeviceMac; }
  const std::string& getBtDeviceName() const { return btDeviceName; }
  void setBtDevice(const std::string& mac, const std::string& name);
  void clearBtDevice();

  bool getAutoPageTurn() const { return autoPageTurn; }
  void setAutoPageTurn(bool enabled) { autoPageTurn = enabled; }

  uint8_t getKeepRollingChapters() const { return keepRollingChapters; }
  void setKeepRollingChapters(uint8_t count);

  uint16_t getMaxStorageMb() const { return maxStorageMb; }
  void setMaxStorageMb(uint16_t mb);

  uint8_t getAccountTier() const { return accountTier; }
  bool isOpenTier() const { return accountTier == TIER_OPEN; }
  void setAccountTier(uint8_t tier);
  void setAccountTierFromString(const char* s);
  const char* getAccountTierLabel() const { return accountTier == TIER_OPEN ? "OPEN" : "FREE"; }

  uint8_t getOpenQuotaUsed() const { return openQuotaUsed; }
  uint8_t getOpenQuotaLimit() const { return openQuotaLimit; }
  void setOpenQuota(uint8_t used, uint8_t limit);

 private:
  TtsSettingsStore();

  std::string serverUrl;
  std::string apiKey;
  std::string voice = "vtts:vi-s";
  int8_t ratePercent = 0;
  uint16_t speedX100 = 100;
  uint8_t emotionLevel = 0;
  uint16_t sceneToneX100 = 100;
  uint16_t voiceVarianceX100 = 70;
  uint8_t volume = 70;
  uint8_t outputMode = OUTPUT_SPEAKER;
  std::string btDeviceMac;
  std::string btDeviceName;
  bool autoPageTurn = true;
  bool announceChapterEnd = true;
  bool autoPrefetchChapter = true;
  bool aiKeyForTts = true;
  uint8_t keepRollingChapters = 2;
  uint16_t maxStorageMb = 100;
  uint8_t accountTier = TIER_FREE;
  uint8_t openQuotaUsed = 0;
  uint8_t openQuotaLimit = 3;
  bool loaded = false;
};

#define TTS_SETTINGS TtsSettingsStore::getInstance()
