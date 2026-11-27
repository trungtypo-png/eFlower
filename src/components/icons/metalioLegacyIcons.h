#pragma once

#include <array>

#include "metalioNav.h"

namespace MetalioNavIcons {
// GfxRenderer::drawIcon uses 0 = ink and stores logical Y across its bytes.
// Convert the shared assets at compile time for themes using that renderer.
template <int Size, const freeink::ui::BitmapRef& Icon>
inline constexpr auto legacyBits = [] {
  std::array<uint8_t, Size * Size / 8> result{};
  for (int y = 0; y < Size; ++y) {
    for (int x = 0; x < Size; ++x) {
      const int sx = x * Icon.width / Size;
      const int sy = y * Icon.height / Size;
      const int stride = (Icon.width + 7) / 8;
      if (!(Icon.data[sy * stride + sx / 8] & (0x80 >> (sx % 8)))) {
        result[(Size - 1 - x) * (Size / 8) + y / 8] |= 0x80 >> (y % 8);
      }
    }
  }
  return result;
}();

template <const freeink::ui::BitmapRef& Icon>
constexpr const uint8_t* legacy(const int size) {
  if (size == 24) return legacyBits<24, Icon>.data();
  if (size == 32) return legacyBits<32, Icon>.data();
  return nullptr;
}
}  // namespace MetalioNavIcons
