// Пульт в монетнице (Проект 2): все пины и параметры железа — только здесь.
// Плата: ESP32-S3-DevKitC-1 N16R8 (клон, два Type-C).
//   «UART» — мост USB-UART на GPIO43/44: прошивка и Serial 115200.
//   «USB»  — нативный USB OTG на GPIO19/20: HID-клавиатура для Teyes (шаг 2).
// Нельзя использовать: 0, 3, 45, 46 (strapping), 19/20 (USB), 26–37 (flash/PSRAM), 43/44 (UART0).
#pragma once
#include <stdint.h>

namespace cfg {

// --- Джойстик ALPS RKJXT1F42001: все контакты замыкаются на GND, INPUT_PULLUP, активный LOW ---
// Проверено сканером 2026-12-02 (console/tools/pinscan_s3).
// Особенность: при любом наклоне вместе с направлением замыкается и нажатие (GPIO15),
// фронты совпадают до микросекунды. Нажатие считается только при отпущенных направлениях.
constexpr int kPinUp    = 6;
constexpr int kPinRight = 5;
constexpr int kPinDown  = 9;
constexpr int kPinLeft  = 7;
constexpr int kPinPush  = 15;   // нажатие джойстика
// GPIO4 припаян к ножке RKJXT, но не срабатывает ни на одно действие
// (вероятно, второй общий вывод). В прошивке не используется.

// --- Энкодер джойстика: общий вывод на GND ---
// По факту: по часовой первым меняется GPIO17, значит A = 17, B = 16.
constexpr int kPinEncA = 17;
constexpr int kPinEncB = 16;

// --- Отдельные кнопки ---
constexpr int kPinBtn1 = 18;
constexpr int kPinBtn2 = 8;

// --- OLED SSD1306 128×64, I2C, питание 3V3 ---
constexpr int kPinOledSda = 1;
constexpr int kPinOledScl = 2;
constexpr uint32_t kOledI2cHz = 400000;
constexpr bool kOledRotate180 = false;   // если экран стоит вверх ногами

// --- Ввод ---
constexpr uint32_t kDebounceMs = 25;     // антидребезг кнопок и направлений
constexpr uint32_t kPollPeriodMs = 2;    // период опроса кнопок
// Сколько переходов квадратуры (четвертьшагов) приходится на один щелчок энкодера.
// Поддерживаются 4 (щелчок = полный цикл) и 2 (щелчок = полцикла).
// Проверено: 2 перехода на щелчок, положения покоя чередуются 11 ↔ 00.
constexpr int kEncStepsPerDetent = 2;
constexpr bool kEncInvert = false;       // поменять направление вращения

// --- ESP-NOW до экрана P1 (шаг 3) ---
// Канал должен совпадать с каналом Wi-Fi на плате P1.
constexpr uint8_t kEspNowChannel = 1;
// MAC платы P1 (esptool read-mac 2026-12-03). Unicast: подтверждение и повторы на уровне Wi-Fi.
// Команды (COMMAND) принимаются только с этого адреса. Все FF — broadcast и приём от любого.
constexpr uint8_t kP1Mac[6] = {0x94, 0xA9, 0x90, 0xD2, 0xE5, 0x5C};

// --- Serial (через порт «UART») ---
constexpr uint32_t kSerialBaud = 115200;

// --- Обновление прошивки по Wi-Fi (src/ota_update) ---
// Включается командой с экрана P1 (плитка «ОБНОВЛЕНИЕ» → ПУЛЬТ) или кнопками 1+2 при включении.
constexpr const char* kOtaSsid = "P2-update";
constexpr const char* kOtaPassword = "subaru-gh-ota";  // WPA2, не короче 8 символов
constexpr uint32_t kOtaTimeoutMs = 10 * 60 * 1000;     // выключить, если загрузка не началась

}  // namespace cfg
