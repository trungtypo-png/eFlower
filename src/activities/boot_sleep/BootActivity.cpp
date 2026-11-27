#include "BootActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include "fontIds.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <FreeInkUIGfxRenderer.h>

#include "images/FlowerBootLogo.h"
#else
#include "images/Logo120.h"
#endif

void BootActivity::onEnter() {
  Activity::onEnter();
  RenderLock lock(*this);

  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  namespace fui = freeink::ui;
  constexpr auto logo = FlowerBootLogo::bitmap;
  constexpr auto wordmark = FlowerBootLogo::wordmarkBoot;
  const int smallHeight = renderer.getLineHeight(SMALL_FONT_ID);
  const int blockHeight = logo.height + 20 + wordmark.height + 16 + 3 * smallHeight + 22;
  const int logoY = (pageHeight - blockHeight) / 2;
  const int titleY = logoY + logo.height + 20;
  fui::GfxRendererTarget target(renderer);
  target.bitmap({static_cast<int16_t>((pageWidth - logo.width) / 2), static_cast<int16_t>(logoY),
                 static_cast<int16_t>(logo.width), static_cast<int16_t>(logo.height)},
                logo, fui::BitmapMode::Center, fui::Paint::solid(fui::Color::Black));
  target.bitmap({static_cast<int16_t>((pageWidth - wordmark.width) / 2), static_cast<int16_t>(titleY),
                 static_cast<int16_t>(wordmark.width), static_cast<int16_t>(wordmark.height)},
                wordmark, fui::BitmapMode::Center, fui::Paint::solid(fui::Color::Black));
  const int platformY = titleY + wordmark.height + 16;
  renderer.drawCenteredText(SMALL_FONT_ID, platformY, "Metalio E-Ink4 Plus");
  renderer.drawCenteredText(SMALL_FONT_ID, platformY + smallHeight + 4, "Pure Paper Edition");
  renderer.drawCenteredText(SERIF_16_FONT_ID, platformY + 2 * smallHeight + 22, tr(STR_BOOTING), true,
                            EpdFontFamily::ITALIC);
#else
  constexpr int LOGO_SIZE = 120;

  const int logoX = (pageWidth - LOGO_SIZE) / 2;
  const int logoY = (pageHeight - LOGO_SIZE) / 2;

  renderer.drawImage(Logo120, logoX, logoY, LOGO_SIZE, LOGO_SIZE);

  renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2 + 70, tr(STR_CROSSPOINT), true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight / 2 + 95, tr(STR_BOOTING));
#endif
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight - 30, CROSSPOINT_VERSION);
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
}
