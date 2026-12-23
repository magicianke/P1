// Лог по Wi-Fi: P1 держит свою точку доступа (cfg::kOtaSsid) и отдаёт по TCP (cfg::kWifiLogPort)
// тот же текст, что пишет в USB: кадры CAN в формате candump -L и служебные строки «# ...».
// Ноутбук подключается к точке и пишет поток в файл: tools/wifi_log.ps1.
//
// Лог — только приём с шины: в CAN модуль ничего не передаёт. Буфер — кольцо в PSRAM; пока клиента нет,
// старые строки вытесняются (при подключении клиент получает последние ~20 с),
// при подключённом клиенте лишнее отбрасывается и считается в dropped.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace wifilog {

struct Stats {
  bool running;        // точка доступа и TCP-сервер подняты
  bool client;         // ноутбук подключён к TCP
  uint8_t stations;    // устройств в точке доступа
  uint32_t sent;       // байт отправлено текущему клиенту
  uint32_t dropped;    // строк отброшено (буфер полон при клиенте)
  uint32_t buffered;   // байт ждут отправки
  uint32_t sessions;   // сколько раз подключался клиент
};

// Поднять точку доступа и сервер. Звать после input::begin() (ESP-NOW ставит режим STA).
bool begin();
// Записать готовые строки (с '\n'). Безопасно из любой задачи; без begin() — ничего не делает.
void write(const char* s, size_t n);
Stats stats();
// Строки, присланные клиентом (без '\n'), — в handler из задачи Wi-Fi-лога (ядро 1).
// Сейчас это только «time <секунды>» от tools/wifi_log.ps1.
void onLine(void (*handler)(const char* line));

}  // namespace wifilog
