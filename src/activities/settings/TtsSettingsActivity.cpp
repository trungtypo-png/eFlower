#include "TtsSettingsActivity.h"

#include <I18n.h>

#include <cstdio>

#include "BtAudioActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "tts/TtsEngine.h"
#include "tts/TtsSettingsStore.h"

namespace {
constexpr const char* kVoices[] = {
    "vi-VN-HoaiMyNeural", "vi-VN-NamMinhNeural", "en-US-AriaNeural",     "en-US-GuyNeural",
    "en-GB-SoniaNeural",  "ja-JP-NanamiNeural",  "zh-CN-XiaoxiaoNeural",
};
constexpr int8_t kRates[] = {-25, -10, 0, 10, 25, 50};
constexpr uint16_t kMaxStorageOptions[] = {50, 100, 200, 500};
}  // namespace

void TtsSettingsActivity::onEnter() {
  TTS_SETTINGS.loadFromFile();
  UiListActivity::onEnter();
  requestUpdate();
}

void TtsSettingsActivity::loop() {
  UiListActivity::loop();
  if (!watchingStatus_) return;
  auto& tts = TtsEngine::getInstance();
  const std::string live = tts.statusText();
  if (!live.empty() && live != statusMsg_) {
    statusMsg_ = live;
    requestUpdate();
  }
  if (!tts.isActive() && !tts.isPrefetching()) {
    watchingStatus_ = false;
  }
}

void TtsSettingsActivity::rebuildRows() {
  char buf[64];
  int n = 0;
  auto setRow = [&](const std::string& lbl, const std::string& sub) {
    rowLabels_[n] = lbl;
    rowSubtitles_[n] = sub;
    auto& item = rowItems_[n];
    item = {};
    item.label = rowLabels_[n].c_str();
    item.subtitle = rowSubtitles_[n].c_str();
    item.actionValue = static_cast<int16_t>(n);
    ++n;
  };

  setRow("TTS Server URL",
         TTS_SETTINGS.getServerUrl().empty() ? "Not set (e.g. http://IP:8765)" : TTS_SETTINGS.getServerUrl());
  setRow("API Key", TTS_SETTINGS.getApiKey().empty() ? "None" : "Configured (tap to edit)");
  setRow("Voice", TTS_SETTINGS.getVoice());
  setRow("Speech Speed", TTS_SETTINGS.getRateString());

  snprintf(buf, sizeof(buf), "%u%%", static_cast<unsigned>(TTS_SETTINGS.getVolume()));
  setRow("Volume", buf);
  setRow("Auto Page Turn", TTS_SETTINGS.getAutoPageTurn() ? "On (turn page after reading)" : "Off");

  const unsigned usedMb = static_cast<unsigned>(TtsEngine::getInstance().cacheUsageBytes() / (1024ULL * 1024ULL));
  snprintf(buf, sizeof(buf), "%u MB limit (used: %u MB, rolling 2 ch)",
           static_cast<unsigned>(TTS_SETTINGS.getMaxStorageMb()), usedMb);
  setRow("Max Cache Storage", buf);

  setRow("Audio Output", TTS_SETTINGS.getOutputMode() == TtsSettingsStore::OUTPUT_BLUETOOTH ? "Bluetooth Headphones"
                                                                                            : "Internal Speaker");
  setRow("Bluetooth Headphones...",
         TTS_SETTINGS.getBtDeviceName().empty() ? "Scan & pair headphones" : TTS_SETTINGS.getBtDeviceName());
  setRow("Test TTS Voice", statusMsg_.empty() ? "Fetch & speak Vietnamese test line" : statusMsg_);
  setRow("Clear TTS Cache", "Delete all cached chapter audio on SD");
}

void TtsSettingsActivity::buildScreen(UiScreen& screen) {
  layoutListArea(screen);
  rebuildRows();
  auto props = listProps(screen);
  props.labelText = {};
  props.items = rowItems_;
  props.count = kRowCount;
  addList(screen, props, /*hasSubtitle=*/true);
}

