// P1_status.ino — отдельный тестовый скетч для платы P1 rev 1.0
// Страница «СОСТОЯНИЕ СИСТЕМ»: статус каждого блока машины, Check Engine,
// коды ошибок (сохранённые и ожидающие), самотесты (readiness), напряжение бортсети.
//
// Данные — стандартные OBD-II запросы на 0x7DF (как у любого ELM327):
//   01 01 — лампа Check Engine, число ошибок, readiness
//   01 42 — напряжение блока управления
//   03    — сохранённые коды ошибок
//   07    — ожидающие коды ошибок (pending)
// Отвечают блоки 0x7E8 (двигатель), 0x7E9 (АКПП) и т. д.
// ABS и подушки по стандартному OBD недоступны — показываются как «нет доступа».
//
// БЕЗОПАСНОСТЬ (правила из CLAUDE.md):
//   * активные запросы только при kActiveRequests = true;
//   * передача только на 0x7DF и 0x7E0–0x7E7 (Flow Control ISO-TP);
//   * не чаще 1 запроса за 400 мс, цикл раз в 5 с;
//   * сброса ошибок (сервис 04) в этом скетче НЕТ;
//   * bus-off / error passive — передача останавливается, восстановление не чаще раза в 30 с.
//
// Плата: Arduino ESP32 core 3.x, ESP32S3 Dev Module, PSRAM: OPI, USB CDC On Boot: Enabled.
// Библиотека: LovyanGFX.

#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include "driver/twai.h"

// ---------------- Настройки ----------------
constexpr bool     kActiveRequests = true;   // false — только прослушивание, без запросов
constexpr uint32_t kCycleMs        = 5000;   // полный цикл опроса
constexpr uint32_t kReqGapMs       = 400;    // пауза между запросами
constexpr uint32_t kNoAnswerCycles = 3;      // столько циклов без ответа — «нет ответа»
constexpr uint32_t kRedrawMs       = 500;

// Пины P1 rev 1.0 (src/board_config.h)
constexpr int kTftSclk = 10, kTftMosi = 11, kTftCs = 14, kTftDc = 12, kTftRst = 13, kTftBl = 9;
constexpr int kCanTx = 41, kCanRx = 21;

// ---------------- Дисплей (как в src/ui/display.h) ----------------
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
      c.invert = true; c.rgb_order = false;   // inv:1 bgr:1 (подтверждено 2026-10-20)
      c.dlen_16bit = false; c.bus_shared = false;
      _panel.config(c); }
    { auto c = _light.config();
      c.pin_bl = kTftBl; c.invert = false; c.freq = 44100; c.pwm_channel = 7;
      _light.config(c); _panel.setLight(&_light); }
    setPanel(&_panel);
  }
};
static LGFX tft;
static LGFX_Sprite page(&tft);

static const uint16_t C_BG    = lgfx::color565(0, 0, 0);
static const uint16_t C_TEXT  = lgfx::color565(230, 230, 230);
static const uint16_t C_DIM   = lgfx::color565(110, 110, 110);
static const uint16_t C_LINE  = lgfx::color565(45, 45, 45);
static const uint16_t C_OK    = lgfx::color565(60, 200, 90);
static const uint16_t C_WARN  = lgfx::color565(255, 190, 40);
static const uint16_t C_BAD   = lgfx::color565(240, 60, 50);
static const lgfx::IFont* const F_BIG   = &fonts::efontKR_24_b;  // кириллица есть только в efont
static const lgfx::IFont* const F_SMALL = &fonts::efontKR_16;

// ---------------- Данные ----------------
constexpr int kMaxDtc = 12;
struct Ecu {
  uint16_t rxId = 0;           // 0x7E8...
  char name[20] = "";
  uint32_t lastAnswerCycle = 0;
  bool seen = false;
  bool haveReady = false;
  uint8_t rd[4] = {0};         // ответ 01 01: A B C D
  bool haveStored = false, havePending = false;
  uint16_t stored[kMaxDtc];  uint8_t nStored = 0;
  uint16_t pending[kMaxDtc]; uint8_t nPending = 0;
};
constexpr int kMaxEcu = 4;
static Ecu ecus[kMaxEcu];
static int nEcu = 0;

