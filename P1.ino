// CAN-ридер для Subaru Impreza GH 2.0 / 4EAT TZ1
// Дисплей с экранами по дизайну v1 (docs/design/screens.md): приборка / парковка, системы машины,
// уведомление о новой ошибке; служебные «ИНФО», сниффер, настройки. По умолчанию только
// прослушивание CAN; запросы OBD — плиткой «OBD» в настройках. Лог по Wi-Fi.

#include <WiFi.h>
#include <freertos/semphr.h>

#include "src/board_config.h"
#include "src/can/twai_bus.h"
#include "src/input/buttons.h"
#include "src/input/remote.h"
#include "src/net/ota_update.h"
#include "src/net/wifi_log.h"
#include "src/obd/systems.h"
#include "src/ui/controls_screen.h"
#include "src/ui/dash_screen.h"
#include "src/ui/display.h"
#include "src/ui/info_screen.h"
#include "src/ui/input_badge.h"
#include "src/ui/notify.h"
#include "src/ui/screen_guard.h"
#include "src/ui/sniffer_screen.h"
#include "src/ui/systems_screen.h"
#include "src/ui/top_bar.h"
#include "src/ui/ui_data.h"
#include "src/util/clock.h"

// Экраны по кругу (приборка → системы → инфо → сниффер → настройки) кнопкой BOOT или «Домой» на пульте;
// «Назад» на пульте — к приборке (в «Системах» из подробного — сначала к узлам).
enum class Screen : uint8_t { Dash, Systems, Info, Sniffer, Controls };
static constexpr Screen kNextScreen[] = {Screen::Systems, Screen::Info, Screen::Sniffer, Screen::Controls,
                                         Screen::Dash};
static constexpr const char* kScreenName[] = {"dash", "systems", "info", "sniffer", "controls"};
static Screen s_screen = Screen::Dash;

// Служебная строка «# ...»: в Serial (если есть место) и в Wi-Fi-лог
static void logLine(const char* line, int n) {
  if (n <= 0) return;
  if (Serial.availableForWrite() >= n) Serial.write(line, n);
  wifilog::write(line, n);
}

