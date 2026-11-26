#include "TtsVoicePickerActivity.h"

#include <I18n.h>
#include <I18nKeys.h>

#include <cstdio>

#include "tts/TtsSettingsStore.h"

void TtsVoicePickerActivity::onEnter() {
  TTS_SETTINGS.ensureLoaded();
  nav.selected = 0;
  for (size_t i = 0; i < kTtsVoiceOptionCount; ++i) {
    if (TTS_SETTINGS.getVoice() == kTtsVoiceOptions[i].id) {
      nav.selected = static_cast<int>(i);
      break;
    }
  }
  UiListActivity::onEnter();
  requestUpdate();
}

void TtsVoicePickerActivity::buildScreen(UiScreen& screen) {
  layoutListArea(screen);
  const std::string& activeVoice = TTS_SETTINGS.getVoice();
  const bool openTier = TTS_SETTINGS.isOpenTier();
  const uint8_t used = TTS_SETTINGS.getOpenQuotaUsed();
  const uint8_t limit = TTS_SETTINGS.getOpenQuotaLimit();
  char sub[64];
  for (size_t i = 0; i < kTtsVoiceOptionCount; ++i) {
    const bool isActive = (activeVoice == kTtsVoiceOptions[i].id);
    rowLabels_[i] = kTtsVoiceOptions[i].label;
    if (!kTtsVoiceOptions[i].isOpenTier) {
      rowSubtitles_[i] = isActive ? (std::string(tr(STR_TTS_SELECTED_PREFIX)) + tr(STR_TTS_VOICE_FREE_SUB))
                                  : tr(STR_TTS_VOICE_FREE_SUB);
    } else if (openTier) {
      rowSubtitles_[i] = isActive ? (std::string(tr(STR_TTS_SELECTED_PREFIX)) + tr(STR_TTS_VOICE_OPEN_SUB))
                                  : tr(STR_TTS_VOICE_OPEN_SUB);
    } else if (used >= limit) {
      snprintf(sub, sizeof(sub), tr(STR_TTS_VOICE_QUOTA_USED), static_cast<unsigned>(used),
               static_cast<unsigned>(limit));
      rowSubtitles_[i] = isActive ? (std::string(tr(STR_TTS_SELECTED_PREFIX)) + sub) : std::string(sub);
    } else {
      snprintf(sub, sizeof(sub), tr(STR_TTS_VOICE_QUOTA_LEFT), static_cast<unsigned>(used),
               static_cast<unsigned>(limit));
      rowSubtitles_[i] = isActive ? (std::string(tr(STR_TTS_SELECTED_PREFIX)) + sub) : std::string(sub);
    }
    auto& item = rowItems_[i];
    item = {};
    item.label = rowLabels_[i].c_str();
    item.subtitle = rowSubtitles_[i].c_str();
    item.actionValue = static_cast<int16_t>(i);
  }
  auto props = listProps(screen);
  props.labelText = {};
  props.items = rowItems_;
  props.count = static_cast<uint16_t>(kTtsVoiceOptionCount);
  addList(screen, props, /*hasSubtitle=*/true);
}

void TtsVoicePickerActivity::activateIndex(const int index) {
  if (index < 0 || index >= static_cast<int>(kTtsVoiceOptionCount)) return;
  nav.selected = index;
  app.clearTapFlash();
  TTS_SETTINGS.setVoice(kTtsVoiceOptions[index].id);
  TTS_SETTINGS.saveToFile();
  finish();
}
