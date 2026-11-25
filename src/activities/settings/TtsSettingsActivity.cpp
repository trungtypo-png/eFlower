#include "TtsSettingsActivity.h"

#include <I18n.h>

#include <cstdio>

#include "BtAudioActivity.h"
#include "TtsQrLoginActivity.h"
#include "TtsVoicePickerActivity.h"
#include "activities/SliderPickerActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "tts/TtsEngine.h"
#include "tts/TtsSettingsStore.h"

void TtsSettingsActivity::onEnter() {
  TTS_SETTINGS.ensureLoaded();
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
  char buf[80];
  int n = 0;
  auto setRow = [&](const std::string& lbl, const std::string& sub) {
    if (n >= kMaxRows) return;
    rowLabels_[n] = lbl;
    rowSubtitles_[n] = sub;
    auto& item = rowItems_[n];
    item = {};
    item.label = rowLabels_[n].c_str();
    item.subtitle = rowSubtitles_[n].c_str();
    item.actionValue = static_cast<int16_t>(n);
    ++n;
  };

  if (readerQuickMode_) {
    setRow("Chọn giọng đọc", TTS_SETTINGS.getVoice());
    setRow("Tốc độ đọc", TTS_SETTINGS.getSpeedString());
    setRow("Cảm xúc đọc", TTS_SETTINGS.getEmotionLabel());
    setRow("Tải trước chương", statusMsg_.empty() ? "Tải sẵn chương hiện tại & chương kế" : statusMsg_);
    rowCount_ = n;
    return;
  }

  if (TTS_SETTINGS.isOpenTier()) {
    setRow("Login (QR / Mã thiết bị)", "Gói: OPEN (Không giới hạn · bấm đổi)");
  } else {
    snprintf(buf, sizeof(buf), "Gói: FREE (Open %u/%u ch/ngày · Quét QR)",
             static_cast<unsigned>(TTS_SETTINGS.getOpenQuotaUsed()),
             static_cast<unsigned>(TTS_SETTINGS.getOpenQuotaLimit()));
    setRow("Login (QR / Mã thiết bị)", buf);
  }
  setRow("Giọng đọc (QReader)", TTS_SETTINGS.getVoice());
  setRow("Cảm xúc đọc", TTS_SETTINGS.getEmotionLabel());
  setRow("Tốc độ đọc", TTS_SETTINGS.getSpeedString() + " (mặc định 1.00x)");
  setRow("Sắc thái theo cảnh", TTS_SETTINGS.getSceneToneString() + " (mặc định 1.0)");
  setRow("Độ biến thiên giọng", TTS_SETTINGS.getVoiceVarianceString() + " (mặc định 0.7)");
  setRow("Báo hết chương", TTS_SETTINGS.getAnnounceChapterEnd() ? "Bật (chuông báo khi sang chương)" : "Tắt");
  setRow("Tải trước chương", TTS_SETTINGS.getAutoPrefetchChapter() ? "Bật (tải gối đầu 2 chương)" : "Tắt");
  setRow("Gán nút AI trên cùng thành TTS", TTS_SETTINGS.getAiKeyForTts() ? "Bật" : "Tắt");
  setRow("Âm thanh & Tai nghe Bluetooth...",
         TTS_SETTINGS.getOutputMode() == TtsSettingsStore::OUTPUT_BLUETOOTH
             ? (TTS_SETTINGS.getBtDeviceName().empty() ? "Bluetooth" : TTS_SETTINGS.getBtDeviceName())
             : "Loa ngoài");
  setRow("TTS Server URL (Thủ công)", TTS_SETTINGS.getServerUrl().empty() ? "Chưa nhập" : TTS_SETTINGS.getServerUrl());
  setRow("API Key (Thủ công)", TTS_SETTINGS.getApiKey().empty() ? "Trống" : "Đã cấu hình");
  setRow("Test TTS Voice", statusMsg_.empty() ? "Nghe thử giọng đọc mẫu" : statusMsg_);
  const unsigned usedMb = static_cast<unsigned>(TtsEngine::getInstance().cacheUsageBytes() / (1024ULL * 1024ULL));
  snprintf(buf, sizeof(buf), "Đã dùng %u MB / giới hạn %u MB (xóa cache)", usedMb,
           static_cast<unsigned>(TTS_SETTINGS.getMaxStorageMb()));
  setRow("Xóa cache TTS", buf);
  rowCount_ = n;
}

