#pragma once
#include "display.h"

// Цвета и шрифты экранов по дизайну v1 (docs/design/screens.md)
namespace ui {
namespace theme {

constexpr uint16_t kOk = lgfx::color565(0x3C, 0xC8, 0x5A);    // норма
constexpr uint16_t kWarn = lgfx::color565(0xFF, 0xBE, 0x28);  // внимание
constexpr uint16_t kBad = lgfx::color565(0xF0, 0x3C, 0x32);   // неисправность
constexpr uint16_t kInfo = lgfx::color565(0x5A, 0xAA, 0xFF);  // информация / холодно
constexpr uint16_t kNoData = lgfx::color565(0x6E, 0x6E, 0x6E);
constexpr uint16_t kText = lgfx::color565(0xE6, 0xE6, 0xE6);
constexpr uint16_t kLine = lgfx::color565(0x2D, 0x2D, 0x2D);
constexpr uint16_t kTile = lgfx::color565(18, 18, 18);
constexpr uint16_t kLabel = lgfx::color565(0x8C, 0x8C, 0x8C);   // подписи над значениями
constexpr uint16_t kBadFill = lgfx::color565(0x45, 0x08, 0x08);  // фон красных плашек
constexpr uint16_t kOff = lgfx::color565(0x1E, 0x1E, 0x1E);      // погасшая плашка
constexpr uint16_t kVeryDim = lgfx::color565(0x3C, 0x3C, 0x3C);  // плашка без данных

// Кириллица есть только в efont (bitmap)
inline const lgfx::IFont* fontSmall() { return &fonts::efontKR_16; }
inline const lgfx::IFont* fontSmallBold() { return &fonts::efontKR_16_b; }
inline const lgfx::IFont* fontBig() { return &fonts::efontKR_24_b; }

}  // namespace theme

// Текст в спрайте или на экране: шрифт, масштаб 1, привязка, цвет
template <typename G>
inline void text(G& g, const char* s, int x, int y, uint16_t color, const lgfx::IFont* font,
                 textdatum_t datum = textdatum_t::middle_center, float size = 1) {
  g.setFont(font);
  g.setTextSize(size);
  g.setTextDatum(datum);
  g.setTextColor(color);
  g.drawString(s, x, y);
}

}  // namespace ui
