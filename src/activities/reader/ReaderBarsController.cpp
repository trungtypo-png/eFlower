#include "ReaderBarsController.h"

#include <Epub/LineSpacing.h>
#include <GfxRenderer.h>
#include <HalFrontlight.h>
#include <I18n.h>
#include <Logging.h>

#include <cstdio>
#include <utility>

#include "MappedInputManager.h"
#include "ReaderLayoutControls.h"
#include "SdCardFontGlobals.h"
#include "SerialTestApi.h"
#include "activities/ListTabBar.h"
#include "activities/RenderLock.h"
#include "components/UIThemeTokens.h"
#include "util/SerialCommandGrammar.h"
#if FREEINK_CAP_AUDIO
#include "tts/TtsSettingsStore.h"
#endif

namespace fui = freeink::ui;
using namespace ReaderBarsLayout;
using ReaderLayout::Control;

namespace {

// The labels as the settings store the values: TEXT_DARKNESS and PARAGRAPH_ALIGNMENT, in their stored order.
constexpr StrId kDarknessLabels[] = {StrId::STR_NORMAL, StrId::STR_DARK, StrId::STR_EXTRA_DARK, StrId::STR_MAX_DARK,
                                     StrId::STR_LIGHT};
static_assert(sizeof(kDarknessLabels) / sizeof(kDarknessLabels[0]) == CrossPointSettings::TEXT_DARKNESS_COUNT);
constexpr StrId kAlignmentLabels[] = {StrId::STR_JUSTIFY, StrId::STR_ALIGN_LEFT, StrId::STR_CENTER,
                                      StrId::STR_ALIGN_RIGHT, StrId::STR_BOOK_S_STYLE};
static_assert(sizeof(kAlignmentLabels) / sizeof(kAlignmentLabels[0]) == CrossPointSettings::PARAGRAPH_ALIGNMENT_COUNT);
// The controls' labels, in ReaderLayout::Control order.
constexpr StrId kControlLabels[] = {
    StrId::STR_LAYOUT_SIZE,          StrId::STR_LAYOUT_LINES, StrId::STR_LAYOUT_MARGIN,  StrId::STR_LAYOUT_DARKNESS,
    StrId::STR_LAYOUT_PARAGRAPH_GAP, StrId::STR_LAYOUT_ALIGN, StrId::STR_LAYOUT_HYPHENS, StrId::STR_LAYOUT_BOOK_STYLE};
static_assert(sizeof(kControlLabels) / sizeof(kControlLabels[0]) == ReaderLayout::kControlCount);

const char* text(const StrId id) { return I18n::getInstance().get(id); }
const char* onOff(const bool on) { return text(on ? StrId::STR_ON : StrId::STR_OFF); }

}  // namespace

ReaderBarsController::ReaderBarsController(GfxRenderer& renderer, Info info)
    : UiAppHost(renderer), renderer(renderer), info(std::move(info)) {}

void ReaderBarsController::begin(const bool touch, const bool fontWaits) {
  fontWaits_ = fontWaits;
  starred = info.starred;
  autoRotate = info.autoRotate;
  autoTurnSeconds_ = info.autoTurnSeconds;
  autoTurnChanged_ = false;
  formatAutoRotateLabel();
  thisBookOnly = info.thisBookOnly;
  layout = thisBookOnly ? info.bookValues : info.globalValues;
  // Keys show their cursor from the start where they are the only way in; a touch board waits for a key.
  focus = touch ? Focus::None : Focus::Tabs;

  resetUi();
  area = fui::Rect{0, 0, static_cast<int16_t>(renderer.getScreenWidth()),
                   static_cast<int16_t>(renderer.getScreenHeight())};
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  constexpr int16_t barTabHeight = 76;
#else
  const int16_t barTabHeight = ListTabBar::HEIGHT;
#endif
  metrics =
      ReaderBarsLayout::metricsFor(uiTarget, uiThemeTokens(uiTarget), barTabHeight, touch, area.width, area.height);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  metrics.topBar = 0;
  metrics.button = static_cast<int16_t>(std::max<int>(58, metrics.button));
  metrics.gap = 10;
  metrics.sideInset = MetalioStyle::sideInset;
  focusedTab = Tab::Progress;
  panel = Panel::Progress;
#endif
  fontLabel = fontOptionLabel(layout.font);
  // Three actions, one handler: FreeInkApp keeps 8 a screen and drops any past that without a sign.
  app.on(ACTION_BAR, &ReaderBarsController::onAction, this);
  app.on(ACTION_TAB, &ReaderBarsController::onAction, this);
  app.on(ReaderLayoutSheet::ACTION_SHEET, &ReaderBarsController::onAction, this);
  app.setScreen(&ReaderBarsController::barsScreen, this);
}

