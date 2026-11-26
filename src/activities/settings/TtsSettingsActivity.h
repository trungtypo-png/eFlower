#pragma once

#include <FreeInkUI.h>

#include <functional>
#include <string>

#include "activities/UiListActivity.h"

class TtsSettingsActivity final : public UiListActivity {
 public:
  explicit TtsSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                               const bool readerQuickMode = false, std::function<void()> onPrefetch = {})
      : UiListActivity("TtsSettings", renderer, mappedInput),
        readerQuickMode_(readerQuickMode),
        onPrefetch_(std::move(onPrefetch)) {}

  bool usesWifi() const override { return true; }
  void onEnter() override;
  void loop() override;

 private:
  static constexpr int kMaxRows = 16;

  int listCount() const override { return rowCount_; }
  const char* headerTitle() const override { return readerQuickMode_ ? "Cài đặt TTS" : "TTS & Bluetooth"; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;

  void rebuildRows();

  bool readerQuickMode_ = false;
  std::function<void()> onPrefetch_;
  bool watchingStatus_ = false;
  int rowCount_ = 0;
  std::string statusMsg_;
  std::string cacheStatusMsg_;
  std::string rowLabels_[kMaxRows];
  std::string rowSubtitles_[kMaxRows];
  freeink::ui::ListItem rowItems_[kMaxRows];
};