void TtsSettingsActivity::activateIndex(const int index) {
  nav.selected = index;
  app.clearTapFlash();

  switch (index) {
    case 0:
      startActivityForResult(std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, "TTS Server URL",
                                                                     TTS_SETTINGS.getServerUrl(), 128, InputType::Url),
                             [this](const ActivityResult& result) {
                               if (result.isCancelled) return;
                               const auto& kb = std::get<KeyboardResult>(result.data);
                               TTS_SETTINGS.setServerUrl(kb.text);
                               TTS_SETTINGS.saveToFile();
                               requestUpdate();
                             });
      return;
    case 1:
      startActivityForResult(std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, "TTS API Key",
                                                                     TTS_SETTINGS.getApiKey(), 96, InputType::Text),
                             [this](const ActivityResult& result) {
                               if (result.isCancelled) return;
                               const auto& kb = std::get<KeyboardResult>(result.data);
                               TTS_SETTINGS.setApiKey(kb.text);
                               TTS_SETTINGS.saveToFile();
                               requestUpdate();
                             });
      return;
    case 2: {
      constexpr size_t kCount = sizeof(kVoices) / sizeof(kVoices[0]);
      size_t idx = 0;
      for (size_t i = 0; i < kCount; ++i) {
        if (TTS_SETTINGS.getVoice() == kVoices[i]) {
          idx = (i + 1) % kCount;
          break;
        }
      }
      TTS_SETTINGS.setVoice(kVoices[idx]);
      TTS_SETTINGS.saveToFile();
      break;
    }
    case 3: {
      constexpr size_t kCount = sizeof(kRates) / sizeof(kRates[0]);
      size_t idx = 2;
      for (size_t i = 0; i < kCount; ++i) {
        if (TTS_SETTINGS.getRatePercent() == kRates[i]) {
          idx = (i + 1) % kCount;
          break;
        }
      }
      TTS_SETTINGS.setRatePercent(kRates[idx]);
      TTS_SETTINGS.saveToFile();
      break;
    }
    case 4: {
      uint8_t nextVol = static_cast<uint8_t>(TTS_SETTINGS.getVolume() + 10);
      if (nextVol > 100) nextVol = 20;
      TtsEngine::getInstance().setVolume(nextVol);
      TTS_SETTINGS.saveToFile();
      break;
    }
    case 5:
      TTS_SETTINGS.setAutoPageTurn(!TTS_SETTINGS.getAutoPageTurn());
      TTS_SETTINGS.saveToFile();
      break;
    case 6: {
      constexpr size_t kCount = sizeof(kMaxStorageOptions) / sizeof(kMaxStorageOptions[0]);
      size_t idx = 0;
      for (size_t i = 0; i < kCount; ++i) {
        if (TTS_SETTINGS.getMaxStorageMb() == kMaxStorageOptions[i]) {
          idx = (i + 1) % kCount;
          break;
        }
      }
      TTS_SETTINGS.setMaxStorageMb(kMaxStorageOptions[idx]);
      TTS_SETTINGS.saveToFile();
      break;
    }
    case 7:
      TTS_SETTINGS.setOutputMode(TTS_SETTINGS.getOutputMode() == TtsSettingsStore::OUTPUT_BLUETOOTH
                                     ? TtsSettingsStore::OUTPUT_SPEAKER
                                     : TtsSettingsStore::OUTPUT_BLUETOOTH);
      TTS_SETTINGS.saveToFile();
      break;
    case 8:
      startActivityForResult(std::make_unique<BtAudioActivity>(renderer, mappedInput),
                             [this](const ActivityResult&) { requestUpdate(); });
      return;
    case 9:
      if (TTS_SETTINGS.getServerUrl().empty()) {
        statusMsg_ = "Set Server URL first!";
      } else {
        auto& tts = TtsEngine::getInstance();
        const bool ok = tts.speakTestText("Xin chào, đây là giọng đọc thử trên Metalio.");
        watchingStatus_ = ok;
        statusMsg_ = ok ? tts.statusText() : "TTS failed";
      }
      break;
    case 10: {
      const size_t removed = TtsEngine::getInstance().clearCache();
      char msg[48];
      snprintf(msg, sizeof(msg), "Cleared %u folder(s)", static_cast<unsigned>(removed));
      statusMsg_ = msg;
      break;
    }
    default:
      break;
  }

  requestUpdate();
}
