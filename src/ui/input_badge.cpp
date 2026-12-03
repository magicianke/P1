#include "input_badge.h"

#include <Arduino.h>

#include "../board_config.h"
#include "../input/remote.h"
#include "display.h"

namespace ui {

static constexpr uint16_t kIconColor = lgfx::color565(200, 200, 200);
static constexpr uint16_t kDimColor = lgfx::color565(70, 70, 70);
static constexpr uint16_t kOkColor = lgfx::color565(0, 170, 0);

static LGFX_Sprite s_spr(&tft);
static input::Event s_ev = input::Event::None;
static uint32_t s_evMs;
static uint32_t s_shownKey = 0xFFFFFFFFu;
static int16_t s_x = -1, s_y = -1, s_w, s_h;

void badgeBegin() {
  s_spr.setPsram(true);
  s_spr.setColorDepth(16);
}

void badgeEvent(input::Event ev) {
  if (ev == input::Event::None) return;
  s_ev = ev;
  s_evMs = millis();
  s_shownKey = 0xFFFFFFFFu;  // повторное то же событие — тоже перерисовать (новый отсчёт)
}

void badgeInvalidate() { s_shownKey = 0xFFFFFFFFu; }

// Значок события в квадрате (x, y, s×s)
static void drawIcon(input::Event ev, int x, int y, int s) {
  const int m = s / 6;  // поля
  const int l = x + m, r = x + s - m, t = y + m, b = y + s - m, cx = x + s / 2, cy = y + s / 2;
  switch (ev) {
    case input::Event::Up: s_spr.fillTriangle(cx, t, l, b, r, b, kIconColor); break;
    case input::Event::Down: s_spr.fillTriangle(cx, b, l, t, r, t, kIconColor); break;
    case input::Event::Left: s_spr.fillTriangle(l, cy, r, t, r, b, kIconColor); break;
    case input::Event::Right: s_spr.fillTriangle(r, cy, l, t, l, b, kIconColor); break;
    case input::Event::EncCw:  // энкодер: стрелка вправо/влево с чертой
      s_spr.fillTriangle(r, cy, cx, t, cx, b, kIconColor);
      s_spr.fillRect(l, t, s / 8 + 1, b - t, kIconColor);
      break;
    case input::Event::EncCcw:
      s_spr.fillTriangle(l, cy, cx, t, cx, b, kIconColor);
      s_spr.fillRect(r - s / 8 - 1, t, s / 8 + 1, b - t, kIconColor);
      break;
    case input::Event::Enter:
      s_spr.fillCircle(cx, cy, s / 2 - m, kIconColor);
      break;
    case input::Event::Back:  // стрелка назад: треугольник + хвост
      s_spr.fillTriangle(l, cy, cx, t, cx, b, kIconColor);
      s_spr.fillRect(cx, cy - s / 8, r - cx, s / 4, kIconColor);
      break;
    case input::Event::Boot:  // следующий экран: два прямоугольника
      s_spr.drawRect(l, t, (r - l) * 2 / 3, (b - t) * 2 / 3, kIconColor);
      s_spr.fillRect(l + (r - l) / 3, t + (b - t) / 3, (r - l) * 2 / 3, (b - t) * 2 / 3, kIconColor);
      break;
    default: break;
  }
}

void badgeLoop(int16_t x, int16_t y, int16_t w, int16_t h) {
  uint32_t now = millis();
  if (x != s_x || y != s_y || w != s_w || h != s_h) {
    if (w != s_w || h != s_h) s_spr.createSprite(w, h);
    s_x = x, s_y = y, s_w = w, s_h = h;
    s_shownKey = 0xFFFFFFFFu;
  }

  remote::Stats rs = remote::stats();
  uint8_t link = !cfg::kRemoteEnabled ? 0 : !rs.running ? 1 : rs.active ? 3 : 2;
  bool showEv = s_ev != input::Event::None && now - s_evMs < cfg::kBadgeShowMs;
  uint32_t key = link | (showEv ? (uint32_t)s_ev << 8 : 0);
  if (key == s_shownKey) return;
  s_shownKey = key;

  s_spr.fillSprite(TFT_BLACK);
  // Точка состояния пульта — слева, иконка — в квадрате справа
  const int sq = h < w ? h : w;
  if (link) {
    const uint16_t c = link == 1 ? TFT_RED : link == 3 ? kOkColor : kDimColor;
    if (h >= 28 && w - sq >= 100) {
      // Крупная плашка «ПУЛЬТ»: залита зелёным, когда пульт управляет экраном
      const int pw = w - sq - 6;
      if (link == 3) s_spr.fillRoundRect(0, 0, pw, h, h / 2, c);
      else s_spr.drawRoundRect(0, 0, pw, h, h / 2, c);
      s_spr.setFont(&fonts::efontKR_24_b);
      s_spr.setTextSize(1);
      s_spr.setTextDatum(textdatum_t::middle_center);
      s_spr.setTextColor(link == 3 ? TFT_BLACK : c);
      s_spr.drawString("ПУЛЬТ", pw / 2, h / 2 + 1);
    } else {
      const int rad = sq / 6 > 2 ? sq / 6 : 2;
      s_spr.fillCircle(rad + 2, h / 2, rad, c);
    }
  }
  if (showEv) drawIcon(s_ev, w - sq, (h - sq) / 2, sq);
  s_spr.pushSprite(x, y);
}

}  // namespace ui
