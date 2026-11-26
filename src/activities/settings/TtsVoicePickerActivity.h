#pragma once

#include <FreeInkUI.h>
#include <I18n.h>
#include <I18nKeys.h>

#include <string>

#include "activities/UiListActivity.h"
#include "tts/TtsVoices.h"

class TtsVoicePickerActivity final : public UiListActivity {
 public:
  explicit TtsVoicePickerActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : UiListActivity("TtsVoicePicker", renderer, mappedInput) {}

  void onEnter() override;

 private:
  int listCount() const override { return static_cast<int>(kTtsVoiceOptionCount); }
  const char* headerTitle() const override { return tr(STR_TTS_VOICE_LIST); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;

  std::string rowLabels_[kTtsVoiceOptionCount];
  std::string rowSubtitles_[kTtsVoiceOptionCount];
  freeink::ui::ListItem rowItems_[kTtsVoiceOptionCount];
};
