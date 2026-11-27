#include "LanguageSelectActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <iterator>

#include "I18nKeys.h"
#include "MappedInputManager.h"
#include "UiLanguage.h"
#include "UiLanguagePacks.h"
#include "components/themes/BaseTheme.h"
#include "components/themes/MetalioSettingsStyle.h"
#include "components/themes/MetalioStyle.h"

namespace fui = freeink::ui;

LanguageSelectActivity::LanguageSelectActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("LanguageSelect", renderer, mappedInput) {}

void LanguageSelectActivity::onEnter() {
  UiListActivity::onEnter();

  // Set current selection based on current language
  const auto currentLang = static_cast<uint8_t>(I18N.getLanguage());
  const auto* begin = std::begin(languageIndices);
  const auto* end = std::end(languageIndices);
  const auto* it = std::find(begin, end, currentLang);
  nav.selected = (it != end) ? static_cast<int>(std::distance(begin, it)) : 0;

  for (size_t index = 0; index < totalItems; ++index) {
    fui::ListItem item;
    item.label = I18N.getLanguageName(static_cast<Language>(languageIndices[index]));
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
    if (languageIndices[index] == currentLang) item.valueIcon = &MetalioNavIcons::checkSm;
    item.boxCorners = index == 0 ? fui::CornersTop : fui::CornersBottom;
#else
    if (languageIndices[index] == currentLang) item.value = tr(STR_SELECTED);
#endif
    item.actionValue = static_cast<int16_t>(index);
    rowItems[index] = item;
  }
}

const char* LanguageSelectActivity::headerTitle() const { return tr(STR_LANGUAGE); }

void LanguageSelectActivity::activateIndex(const int index) {
  if (index < 0 || static_cast<size_t>(index) >= totalItems) return;
  app.clearTapFlash();
  nav.selected = index;
  UiLanguage::apply(static_cast<Language>(languageIndices[index]));
  // The new language's packs, when the card lacks them: its own strings (the interface stays English without them,
  // and they are offered even if declined before: the reader just chose the language), with its hyphenation or its
  // CJK interface pack (UiLanguagePacks). Yes opens the Font Manager in Settings' place, and leaving it restarts into
  // Settings, which reads the new pack.
  const PackOffer::Offer offer = UiLanguagePacks::due(/*chosen=*/true);
  if (!offer || !PackOffer::ask(*this, renderer, mappedInput, offer, FontDownloadActivity::ReturnTo::Settings,
                                [](Activity& host) { host.finish(); })) {
    finish();
  }
}

void LanguageSelectActivity::buildScreen(UiScreen& screen) {
  auto props = listProps(screen);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const auto header = listHeaderRect();
  const auto top = static_cast<int16_t>(header.y + header.height);
  MetalioSettingsStyle::drawCanvas(screen.target(), screen.frame().screen(), top);
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(top + 16), MetalioStyle::sideInset, 16,
                                               MetalioStyle::sideInset});
  MetalioSettingsStyle::apply(props, screen.theme().bodyText);
  props.rowInset = 0;
  props.rowHeight = 72;
  props.scrollIndicator = false;
#else
  layoutListArea(screen);
#endif
  props.items = rowItems;
  props.count = totalItems;
  addList(screen, props);
}
