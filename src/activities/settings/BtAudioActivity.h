#pragma once

#include <BoardConfig.h>
#include <FreeInkUI.h>
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <MetalioAudio.h>
#endif

#include <string>
#include <vector>

#include "activities/UiListActivity.h"

class BtAudioActivity final : public UiListActivity {
 public:
  explicit BtAudioActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : UiListActivity("BtAudio", renderer, mappedInput) {}

  void onEnter() override;

 private:
  static constexpr int kFixedRows = 5;
  static constexpr int kMaxRows = 24;

  int listCount() const override { return rowCount_; }
  const char* headerTitle() const override { return "Bluetooth Audio"; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;

  void rebuildRows();
  void runScan();

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  std::vector<freeink::metalio::BtDevice> devices_;
#endif
  std::string statusMsg_;
  std::string rowLabels_[kMaxRows];
  std::string rowSubtitles_[kMaxRows];
  freeink::ui::ListItem rowItems_[kMaxRows];
  int rowCount_ = 0;
};
