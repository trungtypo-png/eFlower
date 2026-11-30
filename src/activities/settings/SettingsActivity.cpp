#include "SettingsActivity.h"

#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <Logging.h>

#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "SdCardFontGlobals.h"
#include "SettingActionDispatch.h"
#include "SettingsList.h"
#include "SettingsSubmenuActivity.h"
#include "TouchUi.h"
#include "UiFontScale.h"
#include "UiLanguage.h"
#include "activities/RenderLock.h"
#include "activities/ListTabBar.h"
#include "components/UITheme.h"
#include "components/themes/MetalioStyle.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include "activities/SliderPickerActivity.h"
#include "components/icons/metalioNav.h"
#include "components/themes/MetalioSettingsStyle.h"
#include "tts/TtsSettingsStore.h"
#endif
#include "fontIds.h"
#include "network/OtaBootSwitch.h"

namespace fui = freeink::ui;

namespace {
constexpr int kBottomInset = 12;
}  // namespace

bool SettingsActivity::isRowSelectable(const int index) const {
  return index >= 0 && index < settingsCount && !(*currentSettings)[index].isSeparator;
}

bool SettingsActivity::activatesOnFirstTap(const int index) const {
  return isRowSelectable(index) && (*currentSettings)[index].cyclesOnTap();
}

bool SettingsActivity::releaseBuriedState() {
  // The four tabs' rows, the submenus and the visible window's labels: ~80 SettingInfo rows with
  // their label vectors, in many small blocks across the heap. onEnter() builds them all again.
  std::vector<SettingInfo>().swap(displaySettings);
  std::vector<SettingInfo>().swap(readerSettings);
  std::vector<SettingInfo>().swap(controlsSettings);
  std::vector<SettingInfo>().swap(systemSettings);
#if FREEINK_CAP_AUDIO
  std::vector<SettingInfo>().swap(ttsSettings);
#endif
  std::vector<SettingInfo::SubmenuData>().swap(submenuData);
  for (std::string& label : windowLabels) std::string().swap(label);
  for (std::string& value : windowValues) std::string().swap(value);
  currentSettings = nullptr;
  settingsCount = 0;
  windowCount = 0;
  return true;
}

void SettingsActivity::onEnter() {
  needsHalfRefresh = true;
  buildRows();

  resetUi();
  // Opens on the Display tab with the bar focused; TabbedUiListActivity::onEnter() wires the row
  // and tab actions, points the screen at buildScreen(), and puts focus on the bar.
  enterCategory(0);
  TabbedUiListActivity::onEnter();
  // Another tab when asked for one (the serial CMD:ACT:SETTINGS:<tab>), the way a tap on it goes.
  if (initialTab > 0) selectTab(initialTab);
}

void SettingsActivity::rebuildRowsIfShownChanged() {
  bool changed = false;
  for (size_t i = 0; i < shownAnswerCount; ++i) changed |= shownAnswers[i].fn() != shownAnswers[i].shown;
  if (!changed) return;
  // The rows that come and go follow the one that decides them, so the selected row keeps its index.
  buildRows();
  enterCategory(selectedTab());
}

