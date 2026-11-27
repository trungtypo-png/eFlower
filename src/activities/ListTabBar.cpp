#include "ListTabBar.h"

#include <algorithm>

#include "components/icons/metalioNav.h"
#include "components/themes/MetalioStyle.h"

namespace fui = freeink::ui;

namespace ListTabBar {

fui::TabBarProps props(UiAppHost::UiScreen& screen, const fui::TabItem* tabs, const uint8_t count,
                       const fui::ActionId action, const bool barFocused) {
  fui::TabBarProps props;
  props.tabs = tabs;
  props.count = count;
  props.action = action;
  props.inputMask = fui::InputTouch;
  // Four tabs share 60 px on a compact panel, where a body-size "Controls" does not fit.
  props.text = PanelMetrics::COMPACT ? screen.theme().smallText : screen.theme().bodyText;
  props.tabInset = fui::Insets{};
  props.contentInset = fui::Insets{};

  // The focus-dependent selected styling is the one piece that is not decoration, so it is set here
  // rather than left to a screen's own touches.
  //
  // Adapted from CrossInk (MIT): https://github.com/uxjulia/crossink -- the FreeInkUI tab
  // composition and touch tab routing at commit cd4b122e, which the settings screen and the
  // reader menu had each taken a copy of. The reader menu's icon-tab treatment (commit 60cc4da5)
  // stays with it, in its customizeTabBar().
  fui::StyleSet tabStyles;
  tabStyles.explicitlySet = true;
  tabStyles.normal.background = fui::Paint::solid(fui::Color::White);
  tabStyles.normal.foreground = fui::Paint::solid(fui::Color::Black);
  tabStyles.normal.border = fui::Paint::solid(fui::Color::Black);
  tabStyles.normal.borderWidth = 1;
  tabStyles.selected.background =
      barFocused ? fui::Paint::solid(fui::Color::Black) : fui::Paint::dither(fui::Color::LightGray);
  tabStyles.selected.foreground = fui::Paint::solid(barFocused ? fui::Color::White : fui::Color::Black);
  tabStyles.selected.border = fui::Paint::solid(fui::Color::Black);
  tabStyles.selected.borderWidth = 1;
  tabStyles.focused = tabStyles.selected;
  tabStyles.active = tabStyles.selected;
  props.tabStyles = tabStyles;
  return props;
}

void drawMetalio(UiAppHost::UiScreen& screen, const fui::Rect rect, const fui::TabBarProps& props) {
  if (props.count == 0 || rect.empty()) return;
  auto& target = screen.target();
  const auto ink = MetalioStyle::ink;
  const auto paper = MetalioStyle::paper;
  constexpr int16_t iconSize = MetalioNavIcons::iconSize;
  constexpr int16_t gap = 10;
  const bool barFocused = props.tabStyles.selected.background.color == fui::Color::Black;

  // Clean white bar with a 1px bottom hairline (no outer rounded box)
  target.fill(rect, paper);
  target.fill(fui::Rect{rect.x, static_cast<int16_t>(rect.bottom() - 1), rect.width, 1}, MetalioStyle::hairline);

  const auto inner = rect.inset(fui::Insets{4, 4, 4, 5});
  if (inner.empty()) return;

  int selIdx = -1;
  for (uint8_t i = 0; i < props.count; ++i) {
    if (props.tabs[i].selected) {
      selIdx = i;
      break;
    }
  }

  auto labelStyle = props.text;
  labelStyle.font = fui::GfxRendererTarget::FONT_LABEL;
  labelStyle.color = fui::Color::White;
  labelStyle.inverted = true;
  labelStyle.align = fui::TextAlign::Left;
  labelStyle.bold = true;
  labelStyle.maxLines = 1;

  // Allocate dynamic width: active tab expands to fit icon + label on one line,
  // remaining width is shared evenly by inactive icon-only tabs.
  int16_t activeW = static_cast<int16_t>(inner.width / props.count);
  int16_t inactiveW = activeW;
  if (selIdx >= 0 && props.count > 1) {
    const auto& sel = props.tabs[selIdx];
    const bool hasLabel = sel.label && sel.label[0];
    const int16_t textW = hasLabel ? target.measureText(labelStyle.font, sel.label, labelStyle).width : 0;
    const int16_t wantedW = hasLabel ? static_cast<int16_t>(iconSize + gap + textW + 28) : activeW;
    const int16_t minInactiveW = 64;
    const int16_t maxActiveW = static_cast<int16_t>(inner.width - (props.count - 1) * minInactiveW);
    activeW = std::clamp(wantedW, activeW, std::max(activeW, maxActiveW));
    inactiveW = static_cast<int16_t>((inner.width - activeW) / (props.count - 1));
  }

  int16_t cursorX = inner.x;
  const uint8_t pillR = static_cast<uint8_t>(std::max<int>(8, MetalioStyle::cardRadius - 3));
  for (uint8_t index = 0; index < props.count; ++index) {
    const auto& tab = props.tabs[index];
    const bool isSel = (static_cast<int>(index) == selIdx);
    const int16_t slotW = (index + 1 == props.count)
                              ? static_cast<int16_t>(inner.right() - cursorX)
                              : (isSel ? activeW : inactiveW);
    const fui::Rect slot{cursorX, inner.y, slotW, inner.height};
    const fui::Rect hitRect{cursorX, rect.y, slotW, rect.height};
    cursorX = static_cast<int16_t>(cursorX + slotW);

    const auto state = tab.selected ? fui::StateSelected : fui::StateNormal;
    if (tab.enabled) screen.frame().hit(hitRect, props.action, tab.value, props.inputMask, state);

    if (!isSel) {
      target.bitmap(slot, tab.icon, fui::BitmapMode::Center, ink);
      continue;
    }

    target.fill(slot, ink, MetalioStyle::cardRadius);
    if (barFocused) {
      target.fill(fui::Rect{static_cast<int16_t>(slot.x + 8), static_cast<int16_t>(slot.bottom() - 3),
                            static_cast<int16_t>(std::max<int>(8, slot.width - 16)), 2},
                  paper);
    }

    const bool hasLabel = tab.label && tab.label[0];
    if (!hasLabel) {
      target.bitmap(slot, tab.icon, fui::BitmapMode::Center, paper);
    } else {
      const int16_t maxTextW = static_cast<int16_t>(std::max<int>(0, slot.width - iconSize - gap - 20));
      const int16_t measuredW = target.measureText(labelStyle.font, tab.label, labelStyle).width;
      const int16_t drawTextW = std::min(measuredW, maxTextW);
      const int16_t contentW = static_cast<int16_t>(iconSize + gap + drawTextW);
      const int16_t left = static_cast<int16_t>(slot.x + (slot.width - contentW) / 2);
      target.bitmap({left, slot.y, iconSize, slot.height}, tab.icon, fui::BitmapMode::Center, paper);
      target.text({static_cast<int16_t>(left + iconSize + gap), slot.y, drawTextW, slot.height}, tab.label, labelStyle);
    }
  }
}

}  // namespace ListTabBar
