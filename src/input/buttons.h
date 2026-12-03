#pragma once
#include <stdint.h>

// Кнопки управления: джойстик на H1 (если запаян), BOOT на DevKit и пульт в монетнице по ESP-NOW.
// Опрос неблокирующий, вызывать из loop() не реже ~50 раз в секунду.
namespace input {

// Boot — следующий экран (BOOT или «Домой» на пульте), Back — назад (кнопка 1 пульта).
// EncCw / EncCcw — щелчок энкодера по / против часовой (одно событие на щелчок).
enum class Event : uint8_t { None, Up, Down, Left, Right, Enter, Back, Boot, EncCw, EncCcw };

void begin();

// Следующее событие нажатия (по фронту, с антидребезгом) или Event::None.
Event poll();

}  // namespace input