void ReaderBarsController::appendDebugState(std::string& out) const {
  static constexpr const char* kFocus[] = {"none", "exit",   "star",  "tabs", "prev", "goto",
                                           "next", "layout", "title", "pull", "push", "list"};
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  static constexpr const char* kTab[] = {"progress", "navigation", "layout", "orientation", "more"};
#else
  static constexpr const char* kTab[] = {"navigation", "progress", "layout", "orientation", "more"};
#endif
  static constexpr const char* kPanel[] = {"none", "progress", "layout", "navigation", "orientation", "tools"};
  SerialCommandGrammar::appendField(out, "focus", kFocus[static_cast<uint8_t>(focus)]);
  SerialCommandGrammar::appendField(out, "tab", kTab[static_cast<uint8_t>(focusedTab)]);
  SerialCommandGrammar::appendField(out, "panel", kPanel[static_cast<uint8_t>(panel)]);
  if (focus == Focus::List) SerialCommandGrammar::appendField(out, "row", static_cast<long>(listFocus));
  SerialCommandGrammar::appendField(out, "starred", starred ? 1L : 0L);
  if (info.hasAutoRotate) SerialCommandGrammar::appendField(out, "autorotate", autoRotate ? 1L : 0L);
#if SERIAL_TEST_API
  // The Layout tab's values: what a device test checks a press against. Release builds keep the short reply.
  if (panel != Panel::Layout) return;
  SerialCommandGrammar::appendField(out, "target", static_cast<long>(layoutFocus));
  SerialCommandGrammar::appendField(out, "own", thisBookOnly ? 1L : 0L);
  SerialCommandGrammar::appendField(out, "size", static_cast<long>(layout.fontSize));
  SerialCommandGrammar::appendField(out, "lines", static_cast<long>(layout.lineSpacing));
  SerialCommandGrammar::appendField(out, "margin", static_cast<long>(layout.marginHorizontal));
  SerialCommandGrammar::appendField(out, "darkness", static_cast<long>(layout.textDarkness));
  SerialCommandGrammar::appendField(out, "paragraphs", layout.extraParagraphSpacing ? 1L : 0L);
  SerialCommandGrammar::appendField(out, "align", static_cast<long>(layout.paragraphAlignment));
  SerialCommandGrammar::appendField(out, "hyphens", layout.hyphenation ? 1L : 0L);
  SerialCommandGrammar::appendField(out, "bookstyle", layout.embeddedStyle ? 1L : 0L);
#endif
}

void ReaderBarsController::end() { closeRouting(); }

ReaderBarsLayout::Model ReaderBarsController::model() const {
  ReaderBarsLayout::Model model;
  model.title = info.title.c_str();
  model.starred = starred;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  model.showLight = Frontlight.present();
#endif
#if FREEINK_CAP_AUDIO
  model.showTts = true;
  model.ttsActive = info.ttsActive;
#endif
  model.panel = panel;
  model.focus = focus;
  model.focusedTab = focusedTab;
  model.bookLabel = tr(STR_BOOK);
  model.bookValue = info.bookValue.c_str();
  model.chapterLabel = tr(STR_CHAPTER);
  model.chapterValue = info.chapterValue.empty() ? nullptr : info.chapterValue.c_str();
  model.timeLabel = tr(STR_READING_STATS_TOTAL_TIME);
  model.timeValue = info.timeValue.empty() ? nullptr : info.timeValue.c_str();
  model.goToLabel = tr(STR_GO_TO_PERCENT);
  if (info.hasSync) {
    model.syncPullLabel = tr(STR_SYNC_PULL);
    model.syncPushLabel = tr(STR_SYNC_PUSH);
  }
  model.listFocus = listFocus;
  fillList(model, panel);
  return model;
}

