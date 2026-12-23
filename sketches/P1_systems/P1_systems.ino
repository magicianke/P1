// P1_systems.ino — тестовый скетч для платы P1 rev 1.0
// Страница «СИСТЕМЫ МАШИНЫ»: таблица 4×4 из всех узлов, состояние которых можно узнать
// по стандартному OBD-II. Названия окрашены по статусу:
//   зелёный — норма, жёлтый — внимание, красный — неисправность,
//   голубой — информация / прогрев, серый — нет данных или блок не отвечает.
// Выбор узла открывает подробный статус: все его параметры с расшифровкой.
//
// Управление:
//   кнопка BOOT (GPIO0): коротко — следующий узел, долго (0,6 с) — открыть / назад;
//   джойстик на H1 (если kControlsConnected = true): стрелки — выбор, нажатие — открыть / назад.
//
// Данные: OBD-II сервис 01 (живые параметры, только поддерживаемые ECU — список
// берётся из PID 00/20/40), 03 и 07 (коды ошибок). Запросы на 0x7DF, ответы 0x7E8/0x7E9.
//
// БЕЗОПАСНОСТЬ (CLAUDE.md): запросы только при kActiveRequests; передача только на 0x7DF
// и 0x7E0–0x7E7; не чаще 1 запроса за 120 мс (~8/с); без сброса ошибок (сервис 04);
// при bus-off / error passive — молчим, восстановление не чаще раза в 30 с.
//
// Плата: Arduino ESP32 core 3.x, ESP32S3 Dev Module, PSRAM: OPI, USB CDC On Boot: Enabled.
// Библиотека: LovyanGFX.

#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include "driver/twai.h"

// ---------------- Настройки ----------------
constexpr bool     kActiveRequests    = true;
constexpr bool     kControlsConnected = false;  // H1 с джойстиком запаян
constexpr uint32_t kReqGapMs          = 120;
constexpr uint32_t kRedrawMs          = 300;
constexpr uint32_t kLongPressMs       = 600;
constexpr uint32_t kStaleMs           = 15000;  // значение старше — «--»

// Пины P1 rev 1.0 (src/board_config.h)
constexpr int kTftSclk = 10, kTftMosi = 11, kTftCs = 14, kTftDc = 12, kTftRst = 13, kTftBl = 9;
constexpr int kCanTx = 41, kCanRx = 21;
constexpr int kBoot = 0;
constexpr int kJoyUp = 5, kJoyDown = 6, kJoyLeft = 7, kJoyRight = 15, kJoyEnter = 16;

// ---------------- Дисплей ----------------
class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ILI9488 _panel;
  lgfx::Bus_SPI _bus;
  lgfx::Light_PWM _light;
 public:
  LGFX() {
    { auto c = _bus.config();
      c.spi_host = SPI2_HOST; c.spi_mode = 0; c.freq_write = 20000000; c.spi_3wire = false;
      c.use_lock = true; c.dma_channel = SPI_DMA_CH_AUTO;
      c.pin_sclk = kTftSclk; c.pin_mosi = kTftMosi; c.pin_miso = -1; c.pin_dc = kTftDc;
      _bus.config(c); _panel.setBus(&_bus); }
    { auto c = _panel.config();
      c.pin_cs = kTftCs; c.pin_rst = kTftRst; c.pin_busy = -1;
      c.panel_width = 320; c.panel_height = 480; c.readable = false;
      c.invert = true; c.rgb_order = false; c.dlen_16bit = false; c.bus_shared = false;
      _panel.config(c); }
    { auto c = _light.config();
      c.pin_bl = kTftBl; c.invert = false; c.freq = 44100; c.pwm_channel = 7;
      _light.config(c); _panel.setLight(&_light); }
    setPanel(&_panel);
  }
};
static LGFX tft;
static LGFX_Sprite page(&tft);

static const uint16_t C_BG   = lgfx::color565(0, 0, 0);
static const uint16_t C_TILE = lgfx::color565(18, 18, 18);
static const uint16_t C_SEL  = lgfx::color565(40, 40, 40);
static const uint16_t C_TEXT = lgfx::color565(230, 230, 230);
static const uint16_t C_DIM  = lgfx::color565(110, 110, 110);
static const uint16_t C_LINE = lgfx::color565(45, 45, 45);
static const uint16_t C_OK   = lgfx::color565(60, 200, 90);
static const uint16_t C_WARN = lgfx::color565(255, 190, 40);
static const uint16_t C_BAD  = lgfx::color565(240, 60, 50);
static const uint16_t C_INFO = lgfx::color565(90, 170, 255);
static const lgfx::IFont* const F_BIG   = &fonts::efontKR_24_b;
static const lgfx::IFont* const F_SMALL = &fonts::efontKR_16;