void SettingsActivity::buildRows() {
  shownAnswerCount = 0;
  // Build per-category vectors from the shared settings list.
  // addTo tracks the last subcategory per vector and automatically inserts a separator
  // row whenever a setting carries a new subcategory label.
  displaySettings.clear();
  readerSettings.clear();
  controlsSettings.clear();
  systemSettings.clear();
#if FREEINK_CAP_AUDIO
  ttsSettings.clear();
#endif
  submenuData.clear();
  displaySettings.reserve(20);
  readerSettings.reserve(30);
  controlsSettings.reserve(8);
  systemSettings.reserve(20);
  submenuData.reserve(4);

  // Rows go in plain; the subcategory separators are inserted at the END, once prepareSubmenus
  // has moved whatever it is going to move into submenus.
  //
  // Inserting them here instead put headings in front of rows that were about to leave. The
  // gesture rows are the case that showed it: four groups' worth of headings went into the
  // Controls tab, then all twenty rows moved into the Gesture actions submenu, and three of the
  // four headings stayed behind with nothing underneath them. Separators describe a list, so
  // they can only be computed once the list has stopped changing -- which is the order
  // MenuListActivity has always used.
  auto addTo = [](std::vector<SettingInfo>& vec, const SettingInfo& s) { vec.push_back(s); };
  auto addToMoved = [](std::vector<SettingInfo>& vec, SettingInfo s) { vec.push_back(std::move(s)); };

  bool sawReaderFontSection = false;
  bool insertedFontDownload = false;
  bool sawIncludeBetaUpdates = false;
  SettingInfo includeBetaUpdatesSetting{};

  auto insertFontDownloadBelowFontSection = [&]() {
    auto fontDownload = SettingInfo::Action(StrId::STR_FONT_MANAGER, SettingAction::DownloadFonts);
    fontDownload.withSubcategory(StrId::STR_MENU_READER_FONT);
    addToMoved(readerSettings, std::move(fontDownload));
    insertedFontDownload = true;
  };

  forEachSetting([&](const SettingInfo& setting) {
    if (setting.category == StrId::STR_NONE_OPT) return;
    if (setting.shownWhen) {
      const bool shown = setting.shownWhen();
      bool known = false;
      for (size_t i = 0; i < shownAnswerCount; ++i) known |= shownAnswers[i].fn == setting.shownWhen;
      if (!known && shownAnswerCount < MAX_SHOWN_ANSWERS) shownAnswers[shownAnswerCount++] = {setting.shownWhen, shown};
      if (!shown) return;
    }
    if (setting.category == StrId::STR_CAT_SYSTEM &&
        (setting.nameId == StrId::STR_USE_CLOCK || setting.nameId == StrId::STR_CLOCK_FORMAT ||
         setting.nameId == StrId::STR_TIMEZONE)) {
      return;
    }
    // Enrich font-family entries with SD card families discovered at boot.
    // The row is the walk's temporary; the screen keeps its own copy, and only that is enriched.
    SettingInfo enriched = setting;
    if (setting.key &&
        (std::strcmp(setting.key, "fontFamily") == 0 || std::strcmp(setting.key, "txtFontFamily") == 0)) {
      const uint8_t n = fontFamilyOptionCount();
      enriched.enumLabels.clear();
      enriched.enumLabels.reserve(n);
      for (uint8_t i = 0; i < n; i++) enriched.enumLabels.push_back(fontFamilyOptionLabel(i));
    }
    if (enriched.nameId == StrId::STR_INCLUDE_BETA_UPDATES) {
      includeBetaUpdatesSetting = enriched;
      sawIncludeBetaUpdates = true;
      return;
    }
    const bool isReaderFontEntry =
        enriched.category == StrId::STR_CAT_READER &&
        (enriched.submenu == StrId::STR_MENU_READER_FONT || enriched.submenu == StrId::STR_MENU_TXT_FONT);

    if (!insertedFontDownload && sawReaderFontSection && !isReaderFontEntry) {
      insertFontDownloadBelowFontSection();
    }

    if (enriched.category == StrId::STR_CAT_DISPLAY) {
      addTo(displaySettings, enriched);
    } else if (enriched.category == StrId::STR_CAT_READER) {
      addTo(readerSettings, enriched);
    } else if (enriched.category == StrId::STR_CAT_CONTROLS) {
      addTo(controlsSettings, enriched);
    } else if (enriched.category == StrId::STR_CAT_SYSTEM) {
      addTo(systemSettings, enriched);
    }
    if (isReaderFontEntry) sawReaderFontSection = true;

    // Web-only categories (KOReader Sync, OPDS Browser) are skipped for device UI
  });

  if (!insertedFontDownload && sawReaderFontSection) {
    insertFontDownloadBelowFontSection();
  }

  // Device-only ACTION items — subcategory drives separator insertion automatically.
#if !FREEINK_DEVICE_METALIO_EINK4_PLUS
  controlsSettings.insert(controlsSettings.begin(),
                          SettingInfo::Action(StrId::STR_REMAP_FRONT_BUTTONS, SettingAction::RemapFrontButtons));
  controlsSettings.insert(controlsSettings.begin(), SettingInfo::Separator(StrId::STR_MENU_BTN_PHYSICAL));
#endif

  auto buttonOverview = SettingInfo::Action(StrId::STR_BTN_ACTIONS_OVERVIEW, SettingAction::ButtonActionsOverview);
  buttonOverview.withSubcategory(StrId::STR_MENU_BTN_ACTIONS);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const auto lastButtonAction = std::find_if(controlsSettings.rbegin(), controlsSettings.rend(),
                                            [](const SettingInfo& row) { return row.submenu == StrId::STR_MENU_BTN_COMBOS; });
  controlsSettings.insert(lastButtonAction.base(), std::move(buttonOverview));
#else
  addToMoved(controlsSettings, std::move(buttonOverview));
#endif

#if CP_TOUCH_UI
  // The same thing for touch: where the zones are and what each currently does. Sits beside
  // the gesture rows it summarises. Inside the CP_TOUCH_UI bracket with every other touch-UI
  // row, so a non-touch build does not construct a SettingInfo it will only delete again --
  // the runtime requiring() below is for a multi-board binary, not a substitute for the gate.
  addToMoved(controlsSettings,
             std::move(SettingInfo::Action(StrId::STR_GEST_ACTIONS_OVERVIEW, SettingAction::GestureActionsOverview)
                           .withSubcategory(StrId::STR_MENU_GESTURE_ACTIONS)
                           .requiring(SettingRequires::TouchPanel)));
#endif  // CP_TOUCH_UI

  addToMoved(readerSettings, SettingInfo::Action(StrId::STR_CUSTOMISE_STATUS_BAR, SettingAction::CustomiseStatusBar));

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  auto language = SettingInfo::DynamicEnum(
      StrId::STR_LANGUAGE, {}, [](const void*) -> uint8_t { return I18N.getLanguage() == Language::VI; },
      [](void*, uint8_t value) { UiLanguage::apply(value == 1 ? Language::VI : Language::EN); });
  language.enumLabels = {I18N.getLanguageName(Language::EN), I18N.getLanguageName(Language::VI)};
  addToMoved(systemSettings, std::move(language));
#else
  addToMoved(systemSettings, SettingInfo::Action(StrId::STR_LANGUAGE, SettingAction::Language));
#endif
  addToMoved(systemSettings, SettingInfo::Action(StrId::STR_KEYBOARD_LAYOUTS, SettingAction::KeyboardLayouts));
  addToMoved(systemSettings, std::move(SettingInfo::Action(StrId::STR_WIFI_NETWORKS, SettingAction::Network)
                                           .withSubcategory(StrId::STR_MENU_SYS_NETWORK)));
  addToMoved(systemSettings, std::move(SettingInfo::Action(StrId::STR_KOREADER_SYNC, SettingAction::KOReaderSync)
                                           .withSubcategory(StrId::STR_MENU_SYS_NETWORK)));
  addToMoved(systemSettings, std::move(SettingInfo::Action(StrId::STR_OPDS_SERVERS, SettingAction::OPDSBrowser)
                                           .withSubcategory(StrId::STR_MENU_SYS_NETWORK)));
  addToMoved(systemSettings, std::move(SettingInfo::Action(StrId::STR_CLOCK_SETTINGS, SettingAction::ClockSettings)
                                           .withSubcategory(StrId::STR_MENU_SYS_TOOLS)));
  addToMoved(systemSettings, std::move(SettingInfo::Action(StrId::STR_WEATHER_SETTINGS, SettingAction::Weather)
                                           .withSubcategory(StrId::STR_MENU_SYS_TOOLS)));
#if FREEINK_CAP_AUDIO
#if !FREEINK_DEVICE_METALIO_EINK4_PLUS
  addToMoved(systemSettings, std::move(SettingInfo::Action(StrId::STR_TTS_SETTINGS, SettingAction::TtsSettings)
                                           .withSubcategory(StrId::STR_MENU_SYS_TOOLS)));
#endif
#endif
  // Every file on the card, images and sidecars included. Housekeeping rather than reading, so it
  // lives here and not on Home, whose browser lists only books.
  addToMoved(systemSettings, std::move(SettingInfo::Action(StrId::STR_ALL_FILES, SettingAction::AllFiles)
                                           .withSubcategory(StrId::STR_MENU_SYS_TOOLS)));
  addToMoved(systemSettings, std::move(SettingInfo::Action(StrId::STR_CLEAR_READING_CACHE, SettingAction::ClearCache)
                                           .withSubcategory(StrId::STR_MENU_SYS_SYSTEM)));
  addToMoved(systemSettings, std::move(SettingInfo::Action(StrId::STR_SCREEN_REPAIR, SettingAction::ScreenRepair)
                                           .withSubcategory(StrId::STR_MENU_SYS_SYSTEM)));

  // A partition table with one app slot (a BOOX Picco on Onyx's stock table) has nowhere to write
  // an update but over the running app, so the System Update submenu does not exist there.
  const bool canSelfUpdate = ota_boot::idleAppPartition() != nullptr;
  if (canSelfUpdate) {
    addToMoved(systemSettings,
               std::move(SettingInfo::Separator(StrId::STR_SYSTEM_UPDATE_TYPE1).withSubmenu(StrId::STR_SYSTEM_UPDATE)));
    addToMoved(systemSettings, std::move(SettingInfo::Action(StrId::STR_CHECK_UPDATES, SettingAction::CheckForUpdates)
                                             .withSubmenu(StrId::STR_SYSTEM_UPDATE)));
    if (sawIncludeBetaUpdates) {
      addToMoved(systemSettings, std::move(includeBetaUpdatesSetting.withSubmenu(StrId::STR_SYSTEM_UPDATE)));
    }
    addToMoved(systemSettings,
               std::move(SettingInfo::Separator(StrId::STR_SYSTEM_UPDATE_TYPE2).withSubmenu(StrId::STR_SYSTEM_UPDATE)));
  }
  addToMoved(systemSettings, std::move(SettingInfo::Action(StrId::STR_READING_STATS, SettingAction::ReadingStats)
                                           .withSubcategory(StrId::STR_MENU_SYS_SYSTEM)));
  if (canSelfUpdate) {
    addToMoved(systemSettings,
               std::move(SettingInfo::Action(StrId::STR_SD_FIRMWARE_UPDATE, SettingAction::SdFirmwareUpdate)
                             .withSubmenu(StrId::STR_SYSTEM_UPDATE)));
  }
  // addToMoved(systemSettings,
  //            std::move(SettingInfo::Action(StrId::STR_SWITCH_TO_USB_DRIVE, SettingAction::SwitchToUsbDrive)
  //                          .withSubmenu(StrId::STR_SYSTEM_UPDATE)));
  addToMoved(systemSettings, std::move(SettingInfo::Action(StrId::STR_SYSTEM_INFO, SettingAction::SystemInfo)
                                           .withSubcategory(StrId::STR_MENU_SYS_SYSTEM)));
  // Next to System Information, which is where anyone chasing a "the power button did
  // nothing" report already looks.
  addToMoved(systemSettings, std::move(SettingInfo::Action(StrId::STR_BOOT_DIAGNOSTICS, SettingAction::BootDiagnostics)
                                           .withSubcategory(StrId::STR_MENU_SYS_SYSTEM)));
  // A comparison screen, not a setting: it decides whether the size ladder can ship fewer real
  // faces and scale the rest, which the coverage metrics in bench/font_main.cpp cannot settle.
  addToMoved(systemSettings, std::move(SettingInfo::Action(StrId::STR_FONT_SCALING_TEST, SettingAction::FontScalingTest)
                                           .withSubcategory(StrId::STR_MENU_SYS_SYSTEM)));

#if FREEINK_CAP_AUDIO
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  TTS_SETTINGS.ensureLoaded();
  ttsSettings.push_back(SettingInfo::Action(StrId::STR_TTS_VOICE, SettingAction::TtsVoice)
                            .withSubcategory(StrId::STR_METALIO_VOICE_GROUP)
                            .withDisplayGetter([](void*) { return TTS_SETTINGS.getVoice(); }));
  ttsSettings.push_back(SettingInfo::Action(StrId::STR_TTS_SPEED, SettingAction::TtsSpeed)
                            .withSubcategory(StrId::STR_METALIO_VOICE_GROUP)
                            .withDisplayGetter([](void*) { return TTS_SETTINGS.getSpeedString(); }));
  ttsSettings.push_back(SettingInfo::Action(StrId::STR_TTS_AUDIO_OUTPUT, SettingAction::TtsOutput)
                            .withSubcategory(StrId::STR_METALIO_PLAYBACK_GROUP)
                            .withDisplayGetter([](void*) {
                              const auto label = TTS_SETTINGS.getOutputMode() == TtsSettingsStore::OUTPUT_BLUETOOTH
                                                     ? StrId::STR_TTS_BT_SPEAKER
                                                     : StrId::STR_TTS_SPEAKER;
                              return std::string(I18N.get(label));
                            }));
  ttsSettings.push_back(SettingInfo::DynamicToggle(StrId::STR_TTS_AUTO_PREFETCH,
                            [](const void*) -> uint8_t { return TTS_SETTINGS.getAutoPrefetchChapter(); },
                            [](void*, uint8_t value) {
                              TTS_SETTINGS.setAutoPrefetchChapter(value);
                              TTS_SETTINGS.saveToFile();
                            }).withSubcategory(StrId::STR_METALIO_PLAYBACK_GROUP));
  ttsSettings.push_back(SettingInfo::DynamicToggle(StrId::STR_TTS_CHAPTER_END_CHIME,
                            [](const void*) -> uint8_t { return TTS_SETTINGS.getAnnounceChapterEnd(); },
                            [](void*, uint8_t value) {
                              TTS_SETTINGS.setAnnounceChapterEnd(value);
                              TTS_SETTINGS.saveToFile();
                            }).withSubcategory(StrId::STR_METALIO_PLAYBACK_GROUP));
  ttsSettings.push_back(SettingInfo::Action(StrId::STR_TTS_ACCOUNT, SettingAction::TtsAccount)
                            .withSubcategory(StrId::STR_METALIO_SERVICE_GROUP));
  ttsSettings.push_back(SettingInfo::Action(StrId::STR_METALIO_ADVANCED_AUDIO, SettingAction::TtsSettings)
                            .withSubcategory(StrId::STR_METALIO_SERVICE_GROUP));
#else
  addToMoved(ttsSettings, std::move(SettingInfo::Action(StrId::STR_TTS_SETTINGS, SettingAction::TtsSettings)
                                        .withSubcategory(StrId::STR_CAT_TTS)));
#endif
  SettingInfo::groupRows(ttsSettings, submenuData);
#endif

  // Each tab ends up holding exactly the rows it will show, grouped under its headings; the same
  // goes for each submenu's own rows.
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  for (auto& item : displaySettings) {
    if (item.submenu == StrId::STR_MENU_DISP_REFRESH || item.submenu == StrId::STR_MENU_DISP_LIGHT) {
      item.subcategory = item.submenu;
      item.submenu = StrId::STR_NONE_OPT;
    }
  }
#endif
  SettingInfo::groupRows(displaySettings, submenuData);
  SettingInfo::groupRows(readerSettings, submenuData);
  SettingInfo::groupRows(controlsSettings, submenuData);
  SettingInfo::groupRows(systemSettings, submenuData);
}

