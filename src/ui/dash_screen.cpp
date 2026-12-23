#include "dash_screen.h"

#include <string.h>

#include "../can/signals.h"
#include "../can/twai_bus.h"
#include "car_view.h"
#include "display.h"
#include "theme.h"
#include "top_bar.h"
#include "ui_data.h"

// Приборка по дизайну v1 (docs/design/screens.md, img/1 и img/2).
// Две раскладки 480×320, сверху у обеих — верхняя строка (ui/top_bar), под ней машина сбоку (440×148).
//
// В движении (селектор R / N / D): под машиной плашки света; ниже черты (y ≥ 214) слева
// ОБОРОТЫ крупно, под ними СКОРОСТЬ и ОЖ; справа за вертикальной чертой ПЕРЕДАЧА.
// Парковка (селектор в P или о нём нет данных): машина повёрнута открытой стороной,
// под ней красная плашка «ДВЕРЬ ВОДИТЕЛЯ» и т. п., плашки света; внизу ОЖ · БОРТСЕТЬ · ОШИБКИ.
namespace ui {

static constexpr uint32_t kRefreshMs = 100;  // 10 Гц: цифры оборотов успевают читаться
static constexpr uint32_t kStaleKey = 0xFFFFFFFFu;

// Область экрана со своим спрайтом. key — что сейчас нарисовано.
struct Widget {
  int16_t x, y, w, h;
  LGFX_Sprite spr;
  uint32_t key;
  bool drawn;
};

static Widget s_car{0, 34, 480, 152, LGFX_Sprite(&tft), 0, false};
// Движение
static Widget s_lightsDrive{0, 188, 480, 22, LGFX_Sprite(&tft), 0, false};
static Widget s_rpm{0, 216, 298, 64, LGFX_Sprite(&tft), 0, false};
static Widget s_speed{0, 280, 150, 40, LGFX_Sprite(&tft), 0, false};
static Widget s_coolDrive{150, 280, 148, 40, LGFX_Sprite(&tft), 0, false};
static Widget s_gear{302, 216, 178, 104, LGFX_Sprite(&tft), 0, false};
// Парковка
static Widget s_alert{0, 192, 480, 32, LGFX_Sprite(&tft), 0, false};
static Widget s_lightsPark{0, 230, 480, 22, LGFX_Sprite(&tft), 0, false};
static Widget s_coolPark{0, 264, 160, 56, LGFX_Sprite(&tft), 0, false};
static Widget s_volt{160, 264, 160, 56, LGFX_Sprite(&tft), 0, false};
static Widget s_errors{320, 264, 160, 56, LGFX_Sprite(&tft), 0, false};

static Widget* const kWidgets[] = {&s_car,   &s_lightsDrive, &s_rpm,  &s_speed, &s_coolDrive, &s_gear,
                                   &s_alert, &s_lightsPark,  &s_coolPark, &s_volt, &s_errors};

enum class Layout : uint8_t { None, Park, Drive };
static Layout s_layout = Layout::None;

// Демо (cfg::kCarDemo), по кругу нажатием: 0 — выкл; парковка: 1 — водительская дверь,
// 2 — пассажирская, 3 — пятая; движение: 4 — всё закрыто, 5 — водительская дверь.
static uint8_t s_demo;
static constexpr uint8_t kDemoSteps = 6;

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
  // Остальные двери, пятая дверь и свет в шине пока не найдены (docs/can_ids.md)
  if (s_demo) {
    cs.doorFL = (s_demo == 1 || s_demo == 5) ? Part::Open : Part::Closed;
    cs.doorFR = s_demo == 2 ? Part::Open : Part::Closed;
    cs.doorRL = cs.doorRR = Part::Closed;
    cs.trunk = s_demo == 3 ? Part::Open : Part::Closed;
  }
  return cs;
}

// ---------------- Общие элементы ----------------

static void drawCarWidget(const CarState& cs) {
  const CarPose pose = carPose(cs);
  update(s_car, cs.key() ^ (uint32_t)pose << 24, [&](LGFX_Sprite& s, uint32_t) {
    int w, h;
    carSize(pose, CarSize::Mid, w, h);
    drawCar(s, cs, pose, CarSize::Mid, (s.height() - h) / 2);
  });
}

