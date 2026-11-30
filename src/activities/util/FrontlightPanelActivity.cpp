#include "FrontlightPanelActivity.h"

#include <BoardConfig.h>

#if CP_TOUCH_UI

#include <GfxRenderer.h>
#include <HalFrontlight.h>
#include <I18n.h>

#include <cstdio>

#include "CrossPointSettings.h"
#include "DarkModeNow.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "components/UIThemeTokens.h"
#include "components/themes/PanelMetrics.h"
#include "fontIds.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO
#include <I18nKeys.h>
#include "tts/TtsEngine.h"
#include "tts/TtsSettingsStore.h"
#endif

namespace fui = freeink::ui;

namespace {
using namespace LightDrawerLayout;

constexpr int BUTTON_BRIGHTNESS_STEP = 5;
constexpr int FINE_STEP = 1;

// Upstream's, unchanged, and deliberately clamping to the full 0..100: this is shared by BOTH
// sliders and warmth 0 (fully cool) is a level a reader may genuinely want. The brightness floor
// is applied at the brightness call sites instead.
uint8_t percentFromPermille(const int16_t permille) {
  int value = (static_cast<int>(permille) * 100 + 500) / 1000;
  if (value < 0) value = 0;
  if (value > 100) value = 100;
  return static_cast<uint8_t>(value);
}

// See the header: a 0% level with the light still "on" would leave the sun icon lit over a dark
// panel, so brightness stops at MIN_BRIGHTNESS and the switch is what reaches off.
uint8_t clampBrightness(const int value) {
  if (value < static_cast<int>(HalFrontlight::MIN_BRIGHTNESS)) return HalFrontlight::MIN_BRIGHTNESS;
  if (value > 100) return 100;
  return static_cast<uint8_t>(value);
}
}  // namespace

FrontlightPanelActivity::FrontlightPanelActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("FrontlightPanel", renderer, mappedInput), UiAppHost(renderer) {}

void FrontlightPanelActivity::onEnter() {
  Activity::onEnter();

  closing_ = false;
  brightness = Frontlight.brightness();
  warmth = Frontlight.warmth();
  lightOn = Frontlight.isOn();
  lightOnChanged = false;

  resetUi();
  app.on(ACTION_BRIGHTNESS, &FrontlightPanelActivity::onBrightnessEvent, this);
  app.on(ACTION_WARMTH, &FrontlightPanelActivity::onWarmthEvent, this);
  app.on(ACTION_LIGHT, &FrontlightPanelActivity::onToggleEvent, this);
  app.on(ACTION_BRIGHTNESS_STEP, &FrontlightPanelActivity::onBrightnessStepEvent, this);
  app.on(ACTION_WARMTH_STEP, &FrontlightPanelActivity::onWarmthStepEvent, this);
  app.on(ACTION_DISMISS, &FrontlightPanelActivity::onDismissEvent, this);
  app.on(ACTION_DARK_MODE, &FrontlightPanelActivity::onDarkModeEvent, this);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO
  TTS_SETTINGS.ensureLoaded();
  ttsVolume_ = TTS_SETTINGS.getVolume();
  ttsVolumeDirty_ = false;
  ttsSpeedX100_ = TTS_SETTINGS.getSpeedX100();
  ttsSpeedDirty_ = false;
  app.on(ACTION_TTS_PLAY_PAUSE, &FrontlightPanelActivity::onTtsPlayPauseEvent, this);
  app.on(ACTION_TTS_OUTPUT, &FrontlightPanelActivity::onTtsOutputEvent, this);
  app.on(ACTION_TTS_VOLUME, &FrontlightPanelActivity::onTtsVolumeEvent, this);
  app.on(ACTION_TTS_VOLUME_STEP, &FrontlightPanelActivity::onTtsVolumeStepEvent, this);
  app.on(ACTION_TTS_SPEED_STEP, &FrontlightPanelActivity::onTtsSpeedStepEvent, this);
  app.on(ACTION_TTS_JUMP_BACK, &FrontlightPanelActivity::onTtsJumpBackEvent, this);
#endif
  app.setScreen(&FrontlightPanelActivity::panelScreen, this);
  requestUpdate();
}

void FrontlightPanelActivity::saveLightSettings() {
  // brightness/warmth are always restored unconditionally on boot (see main.cpp), so they never
  // diverge from SETTINGS at onEnter() -- comparing against SETTINGS here only fires on a genuine
  // user change. lightOn has no such guarantee (see lightOnChanged's declaration), so it's gated
  // on the user actually having touched it this session instead.
  //
  // A drag changes the hardware as it moves. Persist only a completed interaction.
  const bool changed = SETTINGS.frontlightBrightness != brightness || SETTINGS.frontlightWarmth != warmth ||
                       (lightOnChanged && SETTINGS.frontlightOn != (lightOn ? 1 : 0));
  if (changed) {
    SETTINGS.frontlightBrightness = brightness;
    SETTINGS.frontlightWarmth = warmth;
    if (lightOnChanged) SETTINGS.frontlightOn = lightOn ? 1 : 0;
    SETTINGS.saveToFile();
  }
#if FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO
  if (ttsVolumeDirty_ || ttsSpeedDirty_) {
    ttsVolumeDirty_ = false;
    ttsSpeedDirty_ = false;
    TTS_SETTINGS.saveToFile();
  }
#endif
}