void SettingsActivity::onExit() {
  TabbedUiListActivity::onExit();
  // Both read SETTINGS, so they are independent — but they are a pair: the ladder binds the UI
  // fonts and reload() re-derives the metrics sized to hold them. Changing one without the other
  // leaves rows that clip their own text.
  applyUiFontScale();               // Re-bind the UI font ladder in case the size was changed
  UITheme::getInstance().reload();  // Re-apply theme in case it was changed
}

void SettingsActivity::enterCategory(const int categoryIndex) {
  switch (categoryIndex) {
    case 0:
      currentSettings = &displaySettings;
      break;
    case 1:
      currentSettings = &readerSettings;
      break;
    case 2:
      currentSettings = &controlsSettings;
      break;
    case 3:
      currentSettings = &systemSettings;
      break;
#if FREEINK_CAP_AUDIO
    case 4:
      currentSettings = &ttsSettings;
      break;
#endif
  }
  settingsCount = static_cast<int>(currentSettings->size());
  listTapActivation.reset();
}

void SettingsActivity::activateIndex(const int index) {
  if (index < 0 || index >= settingsCount) {
    return;
  }
  app.clearTapFlash();

  const auto& setting = (*currentSettings)[index];
  if (setting.isSeparator) return;

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (setting.action == SettingAction::TtsSpeed) {
    SliderPickerActivity::Config config{};
    config.titleId = StrId::STR_TTS_SPEED;
    config.hintId = StrId::STR_NONE_OPT;
    config.minValue = 50;
    config.maxValue = 200;
    config.initialValue = TTS_SETTINGS.getSpeedX100();
    config.formatValue = [](int value) {
      char rating[16];
      snprintf(rating, sizeof(rating), "%d.%02dx", value / 100, value % 100);
      return std::string(rating);
    };
    startActivityForResult(std::make_unique<SliderPickerActivity>(renderer, mappedInput, std::move(config)),
                           [this](const ActivityResult& result) {
                             const auto* speed = std::get_if<PercentResult>(&result.data);
                             if (!result.isCancelled && speed) {
                               TTS_SETTINGS.setSpeedX100(static_cast<uint16_t>(speed->percent));
                               TTS_SETTINGS.saveToFile();
                             }
                             requestUpdate();
                           });
    return;
  }
#endif
  if (setting.opensSelector()) {
    auto selector = createSelectorActivity(setting, renderer, mappedInput);
    if (selector) {
      const auto previousTheme = SETTINGS.uiTheme;
      startActivityForResult(std::move(selector), [this, previousTheme](const ActivityResult&) {
        if (BoardConfig::isMetalioEInk4Plus() && SETTINGS.uiTheme != previousTheme) {
          RenderLock lock{RenderLock::ExclusiveActivityAccess{}};
          UITheme::getInstance().reload();
          resetUi();
        }
        CrossPointSettings::normalizeDependentSettings(SETTINGS);
        SETTINGS.saveToFile();
        needsHalfRefresh = true;
        rebuildRowsIfShownChanged();
      });
    }
    return;
  }

  if (setting.type == SettingType::ACTION && tryOpenSliderFor(setting.action, [this] { needsHalfRefresh = true; })) {
    return;
  }

  if (setting.type == SettingType::ACTION) {
    auto resultHandler = [this](const ActivityResult& result, const bool usedWifi) {
      CrossPointSettings::normalizeDependentSettings(SETTINGS);
      SETTINGS.saveToFile();
      if (usedWifi) restartToSettingsIfRadioLeftOn();
      needsHalfRefresh = true;
      const auto* menuResult = std::get_if<MenuResult>(&result.data);
      if (menuResult && menuResult->action != -1) {
        auto activity = createActivityForAction(static_cast<SettingAction>(menuResult->action), renderer, mappedInput);
        if (activity) {
          const bool nextUsedWifi = activity->usesWifi();
          startActivityForResult(std::move(activity), [this, nextUsedWifi](const ActivityResult&) {
            CrossPointSettings::normalizeDependentSettings(SETTINGS);
            SETTINGS.saveToFile();
            if (nextUsedWifi) restartToSettingsIfRadioLeftOn();
            needsHalfRefresh = true;
          });
        }
      }
    };

    if (setting.action == SettingAction::Submenu) {
      auto it = std::find_if(submenuData.begin(), submenuData.end(),
                             [&setting](const SettingInfo::SubmenuData& d) { return d.id == setting.nameId; });
      if (it != submenuData.end()) {
        startActivityForResult(
            std::make_unique<SettingsSubmenuActivity>(renderer, mappedInput, setting.nameId, it->items),
            [this](const ActivityResult&) { needsHalfRefresh = true; });
      }
    } else {
      auto activity = createActivityForAction(setting.action, renderer, mappedInput);
      if (activity) {
        const bool usedWifi = activity->usesWifi();
        startActivityForResult(std::move(activity), [resultHandler, usedWifi](const ActivityResult& result) {
          resultHandler(result, usedWifi);
        });
      }
    }
    return;
  }

  setting.toggleValue();
  CrossPointSettings::normalizeDependentSettings(SETTINGS);
  SETTINGS.saveToFile();
  if (setting.valuePtr == &CrossPointSettings::uiFontSize) {
    RenderLock lock{RenderLock::ExclusiveActivityAccess{}};
    applyUiFontScale();
    UITheme::getInstance().reload();
    resetUi();
    needsHalfRefresh = true;
  }
  // Last use of `setting`: a rebuild replaces the row it refers to.
  rebuildRowsIfShownChanged();
  // Repaint: nothing else will. Every other way this list changes asks for an
  // update -- moveSelectionTo(), the swipe handler, routeListTouch() -- but the
  // Confirm path in the list controller calls activateIndex() and
  // returns, so an inline toggle would change and persist the value while the
  // row kept showing the old one until some later event forced a render.
  // MenuListActivity::toggleCurrentItem() does this too, which is why the
  // submenus were never affected.
  //
  // Whole-screen rather than the one row on purpose: normalizeDependentSettings()
  // may have changed other rows' values as well.
  requestUpdate();
}

