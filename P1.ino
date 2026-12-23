// CAN-ридер для Subaru Impreza GH 2.0 / 4EAT TZ1
// Этап 1: дисплей, приборка, экран «ИНФО», сниффер CAN (только прослушивание), лог по Wi-Fi

#include <WiFi.h>

#include "src/board_config.h"
#include "src/can/twai_bus.h"
#include "src/input/buttons.h"
#include "src/input/remote.h"
#include "src/net/ota_update.h"
#include "src/net/wifi_log.h"
#include "src/ui/controls_screen.h"
#include "src/ui/dash_screen.h"
#include "src/ui/input_badge.h"
#include "src/ui/display.h"
#include "src/ui/info_screen.h"
#include "src/ui/sniffer_screen.h"

// Экраны по кругу (приборка → инфо → сниффер → управление) кнопкой BOOT или «Домой» на пульте;
// «Назад» на пульте — к приборке. Первый — инфо (cfg::kStartOnInfo) или приборка.
enum class Screen : uint8_t { Dash, Info, Sniffer, Controls };
static constexpr Screen kNextScreen[] = {Screen::Info, Screen::Sniffer, Screen::Controls, Screen::Dash};
static constexpr const char* kScreenName[] = {"dash", "info", "sniffer", "controls"};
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
    Serial.printf("# P1 wifilog: %s, Wi-Fi %s, tcp://192.168.4.1:%u\n", ok ? "ok" : "НЕ запустился",
                  cfg::kOtaSsid, cfg::kWifiLogPort);
  }
  ui::badgeBegin();
  ui::dashBegin();
  ui::controlsBegin();
  ui::snifferBegin();
  ui::infoBegin();
  if (cfg::kStartOnInfo) {
    s_screen = Screen::Info;
    ui::infoEnter();
  } else {
    ui::dashEnter();
  }
}

// Раз в cfg::kStateLogMs — расшифрованные сигналы одной строкой (разбор поездки без декодера)
static void stateLog() {
  static uint32_t last;
  uint32_t now = millis();
  if (now - last < cfg::kStateLogMs) return;
  last = now;
  const sig::DashState st = canbus::dash();
  const canbus::Stats cs = canbus::stats();
  const wifilog::Stats ws = wifilog::stats();
  char line[220];
  int n = snprintf(line, sizeof(line),
                   "# P1 state t:%lu rpm:%d cool:%d sel:%d brake:%d door:%d fr/s:%lu miss:%lu err:%lu "
                   "sta:%u wdrop:%lu heap:%lu psram:%lu\n",
                   (unsigned long)now, st.rpm.fresh(now) ? (int)st.rpm.v : -1,
                   st.coolant_c.fresh(now) ? st.coolant_c.v : -999,
                   st.selector.fresh(now) ? (int)st.selector.v : -1, st.brake.fresh(now) ? (int)st.brake.v : -1,
                   st.door_open.fresh(now) ? (int)st.door_open.v : -1, (unsigned long)cs.rx_per_sec,
                   (unsigned long)cs.rx_missed, (unsigned long)cs.bus_errors, ws.stations,
                   (unsigned long)ws.dropped, (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getFreePsram());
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
  input::Event ev = input::poll();
  ui::badgeEvent(ev);
  if (ev == input::Event::Boot || (ev == input::Event::Back && s_screen != Screen::Dash)) {
    s_screen = ev == input::Event::Boot ? kNextScreen[(int)s_screen] : Screen::Dash;
    switch (s_screen) {
      case Screen::Dash: ui::dashEnter(); break;
      case Screen::Info: ui::infoEnter(); break;
      case Screen::Sniffer: ui::snifferEnter(); break;
      case Screen::Controls: ui::controlsEnter(); break;
    }
    Serial.printf("# P1 screen: %s\n", kScreenName[(int)s_screen]);
    ev = input::Event::None;
  }
  switch (s_screen) {
    case Screen::Dash: ui::dashLoop(ev); break;
    case Screen::Info: ui::infoLoop(ev); break;
    case Screen::Sniffer: ui::snifferLoop(ev); break;
    case Screen::Controls: ui::controlsLoop(ev); break;
  }
  ui::controlsService();
  ota::loop();  // обновление по Wi-Fi, если включено на плитке «ОБНОВЛЕНИЕ»
  serialHeartbeat();
  stateLog();
  vTaskDelay(pdMS_TO_TICKS(10));
}