enum class St : uint8_t { NoData, Ok, Info, Warn, Bad };
static uint16_t stColor(St s) {
  switch (s) { case St::Ok: return C_OK; case St::Info: return C_INFO; case St::Warn: return C_WARN;
               case St::Bad: return C_BAD; default: return C_DIM; }
}
static const char* stText(St s) {
  switch (s) { case St::Ok: return "НОРМА"; case St::Info: return "ИНФО"; case St::Warn: return "ВНИМАНИЕ";
               case St::Bad: return "НЕИСПРАВНОСТЬ"; default: return "НЕТ ДАННЫХ"; }
}

// ---------------- Данные OBD ----------------
struct Pid { uint8_t v[4]; uint8_t len; uint32_t ms; };
static Pid pid[0x60];               // ответы двигателя (0x7E8) на сервис 01
static bool supported[0x60];        // из битовых карт PID 00/20/40
static bool haveMap[3];

constexpr int kMaxDtc = 12;
struct Ecu {
  bool seen = false; uint32_t ms = 0;
  uint16_t stored[kMaxDtc]; uint8_t nStored = 0; bool haveStored = false;
  uint16_t pending[kMaxDtc]; uint8_t nPending = 0; bool havePending = false;
};
static Ecu engine, tcu;             // 0x7E8, 0x7E9

static uint32_t frames = 0, fps = 0, fpsMs = 0;
static bool busError = false;
static uint32_t busOffMs = 0;

static bool fresh(uint8_t p) { return pid[p].ms && millis() - pid[p].ms < kStaleMs; }
static int  pA(uint8_t p) { return pid[p].v[0]; }  // байт A ответа
static int  pB(uint8_t p) { return pid[p].v[1]; }
static int  AB(uint8_t p) { return (pid[p].v[0] << 8) | pid[p].v[1]; }
static int  CD(uint8_t p) { return (pid[p].v[2] << 8) | pid[p].v[3]; }
static bool alive(const Ecu& e) { return e.seen && millis() - e.ms < kStaleMs; }

static void dtcText(uint16_t c, char* out) {
  static const char k[] = {'P', 'C', 'B', 'U'};
  snprintf(out, 6, "%c%X%X%X%X", k[c >> 14], (c >> 12) & 3, (c >> 8) & 0xF, (c >> 4) & 0xF, c & 0xF);
}
// Есть ли код ошибки P0xyz, у которого первые цифры = prefix (например 0x030 -> P030x)
static bool hasDtc(uint16_t prefix3, bool pendingToo) {
  auto scan = [&](const Ecu& e) {
    for (int i = 0; i < e.nStored; i++) if ((e.stored[i] >> 4) == prefix3) return true;
    if (pendingToo) for (int i = 0; i < e.nPending; i++) if ((e.pending[i] >> 4) == prefix3) return true;
    return false;
  };
  return scan(engine) || scan(tcu);
}

static void parseDtc(const uint8_t* p, int len, uint16_t* list, uint8_t& n) {
  int cnt = p[1]; const uint8_t* d = p + 2;
  if (2 + cnt * 2 > len) { cnt = (len - 1) / 2; d = p + 1; }
  n = 0;
  for (int i = 0; i < cnt && n < kMaxDtc; i++) { uint16_t c = (d[i * 2] << 8) | d[i * 2 + 1]; if (c) list[n++] = c; }
}

static void handlePayload(uint16_t rx, const uint8_t* p, int len) {
  Ecu* e = rx == 0x7E8 ? &engine : rx == 0x7E9 ? &tcu : nullptr;
  if (!e || len < 1) return;
  e->seen = true; e->ms = millis();
  if (p[0] == 0x41 && len >= 2 && rx == 0x7E8) {
    uint8_t n = p[1];
    if (n == 0x00 || n == 0x20 || n == 0x40) {              // битовая карта поддерживаемых PID
      if (len >= 6) {
        uint32_t bits = ((uint32_t)p[2] << 24) | (p[3] << 16) | (p[4] << 8) | p[5];
        for (int i = 0; i < 32; i++) if (n + 1 + i < 0x60) supported[n + 1 + i] = bits & (1u << (31 - i));
        haveMap[n / 0x20] = true;
      }
    } else if (n < 0x60) {
      Pid& d = pid[n]; d.len = min(4, len - 2); memcpy(d.v, p + 2, d.len); d.ms = millis();
    }
  } else if (p[0] == 0x43 && len >= 2) { parseDtc(p, len, e->stored, e->nStored);  e->haveStored = true; }
  else if (p[0] == 0x47 && len >= 2)   { parseDtc(p, len, e->pending, e->nPending); e->havePending = true; }
}