static float    voltage = NAN;
static uint32_t voltageMs = 0;
static uint32_t cycleNo = 0;
static uint32_t frames = 0, fps = 0, fpsMs = 0;
static bool     busError = false;
static uint32_t busOffMs = 0;

// ---------------- Блоки ----------------
static Ecu* ecuFor(uint16_t rx) {
  for (int i = 0; i < nEcu; i++) if (ecus[i].rxId == rx) return &ecus[i];
  if (nEcu >= kMaxEcu) return nullptr;
  Ecu& e = ecus[nEcu++];
  e.rxId = rx;
  if (rx == 0x7E8)      strcpy(e.name, "Двигатель");
  else if (rx == 0x7E9) strcpy(e.name, "АКПП");
  else                  snprintf(e.name, sizeof(e.name), "Блок %03X", rx);
  return &e;
}

// DTC: 2 байта -> "P0420"
static void dtcText(uint16_t code, char* out) {
  static const char kSys[] = {'P', 'C', 'B', 'U'};
  snprintf(out, 6, "%c%X%X%X%X", kSys[code >> 14], (code >> 12) & 3, (code >> 8) & 0xF,
           (code >> 4) & 0xF, code & 0xF);
}

static void parseDtcList(const uint8_t* p, int len, uint16_t* list, uint8_t& n) {
  // p[0] = 0x43/0x47, p[1] = число кодов (ISO 15765-4), далее по 2 байта
  int cnt = p[1];
  const uint8_t* d = p + 2;
  if (2 + cnt * 2 > len) { cnt = (len - 1) / 2; d = p + 1; }  // блок без байта количества
  n = 0;
  for (int i = 0; i < cnt && n < kMaxDtc; i++) {
    uint16_t c = (d[i * 2] << 8) | d[i * 2 + 1];
    if (c) list[n++] = c;
  }
}

static void handlePayload(uint16_t rx, const uint8_t* p, int len) {
  Ecu* e = ecuFor(rx);
  if (!e || len < 1) return;
  e->seen = true;
  e->lastAnswerCycle = cycleNo;
  if (p[0] == 0x41 && len >= 2) {
    if (p[1] == 0x01 && len >= 6) { memcpy(e->rd, p + 2, 4); e->haveReady = true; }
    if (p[1] == 0x42 && len >= 4) { voltage = ((p[2] << 8) | p[3]) / 1000.0f; voltageMs = millis(); }
  } else if (p[0] == 0x43 && len >= 2) {
    parseDtcList(p, len, e->stored, e->nStored); e->haveStored = true;
  } else if (p[0] == 0x47 && len >= 2) {
    parseDtcList(p, len, e->pending, e->nPending); e->havePending = true;
  }
  // 0x7F — отрицательный ответ (сервис не поддерживается): просто игнорируем
}

// ---------------- CAN / ISO-TP ----------------
static bool canSend(uint32_t id, const uint8_t* d) {
  if (!kActiveRequests || busError) return false;
  // Жёсткий запрет: только диагностические ID
  if (!(id == 0x7DF || (id >= 0x7E0 && id <= 0x7E7))) return false;
  twai_message_t m = {};
  m.identifier = id; m.data_length_code = 8;
  memcpy(m.data, d, 8);
  return twai_transmit(&m, pdMS_TO_TICKS(5)) == ESP_OK;
}

static void sendObd(uint8_t mode, int pid) {
  uint8_t d[8] = {0};
  if (pid >= 0) { d[0] = 2; d[1] = mode; d[2] = (uint8_t)pid; }
  else          { d[0] = 1; d[1] = mode; }
  canSend(0x7DF, d);
}

struct IsoTp { uint16_t rx = 0; uint8_t buf[64]; int need = 0, have = 0; uint8_t seq = 0; };
static IsoTp tp[kMaxEcu + 4];