void FrontlightPanelActivity::onExit() {
  saveLightSettings();
  closeRouting();
  Activity::onExit();
}

void FrontlightPanelActivity::onBrightnessEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  if (event.dragPermille < 0) return;
  self->brightness = clampBrightness(percentFromPermille(event.dragPermille));
  Frontlight.setBrightness(self->brightness);
  if (!self->lightOn) {
    self->lightOn = true;
    self->lightOnChanged = true;
    Frontlight.setOn(true);
  }
}

void FrontlightPanelActivity::onWarmthEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  if (event.dragPermille < 0) return;
  self->warmth = percentFromPermille(event.dragPermille);
  Frontlight.setWarmth(self->warmth);
}

void FrontlightPanelActivity::onToggleEvent(const fui::ActionEvent&, void* user) {
  static_cast<FrontlightPanelActivity*>(user)->toggleLight();
}

void FrontlightPanelActivity::onBrightnessStepEvent(const fui::ActionEvent& event, void* user) {
  static_cast<FrontlightPanelActivity*>(user)->adjustBrightness(event.value * FINE_STEP);
}

void FrontlightPanelActivity::onWarmthStepEvent(const fui::ActionEvent& event, void* user) {
  static_cast<FrontlightPanelActivity*>(user)->adjustWarmth(event.value * FINE_STEP);
}

void FrontlightPanelActivity::onDismissEvent(const fui::ActionEvent&, void* user) {
  static_cast<FrontlightPanelActivity*>(user)->close();
}

// One tap, and the drawer goes: the screen under it is what has to come back in the other polarity, and it does on its
// next frame (ActivityManager::applyOutputPolarity), drawn afresh with the full refresh every polarity change takes.
// Left open, the drawer would composite over a copy of that screen, whose pictures were drawn for the old polarity.
void FrontlightPanelActivity::onDarkModeEvent(const fui::ActionEvent&, void* user) {
  DarkModeNow::flip();
  static_cast<FrontlightPanelActivity*>(user)->close();
}

#if FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO
void FrontlightPanelActivity::onTtsPlayPauseEvent(const fui::ActionEvent&, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  auto& tts = TtsEngine::getInstance();
  if (tts.isActive()) {
    tts.togglePause();
    self->requestUpdate();
  } else if (tts.isReaderInBook()) {
    tts.requestReaderAction(TtsEngine::ReaderAction::StartOrToggle);
    self->close();
  }
}

void FrontlightPanelActivity::onTtsOutputEvent(const fui::ActionEvent&, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  TTS_SETTINGS.ensureLoaded();
  const uint8_t next = (TTS_SETTINGS.getOutputMode() == TtsSettingsStore::OUTPUT_BLUETOOTH)
                           ? TtsSettingsStore::OUTPUT_SPEAKER
                           : TtsSettingsStore::OUTPUT_BLUETOOTH;
  TTS_SETTINGS.setOutputMode(next);
  TTS_SETTINGS.saveToFile();
  TtsEngine::getInstance().ensureAudioRoute();
  self->requestUpdate();
}

void FrontlightPanelActivity::onTtsVolumeEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  if (event.dragPermille < 0) return;
  self->ttsVolume_ = percentFromPermille(event.dragPermille);
  self->ttsVolumeDirty_ = true;
  TtsEngine::getInstance().setVolume(self->ttsVolume_);
}

void FrontlightPanelActivity::onTtsVolumeStepEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  int next = static_cast<int>(self->ttsVolume_) + event.value * 10;
  if (next < 0) next = 0;
  if (next > 100) next = 100;
  if (next == self->ttsVolume_) return;
  self->ttsVolume_ = static_cast<uint8_t>(next);
  self->ttsVolumeDirty_ = true;
  TtsEngine::getInstance().setVolume(self->ttsVolume_);
  self->requestUpdate();
}

void FrontlightPanelActivity::onTtsSpeedStepEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  int next = static_cast<int>(self->ttsSpeedX100_) + event.value * 10;
  if (next < 50) next = 50;
  if (next > 200) next = 200;
  if (next == self->ttsSpeedX100_) return;
  self->ttsSpeedX100_ = static_cast<uint16_t>(next);
  self->ttsSpeedDirty_ = true;
  TtsEngine::getInstance().setSpeedX100(self->ttsSpeedX100_);
  self->requestUpdate();
}

