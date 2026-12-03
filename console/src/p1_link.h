// Связь с экраном P1 по ESP-NOW: события пульта туда, команды для Teyes оттуда.
#pragma once
#include <stdint.h>

#include "p1_proto.h"

namespace p1_link {

bool begin();   // false — ESP-NOW не поднялся (пульт продолжит работать в режиме Teyes)
bool ready();

// Возвращает true, если пакет передан в стек ESP-NOW. Для broadcast подтверждения доставки нет.
bool sendKey(p1proto::Key key, p1proto::KeyState state);
bool sendEncoder(int8_t delta, bool pushHeld);
bool sendMode(bool p1Active);

// Следующая команда от P1 (пакет COMMAND), false — очередь пуста. Неблокирующий.
bool pollCommand(p1proto::Command& cmd, int8_t& steps);
uint32_t rxCount();  // принятые команды от P1

uint16_t lastSeq();
uint32_t failCount();  // ошибки отправки (по колбэку ESP-NOW)

}  // namespace p1_link
