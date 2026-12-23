#include "systems_screen.h"

#include <string.h>

#include "../can/twai_bus.h"
#include "../obd/dtc_text.h"
#include "../obd/systems.h"
#include "car_view.h"
#include "display.h"
#include "theme.h"
#include "top_bar.h"
#include "ui_data.h"

namespace ui {

namespace {

constexpr uint32_t kRefreshMs = 300;
constexpr int kTileW = 76, kTileH = 32, kTileX0 = 4, kTileX1 = 84, kTileY0 = 35;
constexpr float kTileStep = 35.6f;  // 8 строк от y 35 до 320
constexpr int kCarX = 164, kCarY = 66, kCarW = 316, kCarH = 170;
constexpr int kErrX = 172, kErrY = 262, kErrW = 304, kErrH = 54;
constexpr int kListY = 84;  // подробно: центр первой строки списка (экран)
constexpr int kRowH = 23;

LGFX_Sprite s_tile(&tft);
LGFX_Sprite s_car(&tft);
LGFX_Sprite s_err(&tft);
LGFX_Sprite s_list(&tft);

int s_sel;
bool s_selShown;  // выбор виден только после первого нажатия стрелки на этом экране (как на макете)
bool s_detail;
bool s_dirty = true;
uint32_t s_tileKey[sys::kNodeCount];
uint32_t s_carKey, s_errKey, s_listKey;
sys::Detail s_det;  // ~900 байт — не на стеке

uint16_t stColor(sys::St s) {
  switch (s) {
    case sys::St::Ok: return theme::kOk;
    case sys::St::Info: return theme::kInfo;
    case sys::St::Warn: return theme::kWarn;
    case sys::St::Bad: return theme::kBad;
    default: return theme::kNoData;
  }
}

uint16_t toneColor(sys::Tone t) {
  switch (t) {
    case sys::Tone::Ok: return theme::kOk;
    case sys::Tone::Info: return theme::kInfo;
    case sys::Tone::Warn: return theme::kWarn;
    case sys::Tone::Bad: return theme::kBad;
    case sys::Tone::Dim: return theme::kNoData;
    default: return theme::kText;
  }
}

sys::Input input(uint32_t now) {
  const canbus::Stats cs = canbus::stats();
  const canbus::ObdStatus os = canbus::obdStatus();
  return sys::Input{&obdData(), sys::Bus{cs.rx_per_sec, os.busError, os.requested, os.active}, now};
}

uint32_t fnv(uint32_t h, const void* p, size_t n) {
  const uint8_t* b = (const uint8_t*)p;
  for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
  return h;
}

// ---------------- Узлы ----------------

void drawTile(int i, sys::St st) {
  const bool sel = s_selShown && i == s_sel;
  const uint32_t key = (uint32_t)st | (sel ? 0x100u : 0);
  if (!s_dirty && s_tileKey[i] == key) return;
  s_tileKey[i] = key;
  const uint16_t c = stColor(st);
  s_tile.fillSprite(TFT_BLACK);
  s_tile.fillRoundRect(0, 0, kTileW, kTileH, 6, theme::kTile);
  s_tile.drawRoundRect(0, 0, kTileW, kTileH, 6, sel ? TFT_WHITE : c);
  if (sel) s_tile.drawRoundRect(1, 1, kTileW - 2, kTileH - 2, 5, TFT_WHITE);
  s_tile.fillCircle(9, 8, 3, c);
  // Название: efont 16, если не влезает — 12
  const char* name = sys::nodeName(i);
  s_tile.setFont(theme::fontSmallBold());
  const lgfx::IFont* f = s_tile.textWidth(name) <= kTileW - 4 ? theme::fontSmallBold() : &fonts::efontKR_12_b;
  text(s_tile, name, kTileW / 2, 20, c, f);
  const int row = i / 2;
  s_tile.pushSprite(i % 2 ? kTileX1 : kTileX0, kTileY0 + (int)(row * kTileStep));
}

void drawCarArea(const sys::St* st) {
  // Пятна — по зонам неисправных узлов, без повторов
  bool zones[5] = {};
  for (int i = 0; i < sys::kNodeCount; i++)
    if (st[i] == sys::St::Bad) zones[(int)sys::zone(i)] = true;
  uint32_t key = 0;
  for (int z = 1; z < 5; z++) key |= zones[z] ? 1u << z : 0;
  if (!s_dirty && key == s_carKey) return;
  s_carKey = key;
  static const Glow kZone[5] = {
      {0, 0, 0, 0, 0},
      {380, 70, 470, 110, theme::kBad},  // моторный отсек
      {260, 140, 340, 160, theme::kBad}, // днище спереди: катализатор, лямбды
      {60, 115, 160, 140, theme::kBad},  // бак, EVAP
      {300, 120, 380, 150, theme::kBad}, // АКПП (туннель)
  };
  Glow g[4];
  int n = 0;
  for (int z = 1; z < 5; z++)
    if (zones[z]) g[n++] = kZone[z];
  CarState cs;
  cs.doorFL = cs.doorFR = cs.doorRL = cs.doorRR = cs.trunk = Part::Closed;
  s_car.fillSprite(TFT_BLACK);
  drawCar(s_car, cs, CarPose::Right, CarSize::Small, 30, g, n);
  s_car.pushSprite(kCarX, kCarY);
}

void drawErrorPlate(const obd::Data& d, const canbus::ObdStatus& os) {
  uint16_t codes[16];
  const bool known = d.engine.haveStored || d.tcu.haveStored;
  const size_t n = known ? obd::allDtc(d, codes, 16) : 0;
  const uint32_t key = fnv(fnv(2166136261u, codes, n * 2), &n, sizeof(n)) ^ (known ? 1 : 0) ^ (os.requested ? 2 : 0) ^
                       (os.busError ? 4 : 0) ^ (obdDemo() >= 0 ? 8 : 0);
  if (!s_dirty && key == s_errKey) return;
  s_errKey = key;
  s_err.fillSprite(TFT_BLACK);
  if (n) {
    char code[6], line[96];
    obd::dtcText(codes[0], code);
    const obd::DtcInfo info = obd::dtcInfo(codes[0]);
    s_err.fillRoundRect(0, 0, kErrW, kErrH, 8, theme::kBadFill);
    s_err.drawRoundRect(0, 0, kErrW, kErrH, 8, theme::kBad);
    s_err.drawRoundRect(1, 1, kErrW - 2, kErrH - 2, 7, theme::kBad);
    snprintf(line, sizeof(line), "%s  %s", code, info.node);
    text(s_err, line, 10, 17, theme::kText, theme::fontBig(), textdatum_t::middle_left);
    snprintf(line, sizeof(line), "%s · ошибок: %u", info.text, (unsigned)n);
    s_err.setFont(theme::fontSmall());
    if (s_err.textWidth(line) > kErrW - 16) snprintf(line, sizeof(line), "%s", info.text);
    text(s_err, line, 10, 40, lgfx::color565(0xF0, 0xC8, 0xC8), theme::fontSmall(), textdatum_t::middle_left);
  } else {
    const uint16_t c = known ? theme::kOk : theme::kNoData;
    s_err.drawRoundRect(0, 0, kErrW, kErrH, 8, c);
    text(s_err, known ? "Ошибок нет" : "Нет данных OBD", 10, 17, c, theme::fontBig(), textdatum_t::middle_left);
    const char* sub = known                ? "ECU отвечает, кодов нет"
                      : os.busError        ? "запросы остановлены: ошибки шины"
                      : os.requested       ? "ждём ответа ECU (зажигание?)"
                                           : "включить: Настройки → OBD";
    text(s_err, sub, 10, 40, theme::kNoData, theme::fontSmall(), textdatum_t::middle_left);
  }
  s_err.pushSprite(kErrX, kErrY);
}

void drawGrid(uint32_t now) {
  const sys::Input in = input(now);
  sys::St st[sys::kNodeCount];
  for (int i = 0; i < sys::kNodeCount; i++) {
    st[i] = sys::status(i, in, nullptr);
    drawTile(i, st[i]);
  }
  drawCarArea(st);
  drawErrorPlate(*in.d, canbus::obdStatus());
  s_dirty = false;
}

// ---------------- Подробно ----------------

void drawDetail(uint32_t now) {
  const sys::Input in = input(now);
  const sys::St st = sys::status(s_sel, in, &s_det);
  uint32_t key = fnv(2166136261u, &s_det.n, sizeof(s_det.n));
  for (int i = 0; i < s_det.n; i++) key = fnv(key, &s_det.lines[i], sizeof(sys::Line));
  key = fnv(key, &st, sizeof(st));
  key = fnv(key, &s_sel, sizeof(s_sel));
  if (!s_dirty && key == s_listKey) return;
  s_listKey = key;
  s_dirty = false;

  const uint16_t c = stColor(st);
  s_list.fillSprite(TFT_BLACK);
  // Заголовок узла и плашка статуса
  text(s_list, sys::nodeName(s_sel), 8, 16, theme::kText, theme::fontBig(), textdatum_t::middle_left);
  s_list.fillRoundRect(300, 2, 176, 28, 6, c);
  text(s_list, sys::stText(st), 388, 16, TFT_BLACK, theme::fontSmallBold());
  s_list.drawFastHLine(0, 36, 480, theme::kLine);
  for (int i = 0; i < s_det.n; i++) {
    const int y = kListY - kTopBarH + i * kRowH;
    text(s_list, s_det.lines[i].k, 10, y, theme::kLabel, theme::fontSmall(), textdatum_t::middle_left);
    text(s_list, s_det.lines[i].v, 470, y, toneColor(s_det.lines[i].t), theme::fontSmall(), textdatum_t::middle_right);
    s_list.drawFastHLine(8, y + 11, 464, theme::kLine);
  }
  if (!s_det.n) text(s_list, "нет данных", 240, 130, theme::kNoData, theme::fontSmall());
  text(s_list, "OK / назад — к узлам, ← → — соседний узел", 240, s_list.height() - 7, theme::kVeryDim,
       &fonts::efontKR_12_b);
  s_list.pushSprite(0, kTopBarH);
}

void clearBody() {
  tft.fillRect(0, kTopBarH, 480, 320 - kTopBarH, TFT_BLACK);
  s_dirty = true;
}

}  // namespace

void systemsBegin() {
  for (LGFX_Sprite* s : {&s_tile, &s_car, &s_err, &s_list}) {
    s->setPsram(true);
    s->setColorDepth(16);
  }
  s_tile.createSprite(kTileW, kTileH);
  s_car.createSprite(kCarW, kCarH);
  s_err.createSprite(kErrW, kErrH);
  s_list.createSprite(480, 320 - kTopBarH);
}

void systemsEnter() {
  tft.fillScreen(TFT_BLACK);
  topBarInvalidate();
  s_dirty = true;
  s_selShown = s_detail;
}

void systemsOpen(int node) {
  s_sel = node;
  s_detail = true;
  s_selShown = true;
}

bool systemsBack() {
  if (!s_detail) return false;
  s_detail = false;
  clearBody();
  return true;
}

void systemsLoop(input::Event ev) {
  static uint32_t last;
  const uint32_t now = millis();
  bool changed = false;
  if (s_detail) {
    switch (ev) {
      case input::Event::Left:
      case input::Event::Up:
      case input::Event::EncCcw: s_sel = (s_sel + sys::kNodeCount - 1) % sys::kNodeCount, changed = true; break;
      case input::Event::Right:
      case input::Event::Down:
      case input::Event::EncCw: s_sel = (s_sel + 1) % sys::kNodeCount, changed = true; break;
      case input::Event::Enter:
        s_detail = false;
        clearBody();
        changed = true;
        break;
      default: break;
    }
  } else {
    int step = 0;
    switch (ev) {
      case input::Event::Up: step = -2; break;
      case input::Event::Down: step = 2; break;
      case input::Event::Left:
      case input::Event::EncCcw: step = -1; break;
      case input::Event::Right:
      case input::Event::EncCw: step = 1; break;
      case input::Event::Enter:
        s_detail = true;
        s_selShown = true;
        clearBody();
        changed = true;
        break;
      default: break;
    }
    if (step) {
      if (s_selShown) s_sel = (s_sel + step + sys::kNodeCount) % sys::kNodeCount;
      s_selShown = true;
      changed = true;
    }
  }
  if (changed || s_dirty || now - last >= kRefreshMs) {
    last = now;
    if (s_detail) drawDetail(now);
    else drawGrid(now);
  }
  topBar("СИСТЕМЫ");
}

}  // namespace ui