void ReaderBarsController::fillList(ReaderBarsLayout::Model& model, const Panel which) const {
  uint8_t count = 0;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const auto add = [&](const StrId label, const Button button, const char* value = nullptr,
                       const Button decrement = Button::Dismiss) {
    if (count < kMaxListRows) model.list[count++] = {text(label), button, false, value, decrement};
  };
  const auto step = [&](const Control control) {
    const auto offset = static_cast<uint8_t>(control);
    add(kControlLabels[offset], static_cast<Button>(static_cast<uint8_t>(Button::StepUp) + offset), cellValue(control),
        static_cast<Button>(static_cast<uint8_t>(Button::StepDown) + offset));
  };
  switch (which) {
    case Panel::Progress:
      add(StrId::STR_SELECT_CHAPTER, Button::Chapters, model.chapterValue);
      add(StrId::STR_GO_TO_PERCENT, Button::GoTo, model.bookValue);
      add(StrId::STR_STARRED_PAGES, Button::StarredPages);
      add(StrId::STR_SEARCH, Button::Search);
      if (info.hasPrintedPages) add(StrId::STR_GO_TO_PRINTED_PAGE, Button::PrintedPage);
      break;
    case Panel::Navigation:
      TTS_SETTINGS.ensureLoaded();
      ttsSpeedValue_ = TTS_SETTINGS.getSpeedString();
      add(info.ttsActive ? StrId::STR_METALIO_STOP_AUDIO : StrId::STR_METALIO_START_AUDIO, Button::Tts);
      add(StrId::STR_TTS_VOICE, Button::TtsVoice, TTS_SETTINGS.getVoice().c_str());
      add(StrId::STR_TTS_SPEED, Button::TtsSpeed, ttsSpeedValue_.c_str());
      add(StrId::STR_TTS_EMOTION, Button::TtsEmotion, TTS_SETTINGS.getEmotionLabel());
      add(StrId::STR_TTS_PREFETCH_CHAPTER, Button::TtsPrefetch);
      break;
    case Panel::Layout:
      add(StrId::STR_LAYOUT_FONT, Button::Font, fontLabel.c_str());
      step(Control::Size);
      step(Control::Darkness);
      add(StrId::STR_THIS_BOOK_ONLY, Button::ThisBook, onOff(thisBookOnly));
      break;
    case Panel::Orientation: {
      constexpr StrId orientations[] = {StrId::STR_PORTRAIT, StrId::STR_LANDSCAPE_CW, StrId::STR_INVERTED,
                                        StrId::STR_LANDSCAPE_CCW};
      step(Control::Line);
      step(Control::Margin);
      add(StrId::STR_LAYOUT_ALIGN, Button::Align, cellValue(Control::Align));
      add(StrId::STR_ORIENTATION, Button::Rotate, text(orientations[info.orientation % 4]));
      if (info.hasAutoRotate) add(StrId::STR_AUTO_ROTATE, Button::AutoRotate, onOff(autoRotate));
      add(StrId::STR_THIS_BOOK_ONLY, Button::ThisBook, onOff(thisBookOnly));
      break;
    }
    case Panel::Tools:
      add(StrId::STR_DICTIONARY, Button::Dictionary);
      add(StrId::STR_FOOTNOTES, Button::Footnotes);
      autoTurnValue_ = autoTurnSeconds_ == 0
                           ? std::string(tr(STR_STATE_OFF))
                           : (std::to_string(autoTurnSeconds_) + tr(STR_SECONDS_SUFFIX));
      add(StrId::STR_AUTO_TURN_SECONDS, Button::AutoTurnUp, autoTurnValue_.c_str(), Button::AutoTurnDown);
      add(StrId::STR_BOOK_INFO, Button::Info);
      add(StrId::STR_READING_STATS_FOR_THIS_BOOK, Button::ReadingStats);
      add(StrId::STR_MORE, Button::More);
      break;
    case Panel::None:
      break;
  }
#else
  const auto add = [&](const StrId label, const Button button, const bool marked) {
    if (count < kMaxListRows) model.list[count++] = {text(label), button, marked};
  };
  switch (which) {
    case Panel::Navigation:
#if FREEINK_CAP_AUDIO
      TTS_SETTINGS.ensureLoaded();
      snprintf(ttsToggleLabel_, sizeof(ttsToggleLabel_), "%s", info.ttsActive ? "TTS: Stop" : "TTS: Start");
      model.list[count++] = {ttsToggleLabel_, Button::Tts, info.ttsActive};
      {
        const std::string& v = TTS_SETTINGS.getVoice();
        snprintf(ttsVoiceLabel_, sizeof(ttsVoiceLabel_), "Voice: %.24s", v.c_str());
        model.list[count++] = {ttsVoiceLabel_, Button::TtsVoice, false};
      }
      snprintf(ttsSpeedLabel_, sizeof(ttsSpeedLabel_), "Speed: %s", TTS_SETTINGS.getSpeedString().c_str());
      model.list[count++] = {ttsSpeedLabel_, Button::TtsSpeed, false};
      snprintf(ttsEmotionLabel_, sizeof(ttsEmotionLabel_), "Emotion: %s", TTS_SETTINGS.getEmotionLabel());
      model.list[count++] = {ttsEmotionLabel_, Button::TtsEmotion, false};
      model.list[count++] = {"Prefetch Ch.", Button::TtsPrefetch, false};
#else
      add(StrId::STR_SELECT_CHAPTER, Button::Chapters, false);
      add(StrId::STR_STARRED_PAGES, Button::StarredPages, false);
      if (info.hasPrintedPages) add(StrId::STR_GO_TO_PRINTED_PAGE, Button::PrintedPage, false);
      add(StrId::STR_SEARCH, Button::Search, false);
      add(StrId::STR_GO_HOME_BUTTON, Button::GoHome, false);
#endif
      break;
    case Panel::Orientation: {
      // CrossPointSettings::ORIENTATION's order, which Button follows from Portrait.
      constexpr StrId kNames[] = {StrId::STR_PORTRAIT, StrId::STR_LANDSCAPE_CW, StrId::STR_INVERTED,
                                  StrId::STR_LANDSCAPE_CCW};
      static_assert(sizeof(kNames) / sizeof(kNames[0]) == CrossPointSettings::ORIENTATION_COUNT);
      for (uint8_t o = 0; o < CrossPointSettings::ORIENTATION_COUNT; ++o) {
        add(kNames[o], static_cast<Button>(static_cast<uint8_t>(Button::Portrait) + o), o == info.orientation);
      }
      if (info.hasAutoRotate && count < kMaxListRows)
        model.list[count++] = {autoRotateLabel, Button::AutoRotate, false};
      break;
    }
    case Panel::None:
    case Panel::Progress:
    case Panel::Layout:
    case Panel::Tools:
      break;
  }
#endif
  model.listCount = count;
}

ReaderLayoutSheet::Model ReaderBarsController::sheetModel() {
  ReaderLayoutSheet::Model sheet;
  // A font that waits for the bars to close is marked, as an unsaved change is: the page keeps the one it has until
  // then.
  const char* fontName = text(StrId::STR_LAYOUT_FONT);
  if (fontPending()) {
    snprintf(fontCellLabel, sizeof(fontCellLabel), "%s *", fontName);
    fontName = fontCellLabel;
  }
  sheet.font = {fontName, fontLabel.c_str()};
  sheet.thisBook = {text(StrId::STR_THIS_BOOK_ONLY), onOff(thisBookOnly)};
  sheet.focus = focus == Focus::Layout ? layoutFocus : int16_t{-1};
  for (uint8_t c = 0; c < ReaderLayout::kControlCount; ++c) {
    sheet.controls[c] = {text(kControlLabels[c]), cellValue(static_cast<Control>(c))};
  }
  return sheet;
}

