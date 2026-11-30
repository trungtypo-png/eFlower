#include "TtsQrLoginActivity.h"

#include <ArduinoJson.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalPowerManager.h>
#include <HalSystem.h>
#include <I18n.h>
#include <Logging.h>
#include <SecureHttpClient.h>
#include <WiFi.h>
#include <esp_mac.h>

#include <cstdio>

#include "MappedInputManager.h"
#include "WifiCredentialStore.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/MacFormat.h"
#include "tts/TtsSettingsStore.h"
#include "util/QrUtils.h"

namespace {
std::string buildDeviceCode() {
  uint8_t mac[6] = {};
  // The Wi-Fi driver may still be off when the QR screen opens.
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) return {};
  char buf[16];
  if ((mac[3] | mac[4] | mac[5]) == 0) {
    if ((mac[0] | mac[1] | mac[2]) == 0) return {};
    snprintf(buf, sizeof(buf), "MT-%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  } else {
    snprintf(buf, sizeof(buf), "MT-%02X%02X%02X", mac[3], mac[4], mac[5]);
  }
  return std::string(buf);
}
}  // namespace

void TtsQrLoginActivity::onEnter() {
  Activity::onEnter();
  TTS_SETTINGS.ensureLoaded();
  deviceCode_ = buildDeviceCode();
  qrUrl_.clear();
  stopRequested_ = false;
  linked_ = false;
  needsRedraw_ = false;
  if (deviceCode_.empty()) {
    statusText_ = tr(STR_TTS_QR_INIT_FAIL);
    requestUpdate();
    return;
  }
  qrUrl_ = TTS_SETTINGS.getServerUrl() + "/link?device=" + deviceCode_;
  statusText_ = tr(STR_TTS_QR_CONNECTING);

  workerRunning_ = true;
  if (xTaskCreatePinnedToCore(workerEntry, "tts_qr", 8192, this, 1, &workerTask_, 0) != pdPASS) {
    workerRunning_ = false;
    workerTask_ = nullptr;
    statusText_ = tr(STR_TTS_QR_INIT_FAIL);
  }
  requestUpdate();
}