// ---------------- CAN / ISO-TP ----------------
static bool canSend(uint32_t id, const uint8_t* d) {
  if (!kActiveRequests || busError) return false;
  if (!(id == 0x7DF || (id >= 0x7E0 && id <= 0x7E7))) return false;   // только диагностика
  twai_message_t m = {}; m.identifier = id; m.data_length_code = 8; memcpy(m.data, d, 8);
  return twai_transmit(&m, pdMS_TO_TICKS(5)) == ESP_OK;
}
static void sendObd(uint8_t mode, int p) {
  uint8_t d[8] = {0};
  if (p >= 0) { d[0] = 2; d[1] = mode; d[2] = (uint8_t)p; } else { d[0] = 1; d[1] = mode; }
  canSend(0x7DF, d);
}

struct IsoTp { uint16_t rx = 0; uint8_t buf[64]; int need = 0, have = 0; uint8_t seq = 0; };
static IsoTp tp[8];
static IsoTp& tpFor(uint16_t rx) {
  for (auto& t : tp) if (t.rx == rx) return t;
  for (auto& t : tp) if (!t.rx) { t.rx = rx; return t; }
  return tp[0];
}
static void onDiagFrame(const twai_message_t& m) {
  const uint8_t* d = m.data; uint8_t pci = d[0] >> 4; IsoTp& t = tpFor(m.identifier);
  if (pci == 0) { int len = d[0] & 0x0F; if (len >= 1 && len <= 7) handlePayload(m.identifier, d + 1, len); }
  else if (pci == 1) {
    t.need = min(((d[0] & 0x0F) << 8) | d[1], (int)sizeof(t.buf)); t.have = 6; memcpy(t.buf, d + 2, 6); t.seq = 1;
    uint8_t fc[8] = {0x30, 0, 0, 0, 0, 0, 0, 0}; canSend(m.identifier - 8, fc);
  } else if (pci == 2 && t.need) {
    if ((d[0] & 0x0F) != (t.seq & 0x0F)) { t.need = 0; return; }
    int n = min(7, t.need - t.have); memcpy(t.buf + t.have, d + 1, n); t.have += n; t.seq++;
    if (t.have >= t.need) { handlePayload(m.identifier, t.buf, t.need); t.need = 0; }
  }
}

static void canBegin() {
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)kCanTx, (gpio_num_t)kCanRx,
                              kActiveRequests ? TWAI_MODE_NORMAL : TWAI_MODE_LISTEN_ONLY);
  g.rx_queue_len = 64;
  twai_timing_config_t tm = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  twai_driver_install(&g, &tm, &f); twai_start();
}
static void canPoll() {
  twai_message_t m;
  while (twai_receive(&m, 0) == ESP_OK) {
    frames++;
    if (!m.extd && m.identifier >= 0x7E8 && m.identifier <= 0x7EF) onDiagFrame(m);
  }
  twai_status_info_t s;
  if (twai_get_status_info(&s) == ESP_OK) {
    bool bad = s.state == TWAI_STATE_BUS_OFF || s.state == TWAI_STATE_RECOVERING || s.tx_error_counter >= 128;
    if (bad && !busError) { busError = true; busOffMs = millis(); }
    if (busError && s.state == TWAI_STATE_BUS_OFF && millis() - busOffMs > 30000) { busOffMs = millis(); twai_initiate_recovery(); }
    if (busError && s.state == TWAI_STATE_STOPPED) twai_start();
    if (busError && s.state == TWAI_STATE_RUNNING && s.tx_error_counter < 96) busError = false;
  }
  if (millis() - fpsMs >= 1000) { fps = frames; frames = 0; fpsMs = millis(); }
}

// Опрос: сначала карты PID, потом по кругу все поддерживаемые нужные PID + коды ошибок
static const uint8_t kWanted[] = {0x01, 0x03, 0x04, 0x05, 0x06, 0x07, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x11,
                                  0x15, 0x1F, 0x21, 0x24, 0x2F, 0x30, 0x31, 0x33, 0x34, 0x3C, 0x42,
                                  0x43, 0x44, 0x45, 0x46, 0x47, 0x49, 0x4A, 0x4C, 0x4D, 0x4E};
