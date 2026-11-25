#include "TtsVoicePickerActivity.h"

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
  for (size_t i = 0; i < kTtsVoiceOptionCount; ++i) {
    rowLabels_[i] = kTtsVoiceOptions[i].label;
    rowSubtitles_[i] = (activeVoice == kTtsVoiceOptions[i].id) ? "Đang chọn" : kTtsVoiceOptions[i].id;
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
