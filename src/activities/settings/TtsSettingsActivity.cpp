#include "TtsSettingsActivity.h"

#include <I18n.h>

#include <cstdio>

#include "BtAudioActivity.h"
#include "TtsQrLoginActivity.h"
#include "TtsVoicePickerActivity.h"
#include "activities/SliderPickerActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/themes/BaseTheme.h"
#include "components/themes/MetalioSettingsStyle.h"
#include "tts/TtsEngine.h"
#include "tts/TtsSettingsStore.h"

void TtsSettingsActivity::onEnter() {
  TTS_SETTINGS.ensureLoaded();
  UiListActivity::onEnter();
  requestUpdate();
}

const char* TtsSettingsActivity::headerTitle() const {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  return readerQuickMode_ ? tr(STR_TTS_SETTINGS) : tr(STR_METALIO_ADVANCED_AUDIO);
#else
  return tr(STR_TTS_SETTINGS);
#endif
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
    setRow(tr(STR_TTS_VOICE), TTS_SETTINGS.getVoice());
    setRow(tr(STR_TTS_SPEED), TTS_SETTINGS.getSpeedString());
    setRow(tr(STR_TTS_EMOTION), TTS_SETTINGS.getEmotionLabel());
    setRow(tr(STR_TTS_PREFETCH_CHAPTER), statusMsg_.empty() ? tr(STR_TTS_PREFETCH_HINT) : statusMsg_);
    const unsigned usedMb = static_cast<unsigned>(TtsEngine::getInstance().cacheUsageBytes() / (1024ULL * 1024ULL));
    snprintf(buf, sizeof(buf), tr(STR_TTS_CACHE_USAGE), usedMb,
             static_cast<unsigned>(TTS_SETTINGS.getMaxStorageMb()));
    setRow(tr(STR_TTS_CLEAR_CACHE), cacheStatusMsg_.empty() ? std::string(buf) : cacheStatusMsg_);
    rowCount_ = n;
    return;
  }

  if (TTS_SETTINGS.isOpenTier()) {
    setRow(tr(STR_TTS_ACCOUNT), tr(STR_TTS_TIER_OPEN_ROW));
  } else {
    snprintf(buf, sizeof(buf), tr(STR_TTS_TIER_FREE_ROW),
             static_cast<unsigned>(TTS_SETTINGS.getOpenQuotaUsed()),
             static_cast<unsigned>(TTS_SETTINGS.getOpenQuotaLimit()));
    setRow(tr(STR_TTS_ACCOUNT), buf);
  }
  setRow(tr(STR_TTS_VOICE), TTS_SETTINGS.getVoice());
  setRow(tr(STR_TTS_EMOTION), TTS_SETTINGS.getEmotionLabel());
  setRow(tr(STR_TTS_SPEED), TTS_SETTINGS.getSpeedString());
  setRow(tr(STR_TTS_SCENE_TONE), TTS_SETTINGS.getSceneToneString());
  setRow(tr(STR_TTS_VOICE_VARIANCE), TTS_SETTINGS.getVoiceVarianceString());
  setRow(tr(STR_TTS_CHAPTER_END_CHIME), TTS_SETTINGS.getAnnounceChapterEnd() ? tr(STR_ON) : tr(STR_OFF));
  setRow(tr(STR_TTS_AUTO_PREFETCH), TTS_SETTINGS.getAutoPrefetchChapter() ? tr(STR_ON) : tr(STR_OFF));
  setRow(tr(STR_TTS_AI_KEY_BIND), TTS_SETTINGS.getAiKeyForTts() ? tr(STR_ON) : tr(STR_OFF));
  setRow(tr(STR_TTS_AUDIO_OUTPUT),
         TTS_SETTINGS.getOutputMode() == TtsSettingsStore::OUTPUT_BLUETOOTH
             ? (TTS_SETTINGS.getBtDeviceName().empty() ? tr(STR_TTS_BT_SPEAKER) : TTS_SETTINGS.getBtDeviceName())
             : tr(STR_TTS_SPEAKER));
  setRow(tr(STR_TTS_SERVER_URL), TTS_SETTINGS.getServerUrl().empty() ? tr(STR_TTS_EMPTY) : TTS_SETTINGS.getServerUrl());
  setRow(tr(STR_TTS_API_KEY), TTS_SETTINGS.getApiKey().empty() ? tr(STR_TTS_EMPTY) : tr(STR_TTS_CONFIGURED));
  setRow(tr(STR_TTS_TEST_VOICE), statusMsg_.empty() ? tr(STR_TTS_TEST_HINT) : statusMsg_);
  const unsigned usedMb = static_cast<unsigned>(TtsEngine::getInstance().cacheUsageBytes() / (1024ULL * 1024ULL));
  snprintf(buf, sizeof(buf), tr(STR_TTS_CACHE_USAGE), usedMb,
           static_cast<unsigned>(TTS_SETTINGS.getMaxStorageMb()));
  setRow(tr(STR_TTS_CLEAR_CACHE), buf);
  rowCount_ = n;
}