static void requestTask() {
  static uint32_t next = 0; static int idx = -3;   // -3..-1: карты 00/20/40, далее kWanted, потом 03 и 07
  if (!kActiveRequests || millis() < next) return;
  next = millis() + kReqGapMs;
  constexpr int n = sizeof(kWanted);
  for (int guard = 0; guard < n + 6; guard++) {
    if (idx < 0) {
      int m = idx + 3; idx++;
      if (!haveMap[m] && (m == 0 || supported[m * 0x20])) { sendObd(0x01, m * 0x20); return; }
      continue;
    }
    if (idx < n) {
      uint8_t p = kWanted[idx++];
      if (!haveMap[0] || supported[p]) { sendObd(0x01, p); return; }   // карты нет — пробуем всё
      continue;
    }
    if (idx == n) { idx++; sendObd(0x03, -1); return; }
    idx = -3; sendObd(0x07, -1); return;
  }
}

// ---------------- Узлы машины ----------------
// Для подробного статуса — до 10 строк «название: значение»
struct Line { char k[24]; char v[28]; uint16_t c; };
static Line lines[10]; static int nLines;
static void addLine(const char* k, uint16_t c, const char* fmt, ...) {
  if (nLines >= 10) return;
  Line& l = lines[nLines++]; strncpy(l.k, k, sizeof(l.k) - 1); l.k[sizeof(l.k) - 1] = 0; l.c = c;
  va_list ap; va_start(ap, fmt); vsnprintf(l.v, sizeof(l.v), fmt, ap); va_end(ap);
}
// Параметр по PID: «не поддерж.», «--» или значение
static bool pidLine(const char* k, uint8_t p) {
  if (haveMap[0] && !supported[p]) { addLine(k, C_DIM, "не поддерж."); return false; }
  if (!fresh(p)) { addLine(k, C_DIM, "--"); return false; }
  return true;
}

static uint8_t rd(int i) { return pid[0x01].v[i]; }   // 01 01: A B C D
static bool monSupported(int byteI, int bit) { return fresh(0x01) && (rd(byteI) & (1 << bit)); }
static bool monDone(int byteI, int bit) { return !(rd(byteI) & (1 << bit)); }

static St ecuStatus(const Ecu& e) {
  if (!alive(e)) return St::NoData;
  if (e.nStored) return St::Bad;
  if (e.nPending) return St::Warn;
  return St::Ok;
}
static void ecuLines(const Ecu& e) {
  char b[28], c[6];
  addLine("Блок отвечает", alive(e) ? C_OK : C_DIM, alive(e) ? "да" : "нет");
  addLine("Сохранённых ошибок", e.nStored ? C_BAD : C_OK, e.haveStored ? "%d" : "--", e.nStored);
  addLine("Ожидающих ошибок", e.nPending ? C_WARN : C_OK, e.havePending ? "%d" : "--", e.nPending);
  b[0] = 0; for (int i = 0; i < e.nStored && i < 4; i++) { dtcText(e.stored[i], c); strcat(b, c); strcat(b, " "); }
  if (b[0]) addLine("Коды", C_BAD, "%s", b);
  b[0] = 0; for (int i = 0; i < e.nPending && i < 4; i++) { dtcText(e.pending[i], c); strcat(b, c); strcat(b, " "); }
  if (b[0]) addLine("Ожидают", C_WARN, "%s", b);
}

// Каждый узел: имя на плитке, расчёт статуса, заполнение подробных строк (detail=true)
typedef St (*NodeFn)(bool detail);

