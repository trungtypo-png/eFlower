#include "TtsSettingsStore.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <JsonFile.h>

#include <algorithm>
#include <cstdio>

TtsSettingsStore& TtsSettingsStore::getInstance() {
  static TtsSettingsStore instance;
  return instance;
}

void TtsSettingsStore::setServerUrl(const std::string& url) {
  serverUrl = url;
  while (!serverUrl.empty() && serverUrl.back() == '/') {
    serverUrl.pop_back();
  }
}

void TtsSettingsStore::setRatePercent(const int8_t pct) { ratePercent = std::clamp<int8_t>(pct, -50, 100); }

std::string TtsSettingsStore::getRateString() const {
  char buf[12];
  snprintf(buf, sizeof(buf), "%+d%%", static_cast<int>(ratePercent));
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
  if (doc["volume"].is<int>()) setVolume(static_cast<uint8_t>(doc["volume"].as<int>()));
  if (doc["outputMode"].is<int>()) setOutputMode(static_cast<uint8_t>(doc["outputMode"].as<int>()));
  if (doc["btDeviceMac"].is<const char*>()) btDeviceMac = doc["btDeviceMac"].as<const char*>();
  if (doc["btDeviceName"].is<const char*>()) btDeviceName = doc["btDeviceName"].as<const char*>();
  if (doc["autoPageTurn"].is<bool>()) autoPageTurn = doc["autoPageTurn"].as<bool>();
  if (doc["keepRollingChapters"].is<int>()) {
    setKeepRollingChapters(static_cast<uint8_t>(doc["keepRollingChapters"].as<int>()));
  }
  if (doc["maxStorageMb"].is<int>()) setMaxStorageMb(static_cast<uint16_t>(doc["maxStorageMb"].as<int>()));
  return true;
}

bool TtsSettingsStore::saveToFile() const {
  Storage.mkdir("/.crosspoint");
  JsonDocument doc;
  doc["serverUrl"] = serverUrl;
  doc["apiKey"] = apiKey;
  doc["voice"] = voice;
  doc["ratePercent"] = static_cast<int>(ratePercent);
  doc["volume"] = static_cast<int>(volume);
  doc["outputMode"] = static_cast<int>(outputMode);
  doc["btDeviceMac"] = btDeviceMac;
  doc["btDeviceName"] = btDeviceName;
  doc["autoPageTurn"] = autoPageTurn;
  doc["keepRollingChapters"] = static_cast<int>(keepRollingChapters);
  doc["maxStorageMb"] = static_cast<int>(maxStorageMb);
  return JsonFile::save("TTS", FILE_PATH, doc);
}
