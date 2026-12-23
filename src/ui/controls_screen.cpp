#include "controls_screen.h"

#include <Arduino.h>
#include <Preferences.h>

#include "../board_config.h"
#include "../can/twai_bus.h"
#include "../input/p1_proto.h"
#include "../input/remote.h"
#include "../net/ota_update.h"
#include "display.h"
#include "theme.h"
#include "top_bar.h"

namespace ui {

static constexpr uint16_t kDimColor = lgfx::color565(70, 70, 70);
static constexpr uint16_t kFocusColor = TFT_WHITE;
static constexpr uint32_t kStepShowMs = 1500;  // сколько показывать «+N» после команды Teyes
static constexpr uint32_t kNoKey = 0xFFFFFFFFu;

static const lgfx::IFont* const kCyrFont = &fonts::efontKR_24_b;

// Что делает плитка
enum class Kind : uint8_t {
  P1Bright,  // подсветка P1, энкодер ±kBrightStepPct
  TeyesStep, // команда пульту, энкодер ±1 шаг
  TeyesTap,  // команда пульту одним нажатием: энкодер в любую сторону или OK
  Update,    // обновление прошивки по Wi-Fi: энкодер — P1 / ПУЛЬТ / ОБА, OK — включить режим
  Obd,       // запросы OBD-II: OK или энкодер — вкл/выкл (сохраняется в NVS)
};

struct Tile {
  const char* line1;
  const char* line2;
  Kind kind;
  uint8_t cmd;       // p1proto::Command для плиток Teyes
  const char* idle;  // значение в покое (для плиток Teyes)
  uint32_t key;      // что сейчас нарисовано
  int steps;         // сумма шагов текущей серии (Teyes)
  uint32_t stepMs;   // время последнего шага
};

// Рабочий стол настроек: сетка 3×3. Новая настройка — новая строка здесь.
static Tile s_tiles[] = {
    {"ЯРКОСТЬ", "P1", Kind::P1Bright, 0, "", kNoKey, 0, 0},
    {"ЯРКОСТЬ", "TEYES", Kind::TeyesStep, p1proto::kCmdTeyesBrightness, "- +", kNoKey, 0, 0},
    {"ГРОМКОСТЬ", "TEYES", Kind::TeyesStep, p1proto::kCmdTeyesVolume, "- +", kNoKey, 0, 0},
    {"ТРЕК", "TEYES", Kind::TeyesStep, p1proto::kCmdTeyesTrack, "<< >>", kNoKey, 0, 0},
    {"ЗВУК", "TEYES", Kind::TeyesTap, p1proto::kCmdTeyesMute, "OK", kNoKey, 0, 0},
    {"ОБНОВЛЕНИЕ", "", Kind::Update, p1proto::kCmdConsoleOta, "OK", kNoKey, 0, 0},
    {"ЗАПРОСЫ", "OBD", Kind::Obd, 0, "", kNoKey, 0, 0},
};
static constexpr int kTileCount = sizeof(s_tiles) / sizeof(s_tiles[0]);
static constexpr int kCols = 3;
// Три ряда под верхней строкой (y 34..316)
static constexpr int16_t kTileW = 148, kTileH = 88, kGridX = 8, kGridY = 36, kGapX = 10, kGapY = 6;

static LGFX_Sprite s_spr(&tft);
static Preferences s_prefs;
static int s_focus = 1;
static uint8_t s_brightPct = cfg::kBrightDefaultPct;
static uint32_t s_brightChangedMs;
static bool s_brightDirty;
// Плитка «ОБНОВЛЕНИЕ»: что обновлять (энкодер по кругу P1 → ПУЛЬТ → ОБА)
enum class OtaTarget : uint8_t { P1, Console, Both };
static OtaTarget s_otaTarget = OtaTarget::P1;

static void applyBrightness() { tft.setBrightness((uint16_t)s_brightPct * 255 / 100); }

static void cyrText(const char* text, int cx, int cy, uint16_t color) {
  s_spr.setFont(kCyrFont);
  s_spr.setTextSize(1);
  s_spr.setTextDatum(textdatum_t::middle_center);
  s_spr.setTextColor(color);
  s_spr.drawString(text, cx, cy);
}

// Состояние плитки «ЗАПРОСЫ OBD»
static bool s_obdOn;

// Плитка «ОБНОВЛЕНИЕ»: вторая строка — что обновлять, внизу — состояние
static void drawUpdateTile(int i, uint32_t now) {
  Tile& t = s_tiles[i];
  const bool focus = i == s_focus;
  const ota::State st = ota::state();
  const bool toConsole = s_otaTarget != OtaTarget::P1;
  const bool toP1 = s_otaTarget != OtaTarget::Console;
  // Пульт ответа о своём режиме не шлёт: видно только, дошла ли команда (ACK Wi-Fi).
  // Результат доставки запоминается в t.steps (1 — дошла, -1 — нет) и показывается,
  // пока у пульта не истёк таймаут режима обновления.
  const bool sent = toConsole && t.stepMs && now - t.stepMs < cfg::kOtaTimeoutMs;
  if (sent && now - t.stepMs < 1000) t.steps = remote::lastTxOk() ? 1 : -1;
  const bool txFail = sent && t.steps < 0;
  uint32_t key = (focus ? 1u : 0u) | (uint32_t)s_otaTarget << 1 | (sent ? 8u : 0u) | (txFail ? 16u : 0u) |
                 (uint32_t)st << 5 | (ota::receivedBytes() / 1024) << 8;
  if (key == t.key) return;
  t.key = key;

  const uint16_t fg = focus ? kFocusColor : kDimColor;
  s_spr.fillSprite(TFT_BLACK);
  const int thick = focus ? 4 : 1;
  for (int k = 0; k < thick; k++) s_spr.drawRoundRect(k, k, kTileW - 2 * k, kTileH - 2 * k, 10, fg);
  cyrText(t.line1, kTileW / 2, 16, fg);
  static const char* const kTargetText[] = {"< P1 >", "< ПУЛЬТ >", "< ОБА >"};
  cyrText(kTargetText[(int)s_otaTarget], kTileW / 2, 38, fg);

  // Состояние P1 (его режим известен точно)
  char p1buf[24];
  uint16_t p1c = kDimColor;
  switch (st) {
    case ota::State::Off: snprintf(p1buf, sizeof(p1buf), "нажми OK"); break;
    case ota::State::Waiting: snprintf(p1buf, sizeof(p1buf), "%s", cfg::kOtaSsid), p1c = TFT_GREEN; break;
    case ota::State::Receiving:
      snprintf(p1buf, sizeof(p1buf), "%lu КБ", (unsigned long)(ota::receivedBytes() / 1024)), p1c = TFT_GREEN;
      break;
    case ota::State::Done: snprintf(p1buf, sizeof(p1buf), "готово"), p1c = TFT_GREEN; break;
    case ota::State::Error: snprintf(p1buf, sizeof(p1buf), "ошибка"), p1c = TFT_RED; break;
  }
  // Состояние пульта (по доставке команды)
  const char* conText = txFail ? "нет связи" : sent ? "P2-update" : "нажми OK";
  const uint16_t conC = txFail ? TFT_RED : sent ? TFT_GREEN : kDimColor;

  if (!toConsole) {
    cyrText(p1buf, kTileW / 2, 66, p1c);
  } else if (!toP1) {
    cyrText(conText, kTileW / 2, 66, conC);
  } else if (st == ota::State::Off && !sent) {
    cyrText("нажми OK", kTileW / 2, 66, kDimColor);
  } else {
    // ОБА: две строки — сеть P1 и сеть пульта
    text(s_spr, p1buf, kTileW / 2, 60, p1c, theme::fontSmallBold());
    text(s_spr, conText, kTileW / 2, 77, conC, theme::fontSmallBold());
  }

  const int col = i % kCols, row = i / kCols;
  s_spr.pushSprite(kGridX + col * (kTileW + kGapX), kGridY + row * (kTileH + kGapY));
}

static void startUpdate(uint32_t now) {
  if (s_otaTarget != OtaTarget::P1) {
    remote::sendCommand(p1proto::kCmdConsoleOta, 1);
    s_tiles[s_focus].stepMs = now;
    s_tiles[s_focus].steps = 0;
    if (s_otaTarget == OtaTarget::Console) return;
  }
  const ota::Config c{cfg::kOtaSsid, cfg::kOtaPassword, cfg::kRemoteChannel, "P1", cfg::kOtaTimeoutMs,
                      cfg::kWifiLog};
  bool ok = ota::start(c);
  Serial.printf("# P1 OTA: %s, Wi-Fi %s, http://192.168.4.1/\n", ok ? "ждёт прошивку" : "НЕ запустился",
                cfg::kOtaSsid);
}

// Плитка «ЗАПРОСЫ OBD»: ВКЛ / ВЫКЛ и что происходит на шине
static void drawObdTile(int i, uint32_t now) {
  Tile& t = s_tiles[i];
  const bool focus = i == s_focus;
  const canbus::ObdStatus os = canbus::obdStatus();
  const bool answer = os.lastRxMs && now - os.lastRxMs < obd::kStaleMs;
  // 0 выкл, 1 ждём ответа, 2 ECU отвечает, 3 ошибка шины (повтор позже), 4 блокировка, 5 запрещено в конфиге
  const uint8_t state = !cfg::kObdAllowed ? 5 : !s_obdOn ? 0 : os.lockout ? 4 : os.busError ? 3 : answer ? 2 : 1;
  const uint32_t key = (focus ? 1u : 0u) | (uint32_t)state << 1;
  if (key == t.key) return;
  t.key = key;

  const uint16_t fg = focus ? kFocusColor : kDimColor;
  s_spr.fillSprite(TFT_BLACK);
  const int thick = focus ? 4 : 1;
  for (int k = 0; k < thick; k++) s_spr.drawRoundRect(k, k, kTileW - 2 * k, kTileH - 2 * k, 10, fg);
  cyrText(t.line1, kTileW / 2, 16, fg);
  static const char* const kSub[] = {"только чтение", "ждём ECU", "ECU отвечает", "ошибка шины", "заблокировано", "запрещено"};
  static const uint16_t kSubColor[] = {kDimColor, theme::kWarn, theme::kOk, theme::kBad, theme::kBad, kDimColor};
  cyrText(s_obdOn && cfg::kObdAllowed ? "OBD: ВКЛ" : "OBD: ВЫКЛ", kTileW / 2, 42,
          s_obdOn && cfg::kObdAllowed ? theme::kOk : fg);
  text(s_spr, kSub[state], kTileW / 2, 70, kSubColor[state], theme::fontSmallBold());

  const int col = i % kCols, row = i / kCols;
  s_spr.pushSprite(kGridX + col * (kTileW + kGapX), kGridY + row * (kTileH + kGapY));
}

static void toggleObd() {
  if (!cfg::kObdAllowed) return;
  s_obdOn = !s_obdOn;
  canbus::setObdRequests(s_obdOn);
  s_prefs.putBool("obd", s_obdOn);
  Serial.printf("# P1 OBD requests: %s\n", s_obdOn ? "ON" : "off");
}

static void drawTile(int i, uint32_t now) {
  if (s_tiles[i].kind == Kind::Update) {
    drawUpdateTile(i, now);
    return;
  }
  if (s_tiles[i].kind == Kind::Obd) {
    drawObdTile(i, now);
    return;
  }
  Tile& t = s_tiles[i];
  const bool focus = i == s_focus;
  const bool teyes = t.kind != Kind::P1Bright;
  const bool showSteps = teyes && t.stepMs && now - t.stepMs < kStepShowMs;
  const bool txFail = showSteps && !remote::lastTxOk();
  // Ключ показа: фокус, значение/шаги, ошибка связи
  uint32_t key = (focus ? 1u : 0u) | (txFail ? 2u : 0u) | (showSteps ? 4u : 0u);
  if (!teyes) key |= (uint32_t)s_brightPct << 8;
  else if (showSteps) key |= (uint32_t)(t.steps + 1000) << 8;
  if (key == t.key) return;
  t.key = key;

  const uint16_t fg = focus ? kFocusColor : kDimColor;
  s_spr.fillSprite(TFT_BLACK);
  const int thick = focus ? 4 : 1;
  for (int k = 0; k < thick; k++) s_spr.drawRoundRect(k, k, kTileW - 2 * k, kTileH - 2 * k, 10, fg);
  cyrText(t.line1, kTileW / 2, 16, fg);
  cyrText(t.line2, kTileW / 2, 38, fg);

  char buf[12];
  if (!teyes) snprintf(buf, sizeof(buf), "%u%%", s_brightPct);
  else if (showSteps && t.kind == Kind::TeyesStep) snprintf(buf, sizeof(buf), "%+d", t.steps);
  else if (showSteps) snprintf(buf, sizeof(buf), "*");
  else snprintf(buf, sizeof(buf), "%s", t.idle);
  s_spr.setFont(&fonts::DejaVu24);
  s_spr.setTextSize(1);
  s_spr.setTextDatum(textdatum_t::middle_center);
  s_spr.setTextColor(showSteps || !teyes ? fg : kDimColor);
  s_spr.drawString(buf, kTileW / 2, 62);
  if (txFail) text(s_spr, "нет связи", kTileW / 2, 79, TFT_RED, theme::fontSmallBold());

  const int col = i % kCols, row = i / kCols;
  s_spr.pushSprite(kGridX + col * (kTileW + kGapX), kGridY + row * (kTileH + kGapY));
}

static void adjust(int dir, uint32_t now) {
  Tile& t = s_tiles[s_focus];
  if (t.kind == Kind::Obd) {
    toggleObd();
    return;
  }
  if (t.kind == Kind::Update) {
    // По кругу P1 → ПУЛЬТ → ОБА. Пока идёт приём прошивки — цель не меняем. Если P1 только ждёт
    // загрузку (или была ошибка), поворот отменяет режим P1, чтобы не оставлять точку доступа зря.
    const ota::State st = ota::state();
    if (st == ota::State::Receiving || st == ota::State::Done) return;
    if (st != ota::State::Off) ota::stop();
    s_otaTarget = (OtaTarget)(((int)s_otaTarget + (dir > 0 ? 1 : 2)) % 3);
    return;
  }
  if (t.kind == Kind::P1Bright) {
    int v = (int)s_brightPct + dir * cfg::kBrightStepPct;
    v = constrain(v, (int)cfg::kBrightMinPct, 100);
    if (v == s_brightPct) return;
    s_brightPct = (uint8_t)v;
    applyBrightness();
    s_brightChangedMs = now;
    s_brightDirty = true;
    return;
  }
  remote::sendCommand(t.cmd, (int8_t)dir);
  // Новая серия, если прошлая уже погасла или сменилось направление
  if (now - t.stepMs >= kStepShowMs || (t.steps > 0) != (dir > 0)) t.steps = 0;
  t.steps += dir;
  t.stepMs = now;
}

// Перемещение фокуса по сетке; вниз за последнюю строку — на последнюю плитку
static void moveFocus(int d) {
  int f = s_focus + d;
  if (d == 1 || d == -1) f = (f + kTileCount) % kTileCount;
  else if (f < 0) f = s_focus;
  else if (f >= kTileCount) f = s_focus / kCols == (kTileCount - 1) / kCols ? s_focus : kTileCount - 1;
  s_focus = f;
}

void controlsBegin() {
  s_spr.setPsram(true);
  s_spr.setColorDepth(16);
  s_spr.createSprite(kTileW, kTileH);
  s_prefs.begin("p1", false);
  s_brightPct = s_prefs.getUChar("bright", cfg::kBrightDefaultPct);
  s_brightPct = constrain(s_brightPct, cfg::kBrightMinPct, (uint8_t)100);
  applyBrightness();
  // Запросы OBD: по умолчанию выключены (cfg::kObdDefaultOn), состояние — из NVS
  s_obdOn = cfg::kObdAllowed && s_prefs.getBool("obd", cfg::kObdDefaultOn);
  canbus::setObdRequests(s_obdOn);
  Serial.printf("# P1 OBD requests: %s\n", s_obdOn ? "ON" : "off (listen only)");
}

void controlsApplyBrightness() { applyBrightness(); }

// Запись в NVS — не на каждый щелчок, а когда крутить перестали (на любом экране)
void controlsService() {
  if (s_brightDirty && millis() - s_brightChangedMs >= cfg::kBrightSaveMs) {
    s_brightDirty = false;
    s_prefs.putUChar("bright", s_brightPct);
  }
}

void controlsEnter() {
  tft.fillScreen(TFT_BLACK);
  topBarInvalidate();
  for (Tile& t : s_tiles) t.key = kNoKey;
}

void controlsLoop(input::Event ev) {
  const uint32_t now = millis();
  const bool tap = s_tiles[s_focus].kind == Kind::TeyesTap;
  switch (ev) {
    case input::Event::Left: moveFocus(-1); break;
    case input::Event::Right: moveFocus(+1); break;
    case input::Event::Up: moveFocus(-kCols); break;
    case input::Event::Down: moveFocus(+kCols); break;
    case input::Event::EncCw: adjust(+1, now); break;
    case input::Event::EncCcw: adjust(tap ? +1 : -1, now); break;
    case input::Event::Enter:
      if (tap) adjust(+1, now);
      else if (s_tiles[s_focus].kind == Kind::Update) startUpdate(now);
      else if (s_tiles[s_focus].kind == Kind::Obd) toggleObd();
      break;
    default: break;
  }

  for (int i = 0; i < kTileCount; i++) drawTile(i, now);
  topBar("НАСТРОЙКИ");
}

}  // namespace ui
