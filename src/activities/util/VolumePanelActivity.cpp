#include "VolumePanelActivity.h"

#if CP_TOUCH_UI && FREEINK_CAP_AUDIO

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>

#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "components/UIThemeTokens.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include "components/icons/metalioNav.h"
#endif
#include "components/themes/PanelMetrics.h"
#include "fontIds.h"
#include "tts/TtsEngine.h"
#include "tts/TtsSettingsStore.h"

namespace fui = freeink::ui;

namespace {
constexpr fui::ActionId ACTION_VOLUME = 1;
constexpr fui::ActionId ACTION_VOLUME_STEP = 2;
constexpr fui::ActionId ACTION_MUTE = 3;
constexpr fui::ActionId ACTION_DISMISS = 4;
constexpr int kButtonStep = 5;
}  // namespace

void VolumePanelActivity::onEnter() {
  Activity::onEnter();
  TTS_SETTINGS.ensureLoaded();
  volume_ = TTS_SETTINGS.getVolume();
  savedBeforeMute_ = volume_ > 0 ? volume_ : 70;
  dirty_ = false;
  firstRender_ = true;

  resetUi();
  app.on(ACTION_VOLUME, &VolumePanelActivity::onVolumeEvent, this);
  app.on(ACTION_VOLUME_STEP, &VolumePanelActivity::onVolumeStepEvent, this);
  app.on(ACTION_MUTE, &VolumePanelActivity::onMuteToggleEvent, this);
  app.on(ACTION_DISMISS, &VolumePanelActivity::onDismissEvent, this);
  app.setScreen(&VolumePanelActivity::panelScreen, this);
  requestUpdate();
}

void VolumePanelActivity::saveIfDirty() {
  if (!dirty_) return;
  dirty_ = false;
  TTS_SETTINGS.saveToFile();
}

void VolumePanelActivity::onExit() {
  saveIfDirty();
  closeRouting();
  Activity::onExit();
}

void VolumePanelActivity::applyVolume(const int value) {
  const uint8_t next = static_cast<uint8_t>(std::clamp(value, 0, 100));
  if (next > 0) savedBeforeMute_ = next;
  if (next == volume_) return;
  volume_ = next;
  dirty_ = true;
  TtsEngine::getInstance().setVolume(volume_);
  requestUpdate();
}

void VolumePanelActivity::toggleMute() {
  if (volume_ > 0) {
    savedBeforeMute_ = volume_;
    applyVolume(0);
  } else {
    applyVolume(savedBeforeMute_ > 0 ? savedBeforeMute_ : 70);
  }
}

void VolumePanelActivity::onVolumeEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<VolumePanelActivity*>(user);
  if (event.dragPermille < 0) return;
  self->applyVolume((event.dragPermille + 5) / 10);
}

void VolumePanelActivity::onVolumeStepEvent(const fui::ActionEvent& event, void* user) {
  static_cast<VolumePanelActivity*>(user)->applyVolume(
      static_cast<int>(static_cast<VolumePanelActivity*>(user)->volume_) + event.value * kButtonStep);
}

void VolumePanelActivity::onMuteToggleEvent(const fui::ActionEvent&, void* user) {
  static_cast<VolumePanelActivity*>(user)->toggleMute();
}

void VolumePanelActivity::onDismissEvent(const fui::ActionEvent&, void* user) {
  static_cast<VolumePanelActivity*>(user)->finish();
}

void VolumePanelActivity::loop() {
  const auto touch = routeTouch(mappedInput, /*routeHeld=*/true);
  if (touch.routed) {
    if (touch.snap.touchReleased) {
      saveIfDirty();
      if (app.invalidated()) requestUpdate();
    }
    if (touch) return;
  }

  if (mappedInput.wasHomeGesture() || mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    toggleMute();
    return;
  }

  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Left, MappedInputManager::Button::PageForward},
                                       [this] { applyVolume(static_cast<int>(volume_) - kButtonStep); });
  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Right, MappedInputManager::Button::PageBack},
                                       [this] { applyVolume(static_cast<int>(volume_) + kButtonStep); });
}

