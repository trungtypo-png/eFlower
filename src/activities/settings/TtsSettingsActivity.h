#pragma once

#include <FreeInkUI.h>

#include <string>

#include "activities/UiListActivity.h"

class TtsSettingsActivity final : public UiListActivity {
 public:
  explicit TtsSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : UiListActivity("TtsSettings", renderer, mappedInput) {}

  bool usesWifi() const override { return true; }
  void onEnter() override;
  void loop() override;

 private:
  static constexpr int kRowCount = 11;

  int listCount() const override { return kRowCount; }
  const char* headerTitle() const override { return "TTS & Bluetooth"; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;

  void rebuildRows();

  bool watchingStatus_ = false;
  std::string statusMsg_;
  std::string rowLabels_[kRowCount];
  std::string rowSubtitles_[kRowCount];
  freeink::ui::ListItem rowItems_[kRowCount];
};