void SettingsActivity::materializeListWindow() {
  windowFirst = static_cast<uint16_t>(std::max(0, std::min(activeNav().top, settingsCount)));
  windowCount = static_cast<uint16_t>(
      std::min(static_cast<size_t>(settingsCount - windowFirst), static_cast<size_t>(LIST_WINDOW_CAPACITY)));
  for (uint16_t offset = 0; offset < windowCount; ++offset) {
    const size_t index = windowFirst + offset;
    const auto& setting = (*currentSettings)[index];
    windowLabels[offset] =
        setting.isSeparator && setting.nameId != StrId::STR_NONE_OPT ? I18N.get(setting.nameId) : setting.getTitle();
    // A TOGGLE row gets fui::list's switch rather than the words ON/OFF: ListItem::toggle
    // replaces the value slot with the same widget ToggleRowProps draws, and the switch visuals
    // are already inside list(), so this is a flag rather than new drawing code. The value string
    // is skipped for those rows -- list() ignores it when toggle is set, so building it would be
    // a std::string per row per render for nothing.
    const bool isToggle = !setting.isSeparator && setting.type == SettingType::TOGGLE;
    windowValues[offset] = isToggle ? std::string{} : setting.getDisplayValue();
    auto& row = windowItems[offset];
    row = {};
    row.label = windowLabels[offset].c_str();
    row.value = windowValues[offset].empty() ? nullptr : windowValues[offset].c_str();
    row.toggle = isToggle;
    row.toggleChecked = isToggle && setting.getToggleState();
    row.actionValue = static_cast<int16_t>(index);
    row.enabled = !setting.isSeparator;
    row.isHeader = setting.isSeparator;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
    MetalioSettingsStyle::setActionChevron(row);
    row.boxCorners = (index == windowFirst || (index > 0 && (*currentSettings)[index - 1].isSeparator))
                         ? fui::CornersTop
                         : 0;
    if (index + 1 == currentSettings->size() || (*currentSettings)[index + 1].isSeparator) {
      row.boxCorners |= fui::CornersBottom;
    }
#endif
  }
}