static St nEngine(bool d) {
  St s = ecuStatus(engine);
  if (d) { ecuLines(engine);
    if (pidLine("Обороты", 0x0C)) addLine("Обороты", C_TEXT, "%d об/мин", AB(0x0C) / 4);
    if (pidLine("Нагрузка", 0x04)) addLine("Нагрузка", C_TEXT, "%d %%", pA(0x04) * 100 / 255);
    if (pidLine("Время работы", 0x1F)) addLine("Время работы", C_TEXT, "%d:%02d", AB(0x1F) / 60, AB(0x1F) % 60); }
  return s;
}
static St nMil(bool d) {
  if (!fresh(0x01)) { if (d) addLine("Лампа", C_DIM, "--"); return St::NoData; }
  bool mil = rd(0) & 0x80; int cnt = rd(0) & 0x7F;
  if (d) { addLine("Лампа Check Engine", mil ? C_BAD : C_OK, mil ? "ГОРИТ" : "не горит");
           addLine("Ошибок по ECU", cnt ? C_BAD : C_OK, "%d", cnt);
           if (pidLine("Пробег с лампой", 0x21)) addLine("Пробег с лампой", C_TEXT, "%d км", AB(0x21));
           if (pidLine("Время с лампой", 0x4D)) addLine("Время с лампой", C_TEXT, "%d мин", AB(0x4D)); }
  return mil ? St::Bad : St::Ok;
}
static St nTcu(bool d) {
  St s = ecuStatus(tcu);
  if (d) { ecuLines(tcu);
           if (!alive(tcu)) addLine("Примечание", C_DIM, "данные АКПП — через SSM"); }
  return s;
}
static St nCool(bool d) {
  if (!fresh(0x05)) { if (d) pidLine("Температура ОЖ", 0x05); return St::NoData; }
  int t = pA(0x05) - 40;
  St s = t < 60 ? St::Info : t < 105 ? St::Ok : t < 110 ? St::Warn : St::Bad;
  if (d) { addLine("Температура ОЖ", stColor(s), "%d °C", t);
           addLine("Состояние", stColor(s), t < 60 ? "прогрев" : t < 105 ? "рабочая" : "перегрев"); }
  return s;
}
static St nIntake(bool d) {
  St s = fresh(0x0F) ? (pA(0x0F) - 40 > 60 ? St::Warn : St::Ok) : St::NoData;
  if (d) { if (pidLine("Воздух на впуске", 0x0F)) addLine("Воздух на впуске", C_TEXT, "%d °C", pA(0x0F) - 40);
           if (pidLine("Расход воздуха MAF", 0x10)) addLine("Расход воздуха MAF", C_TEXT, "%.1f г/с", AB(0x10) / 100.0f);
           if (pidLine("Атм. давление", 0x33)) addLine("Атм. давление", C_TEXT, "%d кПа", pA(0x33));
           if (pidLine("Наружный воздух", 0x46)) addLine("Наружный воздух", C_TEXT, "%d °C", pA(0x46) - 40); }
  return s;
}
static St nThrottle(bool d) {
  St s = fresh(0x11) ? St::Ok : St::NoData;
  if (d) { if (pidLine("Дроссель", 0x11)) addLine("Дроссель", C_TEXT, "%d %%", pA(0x11) * 100 / 255);
           if (pidLine("Дроссель относит.", 0x45)) addLine("Дроссель относит.", C_TEXT, "%d %%", pA(0x45) * 100 / 255);
           if (pidLine("Дроссель B", 0x47)) addLine("Дроссель B", C_TEXT, "%d %%", pA(0x47) * 100 / 255);
           if (pidLine("Педаль газа D", 0x49)) addLine("Педаль газа D", C_TEXT, "%d %%", pA(0x49) * 100 / 255);
           if (pidLine("Педаль газа E", 0x4A)) addLine("Педаль газа E", C_TEXT, "%d %%", pA(0x4A) * 100 / 255);
           if (pidLine("Заданный дроссель", 0x4C)) addLine("Заданный дроссель", C_TEXT, "%d %%", pA(0x4C) * 100 / 255); }
  return s;
}
static St nFuel(bool d) {
  if (!fresh(0x06) && !fresh(0x03)) { if (d) { pidLine("Краткоср. коррекция", 0x06); pidLine("Долгоср. коррекция", 0x07); } return St::NoData; }
  float st = fresh(0x06) ? (pA(0x06) - 128) * 100 / 128.0f : 0, lt = fresh(0x07) ? (pA(0x07) - 128) * 100 / 128.0f : 0;
  float sum = fabsf(st + lt);
  bool fault = fresh(0x03) && (pA(0x03) & (0x08 | 0x10));
  St s = fault || sum > 20 ? St::Bad : sum > 10 ? St::Warn : St::Ok;
  if (hasDtc(0x017, true)) s = St::Bad;                 // P017x — смесь
  if (d) {
    if (pidLine("Режим", 0x03)) { int f = pA(0x03);
      addLine("Режим", fault ? C_BAD : C_TEXT, f & 1 ? "холодный, без лямбды" : f & 2 ? "по лямбде (норма)" :
        f & 4 ? "обогащение под нагрузкой" : f & 8 ? "без лямбды: ошибка" : f & 16 ? "лямбда: ошибка" : "--"); }
    if (pidLine("Краткоср. коррекция", 0x06)) addLine("Краткоср. коррекция", C_TEXT, "%+.1f %%", st);
    if (pidLine("Долгоср. коррекция", 0x07))  addLine("Долгоср. коррекция", stColor(s), "%+.1f %%", lt);
    addLine("Сумма коррекций", stColor(s), "%+.1f %%", st + lt);
    if (pidLine("Уровень топлива", 0x2F)) addLine("Уровень топлива", C_TEXT, "%d %%", pA(0x2F) * 100 / 255);
  }
  return s;
}
static St nIgnition(bool d) {
  St s = hasDtc(0x030, true) ? St::Bad : fresh(0x0E) ? St::Ok : St::NoData;
  if (d) { if (pidLine("Угол опережения", 0x0E)) addLine("Угол опережения", C_TEXT, "%.1f °", pA(0x0E) / 2.0f - 64);
           addLine("Пропуски (P030x)", hasDtc(0x030, true) ? C_BAD : C_OK, hasDtc(0x030, true) ? "есть" : "нет");
           if (monSupported(1, 0)) addLine("Самотест пропусков", monDone(1, 4) ? C_OK : C_WARN, monDone(1, 4) ? "готов" : "не готов"); }
  return s;
}
static St nLambda(bool d) {
  bool dtc = hasDtc(0x013, true) || hasDtc(0x014, true) || hasDtc(0x015, true) || hasDtc(0x016, true);
  bool sup = monSupported(2, 5);
  St s = dtc ? St::Bad : (sup && !monDone(3, 5)) ? St::Warn : (fresh(0x24) || fresh(0x34) || fresh(0x15)) ? St::Ok : St::NoData;
  if (d) {
    if (fresh(0x34)) addLine("Передняя (ШДК), λ", C_TEXT, "%.3f", AB(0x34) * 2.0f / 65536);
    else if (pidLine("Передняя (ШДК), λ", 0x24)) addLine("Передняя (ШДК), λ", C_TEXT, "%.3f", AB(0x24) * 2.0f / 65536);
    if (fresh(0x34)) addLine("Ток ШДК", C_TEXT, "%.2f мА", CD(0x34) / 256.0f - 128);
    if (pidLine("Задняя, напряжение", 0x15)) addLine("Задняя, напряжение", C_TEXT, "%.2f В", pA(0x15) / 200.0f);
    if (pidLine("Заданная λ", 0x44)) addLine("Заданная λ", C_TEXT, "%.3f", AB(0x44) * 2.0f / 65536);
    if (sup) addLine("Самотест датчиков", monDone(3, 5) ? C_OK : C_WARN, monDone(3, 5) ? "готов" : "не готов");
    if (monSupported(2, 6)) addLine("Самотест подогрева", monDone(3, 6) ? C_OK : C_WARN, monDone(3, 6) ? "готов" : "не готов");
    addLine("Ошибки P013x–P016x", dtc ? C_BAD : C_OK, dtc ? "есть" : "нет");
  }
  return s;
}
static St nCat(bool d) {
  bool dtc = hasDtc(0x042, true); bool sup = monSupported(2, 0);
  St s = dtc ? St::Bad : sup ? (monDone(3, 0) ? St::Ok : St::Warn) : St::NoData;
  if (d) { if (sup) addLine("Самотест", monDone(3, 0) ? C_OK : C_WARN, monDone(3, 0) ? "готов" : "не готов");
           if (pidLine("Температура", 0x3C)) addLine("Температура", C_TEXT, "%d °C", AB(0x3C) / 10 - 40);
           addLine("Ошибки P042x", dtc ? C_BAD : C_OK, dtc ? "есть" : "нет"); }
  return s;
}
static St nEvap(bool d) {
  bool dtc = hasDtc(0x044, true) || hasDtc(0x045, true); bool sup = monSupported(2, 2);
  St s = dtc ? St::Bad : sup ? (monDone(3, 2) ? St::Ok : St::Warn) : St::NoData;
  if (d) { if (sup) addLine("Самотест", monDone(3, 2) ? C_OK : C_WARN, monDone(3, 2) ? "готов" : "не готов");
           addLine("Ошибки P044x–P045x", dtc ? C_BAD : C_OK, dtc ? "есть" : "нет");
           addLine("Что это", C_DIM, "улавливание паров топлива"); }
  return s;
}
static St nPower(bool d) {
  if (!fresh(0x42)) { if (d) pidLine("Напряжение", 0x42); return St::NoData; }
  float v = AB(0x42) / 1000.0f; bool running = fresh(0x0C) && AB(0x0C) / 4 > 400;
  St s = running ? (v < 13.0f || v > 15.0f ? St::Warn : St::Ok) : (v < 12.0f ? St::Bad : v < 12.4f ? St::Warn : St::Ok);
  if (running && (v < 12.5f || v > 15.5f)) s = St::Bad;
  if (d) { addLine("Напряжение", stColor(s), "%.2f В", v);
           addLine("Двигатель", C_TEXT, running ? "работает" : "заглушен");
           addLine("Оценка", stColor(s), running ? (s == St::Ok ? "генератор заряжает" : "проверить заряд")
                                           : (s == St::Ok ? "АКБ заряжен" : "АКБ разряжен")); }
  return s;
}
static St nReady(bool d) {
  if (!fresh(0x01)) { if (d) addLine("Данные", C_DIM, "--"); return St::NoData; }
  struct M { const char* n; uint8_t sb, sbit, ib, ibit; };
  static const M k[] = {{"Пропуски зажигания", 1, 0, 1, 4}, {"Топливная система", 1, 1, 1, 5}, {"Компоненты", 1, 2, 1, 6},
                        {"Катализатор", 2, 0, 3, 0}, {"Подогрев катализ.", 2, 1, 3, 1}, {"EVAP", 2, 2, 3, 2},
                        {"Втор. воздух", 2, 3, 3, 3}, {"Лямбда-зонды", 2, 5, 3, 5}, {"Подогрев лямбд", 2, 6, 3, 6},
                        {"EGR", 2, 7, 3, 7}};
  int notReady = 0;
  for (auto& m : k) if (monSupported(m.sb, m.sbit)) {
    bool ok = monDone(m.ib, m.ibit); if (!ok) notReady++;
    if (d) addLine(m.n, ok ? C_OK : C_WARN, ok ? "готов" : "не готов");
  }
  return notReady ? St::Warn : St::Ok;
}
static St nDtc(bool d) {
  int st = engine.nStored + tcu.nStored, pe = engine.nPending + tcu.nPending;
  bool any = engine.haveStored || tcu.haveStored;
  if (d) {
    char c[6];
    addLine("Сохранённых", st ? C_BAD : C_OK, any ? "%d" : "--", st);
    addLine("Ожидающих", pe ? C_WARN : C_OK, any ? "%d" : "--", pe);
    for (const Ecu* e : {&engine, &tcu}) {
      for (int i = 0; i < e->nStored; i++) { dtcText(e->stored[i], c); addLine(e == &engine ? "Двигатель" : "АКПП", C_BAD, "%s", c); }
      for (int i = 0; i < e->nPending; i++) { dtcText(e->pending[i], c); addLine(e == &engine ? "Двиг. (ожид.)" : "АКПП (ожид.)", C_WARN, "%s", c); }
    }
  }
  return !any ? St::NoData : st ? St::Bad : pe ? St::Warn : St::Ok;
}
static St nCan(bool d) {
  St s = busError ? St::Bad : fps ? St::Ok : St::Warn;
  if (d) { addLine("Состояние", stColor(s), busError ? "ошибка шины" : fps ? "работает" : "тишина");
           addLine("Кадров в секунду", C_TEXT, "%lu", (unsigned long)fps);
           addLine("Режим P1", C_TEXT, kActiveRequests ? "запросы OBD" : "только чтение"); }
  return s;
}
static St nMotion(bool d) {
  St s = fresh(0x0D) || fresh(0x0C) ? St::Info : St::NoData;
  if (d) { if (pidLine("Скорость", 0x0D)) addLine("Скорость", C_TEXT, "%d км/ч", pA(0x0D));
           if (pidLine("Обороты", 0x0C)) addLine("Обороты", C_TEXT, "%d об/мин", AB(0x0C) / 4);
           if (pidLine("Абс. нагрузка", 0x43)) addLine("Абс. нагрузка", C_TEXT, "%d %%", AB(0x43) * 100 / 255); }
  return s;
}
static St nCounters(bool d) {
  St s = fresh(0x31) || fresh(0x30) ? St::Info : St::NoData;
  if (d) { if (pidLine("Пробег после сброса", 0x31)) addLine("Пробег после сброса", C_TEXT, "%d км", AB(0x31));
           if (pidLine("Прогревов после сброса", 0x30)) addLine("Прогревов после сброса", C_TEXT, "%d", pA(0x30));
           if (pidLine("Время после сброса", 0x4E)) addLine("Время после сброса", C_TEXT, "%d мин", AB(0x4E));
           if (pidLine("Время работы", 0x1F)) addLine("Время работы", C_TEXT, "%d с", AB(0x1F)); }
  return s;
}

