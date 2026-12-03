// КОПИЯ console/src/p1_proto.h — менять только синхронно с оригиналом (пульт в монетнице).
// Протокол «пульт ⇄ экран P1» по ESP-NOW (пульт → P1: KEY/ENCODER/MODE, P1 → пульт: COMMAND). Чистый заголовок без зависимостей от железа:
// при добавлении приёма в прошивку P1 его можно скопировать как есть. Описание — docs/console.md.
#pragma once
#include <stdint.h>

namespace p1proto {

constexpr uint8_t kMagic0 = 'P';
constexpr uint8_t kMagic1 = '2';
constexpr uint8_t kVersion = 1;

enum Type : uint8_t {
    kTypeKey = 1,      // кнопка/направление: a = Key, b = KeyState
    kTypeEncoder = 2,  // энкодер: a = флаги, b = щелчки (+ по часовой), накопленные с прошлого пакета
    kTypeMode = 3,     // смена режима пульта: a = 1 — пульт управляет P1, 0 — ушёл на Teyes; b = 0
    kTypeCommand = 4,  // P1 → пульт: a = Command, b = шаги int8 (+ больше, − меньше)
};

enum Key : uint8_t {
    kUp = 1,
    kDown = 2,
    kLeft = 3,
    kRight = 4,
    kEnter = 5,
    kBack = 6,
    kHome = 7,
};

enum KeyState : int8_t {
    kRelease = 0,  // отпущено (только для направлений)
    kPress = 1,    // нажато и держится (только для направлений; автоповтор — дело P1)
    kClick = 2,    // одиночное нажатие (Enter, Back, Home: отправляется при отпускании)
};

// Команды P1 → пульт: пульт исполняет их по USB HID на магнитоле Teyes.
enum Command : uint8_t {
    kCmdTeyesBrightness = 1,  // яркость экрана магнитолы
    kCmdTeyesVolume = 2,      // громкость магнитолы
    kCmdTeyesTrack = 3,       // трек: + следующий, − предыдущий
    kCmdTeyesMute = 4,        // вкл/выкл звук (шаги не важны, одно нажатие)
    kCmdConsoleOta = 5,       // пульту: включить режим обновления прошивки по Wi-Fi (шаги не важны)
};

constexpr uint8_t kEncFlagPushHeld = 0x01;  // энкодер крутят при зажатом нажатии джойстика

// 8 байт, little-endian. seq растёт на 1 с каждым пакетом (общий счётчик) — по нему P1
// отбрасывает повторы и видит потери.
struct __attribute__((packed)) Packet {
    uint8_t magic0;    // 'P'
    uint8_t magic1;    // '2'
    uint8_t version;   // kVersion
    uint8_t type;      // Type
    uint16_t seq;
    uint8_t a;
    int8_t b;
};
static_assert(sizeof(Packet) == 8, "размер пакета зафиксирован протоколом");

inline bool valid(const uint8_t* data, int len) {
    return len == static_cast<int>(sizeof(Packet)) && data[0] == kMagic0 && data[1] == kMagic1 &&
           data[2] == kVersion;
}

}  // namespace p1proto
