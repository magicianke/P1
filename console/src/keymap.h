// Раскладка пульта для Teyes CC3L (USB HID): ВСЯ в этом файле, меняется только здесь.
//
// Типы действий:
//   Key(код, имя)  — клавиша клавиатуры, код = HID Usage ID (страница 0x07, Keyboard).
//   Cc(код, имя)   — consumer control (медиа), код = HID Usage ID (страница 0x0C).
//   kNone          — ничего не отправлять.
//
// Полезные коды (если Android на Teyes реагирует не так, как ждём — пробуй альтернативы,
// проверяя в режиме сниффера):
//   Keyboard: Enter 0x28, Esc 0x29, Backspace 0x2A, Tab 0x2B, Space 0x2C,
//             Right 0x4F, Left 0x50, Down 0x51, Up 0x52, Home 0x4A (в Android = «в начало строки»!).
//   Consumer: Vol+ 0xE9, Vol− 0xEA, Mute 0xE2, Next 0xB5, Prev 0xB6, Play/Pause 0xCD,
//             AC Home 0x223 (Android KEYCODE_HOME), AC Back 0x224 (Android KEYCODE_BACK),
//             Menu 0x40, Search 0x221.
//             Brightness+ 0x6F, Brightness− 0x70.
#pragma once
#include <stdint.h>

#include "input.h"
#include "p1_proto.h"

namespace keymap {

enum class Kind : uint8_t { None, Key, Consumer };

struct Action {
    Kind kind;
    uint16_t code;
    const char* name;   // короткое имя для OLED (до 8 символов) и Serial
};

constexpr Action Key(uint8_t code, const char* name) { return {Kind::Key, code, name}; }
constexpr Action Cc(uint16_t code, const char* name) { return {Kind::Consumer, code, name}; }
constexpr Action kNone{Kind::None, 0, "-"};

// --- Кнопки и направления (индекс = input::Key) ---
// Направления: клавиша (Key) нажата, пока держишь (Android сам делает автоповтор);
// медиа-код (Cc) уходит одним нажатием в момент наклона, без автоповтора.
// Нажатие джойстика: отправляется при отпускании, и только если во время удержания не крутили энкодер.
// Кнопки 1/2: короткое нажатие (< kLongPressMs) отправляется при отпускании, долгое — служебное.
// Влево/вправо/нажатие — управление музыкой (медиа-клавиши: их принимает активный плеер,
// например Яндекс Музыка, даже в фоне). Стрелки и Enter для навигации по меню были:
// Key(0x50, "ВЛЕВО"), Key(0x4F, "ВПРАВО"), Key(0x28, "ENTER").
constexpr Action kKeys[input::kKeyCount] = {
    /* kUp    */ Key(0x52, "ВВЕРХ"),
    /* kRight */ Cc(0xB5, "ТРЕК>>"),
    /* kDown  */ Key(0x51, "ВНИЗ"),
    /* kLeft  */ Cc(0xB6, "<<ТРЕК"),
    /* kPush  */ Cc(0xCD, "ПАУЗА"),     // Play/Pause
    /* kBtn1  */ Cc(0x224, "НАЗАД"),    // AC Back: Android KEYCODE_BACK, в Windows — «назад» в браузере. Было Esc: Key(0x29, ...)
    /* kBtn2  */ Cc(0x223, "ДОМОЙ"),    // AC Home: клавиша Home клавиатуры в Android домой не ведёт
};

// --- Энкодер (за один щелчок) ---
constexpr Action kEncCw       = Cc(0xE9, "ГРОМК+");
constexpr Action kEncCcw      = Cc(0xEA, "ГРОМК-");
// Энкодер при зажатом нажатии джойстика.
constexpr Action kPushEncCw   = Cc(0xB5, "ТРЕК>>");
constexpr Action kPushEncCcw  = Cc(0xB6, "<<ТРЕК");

// --- Команды с экрана P1 (плитки «ЯРКОСТЬ TEYES» / «ГРОМКОСТЬ TEYES», шаг = щелчок энкодера) ---
// Brightness Increment / Decrement (consumer 0x6F / 0x70): в Android — KEYCODE_BRIGHTNESS_UP / DOWN.
// На Teyes CC3L не проверено: если не сработает — искать альтернативу в режиме сниффера.
constexpr Action kTeyesBrightUp   = Cc(0x6F, "ЯРК+");
constexpr Action kTeyesBrightDown = Cc(0x70, "ЯРК-");
constexpr Action kTeyesVolUp      = kEncCw;
constexpr Action kTeyesVolDown    = kEncCcw;
constexpr Action kTeyesTrackNext  = kPushEncCw;
constexpr Action kTeyesTrackPrev  = kPushEncCcw;
constexpr Action kTeyesMute       = Cc(0xE2, "ЗВУК");

// --- Режим P1 (экран на козырьке, ESP-NOW). Логика удержаний та же, что для Teyes:
// направления — нажато/отпущено, нажатие и кнопки — одиночный «клик».
// Энкодер всегда уходит как ENC ±N (с флагом «нажатие зажато»), что с ним делать — решает P1.
struct P1Action {
    uint8_t key;        // p1proto::Key
    const char* name;
};
constexpr P1Action kP1Keys[input::kKeyCount] = {
    /* kUp    */ {p1proto::kUp, "ВВЕРХ"},
    /* kRight */ {p1proto::kRight, "ВПРАВО"},
    /* kDown  */ {p1proto::kDown, "ВНИЗ"},
    /* kLeft  */ {p1proto::kLeft, "ВЛЕВО"},
    /* kPush  */ {p1proto::kEnter, "ENTER"},
    /* kBtn1  */ {p1proto::kBack, "НАЗАД"},
    /* kBtn2  */ {p1proto::kHome, "ДОМОЙ"},
};

// Порог долгого нажатия кнопок 1/2.
constexpr uint32_t kLongPressMs = 1000;

}  // namespace keymap