struct Node { const char* name; NodeFn fn; };
static const Node kNodes[16] = {
  {"Двигатель", nEngine}, {"Check Engine", nMil}, {"АКПП", nTcu},        {"Ошибки", nDtc},
  {"Охлаждение", nCool},  {"Впуск", nIntake},     {"Дроссель", nThrottle}, {"Топливо", nFuel},
  {"Зажигание", nIgnition}, {"Лямбда", nLambda},  {"Катализатор", nCat},  {"EVAP", nEvap},
  {"Бортсеть", nPower},   {"Самотесты", nReady},  {"Движение", nMotion},  {"CAN-шина", nCan},
};

// ---------------- Отрисовка ----------------
static int sel = 0; static bool detail = false;

static void txt(const char* s, int x, int y, uint16_t c, const lgfx::IFont* f, textdatum_t dt) {
  page.setFont(f); page.setTextSize(1); page.setTextDatum(dt); page.setTextColor(c); page.drawString(s, x, y);
}

static void drawGrid() {
  page.fillScreen(C_BG);
  txt("СИСТЕМЫ МАШИНЫ", 8, 16, C_TEXT, F_BIG, textdatum_t::middle_left);
  txt(kControlsConnected ? "нажатие — открыть" : "удерж. BOOT — открыть",
      472, 16, C_DIM, F_SMALL, textdatum_t::middle_right);
  const int x0 = 4, y0 = 34, w = 118, h = 70;
  for (int i = 0; i < 16; i++) {
    St s = kNodes[i].fn(false); uint16_t c = stColor(s);
    int x = x0 + (i % 4) * w, y = y0 + (i / 4) * h;
    page.fillRoundRect(x, y, w - 4, h - 4, 8, i == sel ? C_SEL : C_TILE);
    page.drawRoundRect(x, y, w - 4, h - 4, 8, i == sel ? C_TEXT : c);
    if (i == sel) page.drawRoundRect(x + 1, y + 1, w - 6, h - 6, 7, C_TEXT);
    txt(kNodes[i].name, x + (w - 4) / 2, y + (h - 4) / 2, c, F_SMALL, textdatum_t::middle_center);
  }
}

