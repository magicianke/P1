#pragma once
#include <stdint.h>

#include "buttons.h"

// Пульт в монетнице: приём событий джойстика по ESP-NOW (протокол — p1_proto.h, docs/console.md).
// Пакеты принимает колбэк ESP-NOW в задаче Wi-Fi и кладёт в очередь FreeRTOS;
// разбор, автоповтор и выдача событий — в remote::poll(), который зовёт input::poll().
// P1 только слушает: в эфир ничего не передаётся.
namespace remote {

struct Stats {
  bool running;        // ESP-NOW поднят
  bool active;         // пульт сейчас в режиме «P1» (последний пакет MODE)
  uint32_t rx;         // принятые пакеты от пульта
  uint32_t lost;       // пропуски по seq
  uint32_t dup;        // повторы (тот же seq)
  uint32_t rejected;   // чужой MAC или неверный формат
  uint32_t overflow;   // не влезли в очередь
  uint32_t last_ms;    // millis() последнего принятого пакета, 0 — не было
};

// false — Wi-Fi/ESP-NOW не поднялся (экран работает дальше с локальными кнопками).
bool begin();

// Следующее событие от пульта или Event::None. Неблокирующий.
input::Event poll(uint32_t now);

Stats stats();

}  // namespace remote