void SettingsActivity::buildScreen(UiScreen& screen) {
  if (BoardConfig::isMetalioEInk4Plus()) {
    const Rect header = settingsHeaderRect();
    screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(header.y + header.height + 10),
                                                 MetalioStyle::sideInset, kBottomInset, MetalioStyle::sideInset});
    auto background = screen.frame().screen();
    background.y = static_cast<int16_t>(header.y + header.height);
    background.height = static_cast<int16_t>(screen.frame().screen().bottom() - background.y);
    screen.target().fill(background, MetalioStyle::canvas);
  } else {
    // Classic reserves a line for the firmware version above the footer strip.
    layoutListArea(screen, 0, 0, /*spacer=*/false, CROSSPOINT_VERSION);
  }

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  constexpr fui::BitmapRef icons[] = {MetalioNavIcons::display, MetalioNavIcons::book, MetalioNavIcons::control,
                                      MetalioNavIcons::system, MetalioNavIcons::listen};
  fui::TabItem tabs[categoryCount]{};
  for (int slot = 0; slot < categoryCount; ++slot) {
    tabs[slot].label = slot == 4 ? tr(STR_METALIO_LISTEN) : tabLabel(slot);
    tabs[slot].icon = icons[slot];
    tabs[slot].value = static_cast<int16_t>(slot);
    tabs[slot].selected = slot == selectedTab();
  }
  auto tabProps = ListTabBar::props(screen, tabs, categoryCount, ACTION_USER, tabsFocused());
  tabProps.text = screen.theme().smallText;
  ListTabBar::drawMetalio(screen, screen.takeTop(tabBarHeight()), tabProps);