void TtsSettingsActivity::buildScreen(UiScreen& screen) {
  layoutListArea(screen);
  rebuildRows();
  auto props = listProps(screen);
  props.labelText = {};
  props.items = rowItems_;
  props.count = static_cast<uint16_t>(rowCount_);
  addList(screen, props, /*hasSubtitle=*/true);
}

void TtsSettingsActivity::activateIndex(const int index) {
  nav.selected = index;
  app.clearTapFlash();

  if (readerQuickMode_) {
    switch (index) {
      case 0:
        startActivityForResult(std::make_unique<TtsVoicePickerActivity>(renderer, mappedInput),
                               [this](const ActivityResult&) { requestUpdate(); });
        return;
      case 1: {
        SliderPickerActivity::Config cfg;
        cfg.titleId = StrId::STR_TTS_SPEED;
        cfg.hintId = StrId::STR_NONE_OPT;
        cfg.minValue = 50;
        cfg.maxValue = 200;
        cfg.initialValue = TTS_SETTINGS.getSpeedX100();
        cfg.formatValue = [](int v) {
          char b[16];
          snprintf(b, sizeof(b), "%d.%02dx", v / 100, v % 100);
          return std::string(b);
        };
        startActivityForResult(std::make_unique<SliderPickerActivity>(renderer, mappedInput, std::move(cfg)),
                               [this](const ActivityResult& r) {
                                 if (!r.isCancelled) {
                                   if (const auto* res = std::get_if<PercentResult>(&r.data)) {
                                     TTS_SETTINGS.setSpeedX100(static_cast<uint16_t>(res->percent));
                                     TTS_SETTINGS.saveToFile();
                                   }
                                 }
                                 requestUpdate();
                               });
        return;
      }
      case 2:
        TTS_SETTINGS.cycleEmotionLevel();
        TTS_SETTINGS.saveToFile();
        break;
      case 3:
        if (onPrefetch_) {
          onPrefetch_();
          watchingStatus_ = true;
          statusMsg_ = "Đang tải trước chương...";
        }
        break;
      default:
        break;
    }
    requestUpdate();
    return;
  }

  switch (index) {
    case 0:
      startActivityForResult(std::make_unique<TtsQrLoginActivity>(renderer, mappedInput),
                             [this](const ActivityResult&) { requestUpdate(); });
      return;
    case 1:
      startActivityForResult(std::make_unique<TtsVoicePickerActivity>(renderer, mappedInput),
                             [this](const ActivityResult&) { requestUpdate(); });
      return;
    case 2:
      TTS_SETTINGS.cycleEmotionLevel();
      TTS_SETTINGS.saveToFile();
      break;
    case 3: {
      SliderPickerActivity::Config cfg;
      cfg.titleId = StrId::STR_TTS_SPEED;
      cfg.hintId = StrId::STR_NONE_OPT;
      cfg.minValue = 50;
      cfg.maxValue = 200;
      cfg.initialValue = TTS_SETTINGS.getSpeedX100();
      cfg.formatValue = [](int v) {
        char b[16];
        snprintf(b, sizeof(b), "%d.%02dx", v / 100, v % 100);
        return std::string(b);
      };
      startActivityForResult(std::make_unique<SliderPickerActivity>(renderer, mappedInput, std::move(cfg)),
                             [this](const ActivityResult& r) {
                               if (!r.isCancelled) {
                                 if (const auto* res = std::get_if<PercentResult>(&r.data)) {
                                   TTS_SETTINGS.setSpeedX100(static_cast<uint16_t>(res->percent));
                                   TTS_SETTINGS.saveToFile();
                                 }
                               }
                               requestUpdate();
                             });
      return;
    }
    case 4: {
      SliderPickerActivity::Config cfg;
      cfg.titleId = StrId::STR_TTS_SCENE_TONE;
      cfg.hintId = StrId::STR_NONE_OPT;
      cfg.minValue = 0;
      cfg.maxValue = 200;
      cfg.initialValue = TTS_SETTINGS.getSceneToneX100();
      cfg.formatValue = [](int v) {
        char b[16];
        snprintf(b, sizeof(b), "%d.%d", v / 100, (v % 100) / 10);
        return std::string(b);
      };
      startActivityForResult(std::make_unique<SliderPickerActivity>(renderer, mappedInput, std::move(cfg)),
                             [this](const ActivityResult& r) {
                               if (!r.isCancelled) {
                                 if (const auto* res = std::get_if<PercentResult>(&r.data)) {
                                   TTS_SETTINGS.setSceneToneX100(static_cast<uint16_t>(res->percent));
                                   TTS_SETTINGS.saveToFile();
                                 }
                               }
                               requestUpdate();
                             });
      return;
    }
    case 5: {
      SliderPickerActivity::Config cfg;
      cfg.titleId = StrId::STR_TTS_VOICE_VARIANCE;
      cfg.hintId = StrId::STR_NONE_OPT;
      cfg.minValue = 0;
      cfg.maxValue = 200;
      cfg.initialValue = TTS_SETTINGS.getVoiceVarianceX100();
      cfg.formatValue = [](int v) {
        char b[16];
        snprintf(b, sizeof(b), "%d.%d", v / 100, (v % 100) / 10);
        return std::string(b);
      };
      startActivityForResult(std::make_unique<SliderPickerActivity>(renderer, mappedInput, std::move(cfg)),
                             [this](const ActivityResult& r) {
                               if (!r.isCancelled) {
                                 if (const auto* res = std::get_if<PercentResult>(&r.data)) {
                                   TTS_SETTINGS.setVoiceVarianceX100(static_cast<uint16_t>(res->percent));
                                   TTS_SETTINGS.saveToFile();
                                 }
                               }
                               requestUpdate();
                             });
      return;
    }
    case 6:
      TTS_SETTINGS.setAnnounceChapterEnd(!TTS_SETTINGS.getAnnounceChapterEnd());
      TTS_SETTINGS.saveToFile();
      break;
    case 7:
      TTS_SETTINGS.setAutoPrefetchChapter(!TTS_SETTINGS.getAutoPrefetchChapter());
      TTS_SETTINGS.saveToFile();
      break;
    case 8:
      TTS_SETTINGS.setAiKeyForTts(!TTS_SETTINGS.getAiKeyForTts());
      TTS_SETTINGS.saveToFile();
      break;
    case 9:
      startActivityForResult(std::make_unique<BtAudioActivity>(renderer, mappedInput),
                             [this](const ActivityResult&) { requestUpdate(); });
      return;
    case 10:
      startActivityForResult(std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, "TTS Server URL",
                                                                     TTS_SETTINGS.getServerUrl(), 128, InputType::Url),
                             [this](const ActivityResult& result) {
                               if (!result.isCancelled) {
                                 const auto& kb = std::get<KeyboardResult>(result.data);
                                 TTS_SETTINGS.setServerUrl(kb.text);
                                 TTS_SETTINGS.saveToFile();
                               }
                               requestUpdate();
                             });
      return;
    case 11:
      startActivityForResult(std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, "TTS API Key",
                                                                     TTS_SETTINGS.getApiKey(), 96, InputType::Text),
                             [this](const ActivityResult& result) {
                               if (!result.isCancelled) {
                                 const auto& kb = std::get<KeyboardResult>(result.data);
                                 TTS_SETTINGS.setApiKey(kb.text);
                                 TTS_SETTINGS.saveToFile();
                               }
                               requestUpdate();
                             });
      return;
    case 12:
      if (TTS_SETTINGS.getServerUrl().empty()) {
        statusMsg_ = "Chưa nhập Server URL!";
      } else {
        auto& tts = TtsEngine::getInstance();
        const bool ok = tts.speakTestText("Xin chào, đây là giọng đọc thử trên Metalio.");
        watchingStatus_ = ok;
        statusMsg_ = ok ? tts.statusText() : "TTS failed";
      }
      break;
    case 13: {
      const size_t removed = TtsEngine::getInstance().clearCache();
      char msg[48];
      snprintf(msg, sizeof(msg), "Đã xóa %u thư mục", static_cast<unsigned>(removed));
      statusMsg_ = msg;
      break;
    }
    default:
      break;
  }

  requestUpdate();
}