void TtsSettingsActivity::buildScreen(UiScreen& screen) {
  rebuildRows();
  auto props = listProps(screen);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const auto header = listHeaderRect();
  const auto top = static_cast<int16_t>(header.y + header.height);
  auto background = screen.frame().screen();
  background.height = static_cast<int16_t>(background.bottom() - top);
  background.y = top;
  screen.target().fill(background, MetalioStyle::canvas);
  screen.setContentMarginFromScreen({static_cast<int16_t>(top + 10), 0, 16, 0});
  MetalioSettingsStyle::apply(props, screen.theme().bodyText);
  props.rowInset = MetalioStyle::sideInset;

  const int voiceStart = readerQuickMode_ ? 0 : 1;
  const int playbackStart = readerQuickMode_ ? 3 : 6;
  const int serviceStart = readerQuickMode_ ? rowCount_ : 10;
  for (int i = 0; i < rowCount_; ++i) {
    auto& row = rowItems_[i];
    if (i == voiceStart) row.sectionHeading = tr(STR_METALIO_VOICE_GROUP);
    if (i == playbackStart) row.sectionHeading = tr(STR_METALIO_PLAYBACK_GROUP);
    if (i == serviceStart) row.sectionHeading = tr(STR_METALIO_SERVICE_GROUP);
    row.boxCorners = i == 0 || row.sectionHeading ? freeink::ui::CornersTop : 0;
    if (i + 1 == voiceStart || i + 1 == playbackStart || i + 1 == serviceStart || i + 1 == rowCount_) {
      row.boxCorners |= freeink::ui::CornersBottom;
    }
    if (!readerQuickMode_ && i >= 6 && i <= 8) {
      row.toggle = true;
      row.toggleChecked = i == 6 ? TTS_SETTINGS.getAnnounceChapterEnd()
                                 : i == 7 ? TTS_SETTINGS.getAutoPrefetchChapter() : TTS_SETTINGS.getAiKeyForTts();
      row.subtitle = nullptr;
    } else if (readerQuickMode_ || i != 10) {
      row.value = row.subtitle;
      row.subtitle = nullptr;
    }
  }
#else
  layoutListArea(screen);
  props.labelText = {};
#endif
  props.items = rowItems_;
  props.count = static_cast<uint16_t>(rowCount_);
  addList(screen, props, /*hasSubtitle=*/true);
}

bool TtsSettingsActivity::activatesOnFirstTap(const int index) const {
  return FREEINK_DEVICE_METALIO_EINK4_PLUS &&
         (index == 2 || (!readerQuickMode_ && index >= 6 && index <= 8));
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
                                     TtsEngine::getInstance().setSpeedX100(static_cast<uint16_t>(res->percent));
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
          statusMsg_ = tr(STR_TTS_PREFETCH_WAIT);
        }
        break;
      case 4:
        TtsEngine::getInstance().clearCache();
        cacheStatusMsg_ = tr(STR_TTS_CACHE_CLEARED);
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
                                   TtsEngine::getInstance().setSpeedX100(static_cast<uint16_t>(res->percent));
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
        statusMsg_ = tr(STR_TTS_ERR_NO_KEY);
      } else {
        auto& tts = TtsEngine::getInstance();
        const bool ok = tts.speakTestText("Xin chào, đây là giọng đọc thử trên Metalio.");
        watchingStatus_ = ok;
        statusMsg_ = ok ? tts.statusText() : "TTS failed";
      }
      break;
    case 13: {
      TtsEngine::getInstance().clearCache();
      statusMsg_ = tr(STR_TTS_CACHE_CLEARED);
      break;
    }
    default:
      break;
  }

  requestUpdate();
}
