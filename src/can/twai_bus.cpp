#include "twai_bus.h"

#include <Arduino.h>
#include <driver/twai.h>
#include <freertos/semphr.h>
#include <string.h>

#include "../board_config.h"
#include "../net/wifi_log.h"

namespace canbus {

static SemaphoreHandle_t s_lock;
static IdEntry s_table[kMaxIds];
static size_t s_count;
static Stats s_stats;
static bool s_dump;
static sig::DashState s_dash;

// Таблица отсортирована по ID — бинарный поиск, вставка со сдвигом (редко)
static IdEntry* findOrInsert(uint32_t id, bool ext) {
  const uint32_t key = id | (ext ? 0x80000000u : 0);
  size_t lo = 0, hi = s_count;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    uint32_t k = s_table[mid].id | (s_table[mid].ext ? 0x80000000u : 0);
    if (k == key) return &s_table[mid];
    if (k < key) lo = mid + 1; else hi = mid;
  }
  if (s_count >= kMaxIds) {
    s_stats.ids_overflow++;
    return nullptr;
  }
  memmove(&s_table[lo + 1], &s_table[lo], (s_count - lo) * sizeof(IdEntry));
  s_count++;
  IdEntry* e = &s_table[lo];
  memset(e, 0, sizeof(*e));
  e->id = id;
  e->ext = ext;
  return e;
}

static void update(const twai_message_t& m, uint32_t now) {
  IdEntry* e = findOrInsert(m.identifier, m.extd);
  if (!e) return;
  if (e->count > 0) {
    uint32_t dt = now - e->last_ms;
    e->period_ms = e->period_ms ? (e->period_ms * 7 + dt) / 8 : dt;
  }
  uint8_t dlc = m.data_length_code > 8 ? 8 : m.data_length_code;
  for (uint8_t i = 0; i < dlc; i++) {
    if (e->count > 0 && e->data[i] != m.data[i]) e->changed_ms[i] = now;
    e->data[i] = m.data[i];
  }
  e->dlc = dlc;
  e->count++;
  e->last_ms = now;
}

// Формат candump -L: (сек.мкс) can0 123#DEADBEEF
static void dump(const twai_message_t& m) {
  char line[48];
  uint64_t us = esp_timer_get_time();
  int n = snprintf(line, sizeof(line), "(%lu.%06lu) can0 %0*lX#",
                   (unsigned long)(us / 1000000), (unsigned long)(us % 1000000),
                   m.extd ? 8 : 3, (unsigned long)m.identifier);
  static const char hex[] = "0123456789ABCDEF";
  for (uint8_t i = 0; i < m.data_length_code && i < 8; i++) {
    line[n++] = hex[m.data[i] >> 4];
    line[n++] = hex[m.data[i] & 0xF];
  }
  line[n++] = '\n';
  wifilog::write(line, n);  // без cfg::kWifiLog — ничего не делает
  if (!s_dump) return;
  if (Serial.availableForWrite() >= n) {
    Serial.write(line, n);
  } else {
    s_stats.serial_dropped++;
  }
}

// ---------------- Запросы OBD (только при setObdRequests(true)) ----------------

static volatile bool s_obdWanted;  // пишет UI, читает задача приёма
static bool s_active;              // драйвер в NORMAL
static bool s_busError;
static bool s_lockout;
static uint8_t s_fallbacks;
static uint32_t s_errMs;
static uint32_t s_obdTx;
static uint32_t s_obdRxMs;
static obd::Data s_obd;
static obd::Rx s_isotp;
static obd::Poller s_poller;
static uint32_t s_txTimes[cfg::kObdMaxTxPerSec];  // кольцо времён последних передач
static uint8_t s_txPos;

static bool install(bool active) {
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(
      (gpio_num_t)pins::kCanTx, (gpio_num_t)pins::kCanRx, active ? TWAI_MODE_NORMAL : TWAI_MODE_LISTEN_ONLY);
  g.rx_queue_len = 256;
  g.tx_queue_len = active ? 4 : 0;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  if (twai_driver_install(&g, &t, &f) != ESP_OK) return false;
  if (twai_start() != ESP_OK) {
    twai_driver_uninstall();
    return false;
  }
  return true;
}

// Сменить режим драйвера. Вызывается только из задачи приёма (никто не ждёт в twai_receive).
static void reinstall(bool active, uint32_t now) {
  twai_stop();  // в bus-off вернёт ошибку — удалить драйвер можно и так
  twai_driver_uninstall();
  bool ok = install(active);
  if (!ok && active) ok = install(false);  // не вышло активно — хотя бы слушать
  s_active = ok && active;
  s_stats.running = ok;
  s_poller = obd::Poller{};
  s_poller.nextMs = now + 500;  // дать шине успокоиться
  memset(&s_isotp, 0, sizeof(s_isotp));
  if (s_active) s_obdTx = 0;
  char line[96];
  int n = snprintf(line, sizeof(line), "# P1 can mode: %s%s\n", !ok ? "FAILED" : s_active ? "NORMAL (OBD)" : "LISTEN_ONLY",
                   s_lockout ? " lockout" : s_busError ? " after bus error" : "");
  if (Serial.availableForWrite() >= n) Serial.write(line, n);
  wifilog::write(line, n);
}