// Плашки света ДХО · БЛИЖ · ДАЛЬН · ПТФ · СТОП: горит — залита цветом, выключено — тёмная,
// нет данных — тёмная с еле видной подписью
static void drawLights(Widget& wd, const CarState& cs) {
  const Part parts[5] = {cs.drl, cs.low, cs.high, cs.fog, cs.brake};
  uint32_t key = 0;
  for (int i = 0; i < 5; i++) key |= (uint32_t)parts[i] << (i * 2);
  update(wd, key, [&](LGFX_Sprite& s, uint32_t) {
    static const char* const kNames[5] = {"ДХО", "БЛИЖ", "ДАЛЬН", "ПТФ", "СТОП"};
    static const uint16_t kOn[5] = {lgfx::color565(0xD6, 0xE8, 0xFF), lgfx::color565(0xFF, 0xF0, 0xC8),
                                    TFT_WHITE, lgfx::color565(0xFF, 0xD2, 0x4A), theme::kBad};
    constexpr int kW = 50, kGap = 6, kH = 20;
    const int x0 = (s.width() - (5 * kW + 4 * kGap)) / 2;
    for (int i = 0; i < 5; i++) {
      const int x = x0 + i * (kW + kGap);
      uint16_t fg;
      if (parts[i] == Part::Open) {
        s.fillRoundRect(x, 1, kW, kH, 5, kOn[i]);
        fg = i == 4 ? TFT_WHITE : TFT_BLACK;
      } else {
        s.fillRoundRect(x, 1, kW, kH, 5, theme::kOff);
        s.drawRoundRect(x, 1, kW, kH, 5, theme::kLine);
        fg = parts[i] == Part::Closed ? theme::kNoData : theme::kVeryDim;
      }
      text(s, kNames[i], x + kW / 2, 1 + kH / 2 + 1, fg, theme::fontSmallBold());
    }
  });
}

// ОЖ: с шины (0x600), если нет — из OBD PID 0x05. kStaleKey — нет данных.
static uint32_t coolantKey(const sig::DashState& st, const obd::Data& od, uint32_t now) {
  if (st.coolant_c.fresh(now)) return (uint32_t)(st.coolant_c.v + 1000);
  if (od.fresh(0x05, now)) return (uint32_t)(od.A(0x05) - 40 + 1000);
  return kStaleKey;
}

static uint16_t coolantColor(int c) {
  return c < sig::kCoolantColdC ? theme::kInfo : c > sig::kCoolantHotC ? theme::kBad : theme::kOk;
}

// Подпись сверху, значение под ней; перегрев ОЖ — вся ячейка красная (крупно и контрастно)
static void labeled(LGFX_Sprite& s, const char* label, const char* value, uint16_t color, int labelY, int valueY,
                    bool alarm = false) {
  const int cx = s.width() / 2;
  if (alarm) s.fillRoundRect(2, 0, s.width() - 4, s.height(), 8, theme::kBad);
  text(s, label, cx, labelY, alarm ? TFT_WHITE : theme::kLabel, theme::fontSmallBold());
  text(s, value, cx, valueY, alarm ? TFT_WHITE : color, theme::fontBig());
}

static void coolantCell(Widget& wd, uint32_t key, int labelY, int valueY) {
  update(wd, key, [&](LGFX_Sprite& s, uint32_t k) {
    if (k == kStaleKey) {
      labeled(s, "ОЖ", "--", theme::kNoData, labelY, valueY);
      return;
    }
    const int c = (int)k - 1000;
    char buf[12];
    snprintf(buf, sizeof(buf), "%d °C", c);
    labeled(s, "ОЖ", buf, coolantColor(c), labelY, valueY, c > sig::kCoolantHotC);
  });
}

// ---------------- Парковка ----------------

static void drawPark(const sig::DashState& st, const obd::Data& od, uint32_t now) {
  const CarState cs = carState(st, now);
  drawCarWidget(cs);

  const char* alert = carAlert(cs);
  update(s_alert, alert ? (uint32_t)(uintptr_t)alert : 0, [&](LGFX_Sprite& s, uint32_t) {
    if (!alert) return;
    constexpr int kW = 180;
    const int x = (s.width() - kW) / 2;
    s.fillRoundRect(x, 2, kW, 28, 6, theme::kBadFill);
    s.drawRoundRect(x, 2, kW, 28, 6, theme::kBad);
    text(s, alert, s.width() / 2, 17, theme::kText, theme::fontSmallBold());
  });

  drawLights(s_lightsPark, cs);
  coolantCell(s_coolPark, coolantKey(st, od, now), 12, 38);

  // Бортсеть: только из OBD (PID 0x42), в шине напряжения нет
  const uint32_t vKey = od.fresh(0x42, now) ? (uint32_t)od.AB(0x42) / 100 : kStaleKey;
  const bool running = st.rpm.fresh(now) && st.rpm.v > 400;
  update(s_volt, vKey ^ (running ? 0x40000000u : 0), [&](LGFX_Sprite& s, uint32_t) {
    if (vKey == kStaleKey) {
      labeled(s, "БОРТСЕТЬ", "--", theme::kNoData, 12, 38);
      return;
    }
    const float v = vKey / 10.0f;
    const uint16_t c = running ? (v < 12.5f || v > 15.5f ? theme::kBad : v < 13.0f || v > 15.0f ? theme::kWarn : theme::kOk)
                               : (v < 12.0f ? theme::kBad : v < 12.4f ? theme::kWarn : theme::kOk);
    char buf[12];
    snprintf(buf, sizeof(buf), "%.1f В", v);
    labeled(s, "БОРТСЕТЬ", buf, c, 12, 38);
  });

  // Ошибки: сохранённые и ожидающие по ответам на сервисы 03 / 07
  uint16_t codes[16];
  const bool known = od.engine.haveStored || od.tcu.haveStored;
  const uint32_t eKey = known ? (uint32_t)obd::allDtc(od, codes, 16) : kStaleKey;
  update(s_errors, eKey, [&](LGFX_Sprite& s, uint32_t k) {
    char buf[8];
    snprintf(buf, sizeof(buf), "%lu", (unsigned long)k);
    if (k == kStaleKey) labeled(s, "ОШИБКИ", "--", theme::kNoData, 12, 38);
    else if (k == 0) labeled(s, "ОШИБКИ", "нет", theme::kOk, 12, 38);
    else labeled(s, "ОШИБКИ", buf, theme::kBad, 12, 38);
  });
}