// A control's value as its cell shows it. Numbers go into cellValues, kept for the pass that draws them.
const char* ReaderBarsController::cellValue(const Control control) const {
  char* number = cellValues[static_cast<uint8_t>(control)];
  switch (control) {
    case Control::Size:
      snprintf(number, sizeof(cellValues[0]), "%u", static_cast<unsigned>(info.sizes.snap(layout.fontSize)));
      return number;
    case Control::Line: {
      const char* percent = lineSpacingStepLabel(layout.lineSpacing);
      return percent ? percent : text(StrId::STR_BOOK_S_STYLE);
    }
    case Control::Margin:
      snprintf(number, sizeof(cellValues[0]), "%u", static_cast<unsigned>(layout.marginHorizontal));
      return number;
    case Control::Darkness:
      return text(
          kDarknessLabels[layout.textDarkness < CrossPointSettings::TEXT_DARKNESS_COUNT ? layout.textDarkness : 0]);
    case Control::Paragraph:
      return onOff(layout.extraParagraphSpacing);
    case Control::Align:
      return text(kAlignmentLabels[layout.paragraphAlignment < CrossPointSettings::PARAGRAPH_ALIGNMENT_COUNT
                                       ? layout.paragraphAlignment
                                       : 0]);
    case Control::Hyphenation:
      return onOff(layout.hyphenation);
    case Control::BookStyle:
      return onOff(layout.embeddedStyle);
    case Control::Count:
      break;
  }
  return "";
}

void ReaderBarsController::barsScreen(UiScreen& screen, void* user) {
  static_cast<ReaderBarsController*>(user)->buildBars(screen);
}

void ReaderBarsController::buildBars(UiScreen& screen) {
  // An icon a tab, as KOReader's: five labels did not fit across the Murphy's 240 px, nor most of the translations.
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  constexpr fui::BitmapRef icons[] = {MetalioNavIcons::goTo, MetalioNavIcons::listen, MetalioNavIcons::type,
                                      MetalioNavIcons::page, MetalioNavIcons::more};
  constexpr StrId labels[] = {StrId::STR_METALIO_GO_TO, StrId::STR_METALIO_LISTEN, StrId::STR_METALIO_TYPE,
                              StrId::STR_METALIO_PAGE, StrId::STR_MORE};
  for (uint8_t i = 0; i < kTabCount; ++i) {
    const auto tab = static_cast<Tab>(i);
    tabs[i].selected = tab == focusedTab;
    tabs[i].label = tabs[i].selected ? text(labels[i]) : nullptr;
    tabs[i].icon = icons[i];
    tabs[i].value = static_cast<int16_t>(i);
  }
  auto props = ListTabBar::props(screen, tabs, kTabCount, ACTION_TAB, focus == Focus::Tabs);
  props.text = screen.theme().smallText;
  ReaderBarsLayout::build(screen, model(), metrics, props);
#else
  const freeink::Icon* icons[kTabCount] = {&icon_navigation_32, &icon_progress_32, &icon_layout_32,
                                           &icon_orientation_32, &icon_more_32};
  for (uint8_t i = 0; i < kTabCount; ++i) {
    tabs[i].label = nullptr;
    tabs[i].icon = fui::bitmapFromIcon(*icons[i]);
    tabs[i].value = static_cast<int16_t>(i);
    // The open panel's tab, or the one under the keys' cursor.
    const auto tab = static_cast<Tab>(i);
    tabs[i].selected =
        (panel == Panel::Progress && tab == Tab::Progress) || (panel == Panel::Layout && tab == Tab::Layout) ||
        (panel == Panel::Navigation && tab == Tab::Navigation) ||
        (panel == Panel::Orientation && tab == Tab::Orientation) || (focus == Focus::Tabs && tab == focusedTab);
  }
  fui::TabBarProps props = ListTabBar::props(screen, tabs, kTabCount, ACTION_TAB, focus == Focus::Tabs);
  const ReaderLayoutSheet::Model sheet = sheetModel();
  ReaderBarsLayout::Model bars = model();
  bars.layout = &sheet;
  ReaderBarsLayout::build(screen, bars, metrics, props);
#endif
}

void ReaderBarsController::draw() { renderUi(); }

void ReaderBarsController::close(const ReaderBarsResult::Action action) {
  ReaderBarsResult closing;
  closing.action = action;
  closing.starToggled = starToggled;
  closing.autoRotateToggled = autoRotateToggled;
  // The reader applied every change as it was made: nothing is left to apply but a font that waited.
  closing.layoutChanged = fontPending();
  closing.thisBookOnly = thisBookOnly;
  closing.layout = layout;
  result_ = closing;
  closed_ = true;
}

void ReaderBarsController::toggleStar() {
  {
    RenderLock lock;
    starred = !starred;
    starToggled = !starToggled;
  }
  redraw_ = true;
}

void ReaderBarsController::toggleAutoRotate() {
  {
    RenderLock lock;
    autoRotate = !autoRotate;
    autoRotateToggled = !autoRotateToggled;
    formatAutoRotateLabel();
  }
  redraw_ = true;
}

void ReaderBarsController::formatAutoRotateLabel() {
  snprintf(autoRotateLabel, sizeof(autoRotateLabel), "%s: %s", text(StrId::STR_AUTO_ROTATE), onOff(autoRotate));
}