void FrontlightPanelActivity::onTtsJumpBackEvent(const fui::ActionEvent&, void* user) {
  TtsEngine::getInstance().requestReaderAction(TtsEngine::ReaderAction::JumpToReadingPos);
  static_cast<FrontlightPanelActivity*>(user)->close();
}
#endif

void FrontlightPanelActivity::adjustBrightness(const int delta) {
  const uint8_t next = clampBrightness(static_cast<int>(brightness) + delta);
  if (next == brightness) return;
  brightness = next;
  Frontlight.setBrightness(brightness);
  if (!lightOn) {
    lightOn = true;
    lightOnChanged = true;
    Frontlight.setOn(true);
  }
  requestUpdate();
}

void FrontlightPanelActivity::adjustWarmth(const int delta) {
  int next = static_cast<int>(warmth) + delta;
  if (next < 0) next = 0;
  if (next > 100) next = 100;
  if (next == warmth) return;
  warmth = static_cast<uint8_t>(next);
  Frontlight.setWarmth(warmth);
  requestUpdate();
}

void FrontlightPanelActivity::toggleLight() {
  lightOn = !lightOn;
  lightOnChanged = true;
  Frontlight.setOn(lightOn);
  requestUpdate();
}

void FrontlightPanelActivity::close() {
  if (closing_) return;
  closing_ = true;
  mappedInput.suppressTouchContact();
  mappedInput.flushTouchEvents();
  finish();
}

void FrontlightPanelActivity::loop() {
  if (closing_) return;

  // routeHeld so the capsules track a finger: without it a contact is routed on its press and
  // release edges only, and a slider jumps to where the finger landed and then to where it
  // lifted with nothing in between.
  //
  // No draggingSlider bookkeeping here, unlike upstream: FUI's router grabs a drag to the element
  // it started on and commits a dragged contact as a drag rather than as a tap, so a drag that
  // ends over the page cannot reach the sheet's dismiss zone.
  const auto touch = routeTouch(mappedInput, /*routeHeld=*/true);
  if (touch.routed) {
    if (closing_) return;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
    if (touch.snap.touchReleased) {
      saveLightSettings();
      if (app.invalidated()) requestUpdate();
    }
#else
    if (app.invalidated()) requestUpdate();
#endif
    // A handled event may have been the dismiss, which has already called finish().
    if (touch) return;
    // Touch ended inside the sheet without hitting a control: suppress so it never leaks.
    if (touch.snap.touchReleased) {
      mappedInput.suppressTouchContact();
    }
  }

  // Upstream reaches this through an Activity::handleHomeGesture() override; this fork has no
  // such hook, so the gesture is polled here instead. Same meaning either way: the global Back
  // swipe closes the drawer.
  if (mappedInput.wasHomeGesture()) {
    close();
    return;
  }

  // Consume any swipe on the drawer so it never leaks to the reader underneath.
  const auto swipe = mappedInput.wasSwipe();
  if (swipe != MappedInputManager::SwipeDir::None) {
    if (layoutMetrics.bottom && swipe == MappedInputManager::SwipeDir::Down) {
      close();
      return;
    }
    mappedInput.suppressTouchContact();
    mappedInput.flushTouchEvents();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    close();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    toggleLight();
    return;
  }

  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Left},
                                       [this] { adjustBrightness(-BUTTON_BRIGHTNESS_STEP); });
  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Right},
                                       [this] { adjustBrightness(BUTTON_BRIGHTNESS_STEP); });
}

LightDrawerLayout::Model FrontlightPanelActivity::layoutModel() const {
  LightDrawerLayout::Model model;
  model.brightness = brightness;
  model.warmth = warmth;
  model.warmthKelvin = HalFrontlight::warmthToKelvin(warmth);
  model.lightOn = lightOn;
  model.dark = DarkModeNow::isDark();
  model.hasWarmth = Frontlight.hasColorTemperature();
  model.brightnessLabel = tr(STR_LIGHT_BRIGHTNESS);
  model.warmthLabel = tr(STR_LIGHT_WARMTH);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  model.backLabel = tr(STR_BACK);
#endif
#if FREEINK_DEVICE_METALIO_EINK4_PLUS && FREEINK_CAP_AUDIO
  auto& tts = TtsEngine::getInstance();
  model.hasTtsCard = true;
  model.ttsActive = tts.isActive();
  model.ttsPaused = tts.isPaused();
  model.ttsBtOutput = (TTS_SETTINGS.getOutputMode() == TtsSettingsStore::OUTPUT_BLUETOOTH);
  model.ttsVolume = ttsVolume_;
  model.ttsSpeedX100 = ttsSpeedX100_;
  model.ttsPlayLabel = model.ttsActive ? (model.ttsPaused ? tr(STR_TTS_PLAY) : tr(STR_TTS_PAUSE))
                                       : tr(STR_TTS_READ_ALOUD);
  model.ttsOutputLabel = model.ttsBtOutput ? tr(STR_TTS_BT_HEADPHONES) : tr(STR_TTS_SPEAKER);
  model.ttsVolumeLabel = tr(STR_TTS_VOLUME_SHORT);
  model.ttsSpeedLabel = tr(STR_TTS_SPEED);
  if (model.ttsActive && !tts.isFollowingPage() && tts.isReaderInBook()) {
    model.ttsJumpBackLabel = tr(STR_TTS_GO_TO_READING_POS);
  }
#endif
  return model;
}