// ---------------- Движение ----------------

static void drawDrive(const sig::DashState& st, const obd::Data& od, uint32_t now) {
  const CarState cs = carState(st, now);
  drawCarWidget(cs);
  drawLights(s_lightsDrive, cs);

  const uint32_t rKey = st.rpm.fresh(now) ? st.rpm.v : kStaleKey;
  update(s_rpm, rKey, [](LGFX_Sprite& s, uint32_t k) {
    char buf[8];
    if (k == kStaleKey) snprintf(buf, sizeof(buf), "--");
    else snprintf(buf, sizeof(buf), "%lu", (unsigned long)k);
    text(s, "ОБОРОТЫ", s.width() / 2, 12, theme::kLabel, theme::fontSmallBold());
    text(s, buf, s.width() / 2, 46, k == kStaleKey ? theme::kNoData : theme::kText, &fonts::FreeSansBold24pt7b);
  });

  // Скорость: в шине ещё не найдена — из OBD (PID 0x0D), если запросы включены
  const uint32_t sKey = od.fresh(0x0D, now) ? (uint32_t)od.A(0x0D) : kStaleKey;
  update(s_speed, sKey, [](LGFX_Sprite& s, uint32_t k) {
    char buf[16];
    if (k == kStaleKey) snprintf(buf, sizeof(buf), "--");
    else snprintf(buf, sizeof(buf), "%lu км/ч", (unsigned long)k);
    labeled(s, "СКОРОСТЬ", buf, k == kStaleKey ? theme::kNoData : theme::kText, 8, 28);
  });

  coolantCell(s_coolDrive, coolantKey(st, od, now), 8, 28);

  // Unknown при свежих кадрах — код не из таблицы (3/2/1 не проверены): «?»
  uint32_t gKey = st.selector.fresh(now) ? (uint32_t)st.selector.v : kStaleKey;
  if (s_demo >= 4) gKey = (uint32_t)sig::Selector::D;
  update(s_gear, gKey, [](LGFX_Sprite& s, uint32_t k) {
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
    text(s, "ПЕРЕДАЧА", s.width() / 2, 12, theme::kLabel, theme::fontSmallBold());
    text(s, txt, s.width() / 2, 64, k == kStaleKey ? theme::kNoData : theme::kText, &fonts::DejaVu72);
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
  topBarInvalidate();
  for (Widget* wd : kWidgets) wd->drawn = false;
  s_layout = Layout::None;
}

void dashLoop(input::Event ev) {
  static uint32_t lastDraw;
  const uint32_t now = millis();
  bool force = false;
  if (cfg::kCarDemo && ev == input::Event::Enter) {
    s_demo = (s_demo + 1) % kDemoSteps;
    force = true;
  }
  // Первый проход после dashEnter() — сразу, дальше не чаще kRefreshMs
  if (force || s_layout == Layout::None || now - lastDraw >= kRefreshMs) {
    lastDraw = now;
    const sig::DashState st = canbus::dash();
    const obd::Data& od = obdData();
    const Layout want = parked(st, now) ? Layout::Park : Layout::Drive;
    if (want != s_layout) {
      // Смена раскладки: всё ниже верхней строки очистить и перерисовать
      s_layout = want;
      tft.fillRect(0, kTopBarH, 480, 320 - kTopBarH, TFT_BLACK);
      for (Widget* wd : kWidgets) wd->drawn = false;
      if (want == Layout::Drive) {
        tft.drawFastHLine(0, 213, 480, theme::kLine);
        tft.drawFastVLine(300, 220, 96, theme::kLine);
      } else {
        tft.drawFastHLine(0, 261, 480, theme::kLine);
      }
    }
    if (s_layout == Layout::Park) drawPark(st, od, now);
    else drawDrive(st, od, now);
  }
  topBar(s_layout == Layout::Drive ? "ПРИБОРКА" : "ПАРКОВКА");
}

}  // namespace ui