static void drawDetail() {
  page.fillScreen(C_BG);
  nLines = 0;
  St s = kNodes[sel].fn(true); uint16_t c = stColor(s);
  txt(kNodes[sel].name, 8, 18, C_TEXT, F_BIG, textdatum_t::middle_left);
  page.fillRoundRect(300, 4, 176, 28, 6, c);
  txt(stText(s), 388, 18, C_BG, F_SMALL, textdatum_t::middle_center);
  page.drawFastHLine(0, 38, 480, C_LINE);
  for (int i = 0; i < nLines; i++) {
    int y = 56 + i * 25;
    txt(lines[i].k, 10, y, C_DIM, F_SMALL, textdatum_t::middle_left);
    txt(lines[i].v, 470, y, lines[i].c, F_SMALL, textdatum_t::middle_right);
    page.drawFastHLine(8, y + 12, 464, C_LINE);
  }
  if (!nLines) txt("нет данных", 240, 160, C_DIM, F_SMALL, textdatum_t::middle_center);
  txt(kControlsConnected ? "нажатие — назад, стрелки — соседний узел" : "BOOT: долго — назад, коротко — следующий",
      240, 308, C_DIM, F_SMALL, textdatum_t::middle_center);
}

// ---------------- Управление ----------------
static void onShort() { sel = (sel + 1) % 16; }
static void onLong()  { detail = !detail; }