void FrontlightPanelActivity::panelScreen(UiScreen& screen, void* user) {
  static_cast<FrontlightPanelActivity*>(user)->buildPanelScreen(screen);
}

void FrontlightPanelActivity::buildPanelScreen(UiScreen& screen) {
  LightDrawerLayout::build(screen, layoutModel(), layoutMetrics, panelHeight);
}

void FrontlightPanelActivity::render(RenderLock&&) {
  // The sheet covers only its own band and leaves the page around it standing, so the rest of the
  // frame must hold what is on the panel.
  //
  // NOT on the opening pass. dispatchLightPanelGesture() has already put the displayed frame
  // there, and it had to do more than a sync to manage it: in the reader the secondary buffer
  // holds Background-A's pre-rendered NEXT page rather than the displayed one, so syncing here
  // would copy that wrong page straight back over the prepared frame. (Device log: the drawer
  // opened over the previous screen with hasSecondary=1, i.e. the memcpy ran and was wrong.)
  //
  // Every LATER pass does need it: our own displayBuffer() below ends in a swap, so by the next
  // slider step the write buffer is two frames behind and the secondary holds the sheet frame we
  // just shipped -- which is exactly what a sync recovers. No pre-render can interfere, because
  // the reader is suspended while this is the current activity.
  if (!firstRender) renderer.syncWriteBufferFromDisplayed();

  // Before renderUi(): the sheet is sized at the top of the screen build. The header band is left
  // for GUI.drawHeader below: FUI has its own header component, but the firmware's header language
  // is the themes', and a drawer that titled itself differently from every other screen would read
  // as a different app.
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto tokens = uiThemeTokens(uiTarget);
  constexpr int16_t kSheetHeaderH = 48;
  layoutMetrics = LightDrawerLayout::metricsFor(tokens, kSheetHeaderH, PanelMetrics::COMPACT);
  layoutMetrics.bottom = true;
  layoutMetrics.sideInset = 24;
  layoutMetrics.controlHeight = 52;
#else
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto tokens = uiThemeTokens(uiTarget);
  layoutMetrics = LightDrawerLayout::metricsFor(tokens, static_cast<int16_t>(metrics.topPadding + metrics.headerHeight),
                                                PanelMetrics::COMPACT);
#endif
  panelHeight = LightDrawerLayout::sheetHeight(uiTarget, tokens, layoutModel(), layoutMetrics);
  renderUi();

  // After renderUi(), not before: the sheet paints its own body, which would otherwise erase the
  // header drawn onto it.
  const fui::SheetProps sheet;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const int sheetTop = renderer.getScreenHeight() - panelHeight - uiTarget.deviceContext().safeArea.bottom;
  const int titleY = sheetTop + sheet.grabberMargin + sheet.grabberHeight + sheet.grabberInset;
  renderer.drawText(UI_12_FONT_ID, 24, titleY + (kSheetHeaderH - renderer.getLineHeight(UI_12_FONT_ID)) / 2,
                    tr(STR_MENU_DISP_LIGHT), true, EpdFontFamily::BOLD);
  renderer.drawLine(24, titleY + kSheetHeaderH - 1, renderer.getScreenWidth() - 24, titleY + kSheetHeaderH - 1, true);
#else
  const int headerY = layoutMetrics.bottom
                          ? renderer.getScreenHeight() - panelHeight - uiTarget.deviceContext().safeArea.bottom +
                                sheet.grabberMargin + sheet.grabberHeight + sheet.grabberInset + metrics.topPadding
                          : metrics.topPadding;
  GUI.drawHeader(renderer, Rect{0, headerY, renderer.getScreenWidth(), metrics.headerHeight},
                 tr(STR_MENU_DISP_LIGHT));
#endif

  // Plain FAST throughout. The opening pass was briefly forced to HALF while the stale-frame bug
  // was still open; the device log showed HALF did not fix it (the content was wrong, not the
  // waveform) and cost ~2950 ms against ~1550 ms, so it bought a visible flash and nothing else.
  renderer.displayBuffer();
  firstRender = false;
}

#endif  // CP_TOUCH_UI
