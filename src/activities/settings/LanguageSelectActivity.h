#pragma once

#include <GfxRenderer.h>
#include <I18n.h>

#include "activities/UiListActivity.h"

class MappedInputManager;

/**
 * Activity for selecting UI language
 */
class LanguageSelectActivity final : public UiListActivity {
 public:
  explicit LanguageSelectActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;

 private:
  int listCount() const override { return totalItems; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  static constexpr uint8_t languageIndices[] = {static_cast<uint8_t>(Language::EN), static_cast<uint8_t>(Language::VI)};
#else
  static constexpr auto& languageIndices = SORTED_LANGUAGE_INDICES;
#endif
  static constexpr auto totalItems = sizeof(languageIndices) / sizeof(languageIndices[0]);
  freeink::ui::ListItem rowItems[totalItems]{};
};