static IsoTp& tpFor(uint16_t rx) {
  for (auto& t : tp) if (t.rx == rx) return t;
  for (auto& t : tp) if (t.rx == 0) { t.rx = rx; return t; }
  return tp[0];
}

static void onDiagFrame(const twai_message_t& m) {
  const uint8_t* d = m.data;
  uint8_t pci = d[0] >> 4;
  IsoTp& t = tpFor(m.identifier);
  if (pci == 0) {                                  // одиночный кадр
    int len = d[0] & 0x0F;
    if (len >= 1 && len <= 7) handlePayload(m.identifier, d + 1, len);
  } else if (pci == 1) {                           // первый кадр длинного ответа
    t.need = ((d[0] & 0x0F) << 8) | d[1];
    if (t.need > (int)sizeof(t.buf)) t.need = sizeof(t.buf);
    t.have = 6; memcpy(t.buf, d + 2, 6); t.seq = 1;
    uint8_t fc[8] = {0x30, 0x00, 0x00, 0, 0, 0, 0, 0};   // Flow Control: шли всё без пауз
    canSend(m.identifier - 8, fc);                        // 0x7E8 -> 0x7E0 и т. д.
  } else if (pci == 2 && t.need) {                 // последующие кадры
    if ((d[0] & 0x0F) != (t.seq & 0x0F)) { t.need = 0; return; }
    int n = min(7, t.need - t.have);
    memcpy(t.buf + t.have, d + 1, n); t.have += n; t.seq++;
    if (t.have >= t.need) { handlePayload(m.identifier, t.buf, t.need); t.need = 0; }
  }
}

static void canBegin() {
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)kCanTx, (gpio_num_t)kCanRx,
                              kActiveRequests ? TWAI_MODE_NORMAL : TWAI_MODE_LISTEN_ONLY);
  g.rx_queue_len = 64;
  twai_timing_config_t tm = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();   // всё — для счётчика кадров/с
  twai_driver_install(&g, &tm, &f);
  twai_start();
}

static void canPoll() {
  twai_message_t m;
  while (twai_receive(&m, 0) == ESP_OK) {
    frames++;
    if (!m.extd && m.identifier >= 0x7E8 && m.identifier <= 0x7EF) onDiagFrame(m);
  }
  twai_status_info_t s;
  if (twai_get_status_info(&s) == ESP_OK) {
    bool bad = s.state == TWAI_STATE_BUS_OFF || s.state == TWAI_STATE_RECOVERING ||
               s.tx_error_counter >= 128;   // error passive — тоже замолкаем
    if (bad && !busError) { busError = true; busOffMs = millis(); Serial.println("# bus-off: передача остановлена"); }
    if (busError && s.state == TWAI_STATE_BUS_OFF && millis() - busOffMs > 30000) {
      busOffMs = millis(); twai_initiate_recovery();          // не чаще раза в 30 с
    }
    if (busError && s.state == TWAI_STATE_STOPPED) { twai_start(); }
    if (busError && s.state == TWAI_STATE_RUNNING && s.tx_error_counter < 96) busError = false;  // шина пришла в норму
  }
  if (millis() - fpsMs >= 1000) { fps = frames; frames = 0; fpsMs = millis(); }
}

// Планировщик запросов: 4 запроса с паузой, затем ожидание до конца цикла
static void requestTask() {
  static uint8_t step = 0;
  static uint32_t nextMs = 0, cycleStart = 0;
  if (!kActiveRequests || millis() < nextMs) return;
  switch (step) {
    case 0: cycleStart = millis(); cycleNo++; sendObd(0x01, 0x01); break;
    case 1: sendObd(0x01, 0x42); break;
    case 2: sendObd(0x03, -1); break;
    case 3: sendObd(0x07, -1); break;
  }
  step = (step + 1) % 4;
  nextMs = step ? millis() + kReqGapMs : cycleStart + kCycleMs;
}