static void inputTask() {
  static bool was = false; static uint32_t t0 = 0; static bool longDone = false;
  bool down = digitalRead(kBoot) == LOW;
  if (down && !was) { t0 = millis(); longDone = false; }
  if (down && !longDone && millis() - t0 >= kLongPressMs) { longDone = true; onLong(); }
  if (!down && was && !longDone && millis() - t0 > 30) onShort();
  was = down;

  if (!kControlsConnected) return;
  static uint8_t prev = 0;
  const int pins[5] = {kJoyUp, kJoyDown, kJoyLeft, kJoyRight, kJoyEnter};
  uint8_t now = 0; for (int i = 0; i < 5; i++) if (digitalRead(pins[i]) == LOW) now |= 1 << i;
  uint8_t press = now & ~prev; prev = now;
  if (press & 1)  sel = (sel + 12) % 16;   // вверх
  if (press & 2)  sel = (sel + 4) % 16;    // вниз
  if (press & 4)  sel = (sel + 15) % 16;   // влево
  if (press & 8)  sel = (sel + 1) % 16;    // вправо
  if (press & 16) detail = !detail;
}

// ---------------- setup / loop ----------------
void setup() {
  Serial.begin(115200);
  pinMode(kBoot, INPUT_PULLUP);
  if (kControlsConnected) for (int p : {kJoyUp, kJoyDown, kJoyLeft, kJoyRight, kJoyEnter}) pinMode(p, INPUT_PULLUP);
  tft.init(); tft.setRotation(1); tft.setBrightness(255);
  page.setPsram(true); page.setColorDepth(16); page.createSprite(480, 320);
  canBegin();
  Serial.printf("# P1_systems: запросы %s\n", kActiveRequests ? "ВКЛ" : "выкл (listen-only)");
}

void loop() {
  canPoll();
  requestTask();
  inputTask();
  static uint32_t last = 0; static bool lastDetail = false; static int lastSel = -1;
  if (millis() - last >= kRedrawMs || detail != lastDetail || sel != lastSel) {
    last = millis(); lastDetail = detail; lastSel = sel;
    if (detail) drawDetail(); else drawGrid();
    page.pushSprite(0, 0);
  }
  delay(2);
}
