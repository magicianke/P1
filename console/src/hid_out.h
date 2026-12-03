// Отправка действий раскладки в USB HID (нативный USB, порт «USB» платы).
#pragma once
#include "keymap.h"

namespace hid_out {

void begin();
bool connected();                       // хост (магнитола) опознал устройство

// Каждая функция возвращает true, если отчёт ушёл (USB подключён и действие не kNone).
bool press(const keymap::Action& a);    // нажать и держать
bool release(const keymap::Action& a);  // отпустить
bool tap(const keymap::Action& a);      // нажать и сразу отпустить
void releaseAll();

}  // namespace hid_out
