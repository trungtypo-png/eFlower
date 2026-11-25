#pragma once

#include <HalCapabilities.h>

#include "TouchUi.h"

#if CP_TOUCH_UI && FREEINK_CAP_AUDIO

#include "activities/Activity.h"
#include "components/UiAppHost.h"
#include "util/ButtonNavigator.h"

class VolumePanelActivity final : public Activity, private UiAppHost {
  ButtonNavigator buttonNavigator;
  uint8_t volume_ = 70;
  uint8_t savedBeforeMute_ = 70;
  bool dirty_ = false;
  bool firstRender_ = true;
  int16_t panelHeight_ = 0;

  static void onVolumeEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onVolumeStepEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onMuteToggleEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onDismissEvent(const freeink::ui::ActionEvent& event, void* user);
  static void panelScreen(UiScreen& screen, void* user);

  void buildPanelScreen(UiScreen& screen);
  void applyVolume(int value);
  void toggleMute();
  void saveIfDirty();

 public:
  explicit VolumePanelActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("VolumePanel", renderer, mappedInput), UiAppHost(renderer) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
};

#endif
