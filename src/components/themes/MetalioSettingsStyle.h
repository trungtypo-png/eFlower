#pragma once

#include <FreeInkApp.h>
#include <cstring>

#include "MetalioStyle.h"
#include "components/icons/metalioNav.h"

namespace MetalioSettingsStyle {
namespace fui = freeink::ui;

inline void setActionChevron(fui::ListItem& row) {
  if (row.value && std::strcmp(row.value, ">>") == 0) {
    row.value = nullptr;
    row.valueIcon = &MetalioNavIcons::chevron;
  }
}

inline void apply(fui::ListProps& props, const fui::TextStyle headerText) {
  props.rowHeight = MetalioStyle::rowHeight;
  props.rowPaddingY = 14;
  props.rowGap = 0;
  props.rowRadius = 0;
  props.sidePadding = 16;
  props.scrollIndicatorWidth = 3;
  props.scrollIndicatorInset = 3;
  props.toggleWidth = 54;
  props.toggleHeight = 30;
  props.toggleRadius = 15;
  props.toggleKnobRadius = 11;
  props.toggleKnobInset = 4;
  props.toggleBorderWidth = 2;
  props.headerText = headerText;
  props.headerText.bold = true;
  props.headerBackground = fui::Paint::none();
  props.headerRowHeight = 0;
  props.headerUnderline = true;
  props.sectionGap = 24;
  props.separatorPaint = MetalioStyle::hairline;
  props.rowStyles = MetalioStyle::groupedListRows();
  props.valueText.font = fui::GfxRendererTarget::FONT_SMALL;
  props.subtitleText.font = fui::GfxRendererTarget::FONT_SMALL;
}

inline void applyEditorialList(fui::ListProps& props, const int16_t rowHeight = MetalioStyle::rowHeight) {
  props.rowHeight = rowHeight;
  props.rowPaddingY = 14;
  props.rowGap = 0;
  props.rowRadius = 0;
  props.sidePadding = 16;
  props.scrollIndicatorWidth = 3;
  props.scrollIndicatorInset = 3;
  props.separatorPaint = MetalioStyle::hairline;
  props.rowStyles = MetalioStyle::groupedListRows();
  props.valueText.font = fui::GfxRendererTarget::FONT_SMALL;
  props.subtitleText.font = fui::GfxRendererTarget::FONT_SMALL;
}

inline void applyStandaloneCards(fui::ListProps& props, const int16_t rowHeight = MetalioStyle::rowHeight) {
  props.rowHeight = rowHeight;
  props.rowPaddingY = 14;
  props.rowGap = 10;
  props.rowRadius = MetalioStyle::cardRadius;
  props.sidePadding = 18;
  props.scrollIndicatorWidth = 3;
  props.scrollIndicatorInset = 3;
  props.separatorPaint = fui::Paint::none();
  props.rowStyles = MetalioStyle::listRows();
  props.valueText.font = fui::GfxRendererTarget::FONT_SMALL;
  props.subtitleText.font = fui::GfxRendererTarget::FONT_SMALL;
}

inline void drawCanvas(fui::DrawTarget& target, fui::Rect screen, const int16_t top) {
  screen.height = static_cast<int16_t>(screen.bottom() - top);
  screen.y = top;
  target.fill(screen, MetalioStyle::paper);
}

}  // namespace MetalioSettingsStyle