// ---------------- Отрисовка ----------------
static void txt(const char* s, int x, int y, uint16_t col, const lgfx::IFont* f = F_SMALL,
                textdatum_t dt = textdatum_t::middle_left) {
  page.setFont(f); page.setTextSize(1); page.setTextDatum(dt); page.setTextColor(col);
  page.drawString(s, x, y);
}
static void dot(int x, int y, uint16_t col) { page.fillCircle(x, y, 6, col); }

static bool ecuAnswering(const Ecu& e) {
  return e.seen && cycleNo - e.lastAnswerCycle < kNoAnswerCycles;
}

static void drawRow(int y, const char* name, const char* status, uint16_t col) {
  dot(14, y, col);
  txt(name, 28, y, C_TEXT);
  txt(status, 236, y, col, F_SMALL, textdatum_t::middle_right);
  page.drawFastHLine(4, y + 13, 236, C_LINE);
}

static void drawPage() {
  page.fillScreen(C_BG);
  // --- шапка ---
  bool mil = false; int milCount = 0;
  for (int i = 0; i < nEcu; i++)
    if (ecus[i].haveReady && (ecus[i].rd[0] & 0x80)) { mil = true; milCount += ecus[i].rd[0] & 0x7F; }
  txt("СОСТОЯНИЕ СИСТЕМ", 8, 20, C_TEXT, F_BIG);
  char b[48];
  if (!kActiveRequests) txt("запросы выкл.", 472, 20, C_DIM, F_SMALL, textdatum_t::middle_right);
  else if (mil) { snprintf(b, sizeof(b), "CHECK ENGINE: %d", milCount); page.fillRoundRect(300, 6, 174, 28, 6, C_BAD);
                  txt(b, 387, 20, C_TEXT, F_SMALL, textdatum_t::middle_center); }
  else { page.drawRoundRect(300, 6, 174, 28, 6, C_OK); txt("CHECK ENGINE: нет", 387, 20, C_OK, F_SMALL, textdatum_t::middle_center); }
  page.drawFastHLine(0, 40, 480, C_LINE);

  // --- левая колонка: блоки ---
  txt("БЛОКИ", 8, 54, C_DIM);
  int y = 78;
  const char* fixed[] = {"Двигатель", "АКПП"};
  for (const char* want : fixed) {
    Ecu* e = nullptr;
    for (int i = 0; i < nEcu; i++) if (!strcmp(ecus[i].name, want)) e = &ecus[i];
    if (!e || !ecuAnswering(*e))          drawRow(y, want, "нет ответа", C_DIM);
    else if (e->nStored)  { snprintf(b, sizeof(b), "ошибок: %d", e->nStored);  drawRow(y, want, b, C_BAD); }
    else if (e->nPending) { snprintf(b, sizeof(b), "ожидают: %d", e->nPending); drawRow(y, want, b, C_WARN); }
    else                                  drawRow(y, want, "OK", C_OK);
    y += 28;
  }
  for (int i = 0; i < nEcu; i++) {                           // прочие ответившие блоки
    Ecu& e = ecus[i];
    if (!strcmp(e.name, "Двигатель") || !strcmp(e.name, "АКПП")) continue;
    if (y > 134) break;                                       // место только под один доп. блок
    if (e.nStored) { snprintf(b, sizeof(b), "ошибок: %d", e.nStored); drawRow(y, e.name, b, C_BAD); }
    else drawRow(y, e.name, ecuAnswering(e) ? "OK" : "нет ответа", ecuAnswering(e) ? C_OK : C_DIM);
    y += 28;
  }
  drawRow(y, "ABS", "нет доступа", C_DIM);        y += 28;
  drawRow(y, "Подушки (SRS)", "нет доступа", C_DIM); y += 28;
  if (busError) drawRow(y, "CAN-шина", "ошибка шины", C_BAD);
  else { snprintf(b, sizeof(b), "OK  %lu к/с", (unsigned long)fps); drawRow(y, "CAN-шина", fps ? b : "тишина", fps ? C_OK : C_WARN); }
  y += 28;
  if (!isnan(voltage) && millis() - voltageMs < 3 * kCycleMs) {
    snprintf(b, sizeof(b), "%.1f В", voltage);
    drawRow(y, "Бортсеть", b, voltage < 12.0f ? C_BAD : voltage < 13.0f ? C_WARN : C_OK);
  } else drawRow(y, "Бортсеть", "--", C_DIM);

  // --- правая колонка: самотесты двигателя ---
  page.drawFastVLine(246, 46, 214, C_LINE);
  txt("САМОТЕСТЫ", 256, 54, C_DIM);
  Ecu* eng = nullptr;
  for (int i = 0; i < nEcu; i++) if (ecus[i].rxId == 0x7E8) eng = &ecus[i];
  if (!eng || !eng->haveReady) txt("нет данных", 256, 80, C_DIM);
  else {
    struct Mon { const char* name; uint8_t supByte, supBit, incByte, incBit; };
    static const Mon kMon[] = {  // бензин: B — постоянные мониторы, C/D — остальные
      {"Пропуски зажиг.", 1, 0, 1, 4}, {"Топливная сист.", 1, 1, 1, 5}, {"Компоненты", 1, 2, 1, 6},
      {"Катализатор", 2, 0, 3, 0},     {"Подогрев кат.", 2, 1, 3, 1},   {"EVAP", 2, 2, 3, 2},
      {"Втор. воздух", 2, 3, 3, 3},    {"Лямбда-зонды", 2, 5, 3, 5},    {"Подогрев лямбд", 2, 6, 3, 6},
      {"EGR", 2, 7, 3, 7},
    };
    int yy = 76;
    for (const Mon& m : kMon) {
      if (!(eng->rd[m.supByte] & (1 << m.supBit))) continue;   // не поддерживается — не показываем
      bool done = !(eng->rd[m.incByte] & (1 << m.incBit));
      txt(m.name, 256, yy, C_TEXT);
      txt(done ? "готов" : "не готов", 474, yy, done ? C_OK : C_WARN, F_SMALL, textdatum_t::middle_right);
      yy += 20;
      if (yy > 254) break;
    }
  }

  // --- низ: коды ошибок ---
  page.drawFastHLine(0, 262, 480, C_LINE);
  char line[96] = "", code[6];
  for (int i = 0; i < nEcu; i++)
    for (int k = 0; k < ecus[i].nStored && strlen(line) < 80; k++) { dtcText(ecus[i].stored[k], code); strcat(line, code); strcat(line, " "); }
  if (line[0]) { txt("Ошибки:", 8, 280, C_BAD); txt(line, 90, 280, C_TEXT); }
  else txt(kActiveRequests ? "Сохранённых ошибок нет" : "Ошибки: запросы выключены", 8, 280, kActiveRequests ? C_OK : C_DIM);
  line[0] = 0;
  for (int i = 0; i < nEcu; i++)
    for (int k = 0; k < ecus[i].nPending && strlen(line) < 80; k++) { dtcText(ecus[i].pending[k], code); strcat(line, code); strcat(line, " "); }
  if (line[0]) { txt("Ожидают:", 8, 304, C_WARN); txt(line, 90, 304, C_TEXT); }
  else txt("Ожидающих нет", 8, 304, C_DIM);

  page.pushSprite(0, 0);
}

// ---------------- setup / loop ----------------
void setup() {
  Serial.begin(115200);
  tft.init();
  tft.setRotation(1);           // альбом 480x320
  tft.setBrightness(255);
  page.setPsram(true);
  page.setColorDepth(16);
  page.createSprite(480, 320);  // кадр целиком в PSRAM — без мерцания
  canBegin();
  Serial.printf("# P1_status: запросы %s\n", kActiveRequests ? "ВКЛ" : "выкл (listen-only)");
}

void loop() {
  canPoll();
  requestTask();
  static uint32_t last = 0;
  if (millis() - last >= kRedrawMs) { last = millis(); drawPage(); }
  delay(2);
}