#else
  buildTabBar(screen);
#endif
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const Rect header = settingsHeaderRect();
  screen.setContentMarginFromScreen({
      static_cast<int16_t>(header.y + header.height + 10 + tabBarHeight() + 14), 0, kBottomInset, 0});
#else
  screen.spacer(static_cast<int16_t>(UITheme::getInstance().getMetrics().verticalSpacing));
#endif

  auto props = listProps(screen);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  MetalioSettingsStyle::apply(props, screen.theme().bodyText);
  props.rowInset = MetalioStyle::sideInset;
  props.scrollIndicatorInset = 3;
  props.scrollIndicatorWidth = 3;
#endif
  props.count = static_cast<uint16_t>(settingsCount);
  syncListViewport(screen, props);
  materializeListWindow();
  props.items = windowItems.data();
  props.itemsWindowFirst = windowFirst;
  props.itemsWindowCount = windowCount;
  noteListSelection(props);
  screen.list(props);
}

int16_t SettingsActivity::tabBarHeight() const {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  return MetalioStyle::tabBarHeight;
#else
  return static_cast<int16_t>(UITheme::getInstance().getMetrics().tabBarHeight);
#endif
}

void SettingsActivity::onBackFromTabs() {
  SETTINGS.saveToFile();
  onGoHome();
}