void ReaderBarsController::openTab(const Tab tab) {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  constexpr Panel panels[] = {Panel::Progress, Panel::Navigation, Panel::Layout, Panel::Orientation, Panel::Tools};
  if (tab == Tab::Count) return;
  const Panel wanted = panels[static_cast<uint8_t>(tab)];
  if (!fits(wanted)) {
    close(ReaderBarsResult::Action::More);
    return;
  }
  const int16_t oldHeight = ReaderBarsLayout::bottomHeight(model(), metrics, area.height);
  {
    RenderLock lock;
    focusedTab = tab;
    panel = wanted;
    listFocus = 0;
    if (focus != Focus::None) focus = Focus::List;
  }
  pageRedraw_ = ReaderBarsLayout::bottomHeight(model(), metrics, area.height) < oldHeight;
  redraw_ = true;
#else
  switch (tab) {
    case Tab::More:
      close(ReaderBarsResult::Action::More);
      return;
    case Tab::Navigation:
    case Tab::Progress:
    case Tab::Layout:
    case Tab::Orientation: {
      const Panel wanted = tab == Tab::Navigation    ? Panel::Navigation
                           : tab == Tab::Progress    ? Panel::Progress
                           : tab == Tab::Orientation ? Panel::Orientation
                                                     : Panel::Layout;
      // A screen too short for the panel even without the top bar has the chapter list or the reader menu instead.
      if (panel == Panel::None && !fits(wanted)) {
        close(wanted == Panel::Navigation ? ReaderBarsResult::Action::Contents : ReaderBarsResult::Action::More);
        return;
      }
      // Tapping the already-open tab collapses its panel while keeping the bars open;
      // tapping a different tab switches panels directly without closing the bars.
      if (panel == wanted) {
        {
          RenderLock lock;
          panel = Panel::None;
          if (focus != Focus::None) focus = Focus::Tabs;
        }
        pageRedraw_ = true;
        redraw_ = true;
        return;
      }
      const bool hadPanel = (panel != Panel::None);
      {
        RenderLock lock;
        panel = wanted;
        layoutFocus = 0;
        // On the current orientation, or the list's first row.
        listFocus = wanted == Panel::Orientation ? info.orientation : uint8_t{0};
        if (focus != Focus::None) {
          focus = wanted == Panel::Progress ? Focus::GoTo : wanted == Panel::Layout ? Focus::Layout : Focus::List;
        }
      }
      if (hadPanel) pageRedraw_ = true;
      redraw_ = true;
      return;
    }
    case Tab::Count:
      return;
  }
#endif
}

bool ReaderBarsController::fits(const Panel wanted) const {
#if !FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (wanted == Panel::Layout) return ReaderBarsLayout::layoutFits(metrics, area.height);
#endif
  // As the panel would lie, without opening it.
  ReaderBarsLayout::Model probe = model();
  probe.panel = wanted;
  fillList(probe, wanted);
  return ReaderBarsLayout::panelFits(probe, metrics, area.height);
}

void ReaderBarsController::pressControl(const Control control, const int delta) {
  {
    RenderLock lock;
    ReaderLayout::press(layout, control, delta, info.sizes);
  }
  redraw_ = true;
  layoutChanged_ = true;
}

void ReaderBarsController::stepAutoTurn(const int delta) {
  static constexpr uint8_t kSteps[] = {0, 5, 10, 15, 20, 30, 45, 60, 90, 120};
  uint8_t next = autoTurnSeconds_;
  if (delta > 0) {
    next = kSteps[sizeof(kSteps) - 1];
    for (const uint8_t s : kSteps) {
      if (s > autoTurnSeconds_) {
        next = s;
        break;
      }
    }
  } else if (delta < 0) {
    next = 0;
    for (const uint8_t s : kSteps) {
      if (s < autoTurnSeconds_) next = s;
    }
  }
  if (next == autoTurnSeconds_) return;
  {
    RenderLock lock;
    autoTurnSeconds_ = next;
  }
  autoTurnChanged_ = true;
  redraw_ = true;
}

// Off: the book follows the global settings, which the sheet shows from then on and changes for every book. On: the
// values on show become the book's own.
void ReaderBarsController::flipThisBookOnly() {
  {
    RenderLock lock;
    thisBookOnly = !thisBookOnly;
    if (!thisBookOnly) layout = info.globalValues;
  }
  redraw_ = true;
  layoutChanged_ = true;
}

void ReaderBarsController::onAction(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<ReaderBarsController*>(user);
  switch (event.action) {
    case ACTION_BAR:
      self->pressButton(static_cast<Button>(event.value));
      return;
    case ACTION_TAB:
      if (event.value >= 0 && event.value < kTabCount) self->openTab(static_cast<Tab>(event.value));
      return;
    case ReaderLayoutSheet::ACTION_SHEET:
      self->pressSheet(event.value);
      return;
    default:
      return;
  }
}