void TtsQrLoginActivity::onExit() {
  stopRequested_ = true;
  for (int i = 0; i < 300 && workerRunning_.load(); ++i) {
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  Activity::onExit();
}

void TtsQrLoginActivity::workerEntry(void* arg) {
  auto* self = static_cast<TtsQrLoginActivity*>(arg);
  self->runWorker();
  self->workerTask_ = nullptr;
  self->workerRunning_ = false;
  vTaskDelete(nullptr);
}

void TtsQrLoginActivity::runWorker() {
  HalPowerManager::Lock powerLock;
  bool broughtUpWifi = false;

  if (WiFi.status() != WL_CONNECTED) {
    auto& wifiStore = WifiCredentialStore::getInstance();
    if (wifiStore.getCredentials().empty()) wifiStore.loadFromFile();
    const auto& rawCreds = wifiStore.getCredentials();
    bool connected = false;
    WiFi.persistent(false);
    if (WiFi.getMode() != WIFI_STA) WiFi.mode(WIFI_STA);
    WiFi.setSleep(WIFI_PS_NONE);
    for (const auto& cred : rawCreds) {
      if (stopRequested_ || cred.ssid.empty()) continue;
      WiFi.begin(cred.ssid.c_str(), cred.password.c_str());
      const unsigned long deadline = millis() + 12000UL;
      while (millis() < deadline && !stopRequested_) {
        if (WiFi.status() == WL_CONNECTED) {
          connected = true;
          broughtUpWifi = true;
          break;
        }
        vTaskDelay(pdMS_TO_TICKS(150));
      }
      if (connected) break;
      WiFi.disconnect(false);
    }
    if (!connected) {
      std::lock_guard<std::mutex> lock(mutex_);
      statusText_ = tr(STR_TTS_QR_NO_WIFI);
      needsRedraw_ = true;
      return;
    }
  }

  const std::string baseUrl = TTS_SETTINGS.getServerUrl();

  crosspoint::SecureHttpClient http;
  http.setTimeout(10000);
  http.setAllowInsecureFallback(true);
  http.addHeader("Content-Type", "application/json");

  std::string activeCode = deviceCode_;
  {
    JsonDocument reqDoc;
    reqDoc["device_id"] = deviceCode_;
    std::string body;
    serializeJson(reqDoc, body);
    const int rc = http.request("POST", baseUrl + "/auth/device", body);
    if (rc == 200) {
      JsonDocument resp;
      if (!deserializeJson(resp, http.getBody())) {
        if (resp["code"].is<const char*>()) activeCode = resp["code"].as<const char*>();
        if (resp["url"].is<const char*>()) {
          std::lock_guard<std::mutex> lock(mutex_);
          qrUrl_ = resp["url"].as<const char*>();
          deviceCode_ = activeCode;
        }
      }
    }
  }

  {
    std::lock_guard<std::mutex> lock(mutex_);
    statusText_ = tr(STR_TTS_QR_SCAN_HINT);
  }
  needsRedraw_ = true;

  for (int poll = 0; poll < 60 && !stopRequested_; ++poll) {
    for (int w = 0; w < 30 && !stopRequested_; ++w) {
      vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (stopRequested_) break;

    const int rc = http.request("GET", baseUrl + "/auth/poll?code=" + activeCode, "");
    if (rc == 200) {
      JsonDocument resp;
      if (!deserializeJson(resp, http.getBody())) {
        const char* st = resp["status"] | "";
        if (strcmp(st, "linked") == 0) {
          if (resp["server_url"].is<const char*>()) TTS_SETTINGS.setServerUrl(resp["server_url"].as<const char*>());
          if (resp["api_key"].is<const char*>()) TTS_SETTINGS.setApiKey(resp["api_key"].as<const char*>());
          if (resp["voice"].is<const char*>()) TTS_SETTINGS.setVoice(resp["voice"].as<const char*>());
          if (resp["tier"].is<const char*>()) TTS_SETTINGS.setAccountTierFromString(resp["tier"].as<const char*>());
          if (resp["open_used"].is<int>() || resp["open_limit"].is<int>()) {
            const uint8_t u =
                resp["open_used"].is<int>() ? static_cast<uint8_t>(std::max(0, resp["open_used"].as<int>())) : 0;
            const uint8_t l =
                resp["open_limit"].is<int>() ? static_cast<uint8_t>(std::max(1, resp["open_limit"].as<int>())) : 3;
            TTS_SETTINGS.setOpenQuota(u, l);
          }
          TTS_SETTINGS.saveToFile();
          {
            std::lock_guard<std::mutex> lock(mutex_);
            statusText_ = tr(STR_TTS_QR_SUCCESS);
          }
          linked_ = true;
          needsRedraw_ = true;
          break;
        }
      }
    }
  }

  http.close();
  if (broughtUpWifi) {
    HalClock::wifiOff(/*skipNtpSync=*/true);
    WiFi.disconnect(false);
    WiFi.mode(WIFI_OFF);
  }
}

void TtsQrLoginActivity::loop() {
  if (needsRedraw_.exchange(false)) {
    requestUpdate();
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
      mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasHomeGesture()) {
    finish();
  }
}

void TtsQrLoginActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight},
                 tr(STR_TTS_QR_TITLE));

  std::string codeCopy;
  std::string urlCopy;
  std::string statusCopy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    codeCopy = deviceCode_;
    urlCopy = qrUrl_;
    statusCopy = statusText_;
  }

  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const int qrSize = std::min(w - 120, h - 320);
  const Rect qrRect{(w - qrSize) / 2, metrics.topPadding + metrics.headerHeight + 24, qrSize, qrSize};
  if (!urlCopy.empty()) QrUtils::drawQrCode(renderer, qrRect, urlCopy);

  const int textY = qrRect.y + qrRect.height + 24;
  const std::string codeLine = std::string(tr(STR_TTS_QR_DEVICE_CODE)) + codeCopy;
  if (!codeCopy.empty()) renderer.drawCenteredText(UI_12_FONT_ID, textY, codeLine.c_str(), true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(UI_10_FONT_ID, textY + 38, statusCopy.c_str());

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), "OK", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}
