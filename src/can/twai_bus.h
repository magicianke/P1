#pragma once
#include <stddef.h>
#include <stdint.h>

#include "../obd/obd.h"
#include "signals.h"

namespace canbus {

constexpr size_t kMaxIds = 160;

// Последнее состояние одного CAN ID — для сниффера и поиска сигналов
struct IdEntry {
  uint32_t id;
  bool ext;
  uint8_t dlc;
  uint8_t data[8];
  uint32_t count;
  uint32_t last_ms;
  uint32_t period_ms;      // сглаженный период прихода
  uint32_t changed_ms[8];  // когда последний раз менялся каждый байт
};

struct Stats {
  bool running;
  uint32_t rx_total;
  uint32_t rx_per_sec;
  uint32_t rx_missed;       // переполнение очереди драйвера
  uint32_t bus_errors;
  uint32_t serial_dropped;  // кадры, не влезшие в Serial
  uint32_t ids_overflow;    // ID, не влезшие в таблицу
};

// Запуск TWAI на 500 кбит/с в режиме LISTEN_ONLY (в шину ничего не передаётся, даже ACK).
bool begin(bool dumpToSerial);

Stats stats();

// Копия таблицы ID, отсортированной по ID. Возвращает число записей.
size_t snapshot(IdEntry* out, size_t max);

// Копия состояния сигналов приборки (разбирается в задаче приёма).
sig::DashState dash();

// --- Запросы OBD-II (CLAUDE.md, правило 2) ---
// По умолчанию выключены: драйвер в LISTEN_ONLY. Включение переводит TWAI в NORMAL
// (появляются ACK и запросы на 0x7DF, Flow Control на 0x7E0–0x7E7, не чаще cfg::kObdMaxTxPerSec).
// Переключение режима делает задача приёма (ядро 0) в течение ~0,1 с.
// При bus-off / error passive — сразу назад в LISTEN_ONLY; повтор не раньше cfg::kObdRetryMs,
// после cfg::kObdMaxFallbacks откатов — только чтение до выключения/включения запросов.
void setObdRequests(bool on);

struct ObdStatus {
  bool requested;   // включено пользователем
  bool active;      // драйвер сейчас в NORMAL и опрашивает
  bool busError;    // был откат из-за ошибок шины (ждёт повтора или заблокирован)
  bool lockout;     // откатов слишком много — до выключения/включения только чтение
  uint32_t tx;      // отправлено кадров с начала активного режима
  uint32_t lastRxMs;  // последний ответ ECU (0x7E8..0x7EF), 0 — не было
};
ObdStatus obdStatus();

// Копия данных OBD (ответы ECU, коды ошибок)
void obdSnapshot(obd::Data& out);

}  // namespace canbus