void ReaderBarsController::pressButton(const Button button) {
  const auto value = static_cast<uint8_t>(button);
  const auto down = static_cast<uint8_t>(Button::StepDown);
  const auto up = static_cast<uint8_t>(Button::StepUp);
  if (value >= down && value < up + ReaderLayout::kStepperCount) {
    const bool increase = value >= up;
    pressControl(static_cast<Control>(value - (increase ? up : down)), increase ? 1 : -1);
    return;
  }
  switch (button) {
    case Button::Dismiss:
      close(ReaderBarsResult::Action::None);
      return;
    case Button::Font:
      nextFont();
      return;
    case Button::ThisBook:
      flipThisBookOnly();
      return;
    case Button::Align:
      pressControl(Control::Align, 1);
      return;
    case Button::Rotate:
      close(ReaderBarsResult::Action::Orientation);
      result_.orientation = static_cast<uint8_t>((info.orientation + 1) % CrossPointSettings::ORIENTATION_COUNT);
      return;
    case Button::More:
      close(ReaderBarsResult::Action::More);
      return;
    case Button::Dictionary:
      close(ReaderBarsResult::Action::Dictionary);
      return;
    case Button::Footnotes:
      close(ReaderBarsResult::Action::Footnotes);
      return;
    case Button::AutoTurn:
      close(ReaderBarsResult::Action::AutoTurn);
      return;
    case Button::AutoTurnDown:
      stepAutoTurn(-1);
      return;
    case Button::AutoTurnUp:
      stepAutoTurn(1);
      return;
    case Button::ReadingStats:
      close(ReaderBarsResult::Action::ReadingStats);
      return;
    case Button::StepDown:
    case Button::StepUp:
      return;
    case Button::Exit:
      close(ReaderBarsResult::Action::Exit);
      return;
    case Button::Star:
      toggleStar();
      return;
    case Button::Light:
      close(ReaderBarsResult::Action::Light);
      return;
    case Button::Tts:
      close(ReaderBarsResult::Action::Tts);
      return;
    case Button::TtsVoice:
      close(ReaderBarsResult::Action::TtsVoice);
      return;
    case Button::TtsSpeed:
      close(ReaderBarsResult::Action::TtsSpeed);
      return;
    case Button::TtsEmotion:
#if FREEINK_CAP_AUDIO
      TTS_SETTINGS.ensureLoaded();
      TTS_SETTINGS.cycleEmotionLevel();
      TTS_SETTINGS.saveToFile();
      redraw_ = true;
#endif
      return;
    case Button::TtsPrefetch:
      close(ReaderBarsResult::Action::TtsPrefetch);
      return;
    case Button::PrevChapter:
      close(ReaderBarsResult::Action::PrevChapter);
      return;
    case Button::GoTo:
      close(ReaderBarsResult::Action::GoToPercent);
      return;
    case Button::NextChapter:
      close(ReaderBarsResult::Action::NextChapter);
      return;
    case Button::Info:
      close(ReaderBarsResult::Action::BookInfo);
      return;
    case Button::SyncPull:
      close(ReaderBarsResult::Action::SyncPull);
      return;
    case Button::SyncPush:
      close(ReaderBarsResult::Action::SyncPush);
      return;
    case Button::Chapters:
      close(ReaderBarsResult::Action::Contents);
      return;
    case Button::StarredPages:
      close(ReaderBarsResult::Action::StarredPages);
      return;
    case Button::PrintedPage:
      close(ReaderBarsResult::Action::PrintedPage);
      return;
    case Button::Search:
      close(ReaderBarsResult::Action::Search);
      return;
    case Button::GoHome:
      close(ReaderBarsResult::Action::Exit);
      return;
    case Button::Portrait:
    case Button::LandscapeCw:
    case Button::Inverted:
    case Button::LandscapeCcw:
      close(ReaderBarsResult::Action::Orientation);
      result_.orientation = static_cast<uint8_t>(static_cast<uint8_t>(button) - static_cast<uint8_t>(Button::Portrait));
      return;
    case Button::AutoRotate:
      toggleAutoRotate();
      return;
  }
}

void ReaderBarsController::pressSheet(const int16_t value) {
  if (value == ReaderLayoutSheet::kFontValue) {
    nextFont();
    return;
  }
  if (value == ReaderLayoutSheet::kThisBookValue) {
    flipThisBookOnly();
    return;
  }
  const int16_t control = static_cast<int16_t>(value & ~ReaderLayoutSheet::kUpFlag);
  if (control < 0 || control >= ReaderLayout::kControlCount) return;
  pressControl(static_cast<Control>(control), (value & ReaderLayoutSheet::kUpFlag) != 0 ? +1 : -1);
}

std::string ReaderBarsController::fontOptionLabel(const uint8_t font) {
  return font == 0 ? std::string(tr(STR_BOOK_FONTS)) : fontFamilyOptionLabel(static_cast<uint8_t>(font - 1));
}

// The next font round the list, the book's own first: few enough to go round rather than open a list for. The size
// steps through what the new family offers.
void ReaderBarsController::nextFont() {
  const uint8_t options = static_cast<uint8_t>(1 + fontFamilyOptionCount());
  const uint8_t next = static_cast<uint8_t>((layout.font + 1) % options);
  const ReaderSizeList sizes = sdFontSystem.sizeListFor(
      next == 0 ? SETTINGS.sdFontFamilyName : fontFamilyOptionSdName(static_cast<uint8_t>(next - 1)));
  std::string label = fontOptionLabel(next);
  {
    RenderLock lock;
    layout.font = next;
    info.sizes = sizes;
    fontLabel = std::move(label);
  }
  redraw_ = true;
  // A font that waits for the bars to close changes only the cell.
  layoutChanged_ = !fontWaits_;
}

uint8_t ReaderBarsController::layoutTargets(ReaderLayoutSheet::Target (&out)[ReaderLayoutSheet::kMaxTargets]) const {
  return ReaderLayoutSheet::targets(ReaderBarsLayout::sheetRect(area, model(), metrics), metrics.sheet, out);
}

