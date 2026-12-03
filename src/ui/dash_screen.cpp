#include "dash_screen.h"

#include <string.h>

#include "../can/signals.h"
#include "../can/twai_bus.h"
#include "car_view.h"
#include "display.h"
#include "input_badge.h"

namespace ui {

static constexpr uint32_t kRefreshMs = 100;   // 10 Гц: цифры оборотов успевают читаться
static constexpr uint32_t kStaleKey = 0xFFFFFFFFu;

static constexpr uint16_t kColdColor = lgfx::color565(80, 150, 255);  // синий, читаемый на чёрном
static constexpr uint16_t kDimColor = lgfx::color565(70, 70, 70);
static constexpr uint16_t kFrameColor = lgfx::color565(45, 45, 45);

// Кириллица есть только в efont (bitmap, масштабируется целиком)
static const lgfx::IFont* const kCyrFont = &fonts::efontKR_24_b;

// Область экрана со своим спрайтом. key — что сейчас нарисовано.
struct Widget {
  int16_t x, y, w, h;
  LGFX_Sprite spr;
  uint32_t key;
  bool drawn;
};

// Две раскладки 480x320, сверху (0..36) у обеих — плашка пульта справа.
//
// Парковка (селектор в P или о нём нет данных): машина крупно по центру сверху,
// снизу только обороты и ОЖ.
static Widget s_park{0, 36, 480, 192, LGFX_Sprite(&tft), 0, false};
static Widget s_parkRpm{0, 232, 300, 86, LGFX_Sprite(&tft), 0, false};
static Widget s_parkCoolant{304, 232, 176, 86, LGFX_Sprite(&tft), 0, false};
//
// Движение (R / N / D и др.): слева машина спереди (сзади — при открытой пятой двери),
// под ней тормоз; в центре обороты, под ними скорость | ОЖ; справа селектор.
// Открыта боковая дверь — вид сбоку на широкой полосе вместо машины и оборотов.
static Widget s_car{0, 40, 128, 160, LGFX_Sprite(&tft), 0, false};
static Widget s_carWide{0, 40, 376, 132, LGFX_Sprite(&tft), 0, false};
static Widget s_carLabel{0, 204, 128, 112, LGFX_Sprite(&tft), 0, false};
static Widget s_rpm{128, 44, 248, 124, LGFX_Sprite(&tft), 0, false};
static Widget s_speed{128, 176, 122, 140, LGFX_Sprite(&tft), 0, false};
static Widget s_coolant{254, 176, 122, 140, LGFX_Sprite(&tft), 0, false};
static Widget s_selector{380, 44, 100, 272, LGFX_Sprite(&tft), 0, false};

static Widget* const kWidgets[] = {&s_park,  &s_parkRpm, &s_parkCoolant, &s_car,     &s_carWide,
                                   &s_carLabel, &s_rpm,  &s_speed,       &s_coolant, &s_selector};

enum class Layout : uint8_t { None, Park, Drive };
static Layout s_layout = Layout::None;
static bool s_wide;  // в движении: показан вид сбоку на широкой полосе

// Демо (cfg::kCarDemo), по кругу нажатием: 0 — выкл; парковка: 1 — водительская дверь,
// 2 — пассажирская, 3 — пятая; движение: 4 — всё закрыто, 5 — водительская дверь.
static uint8_t s_demo;
static constexpr uint8_t kDemoSteps = 6;

// Подпись кириллицей: масштаб 1 или 2, чтобы влезла в maxW
static void cyrText(LGFX_Sprite& s, const char* text, int cx, int cy, int maxW, uint16_t color) {
  s.setFont(kCyrFont);
  s.setTextSize(1);
  s.setTextSize(s.textWidth(text) * 2 <= maxW ? 2 : 1);
  s.setTextDatum(textdatum_t::middle_center);
  s.setTextColor(color);
  s.drawString(text, cx, cy);
}

static void bigText(LGFX_Sprite& s, const lgfx::IFont* font, float size, const char* text, int cx,
                    int cy, uint16_t color) {
  s.setFont(font);
  s.setTextSize(size);
  s.setTextDatum(textdatum_t::middle_center);
  s.setTextColor(color);
  s.drawString(text, cx, cy);
}

// Две строки кириллицей: текст делится по первому пробелу
static void twoLines(LGFX_Sprite& s, const char* text, int cx, int cy, uint16_t color) {
  char buf[40];
  snprintf(buf, sizeof(buf), "%s", text);
  char* sp = strchr(buf, ' ');
  s.setFont(kCyrFont);
  s.setTextSize(1);
  s.setTextDatum(textdatum_t::middle_center);
  s.setTextColor(color);
  if (!sp) {
    s.drawString(buf, cx, cy);
    return;
  }
  *sp = 0;
  s.drawString(buf, cx, cy - 13);
  s.drawString(sp + 1, cx, cy + 13);
}

// Перерисовать виджет, если показ изменился
template <typename Draw>
static void update(Widget& wd, uint32_t key, Draw draw) {
  if (wd.drawn && wd.key == key) return;
  wd.key = key;
  wd.drawn = true;
  wd.spr.fillSprite(TFT_BLACK);
  draw(wd.spr, key);
  wd.spr.pushSprite(wd.x, wd.y);
}

static Part part(const sig::Value<bool>& v, uint32_t now) {
  return !v.fresh(now) ? Part::Unknown : v.v ? Part::Open : Part::Closed;
}

static CarState carState(const sig::DashState& st, uint32_t now) {
  CarState cs;
  cs.doorFL = part(st.door_open, now);  // 0x620 — водительская дверь (левый руль)
  cs.brake = part(st.brake, now);
  // Остальные двери и пятая дверь в шине пока не найдены (docs/can_ids.md)
  if (s_demo) {
    cs.doorFL = (s_demo == 1 || s_demo == 5) ? Part::Open : Part::Closed;
    cs.doorFR = s_demo == 2 ? Part::Open : Part::Closed;
    cs.doorRL = cs.doorRR = Part::Closed;
    cs.trunk = s_demo == 3 ? Part::Open : Part::Closed;
  }
  return cs;
}

static void rpmText(uint32_t k, char* buf, size_t n) {
  if (k == kStaleKey) snprintf(buf, n, "--");
  else snprintf(buf, n, "%lu", (unsigned long)k);
}

static uint32_t rpmKey(const sig::DashState& st, uint32_t now) {
  return st.rpm.fresh(now) ? st.rpm.v : kStaleKey;
}

static uint32_t coolantKey(const sig::DashState& st, uint32_t now) {
  return st.coolant_c.fresh(now) ? (uint32_t)(st.coolant_c.v + 1000) : kStaleKey;
}

// Ячейка ОЖ: рамка, подпись сверху, значение; перегрев — вся ячейка красная
static void coolantCell(LGFX_Sprite& s, uint32_t k, int labelY, const lgfx::IFont* font, int valueY) {
  const int cx = s.width() / 2;
  if (k == kStaleKey) {
    s.drawRoundRect(0, 0, s.width(), s.height(), 8, kFrameColor);
    cyrText(s, "ОЖ °C", cx, labelY, s.width() - 8, kDimColor);
    bigText(s, font, 1, "--", cx, valueY, kDimColor);
    return;
  }
  int c = (int)k - 1000;
  uint16_t fg = c < sig::kCoolantColdC ? kColdColor : TFT_WHITE;
  if (c > sig::kCoolantHotC) {
    s.fillRoundRect(0, 0, s.width(), s.height(), 8, TFT_RED);
    fg = TFT_WHITE;
  } else {
    s.drawRoundRect(0, 0, s.width(), s.height(), 8, kFrameColor);
  }
  cyrText(s, "ОЖ °C", cx, labelY, s.width() - 8, fg);
  char buf[8];
  snprintf(buf, sizeof(buf), "%d", c);
  bigText(s, font, 1, buf, cx, valueY, fg);
}

// ---------------- Парковка ----------------

static void drawPark(const sig::DashState& st, uint32_t now) {
  const CarState cs = carState(st, now);
  const CarPose pose = carPose(cs);
  update(s_park, cs.key(), [&](LGFX_Sprite& s, uint32_t) {
    int w, h;
    carSize(pose, CarSize::Big, w, h);
    drawCar(s, cs, pose, CarSize::Big, s.height() - h);
    const char* alert = carAlert(cs);
    if (!alert) return;
    if (carPoseWide(pose)) {
      // Вид сбоку во всю ширину — подпись над крышей
      s.setFont(kCyrFont);
      s.setTextSize(1);
      s.setTextDatum(textdatum_t::top_center);
      s.setTextColor(TFT_RED);
      s.drawString(alert, s.width() / 2, 0);
    } else {
      // Вид сзади по центру — подпись слева
      twoLines(s, alert, (s.width() - w) / 4, s.height() / 2, TFT_RED);
    }
  });

  update(s_parkRpm, rpmKey(st, now), [](LGFX_Sprite& s, uint32_t k) {
    char buf[8];
    rpmText(k, buf, sizeof(buf));
    s.drawRoundRect(0, 0, s.width(), s.height(), 8, kFrameColor);
    bigText(s, &fonts::Font8, 1, buf, 112, s.height() / 2, k == kStaleKey ? kDimColor : TFT_WHITE);
    cyrText(s, "об/мин", 250, s.height() / 2, 90, kDimColor);
  });

  update(s_parkCoolant, coolantKey(st, now), [](LGFX_Sprite& s, uint32_t k) {
    coolantCell(s, k, 16, &fonts::DejaVu40, 56);
  });
}

// ---------------- Движение ----------------

static void drawDriveCar(const sig::DashState& st, uint32_t now) {
  const CarState cs = carState(st, now);
  const CarPose pose = carPose(cs);
  const bool wide = carPoseWide(pose);
  if (wide != s_wide) {
    // Смена раскладки полосы: очистить, всё на ней перерисовать
    s_wide = wide;
    tft.fillRect(0, 40, 376, 136, TFT_BLACK);
    s_car.drawn = s_carWide.drawn = s_rpm.drawn = false;
  }
  const char* alert = carAlert(cs);
  if (wide) {
    update(s_carWide, cs.key(), [&](LGFX_Sprite& s, uint32_t) {
      int w, h;
      carSize(pose, CarSize::Small, w, h);
      drawCar(s, cs, pose, CarSize::Small, s.height() - h);
      s.setFont(kCyrFont);
      s.setTextSize(1);
      s.setTextDatum(textdatum_t::top_center);
      s.setTextColor(TFT_RED);
      if (alert) s.drawString(alert, s.width() / 2, 0);
    });
  } else {
    update(s_car, cs.key(), [&](LGFX_Sprite& s, uint32_t) {
      int w, h;
      carSize(pose, CarSize::Small, w, h);
      drawCar(s, cs, pose, CarSize::Small, (s.height() - h) / 2);
    });
  }
  // Под машиной: подпись открытой пятой двери (в узком виде) и тормоз
  const uint32_t labelKey = (uint32_t)cs.brake | (!wide && alert ? 4u : 0u);
  update(s_carLabel, labelKey, [&](LGFX_Sprite& s, uint32_t) {
    const int cx = s.width() / 2;
    if (!wide && alert) twoLines(s, alert, cx, 28, TFT_RED);
    const int y = s.height() - 40;
    if (cs.brake == Part::Open) {
      s.fillRoundRect(4, y, s.width() - 8, 36, 8, TFT_RED);
      cyrText(s, "ТОРМОЗ", cx, y + 18, s.width() - 16, TFT_WHITE);
    } else {
      s.drawRoundRect(4, y, s.width() - 8, 36, 8, kFrameColor);
      cyrText(s, "ТОРМОЗ", cx, y + 18, s.width() - 16, kDimColor);
    }
  });
}

static void drawRpm(const sig::DashState& st, uint32_t now) {
  update(s_rpm, rpmKey(st, now), [](LGFX_Sprite& s, uint32_t k) {
    const int cx = s.width() / 2;
    char buf[8];
    rpmText(k, buf, sizeof(buf));
    bigText(s, &fonts::Font8, 1, buf, cx, 50, k == kStaleKey ? kDimColor : TFT_WHITE);
    cyrText(s, "об/мин", cx, 108, s.width() - 20, kDimColor);
  });
}

// Скорость: сигнал в шине ещё не найден — пока всегда «--»
static void drawSpeed(const sig::DashState&, uint32_t) {
  update(s_speed, kStaleKey, [](LGFX_Sprite& s, uint32_t) {
    const int cx = s.width() / 2;
    s.drawRoundRect(0, 0, s.width(), s.height(), 8, kFrameColor);
    cyrText(s, "км/ч", cx, 28, s.width() - 8, kDimColor);
    bigText(s, &fonts::DejaVu40, 1, "--", cx, 90, kDimColor);
  });
}

static void drawCoolant(const sig::DashState& st, uint32_t now) {
  update(s_coolant, coolantKey(st, now),
         [](LGFX_Sprite& s, uint32_t k) { coolantCell(s, k, 28, &fonts::DejaVu40, 90); });
}

static void drawSelector(const sig::DashState& st, uint32_t now) {
  // Unknown при свежих кадрах — код не из таблицы (3/2/1 не проверены) или
  // с момента старта были только 0x08: показываем «?»
  uint32_t key = st.selector.fresh(now) ? (uint32_t)st.selector.v : kStaleKey;
  if (s_demo >= 4) key = (uint32_t)sig::Selector::D;
  update(s_selector, key, [](LGFX_Sprite& s, uint32_t k) {
    const char* txt = "--";
    if (k != kStaleKey) {
      switch ((sig::Selector)k) {
        case sig::Selector::P: txt = "P"; break;
        case sig::Selector::R: txt = "R"; break;
        case sig::Selector::N: txt = "N"; break;
        case sig::Selector::D: txt = "D"; break;
        case sig::Selector::Unknown: txt = "?"; break;
      }
    }
    uint16_t fg = k == kStaleKey ? kDimColor : TFT_WHITE;
    s.drawRoundRect(4, 0, s.width() - 8, s.height(), 8, k == kStaleKey ? kFrameColor : fg);
    bigText(s, &fonts::DejaVu72, k == kStaleKey ? 0.7f : 1.5f, txt, s.width() / 2,
            s.height() / 2, fg);
  });
}

// Парковка — селектор в P или данных о нём нет (машина заглушена / дома без CAN)
static bool parked(const sig::DashState& st, uint32_t now) {
  if (s_demo) return s_demo < 4;
  return !st.selector.fresh(now) || st.selector.v == sig::Selector::P;
}

void dashBegin() {
  for (Widget* wd : kWidgets) {
    wd->spr.setPsram(true);
    wd->spr.setColorDepth(16);
    wd->spr.createSprite(wd->w, wd->h);
  }
}

void dashEnter() {
  tft.fillScreen(TFT_BLACK);
  badgeInvalidate();
  for (Widget* wd : kWidgets) wd->drawn = false;
  s_layout = Layout::None;
}

void dashLoop(input::Event ev) {
  static uint32_t lastDraw;
  uint32_t now = millis();
  bool force = false;
  if (cfg::kCarDemo && ev == input::Event::Enter) {
    s_demo = (s_demo + 1) % kDemoSteps;
    force = true;
  }
  // Сверху справа — пульт в монетнице: «ПУЛЬТ» и значок последнего нажатия
  badgeLoop(276, 2, 200, 34);
  // Первый проход после dashEnter() — сразу, дальше не чаще kRefreshMs
  if (!force && s_layout != Layout::None && now - lastDraw < kRefreshMs) return;
  lastDraw = now;

  sig::DashState st = canbus::dash();
  const Layout want = parked(st, now) ? Layout::Park : Layout::Drive;
  if (want != s_layout) {
    // Смена раскладки: всё ниже плашки пульта очистить и перерисовать
    s_layout = want;
    s_wide = false;
    tft.fillRect(0, 36, 480, 284, TFT_BLACK);
    for (Widget* wd : kWidgets) wd->drawn = false;
  }

  if (s_layout == Layout::Park) {
    drawPark(st, now);
    return;
  }
  drawDriveCar(st, now);
  if (!s_wide) drawRpm(st, now);  // при открытой боковой двери место оборотов занято видом сбоку
  drawSpeed(st, now);
  drawCoolant(st, now);
  drawSelector(st, now);
}

}  // namespace ui
