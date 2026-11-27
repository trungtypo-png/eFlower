#pragma once

#include <FreeInkUIGfxRenderer.h>
#include <GfxRenderer.h>

#include "../UITheme.h"
#include "MetalioStyle.h"
#include "UiFontScale.h"
#include "fontIds.h"

namespace MetalioDashboard {

inline int header(GfxRenderer& renderer, const char* title) {
  const Rect box = UITheme::getHeaderRect(renderer, false, false);
  GUI.drawHeader(renderer, box, title);
  return box.y + box.height + 16;
}

inline void card(GfxRenderer& renderer, const Rect& box, const bool selected = false) {
  renderer.fillRoundedRect(box.x, box.y, box.width, box.height, MetalioStyle::cardRadius, Color::White);
  renderer.drawRoundedRect(box.x, box.y, box.width, box.height, selected ? 3 : 1, MetalioStyle::cardRadius, true);
}

inline void action(GfxRenderer& renderer, const Rect& box, const char* label, const bool primary = false,
                   const freeink::ui::BitmapRef* icon = nullptr) {
  const uint8_t radius = static_cast<uint8_t>(std::min<int>(MetalioStyle::cardRadius, box.height / 2));
  renderer.fillRoundedRect(box.x, box.y, box.width, box.height, radius, primary ? Color::Black : Color::White);
  if (!primary) {
    renderer.drawRoundedRect(box.x, box.y, box.width, box.height, 1, radius, true);
  }
  const char* displayLabel = label;
  if (icon && *icon && displayLabel && std::strncmp(displayLabel, "\xC2\xAB ", 3) == 0) {
    displayLabel += 3;
  }
  const auto style = primary ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
  const int iconW = (icon && *icon) ? icon->width : 0;
  const int iconGap = iconW > 0 ? 10 : 0;
  const auto text = renderer.truncatedText(FIT_BODY_FONT_ID, displayLabel, box.width - 24 - iconW - iconGap, style);
  const int textWidth = renderer.getTextWidth(FIT_BODY_FONT_ID, text.c_str(), style);
  const int contentW = iconW + iconGap + textWidth;
  const int startX = box.x + (box.width - contentW) / 2;
  if (icon && *icon) {
    freeink::ui::GfxRendererTarget target(renderer);
    target.bitmap({static_cast<int16_t>(startX), static_cast<int16_t>(box.y + (box.height - icon->height) / 2),
                   static_cast<int16_t>(icon->width), static_cast<int16_t>(icon->height)},
                  *icon, freeink::ui::BitmapMode::Center,
                  primary ? MetalioStyle::paper : MetalioStyle::ink);
  }
  renderer.drawText(FIT_BODY_FONT_ID, startX + iconW + iconGap,
                    box.y + (box.height - renderer.getLineHeight(FIT_BODY_FONT_ID)) / 2, text.c_str(), !primary, style);
}

inline void maskAndFrameCover(GfxRenderer& renderer, const Rect& r, const bool onDarkBg = false,
                              const int radius = MetalioStyle::coverRadius) {
  if (r.width <= 0 || r.height <= 0) return;
  if (radius > 0) {
    const bool fillBlack = onDarkBg;
    for (int dy = 0; dy < radius; ++dy) {
      for (int dx = 0; dx < radius; ++dx) {
        const int rx = radius - 1 - dx;
        const int ry = radius - 1 - dy;
        if (rx * rx + ry * ry >= radius * radius) {
          renderer.drawPixel(r.x + dx, r.y + dy, fillBlack);
          renderer.drawPixel(r.x + r.width - 1 - dx, r.y + dy, fillBlack);
          renderer.drawPixel(r.x + dx, r.y + r.height - 1 - dy, fillBlack);
          renderer.drawPixel(r.x + r.width - 1 - dx, r.y + r.height - 1 - dy, fillBlack);
        }
      }
    }
  }
  if (!onDarkBg && radius > 0) {
    renderer.drawRoundedRect(r.x - 1, r.y - 1, r.width + 2, r.height + 2, 1, radius, true);
  } else {
    renderer.drawRect(r.x - 1, r.y - 1, r.width + 2, r.height + 2, !onDarkBg);
  }
}

inline void drawEditorialTitle(const GfxRenderer& renderer, const int x, const int y, const char* text,
                               const int maxWidth, const int sansFont = UI_12_FONT_ID,
                               const int serifFont = SERIF_16_FONT_ID) {
  if (!text || !text[0] || maxWidth <= 0) return;
  const std::string src(text);
  const size_t sp = src.rfind(' ');
  if (sp != std::string::npos && sp + 1 < src.size()) {
    const std::string prefix = src.substr(0, sp);
    const std::string accent = src.substr(sp + 1);
    const int preW = renderer.getTextWidth(sansFont, prefix.c_str(), EpdFontFamily::BOLD);
    const int spaceW = std::max(8, renderer.getSpaceWidth(sansFont, EpdFontFamily::BOLD));
    const int accW = renderer.getTextWidth(serifFont, accent.c_str(), EpdFontFamily::ITALIC);
    if (preW + spaceW + accW <= maxWidth) {
      const int accY = y + renderer.getFontAscenderSize(sansFont) - renderer.getFontAscenderSize(serifFont);
      renderer.drawText(sansFont, x, y, prefix.c_str(), true, EpdFontFamily::BOLD);
      renderer.drawText(serifFont, x + preW + spaceW, accY, accent.c_str(), true, EpdFontFamily::ITALIC);
      return;
    }
  }
  const auto trunc = renderer.truncatedText(sansFont, text, maxWidth, EpdFontFamily::BOLD);
  renderer.drawText(sansFont, x, y, trunc.c_str(), true, EpdFontFamily::BOLD);
}

inline int drawScaledRight(const GfxRenderer& renderer, const int rightX, const int y, const int fontId,
                           const char* text, const float scale,
                           const EpdFontFamily::Style style = EpdFontFamily::BOLD) {
  const int w = renderer.getTextWidthScaled(fontId, text, style, scale);
  renderer.drawTextScaled(fontId, rightX - w, y, text, true, style, scale);
  return w;
}

}  // namespace MetalioDashboard