void ReaderBarsController::activateFocus() {
  switch (focus) {
    case Focus::None:
      return;
    case Focus::Exit:
      pressButton(Button::Exit);
      return;
    case Focus::Title:
      pressButton(Button::Info);
      return;
    case Focus::Star:
      pressButton(Button::Star);
      return;
    case Focus::Tabs:
      openTab(focusedTab);
      return;
    case Focus::PrevChapter:
      pressButton(Button::PrevChapter);
      return;
    case Focus::GoTo:
      pressButton(Button::GoTo);
      return;
    case Focus::NextChapter:
      pressButton(Button::NextChapter);
      return;
    case Focus::SyncPull:
      pressButton(Button::SyncPull);
      return;
    case Focus::SyncPush:
      pressButton(Button::SyncPush);
      return;
    case Focus::List: {
      const ReaderBarsLayout::Model current = model();
      if (listFocus < current.listCount) pressButton(current.list[listFocus].button);
      return;
    }
    case Focus::Layout: {
      ReaderLayoutSheet::Target all[ReaderLayoutSheet::kMaxTargets];
      const uint8_t count = layoutTargets(all);
      if (layoutFocus >= 0 && layoutFocus < count) pressSheet(all[layoutFocus].value);
      return;
    }
  }
}

// Left/Right: along the row the cursor is on, stopping at its ends.
void ReaderBarsController::moveAlongRow(const int step) {
  ReaderLayoutSheet::Target all[ReaderLayoutSheet::kMaxTargets];
  const uint8_t count = focus == Focus::Layout ? layoutTargets(all) : 0;
  const ReaderBarsLayout::Model now = model();
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (step != 0 && focus == Focus::Tabs) {
    const int next = static_cast<int>(focusedTab) + step;
    if (next >= 0 && next < kTabCount) {
      openTab(static_cast<Tab>(next));
      RenderLock lock;
      focus = Focus::Tabs;
    }
    return;
  }
  if (step != 0 && focus == Focus::List && listFocus < now.listCount &&
      now.list[listFocus].decrement != Button::Dismiss) {
    pressButton(step < 0 ? now.list[listFocus].decrement : now.list[listFocus].button);
    return;
  }
#endif
  const uint8_t columns = ReaderBarsLayout::listColumns(now, metrics, area.height);
  RenderLock lock;
  switch (focus) {
    case Focus::None:
      focus = Focus::Tabs;
      return;
    // The top row runs back, title, star.
    case Focus::Exit:
      if (step > 0) focus = Focus::Title;
      return;
    case Focus::Title:
      if (step != 0) focus = step < 0 ? Focus::Exit : Focus::Star;
      return;
    case Focus::Star:
      if (step < 0) focus = Focus::Title;
      return;
    case Focus::Tabs: {
      const int next = static_cast<int>(focusedTab) + step;
      if (next >= 0 && next < kTabCount) focusedTab = static_cast<Tab>(next);
      return;
    }
    case Focus::PrevChapter:
      if (step > 0) focus = Focus::GoTo;
      return;
    case Focus::GoTo:
      if (step != 0) focus = step < 0 ? Focus::PrevChapter : Focus::NextChapter;
      return;
    case Focus::NextChapter:
      if (step < 0) focus = Focus::GoTo;
      return;
    case Focus::Layout:
      if (step != 0) layoutFocus = ReaderLayoutSheet::targetAlong(all, count, layoutFocus, step);
      return;
    case Focus::SyncPull:
      if (step > 0) focus = Focus::SyncPush;
      return;
    case Focus::SyncPush:
      if (step < 0) focus = Focus::SyncPull;
      return;
    case Focus::List: {
      // Along a row of a two-column list; a one-column list has nothing beside a row.
      const int next = listFocus + step;
      if (columns > 1 && step != 0 && next >= 0 && next < now.listCount && next / columns == listFocus / columns) {
        listFocus = static_cast<uint8_t>(next);
      }
      return;
    }
  }
}

