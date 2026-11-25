#pragma once

#include <FreeInkUI.h>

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
  const char* headerTitle() const override { return "Chọn giọng đọc TTS"; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;

  std::string rowLabels_[kTtsVoiceOptionCount];
  std::string rowSubtitles_[kTtsVoiceOptionCount];
  freeink::ui::ListItem rowItems_[kTtsVoiceOptionCount];
};