// Диагностика подсветки (cfg::kTftBlDiag): только GPIO9, без дисплея и CAN.
// Остальные пины H5 остаются входами. Из этого режима не выходим.
static void backlightDiag() {
  pinMode(pins::kTftBl, OUTPUT);
  bool on = false;
  for (uint32_t n = 0;; n++) {
    on = !on;
    digitalWrite(pins::kTftBl, on ? HIGH : LOW);
    Serial.printf("# P1 BL diag GPIO%d = %s (%lu)\n", pins::kTftBl, on ? "HIGH 3.3V" : "LOW 0V",
                  (unsigned long)n);
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

// ---------------- Команды (Serial и Wi-Fi-лог) ----------------
//   time <секунды>   — местное время от 1970-01-01 (часы в верхней строке)
//   demo obd 0|1|2   — выдуманные ответы ECU для проверки экранов (1 — P0420, 2 — ещё P0301)
//   demo off         — выключить демо
//   screen <имя>     — перейти на экран: dash, systems, info, sniffer, controls
//   wipe [минуты]    — стереть след на матрице: полноэкранные цвета по кругу (по умолчанию cfg::kWipeDefaultMin), wipe 0 — стоп
// Строки из Wi-Fi-лога приходят из его задачи — передаются в loop() через почтовый ящик.
static portMUX_TYPE s_cmdMux = portMUX_INITIALIZER_UNLOCKED;
static char s_cmdBox[64];
static bool s_cmdFull;

static void postCommand(const char* line) {
  portENTER_CRITICAL(&s_cmdMux);
  if (!s_cmdFull) {
    strlcpy(s_cmdBox, line, sizeof(s_cmdBox));
    s_cmdFull = true;
  }
  portEXIT_CRITICAL(&s_cmdMux);
}

static void enterScreen(Screen s);

static void runCommand(const char* line) {
  char out[96];
  int n = 0;
  unsigned long v;
  char arg[16];
  if (sscanf(line, "time %lu", &v) == 1) {
    clk::set((uint32_t)v);
    char t[8];
    clk::hhmm(t, sizeof(t));
    n = snprintf(out, sizeof(out), "# P1 time set %s\n", t);
  } else if (sscanf(line, "demo obd %lu", &v) == 1 && v <= 2) {
    ui::setObdDemo((int)v);
    n = snprintf(out, sizeof(out), "# P1 demo obd %lu\n", v);
  } else if (strcmp(line, "demo off") == 0) {
    ui::setObdDemo(-1);
    n = snprintf(out, sizeof(out), "# P1 demo off\n");
  } else if (strncmp(line, "wipe", 4) == 0 && (line[4] == 0 || line[4] == ' ')) {
    if (sscanf(line, "wipe %lu", &v) != 1) v = cfg::kWipeDefaultMin;
    ui::wipeStart((uint32_t)v);
    n = snprintf(out, sizeof(out), "# P1 wipe %lu min\n", v);
  } else if (sscanf(line, "screen %15s", arg) == 1) {
    ui::notifyDismiss();
    for (int i = 0; i < 5; i++)
      if (strcmp(arg, kScreenName[i]) == 0) enterScreen((Screen)i);
    n = snprintf(out, sizeof(out), "# P1 screen: %s\n", kScreenName[(int)s_screen]);
  } else {
    n = snprintf(out, sizeof(out), "# P1 unknown command: %.40s\n", line);
  }
  logLine(out, n);
}

static void serialCommands() {
  static char buf[64];
  static size_t len;
  while (Serial.available() > 0) {
    int c = Serial.read();
    if (c == '\n' || c == '\r') {
      buf[len] = 0;
      if (len) runCommand(buf);
      len = 0;
    } else if (len < sizeof(buf) - 1) {
      buf[len++] = (char)c;
    }
  }
  char line[64];
  bool have = false;
  portENTER_CRITICAL(&s_cmdMux);
  if (s_cmdFull) {
    strlcpy(line, s_cmdBox, sizeof(line));
    s_cmdFull = false;
    have = true;
  }
  portEXIT_CRITICAL(&s_cmdMux);
  if (have) runCommand(line);
}

// ---------------- Экраны ----------------

static void enterScreen(Screen s) {
  s_screen = s;
  switch (s_screen) {
    case Screen::Dash: ui::dashEnter(); break;
    case Screen::Systems: ui::systemsEnter(); break;
    case Screen::Info: ui::infoEnter(); break;
    case Screen::Sniffer: ui::snifferEnter(); break;
    case Screen::Controls: ui::controlsEnter(); break;
  }
}

// Дисплей только на запись (без MISO), поэтому init() не ждёт ответа
// и не зависает, даже если модуль не подключён.
void setup() {
  Serial.setTxBufferSize(16384);
  Serial.begin(2000000);
  if (cfg::kTftBlDiag) backlightDiag();

  ui::displayBegin();
  if (!canbus::begin(cfg::kSerialDump)) {
    tft.setTextColor(TFT_RED);
    tft.setTextSize(2);
    tft.drawString("TWAI init failed", 10, 10);
    // USB-хост мог ещё не открыть порт — повторяем сообщение
    for (;;) {
      Serial.println("# P1 TWAI init failed");
      vTaskDelay(pdMS_TO_TICKS(5000));
    }
  }
  input::begin();
  // После input::begin(): ESP-NOW ставит режим STA, точка доступа добавляется к нему
  if (cfg::kWifiLog) {
    bool ok = wifilog::begin();
    wifilog::onLine(postCommand);
    Serial.printf("# P1 wifilog: %s, Wi-Fi %s, tcp://192.168.4.1:%u\n", ok ? "ok" : "НЕ запустился",
                  cfg::kOtaSsid, cfg::kWifiLogPort);
  }
  ui::badgeBegin();
  ui::dashBegin();
  ui::controlsBegin();  // здесь же — флаг запросов OBD из NVS
  ui::snifferBegin();
  ui::infoBegin();
  ui::systemsBegin();
  ui::notifyBegin();
  enterScreen(cfg::kStartOnInfo ? Screen::Info : Screen::Dash);
  Serial.printf("# P1 start: heap %lu psram %lu\n", (unsigned long)ESP.getFreeHeap(),
                (unsigned long)ESP.getFreePsram());
}

// Раз в cfg::kStateLogMs — расшифрованные сигналы одной строкой (разбор поездки без декодера)
static void stateLog() {
  static uint32_t last;
  uint32_t now = millis();
  if (now - last < cfg::kStateLogMs) return;
  last = now;
  const sig::DashState st = canbus::dash();
  const canbus::Stats cs = canbus::stats();
  const canbus::ObdStatus os = canbus::obdStatus();
  const wifilog::Stats ws = wifilog::stats();
  char line[240];
  int n = snprintf(line, sizeof(line),
                   "# P1 state t:%lu rpm:%d cool:%d sel:%d brake:%d door:%d fr/s:%lu miss:%lu err:%lu "
                   "obd:%s tx:%lu sta:%u wdrop:%lu heap:%lu psram:%lu\n",
                   (unsigned long)now, st.rpm.fresh(now) ? (int)st.rpm.v : -1,
                   st.coolant_c.fresh(now) ? st.coolant_c.v : -999,
                   st.selector.fresh(now) ? (int)st.selector.v : -1, st.brake.fresh(now) ? (int)st.brake.v : -1,
                   st.door_open.fresh(now) ? (int)st.door_open.v : -1, (unsigned long)cs.rx_per_sec,
                   (unsigned long)cs.rx_missed, (unsigned long)cs.bus_errors,
                   !os.requested ? "off" : os.lockout ? "lockout" : os.busError ? "buserr" : os.active ? "on" : "wait",
                   (unsigned long)os.tx, ws.stations, (unsigned long)ws.dropped, (unsigned long)ESP.getFreeHeap(),
                   (unsigned long)ESP.getFreePsram());
  logLine(line, n);
}

// Строка-комментарий раз в kAliveMs: без кадров на шине видно, что прошивка жива.
// Строка пишется целиком одним write, чтобы не перемешаться с дампом из задачи can_rx.
static void serialHeartbeat() {
  static uint32_t last;
  uint32_t now = millis();
  if (now - last < cfg::kAliveMs) return;
  last = now;
  canbus::Stats st = canbus::stats();
  char line[160];
  int n = snprintf(line, sizeof(line), "# P1 alive %lus rx:%lu fr/s:%lu miss:%lu err:%lu drop:%lu\n",
                   (unsigned long)(now / 1000), (unsigned long)st.rx_total,
                   (unsigned long)st.rx_per_sec, (unsigned long)st.rx_missed,
                   (unsigned long)st.bus_errors, (unsigned long)st.serial_dropped);
  logLine(line, n);
  if (!cfg::kRemoteEnabled) return;
  // Пульт: MAC P1 повторяется, т.к. строка из setup() теряется, пока порт USB не открыт
  remote::Stats rs = remote::stats();
  n = snprintf(line, sizeof(line), "# P1 remote %s %s rx:%lu lost:%lu dup:%lu rej:%lu ovf:%lu MAC %s\n",
               rs.running ? "on" : "FAILED", rs.active ? "active" : "idle", (unsigned long)rs.rx,
               (unsigned long)rs.lost, (unsigned long)rs.dup, (unsigned long)rs.rejected,
               (unsigned long)rs.overflow, WiFi.macAddress().c_str());
  logLine(line, n);
}

void loop() {
  const uint32_t now = millis();
  input::Event ev = input::poll();
  ui::badgeEvent(ev);
  serialCommands();

  // Заставка и стирание следа: пока они на экране, обычные экраны и уведомления не рисуются.
  // Шина «жива», если с прошлого прохода пришли кадры; обновление по Wi-Fi тоже держит экран.
  static uint32_t lastRx;
  const uint32_t rx = canbus::stats().rx_total;
  const bool bus = rx != lastRx || ota::state() != ota::State::Off;
  lastRx = rx;
  bool woke;
  const bool busy = ui::guardLoop(now, ev != input::Event::None, bus, woke);
  if (woke) {
    enterScreen(s_screen);
    ui::notifyRedraw();  // критичное уведомление переживает заставку
  }
  if (busy || woke) {
    ui::controlsService();
    ota::loop();
    serialHeartbeat();
    stateLog();
    vTaskDelay(pdMS_TO_TICKS(10));
    return;
  }

  // Уведомление о новой ошибке — поверх любого экрана; пока оно висит, экран под ним не рисуется
  ui::notifyService(now);
  if (ui::notifyActive()) {
    const ui::NotifyAction a = ui::notifyLoop(ev, now);
    if (a == ui::NotifyAction::OpenErrors) {
      ui::systemsOpen(sys::kDtc);
      enterScreen(Screen::Systems);
    } else if (a == ui::NotifyAction::Closed) {
      enterScreen(s_screen);  // перерисовать экран под уведомлением
    }
    ev = input::Event::None;
  } else if (ev == input::Event::Boot || ev == input::Event::Back) {
    const Screen prev = s_screen;
    if (ev == input::Event::Boot) enterScreen(kNextScreen[(int)s_screen]);
    else if (s_screen == Screen::Systems && ui::systemsBack()) {}  // из подробного — к узлам
    else if (s_screen != Screen::Dash) enterScreen(Screen::Dash);
    if (s_screen != prev) Serial.printf("# P1 screen: %s\n", kScreenName[(int)s_screen]);
    ev = input::Event::None;
  }

  if (!ui::notifyActive()) {
    switch (s_screen) {
      case Screen::Dash: ui::dashLoop(ev); break;
      case Screen::Systems: ui::systemsLoop(ev); break;
      case Screen::Info: ui::infoLoop(ev); break;
      case Screen::Sniffer: ui::snifferLoop(ev); break;
      case Screen::Controls: ui::controlsLoop(ev); break;
    }
  }
  ui::controlsService();
  ota::loop();  // обновление по Wi-Fi, если включено на плитке «ОБНОВЛЕНИЕ»
  serialHeartbeat();
  stateLog();
  vTaskDelay(pdMS_TO_TICKS(10));
}
