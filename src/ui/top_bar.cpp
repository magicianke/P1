#include "top_bar.h"

#include <string.h>

#include "../util/clock.h"
#include "display.h"
#include "input_badge.h"
#include "theme.h"

namespace ui {

// Левая часть (название и значок ошибок) и часы — в одном спрайте до плашки пульта
static constexpr int kLeftW = 284;
static constexpr int kBadgeX = 290;  // плашка пульта: x 290..476
static LGFX_Sprite s_spr(&tft);
static char s_name[40];
static int s_minute = -2;
static int s_errors;
static int s_shownErrors = -1;
static bool s_valid;

void topBarInvalidate() {
  s_valid = false;
  badgeInvalidate();
}

void topBarSetErrors(int n) { s_errors = n; }

// Треугольник «⚠»: в efont такого знака нет — рисуем
static void warnIcon(int x, int cy, int h, uint16_t c) {
  s_spr.fillTriangle(x + h / 2, cy - h / 2, x, cy + h / 2, x + h, cy + h / 2, c);
  s_spr.fillRect(x + h / 2 - 1, cy - h / 2 + 5, 3, h - 10, TFT_BLACK);
  s_spr.fillRect(x + h / 2 - 1, cy + h / 2 - 4, 3, 2, TFT_BLACK);
}

void topBar(const char* name) {
  const int minute = clk::minuteOfDay();
  if (!s_valid || minute != s_minute || s_errors != s_shownErrors || strncmp(name, s_name, sizeof(s_name)) != 0) {
    if (!s_spr.getBuffer()) {
      s_spr.setPsram(true);
      s_spr.setColorDepth(16);
      s_spr.createSprite(kLeftW, kTopBarH);
    }
    s_valid = true;
    s_minute = minute;
    s_shownErrors = s_errors;
    snprintf(s_name, sizeof(s_name), "%s", name);

    s_spr.fillSprite(TFT_BLACK);
    text(s_spr, s_name, 8, 17, theme::kNoData, theme::fontSmallBold(), textdatum_t::middle_left);
    int x = 8 + s_spr.textWidth(s_name) + 12;
    if (s_errors > 0) {
      char buf[24];
      snprintf(buf, sizeof(buf), "ошибки: %d", s_errors);
      warnIcon(x, 16, 16, theme::kWarn);
      text(s_spr, buf, x + 20, 17, theme::kWarn, theme::fontSmallBold(), textdatum_t::middle_left);
      x += 20 + s_spr.textWidth(buf) + 8;
    }
    char t[8];
    clk::hhmm(t, sizeof(t));
    // Часы по центру экрана; если левая часть длинная — правее неё
    int cx = 240;
    s_spr.setFont(&fonts::DejaVu18);
    const int tw = s_spr.textWidth(t);
    if (cx - tw / 2 < x) cx = x + tw / 2;
    text(s_spr, t, cx, 17, clk::valid() ? theme::kNoData : theme::kVeryDim, &fonts::DejaVu18);
    s_spr.pushSprite(0, 0);
  }
  badgeLoop(kBadgeX, 2, 476 - kBadgeX, 28);
}

}  // namespace ui
