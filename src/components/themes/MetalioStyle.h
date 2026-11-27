#pragma once

#include <FreeInkUICore.h>

namespace MetalioStyle {

// Editorial Crisp Paper — Unified Design System Tokens (684x1216, ~294 PPI)
constexpr int16_t sideInset = 24;
constexpr int16_t cardPad = 20;
constexpr int16_t sectionGap = 20;
constexpr int16_t cardGap = 12;
constexpr int16_t rowGap = 8;

constexpr int16_t headerHeight = 84;
constexpr int16_t tabBarHeight = 60;
constexpr int16_t toolbarHeight = 48;
constexpr int16_t rowHeight = 68;
constexpr int16_t rowSubtitleHeight = 84;
constexpr int16_t controlHeight = 56;

// Strict 3-tier corner radius scale
constexpr uint8_t coverRadius = 4;
constexpr uint8_t radiusSm = 6;
constexpr uint8_t cardRadius = 10;
constexpr uint8_t pillRadius = 10;

// Semantic paints
constexpr auto canvas = freeink::ui::Paint::solid(freeink::ui::Color::White);
constexpr auto paper = freeink::ui::Paint::solid(freeink::ui::Color::White);
constexpr auto ink = freeink::ui::Paint::solid(freeink::ui::Color::Black);
constexpr auto hairline = freeink::ui::Paint::dither(freeink::ui::Color::DarkGray);
constexpr auto muted = freeink::ui::Paint::dither(freeink::ui::Color::DarkGray);

// Clean full-width hairline-separated editorial list rows (Library List)
inline freeink::ui::StyleSet editorialListRows() {
  freeink::ui::StyleSet rows;
  rows.explicitlySet = true;
  rows.normal.background = paper;
  rows.normal.foreground = ink;
  rows.normal.border = freeink::ui::Paint::none();
  rows.normal.borderWidth = 0;
  rows.selected = rows.normal;
  rows.selected.border = ink;
  rows.selected.borderWidth = 2;
  rows.focused = rows.selected;
  rows.active = rows.selected;
  return rows;
}

// Standalone card rows (Library list, Network mode, etc.)
inline freeink::ui::StyleSet listRows() {
  freeink::ui::StyleSet rows;
  rows.explicitlySet = true;
  rows.normal.background = paper;
  rows.normal.foreground = ink;
  rows.normal.border = ink;
  rows.normal.borderWidth = 1;
  rows.selected = rows.normal;
  rows.selected.border = ink;
  rows.selected.borderWidth = 3;
  rows.focused = rows.selected;
  rows.active = rows.selected;
  return rows;
}

// Borderless editorial list rows (Settings, Submenus, Reader Menu, TTS Settings)
inline freeink::ui::StyleSet groupedListRows() {
  freeink::ui::StyleSet rows;
  rows.explicitlySet = true;
  rows.normal.background = paper;
  rows.normal.foreground = ink;
  rows.normal.border = freeink::ui::Paint::none();
  rows.normal.borderWidth = 0;
  rows.selected = rows.normal;
  rows.selected.border = ink;
  rows.selected.borderWidth = 2;
  rows.focused = rows.selected;
  rows.active = rows.selected;
  return rows;
}

inline freeink::ui::StyleSet primaryPill() {
  freeink::ui::StyleSet styles;
  styles.explicitlySet = true;
  styles.normal.background = ink;
  styles.normal.foreground = paper;
  styles.normal.border = ink;
  styles.normal.borderWidth = 1;
  styles.selected = styles.normal;
  styles.focused = styles.normal;
  styles.active = styles.normal;
  return styles;
}

inline freeink::ui::StyleSet secondaryPill() {
  freeink::ui::StyleSet styles;
  styles.explicitlySet = true;
  styles.normal.background = paper;
  styles.normal.foreground = ink;
  styles.normal.border = ink;
  styles.normal.borderWidth = 1;
  styles.selected = styles.normal;
  styles.selected.borderWidth = 2;
  styles.focused = styles.selected;
  styles.active = styles.selected;
  return styles;
}

inline freeink::ui::StyleSet segmentedItem(const bool active) {
  freeink::ui::StyleSet styles;
  styles.explicitlySet = true;
  styles.normal.background = active ? ink : paper;
  styles.normal.foreground = active ? paper : ink;
  styles.normal.border = freeink::ui::Paint::none();
  styles.normal.borderWidth = 0;
  styles.selected = styles.normal;
  styles.focused = styles.normal;
  styles.active = styles.normal;
  return styles;
}

}  // namespace MetalioStyle