// Up/Down: between the rows as they lie on screen, the top bar, the open panel's rows, and the tabs. The Progress
// buttons are entered on Go to %, the top bar on the star, the Layout sheet on its nearest target.
void ReaderBarsController::moveBetweenRows(const int step) {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const auto now = model();
  const int columns = ReaderBarsLayout::listColumns(now, metrics, area.height);
  RenderLock lock;
  if (focus == Focus::None) {
    focus = Focus::Tabs;
  } else if (focus == Focus::Tabs && step < 0 && now.listCount > 0) {
    focus = Focus::List;
    listFocus = static_cast<uint8_t>(((now.listCount - 1) / columns) * columns);
  } else if (focus == Focus::List) {
    const int next = listFocus + step * columns;
    if (next >= now.listCount) {
      focus = Focus::Tabs;
    } else if (next >= 0) {
      listFocus = static_cast<uint8_t>(next);
    }
  }
#else
  ReaderLayoutSheet::Target all[ReaderLayoutSheet::kMaxTargets];
  const uint8_t count = panel == Panel::Layout ? layoutTargets(all) : 0;
  const ReaderBarsLayout::Model now = model();
  const bool topBar = ReaderBarsLayout::topRect(area, now, metrics).height > 0;
  const bool syncRow = ReaderBarsLayout::showsSyncRow(now, metrics, area.height);
  const uint8_t columns = ReaderBarsLayout::listColumns(now, metrics, area.height);
  const bool listed = panel == Panel::Navigation || panel == Panel::Orientation;
  RenderLock lock;
  if (focus == Focus::None || step == 0) {
    if (focus == Focus::None) focus = Focus::Tabs;
    return;
  }
  const auto enterTop = [&] {
    if (topBar) focus = Focus::Star;
  };
  const auto enterPanelFromBelow = [&] {
    if (panel == Panel::Progress) {
      focus = syncRow ? Focus::SyncPull : Focus::GoTo;
    } else if (listed && now.listCount > 0) {
      // The last row's first entry.
      focus = Focus::List;
      listFocus = static_cast<uint8_t>((ReaderBarsLayout::listRows(now.listCount, columns) - 1) * columns);
    } else if (panel == Panel::Layout && count > 0) {
      // The last row's target nearest the middle.
      int16_t best = static_cast<int16_t>(count - 1);
      for (int16_t i = 0; i < count; ++i) {
        if (all[i].row == all[count - 1].row && std::abs(all[i].centre - 500) < std::abs(all[best].centre - 500)) {
          best = i;
        }
      }
      focus = Focus::Layout;
      layoutFocus = best;
    } else {
      enterTop();
    }
  };
  switch (focus) {
    case Focus::None:
      return;
    case Focus::Exit:
    case Focus::Title:
    case Focus::Star:
      if (step < 0) return;
      if (panel == Panel::Progress) {
        focus = Focus::GoTo;
      } else if (panel == Panel::Layout) {
        focus = Focus::Layout;
        layoutFocus = 0;
      } else if (listed && now.listCount > 0) {
        focus = Focus::List;
        listFocus = 0;
      } else {
        focus = Focus::Tabs;
      }
      return;
    case Focus::PrevChapter:
    case Focus::GoTo:
    case Focus::NextChapter:
      if (step < 0) {
        enterTop();
      } else if (syncRow) {
        focus = focus == Focus::NextChapter ? Focus::SyncPush : Focus::SyncPull;
      } else {
        focus = Focus::Tabs;
      }
      return;
    case Focus::SyncPull:
    case Focus::SyncPush:
      if (step < 0) {
        focus = focus == Focus::SyncPush ? Focus::NextChapter : Focus::PrevChapter;
      } else {
        focus = Focus::Tabs;
      }
      return;
    case Focus::List: {
      const int next = listFocus + step * columns;
      if (next >= 0 && next < now.listCount) {
        listFocus = static_cast<uint8_t>(next);
      } else if (step < 0) {
        enterTop();
      } else {
        focus = Focus::Tabs;
      }
      return;
    }
    case Focus::Tabs:
      if (step < 0) enterPanelFromBelow();
      return;
    case Focus::Layout: {
      const int16_t next = ReaderLayoutSheet::targetAcross(all, count, layoutFocus, step);
      if (next >= 0) {
        layoutFocus = next;
      } else if (step < 0) {
        enterTop();
      } else {
        focus = Focus::Tabs;
      }
      return;
    }
  }
#endif
}

void ReaderBarsController::handleInput(MappedInputManager& mappedInput) {
  const auto touch = routeTouch(mappedInput);
  if (touch.routed) {
    if (app.invalidated()) redraw_ = true;
    // A handled event may have closed the bars already.
    if (touch) return;
  }
  // A tap on the page between the bars puts the reader back; one on a bar but off its controls does nothing.
  int x = 0;
  int y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    bool onBars = false;
    {
      RenderLock lock;
      onBars = ReaderBarsLayout::onBars(area, model(), metrics, x, y);
    }
    if (!onBars) {
      close(ReaderBarsResult::Action::None);
      return;
    }
  }
  if (mappedInput.wasHomeGesture() || mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    close(ReaderBarsResult::Action::None);
    return;
  }

  // The first key on a touch board only shows the cursor.
  const bool cursorHidden = focus == Focus::None;
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (cursorHidden) {
      moveAlongRow(0);
      redraw_ = true;
      return;
    }
    activateFocus();
    return;
  }
  int along = 0;
  if (mappedInput.wasReleased(MappedInputManager::Button::Left)) along = -1;
  if (mappedInput.wasReleased(MappedInputManager::Button::Right)) along = 1;
  if (along != 0) {
    moveAlongRow(cursorHidden ? 0 : along);
    redraw_ = true;
    return;
  }
  int between = 0;
  if (mappedInput.wasReleased(MappedInputManager::Button::Up)) between = -1;
  if (mappedInput.wasReleased(MappedInputManager::Button::Down)) between = 1;
  if (between != 0) {
    moveBetweenRows(cursorHidden ? 0 : between);
    redraw_ = true;
  }
}

ReaderBarsController::Event ReaderBarsController::loop(MappedInputManager& mappedInput) {
  handleInput(mappedInput);
  if (closed_) return Event::Closed;
  const Event event = layoutChanged_ ? Event::LayoutChanged
                      : pageRedraw_  ? Event::RedrawWithPage
                      : redraw_      ? Event::Redraw
                                     : Event::None;
  layoutChanged_ = false;
  pageRedraw_ = false;
  redraw_ = false;
  return event;
}

void ReaderBarsController::resync(const ReaderLayoutValues& book, const ReaderLayoutValues& global,
                                  const ReaderSizeList& sizes) {
  RenderLock lock;
  info.bookValues = book;
  info.globalValues = global;
  // A font that waits keeps the sizes it offers: the Size cell steps along them.
  if (!fontPending()) info.sizes = sizes;
}

ReaderLayoutValues ReaderBarsController::liveLayoutValues() const {
  ReaderLayoutValues values = layout;
  if (fontWaits_) values.font = info.bookValues.font;
  return values;
}