void VolumePanelActivity::panelScreen(UiScreen& screen, void* user) {
  static_cast<VolumePanelActivity*>(user)->buildPanelScreen(screen);
}

void VolumePanelActivity::buildPanelScreen(UiScreen& screen) {
  const fui::ThemeTokens& theme = screen.theme();
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  constexpr int16_t headerBand = 54;
  constexpr int16_t sideInset = 24;
  constexpr int16_t controlHeight = 80;
#else
  const auto& uiMetrics = UITheme::getInstance().getMetrics();
  const int16_t headerBand = static_cast<int16_t>(uiMetrics.topPadding + uiMetrics.headerHeight);
  const int16_t sideInset = 28;
  const int16_t controlHeight = 88;
#endif

  fui::SheetProps chrome;
  chrome.anchor = fui::SheetEdge::Bottom;
  chrome.dismissAction = ACTION_DISMISS;
  screen.sheet(chrome, panelHeight_);

  screen.insetContent(fui::Insets{0, sideInset, 0, sideInset});
  screen.spacer(static_cast<int16_t>(headerBand + theme.spaceLg));

  char value[16];
  snprintf(value, sizeof(value), "%u%%", static_cast<unsigned>(volume_));

  fui::SliderRowProps row;
  row.label = tr(STR_TTS_VOLUME);
  row.value = value;
  row.sliderValue = volume_;
  row.sliderAction = ACTION_VOLUME;
  row.decrement = ACTION_VOLUME_STEP;
  row.increment = ACTION_VOLUME_STEP;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  row.toggleAction = ACTION_MUTE;
  row.toggleIcon = volume_ == 0 ? MetalioNavIcons::volumeMute : MetalioNavIcons::volumeOn;
#endif
  screen.sliderRow(row, controlHeight);
}

void VolumePanelActivity::render(RenderLock&&) {
  if (!firstRender_) renderer.syncWriteBufferFromDisplayed();

  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto tokens = uiThemeTokens(uiTarget);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  constexpr int16_t headerBand = 54;
  constexpr int16_t controlHeight = 80;
#else
  const int16_t headerBand = static_cast<int16_t>(metrics.topPadding + metrics.headerHeight);
  constexpr int16_t controlHeight = 88;
#endif
  fui::SliderRowProps probe;
  probe.labelText = tokens.smallText;
  probe.labelText.bold = true;
  probe.captionGap = tokens.spaceMd;
  const int16_t rowH = fui::sliderRowHeight(uiTarget, probe, controlHeight);
  const fui::SheetProps sheet;
  panelHeight_ = static_cast<int16_t>(headerBand + tokens.spaceLg + rowH + tokens.spaceLg + sheet.grabberMargin +
                                      sheet.grabberHeight + sheet.grabberInset);

  renderUi();

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const int sheetTop = renderer.getScreenHeight() - panelHeight_ - uiTarget.deviceContext().safeArea.bottom;
  const int titleY = sheetTop + sheet.grabberMargin + sheet.grabberHeight + sheet.grabberInset;
  renderer.drawText(UI_12_FONT_ID, 24, titleY + (headerBand - renderer.getLineHeight(UI_12_FONT_ID)) / 2,
                    tr(STR_TTS_VOLUME), true, EpdFontFamily::BOLD);
  renderer.drawLine(24, titleY + headerBand - 1, renderer.getScreenWidth() - 24, titleY + headerBand - 1, true);
#else
  const int headerY = renderer.getScreenHeight() - panelHeight_ - uiTarget.deviceContext().safeArea.bottom +
                      sheet.grabberMargin + sheet.grabberHeight + sheet.grabberInset + metrics.topPadding;
  GUI.drawHeader(renderer, Rect{0, headerY, renderer.getScreenWidth(), metrics.headerHeight}, tr(STR_TTS_VOLUME));
#endif
  renderer.displayBuffer();
  firstRender_ = false;
}

#endif