// Передача: только в активном режиме, только диагностические ID, не чаще kObdMaxTxPerSec
static bool txDiag(uint32_t id, const uint8_t* data, uint32_t now) {
  if (!s_active || !obd::txAllowed(id)) return false;
  const uint32_t oldest = s_txTimes[s_txPos];
  if (oldest && now - oldest < 1000) return false;
  twai_message_t m = {};
  m.identifier = id;
  m.data_length_code = 8;
  memcpy(m.data, data, 8);
  if (twai_transmit(&m, 0) != ESP_OK) return false;
  s_txTimes[s_txPos] = now ? now : 1;
  s_txPos = (s_txPos + 1) % cfg::kObdMaxTxPerSec;
  s_obdTx++;
  return true;
}

// Ошибки шины в активном режиме: error passive / bus-off — сразу в LISTEN_ONLY
static void checkBus(uint32_t now) {
  twai_status_info_t st;
  if (twai_get_status_info(&st) != ESP_OK) return;
  const bool bad = st.state == TWAI_STATE_BUS_OFF || st.state == TWAI_STATE_RECOVERING ||
                   st.tx_error_counter >= 128 || st.rx_error_counter >= 128;
  if (!bad) return;
  s_busError = true;
  s_errMs = now;
  if (++s_fallbacks >= cfg::kObdMaxFallbacks) s_lockout = true;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_stats.bus_errors++;
  xSemaphoreGive(s_lock);
  reinstall(false, now);
}

static void obdService(uint32_t now) {
  const bool want = s_obdWanted && !s_lockout && !(s_busError && now - s_errMs < cfg::kObdRetryMs);
  if (want != s_active) reinstall(want, now);
  if (!s_active) return;
  checkBus(now);
  if (!s_active) return;
  uint8_t req[8];
  xSemaphoreTake(s_lock, portMAX_DELAY);
  const bool send = obd::nextRequest(s_poller, s_obd, now, req);
  xSemaphoreGive(s_lock);
  if (send) txDiag(obd::kFunctionalId, req, now);
}

static void rxTask(void*) {
  uint32_t secStart = millis();
  uint32_t secCount = 0;
  for (;;) {
    obdService(millis());
    twai_message_t m;
    // В активном режиме — короткое ожидание, чтобы опрос и Flow Control не запаздывали
    if (twai_receive(&m, pdMS_TO_TICKS(s_active ? 10 : 100)) == ESP_OK && !m.rtr) {
      uint32_t now = millis();
      uint8_t dlc = m.data_length_code > 8 ? 8 : m.data_length_code;
      uint32_t fcId = 0;
      uint8_t fc[8];
      bool needFc = false;
      xSemaphoreTake(s_lock, portMAX_DELAY);
      update(m, now);
      if (!m.extd) {
        sig::decode(s_dash, m.identifier, dlc, m.data, now);
        if (s_active && m.identifier >= obd::kRxFirst && m.identifier <= obd::kRxLast) {
          needFc = obd::onFrame(s_obd, s_isotp, m.identifier, m.data, dlc, now, &fcId, fc);
          s_obdRxMs = now;
        }
      }
      s_stats.rx_total++;
      xSemaphoreGive(s_lock);
      if (needFc) txDiag(fcId, fc, now);
      secCount++;
      dump(m);  // в Wi-Fi-лог всегда, в Serial — если s_dump
    }

    uint32_t now = millis();
    if (now - secStart >= 1000) {
      twai_status_info_t st;
      bool ok = twai_get_status_info(&st) == ESP_OK;
      xSemaphoreTake(s_lock, portMAX_DELAY);
      s_stats.rx_per_sec = secCount;
      if (ok) s_stats.rx_missed = st.rx_missed_count + st.rx_overrun_count;
      if (ok && !s_active) s_stats.bus_errors = s_stats.bus_errors > st.bus_error_count ? s_stats.bus_errors : st.bus_error_count;
      xSemaphoreGive(s_lock);
      secCount = 0;
      secStart = now;
    }
  }
}

bool begin(bool dumpToSerial) {
  s_dump = dumpToSerial;
  s_lock = xSemaphoreCreateMutex();
  if (!install(false)) return false;  // по умолчанию только прослушивание
  s_stats.running = true;
  xTaskCreatePinnedToCore(rxTask, "can_rx", 6144, nullptr, 5, nullptr, 0);
  return true;
}

Stats stats() {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  Stats s = s_stats;
  xSemaphoreGive(s_lock);
  return s;
}

size_t snapshot(IdEntry* out, size_t max) {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  size_t n = s_count < max ? s_count : max;
  memcpy(out, s_table, n * sizeof(IdEntry));
  xSemaphoreGive(s_lock);
  return n;
}

sig::DashState dash() {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  sig::DashState s = s_dash;
  xSemaphoreGive(s_lock);
  return s;
}

void setObdRequests(bool on) {
  if (on && !s_obdWanted) {  // ручное включение снимает блокировку после ошибок
    s_lockout = false;
    s_busError = false;
    s_fallbacks = 0;
  }
  s_obdWanted = on;
}

ObdStatus obdStatus() {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  ObdStatus s{s_obdWanted, s_active, s_busError, s_lockout, s_obdTx, s_obdRxMs};
  xSemaphoreGive(s_lock);
  return s;
}

void obdSnapshot(obd::Data& out) {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  out = s_obd;
  xSemaphoreGive(s_lock);
}

}  // namespace canbus