Rect SettingsActivity::settingsHeaderRect() const { return listHeaderRect(); }

void SettingsActivity::drawChrome() {
  const Rect header = settingsHeaderRect();
  if (!BoardConfig::isMetalioEInk4Plus()) {
    GUI.drawHeader(renderer, header, tr(STR_SETTINGS_TITLE), CROSSPOINT_VERSION);
    return;
  }

  GUI.drawHeader(renderer, header, tr(STR_SETTINGS_TITLE));
}

const char* SettingsActivity::footerConfirmLabel() const {
  // Confirm means "next tab" while the bar holds focus and "toggle" on a row, so the hint names
  // the category it would move to rather than a generic label.
  return selectedPosition() == 0 ? I18N.get(categoryNames[(selectedTab() + 1) % categoryCount]) : tr(STR_TOGGLE);
}

// Identical to UiListActivity::render() apart from the last line: this screen returns from a
// settings change that may have altered the theme, and on X3 the first frame after that needs a
// HALF refresh to clear the previous look rather than the FAST one the base ships.
void SettingsActivity::render(RenderLock&&) {
  renderer.clearScreen();
  drawChrome();
  renderUi();
  for (int pass = 0; activeNav().consumeRebuildNeeded() && pass < 8; ++pass) {
    renderer.clearScreen();
    drawChrome();
    renderUi();
  }
  publishListWindow();
  if (!BoardConfig::isMetalioEInk4Plus()) drawFooter();

  // Only spend the HALF if enough FAST refreshes have piled up since the last one to have
  // reintroduced ghosting. needsHalfRefresh is armed on entry AND on returning from every
  // child activity, so without this gate bouncing in and out of a submenu paid a 2186 ms HALF
  // per return against a FAST's 435 ms (X3-measured), even when the previous HALF was three
  // updates ago. Correctness HALFs are armed via setNextDisplayRefreshMode() and bypass this
  // entirely -- see GfxRenderer::ghostClearingHalfWorthwhile().
  const bool halfRefresh =
      renderer.ghostsUnderFastRefresh() && needsHalfRefresh && renderer.ghostClearingHalfWorthwhile();
  // Cleared whether or not it was spent, i.e. a gated request is DROPPED, not deferred. Deferring
  // would land the 2.2 s stall a few cursor moves into the screen, which reads as a freeze; on
  // entry it reads as the screen change it is. The ghosting cost of dropping is marginal because
  // the gate only fires when a HALF ran within the last few updates.
  needsHalfRefresh = false;
  renderer.displayBuffer(halfRefresh ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
}
