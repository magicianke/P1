// Ввод пульта: кнопки/направления с антидребезгом и энкодер.
// Опрос кнопок — в отдельной задаче FreeRTOS, энкодер — по прерываниям.
// Наружу отдаются события через очередь.
#pragma once
#include <stdint.h>

namespace input {

// Порядок совпадает с таблицей пинов в input.cpp.
enum Key : uint8_t { kUp, kRight, kDown, kLeft, kPush, kBtn1, kBtn2, kKeyCount };

enum class EvType : uint8_t { Press, Release, Encoder };

struct Event {
    EvType type;
    Key key;          // для Press/Release
    int8_t delta;     // для Encoder: +1 / −1 (щелчок)
    uint32_t ms;      // millis() момента события
};

void begin();
// Неблокирующее получение события; false — очередь пуста.
bool poll(Event& ev);

// Текущее (отфильтрованное) состояние: бит i = клавиша i нажата.
uint8_t pressedMask();
// Счётчик щелчков энкодера и сырых переходов квадратуры (для подстройки).
int32_t encDetents();
int32_t encRaw();

const char* keyName(Key k);     // латиницей, для Serial
const char* keyNameRu(Key k);   // для OLED

}  // namespace input
