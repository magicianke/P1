#pragma once
#include <stdint.h>

// Плата P1 ревизии 1.0. Источник истины — docs/hardware.md (и схема в docs/hardware/).
// Сначала меняется hardware.md, потом этот файл.
//
// Модуль: клон ESP32-S3-DevKitC-1 N16R8 (16 МБ flash, 8 МБ OPI PSRAM), распиновка как у DevKitC-1.
// На GPIO48 у клона RGB-светодиод (плата GPIO48 не использует).
// НЕ использовать:
//   GPIO0, 3, 46     — strapping-пины (GPIO0 — только чтение кнопки BOOT после старта)
//   GPIO19, 20       — нативный USB (D-/D+)
//   GPIO26–32        — SPI flash
//   GPIO33–37        — OPI PSRAM
//   GPIO43, 44       — UART0 (мост USB-UART)

namespace pins {

// Дисплей 3.5" IPS, 8 выводов (ILI9488 или ST7796, см. cfg::kTftController), гнездо H5. SCK не на IOMUX-пине — сигнал идёт через GPIO matrix.
constexpr int kTftSclk = 10;  // H5 pin 7
constexpr int kTftMosi = 11;  // H5 pin 6 (SDI)
constexpr int kTftMiso = -1;  // SDO (GPIO46, strapping) не используется: контакт не пропаян
constexpr int kTftCs   = 14;  // H5 pin 3
constexpr int kTftDc   = 12;  // H5 pin 5
constexpr int kTftRst  = 13;  // H5 pin 4
constexpr int kTftBl   = 9;   // H5 pin 8, подсветка (ШИМ)

// CAN: SN65HVD230 U3 (D — TX, R — RX)
constexpr int kCanTx = 41;  // U3 pin 1
constexpr int kCanRx = 21;  // U3 pin 4

// Органы управления, гребёнка H1: джойстик ALPS RKJXT1F42001 + потенциометр WH148
constexpr int kJoyUp    = 5;   // H1 pin 1
constexpr int kJoyDown  = 6;   // H1 pin 2
constexpr int kJoyLeft  = 7;   // H1 pin 3
constexpr int kJoyRight = 15;  // H1 pin 4
constexpr int kJoyEnter = 16;  // H1 pin 5
constexpr int kEncA     = 17;  // H1 pin 6
constexpr int kEncB     = 8;   // H1 pin 7
constexpr int kPotBright = 4;  // H1 pin 8, ADC1_CH3 (работает вместе с Wi-Fi)

// Кнопка BOOT на DevKit (замыкает на GND, внешняя подтяжка на плате)
constexpr int kBootButton = 0;

// LED_DATA_3.3V на GPIO45 (H3 pin 3). GPIO45 — strapping-пин (VDD_SPI), но у нашего
// модуля напряжение flash задано eFuse и GPIO45 при загрузке игнорируется
// (проверено 2026-10-13, docs/first_run.md). Ограничение rev 1.0 — только H3 без
// преобразователя уровня (см. «Известные проблемы» в docs/hardware.md).
// Пин в прошивке пока не используется; тест ленты — tests/led_strip/.

}  // namespace pins

namespace cfg {

// --- Дисплей: переключатели для подбора на железе (тестовый экран при старте) ---
enum class TftController { ILI9488, ST7796 };
// Подтверждено 2026-10-20 на тестовом экране: ILI9488, inv:1 bgr:1 rot:1, 20 МГц.
// Белый экран или мусор при правильной подсветке — попробовать другой контроллер.
constexpr TftController kTftController = TftController::ILI9488;
// IPS-матрицам обычно нужна инверсия.
// Если на экране негатив (чёрная полоса белая, красная голубая) — поменять.
constexpr bool kTftInvert = true;
// Порядок цветов (бит MADCTL): true — BGR (норма для ILI9488 и ST7796), false — RGB.
// Если красная и синяя полосы поменялись местами — поменять.
constexpr bool kTftBgr = true;
// Поворот: 0/2 — портрет 320x480, 1/3 — альбом 480x320 (1 и 3 отличаются на 180°).
constexpr uint8_t kTftRotation = 1;
// SCK через GPIO matrix, шлейф 30 см: 20 МГц стабильно.
// Повышать (27 МГц и выше) только с проверкой на тестовом экране, при артефактах — 10 МГц.
constexpr uint32_t kTftSpiHz = 20000000;
// Тестовый экран при старте (полосы, рамка, название контроллера), мс. 0 — не показывать.
constexpr uint32_t kTftTestMs = 1000;
// Диагностика подсветки: вместо обычной прошивки GPIO9 (BL) мигает 1 с / 1 с
// через digitalWrite, без LovyanGFX и CAN. Состояние пишется в Serial.
constexpr bool kTftBlDiag = false;

// H1 запаян и джойстик подключён. Пока false — листание кнопкой BOOT.
constexpr bool kControlsConnected = false;
// Активный уровень кнопок джойстика не подтверждён: true — замыкание на GND
// (INPUT_PULLUP), false — на +3.3 В (INPUT_PULLDOWN). Проверить на железе.
constexpr bool kJoyActiveLow = true;

// --- Пульт в монетнице (console/, docs/console.md): события джойстика по ESP-NOW ---
// Включает Wi-Fi STA (без подключения к сети) ради ESP-NOW. В эфир P1 шлёт только команды
// для Teyes и пульта с экрана «Настройки» (пульт исполняет их по USB HID), и только по действию пользователя.
constexpr bool kRemoteEnabled = true;
// Канал Wi-Fi: должен совпадать с cfg::kEspNowChannel в console/src/board_config.h.
constexpr uint8_t kRemoteChannel = 1;
// MAC пульта: пакеты с других адресов отбрасываются. Все FF — принимать от любого.
// c4:9e:7e:07:2a:54 — пульт, проверено esptool 2026-12-02 (docs/console.md).
constexpr uint8_t kRemoteMac[6] = {0xC4, 0x9E, 0x7E, 0x07, 0x2A, 0x54};
// Автоповтор направления, пока его держат на пульте: задержка и период, мс.
constexpr uint32_t kRemoteRepeatDelayMs = 400;
constexpr uint32_t kRemoteRepeatPeriodMs = 150;
// Если «отпущено» потерялось в эфире — автоповтор прекращается через столько мс удержания.
constexpr uint32_t kRemoteHoldMaxMs = 5000;
// Сколько показывать значок последнего события ввода в углу экрана (ui/input_badge), мс.
constexpr uint32_t kBadgeShowMs = 1000;
// Демо модельки на приборке: нажатие джойстика по кругу — открыта водительская дверь,
// пассажирская, пятая дверь, выкл. Для проверки вида без машины; в машине можно выключить.
constexpr bool kCarDemo = true;

// --- Яркость подсветки P1 (экран «Настройки», плитка «ЯРКОСТЬ P1»), % ---
// Минимум не 0: экран не должен погаснуть совсем, иначе его не найти ночью.
constexpr uint8_t kBrightMinPct = 5;
constexpr uint8_t kBrightStepPct = 5;      // за щелчок энкодера
constexpr uint8_t kBrightDefaultPct = 100;
// Сохранение в NVS через столько мс после последнего изменения (бережём flash).
constexpr uint32_t kBrightSaveMs = 2000;

// --- Обновление прошивки по Wi-Fi (src/net/ota_update, плитка «ОБНОВЛЕНИЕ» в настройках) ---
// Точка доступа P1 на время обновления; ноутбук подключается к ней, затем .\build.ps1 ota.
constexpr const char* kOtaSsid = "P1-update";
constexpr const char* kOtaPassword = "subaru-gh-ota";  // WPA2, не короче 8 символов
constexpr uint32_t kOtaTimeoutMs = 10 * 60 * 1000;     // выключить, если загрузка не началась

// --- Лог по Wi-Fi (src/net/wifi_log, tools/wifi_log.ps1) ---
// Точка доступа kOtaSsid поднимается при старте и не гаснет; по TCP на kWifiLogPort идёт
// тот же поток, что в Serial (candump -L + строки «# ...»). Только приём с шины.
constexpr bool kWifiLog = true;
constexpr uint16_t kWifiLogPort = 3333;
constexpr uint32_t kWifiLogBufBytes = 512 * 1024;  // кольцо в PSRAM, ~20 с потока
// Период строки «# P1 state ...» (расшифрованные сигналы) в Serial и Wi-Fi-лог
constexpr uint32_t kStateLogMs = 1000;
// Экран при старте: true — «ИНФО» (всё состояние), false — приборка
constexpr bool kStartOnInfo = true;

// --- Запросы OBD-II (src/obd, экран «Системы»; CLAUDE.md, правила 2–4) ---
// Включаются плиткой «OBD» в «Настройках» (сохраняется в NVS). Значение по умолчанию —
// выключено: прошивка только слушает шину (LISTEN_ONLY, без ACK).
// kObdAllowed = false запрещает запросы совсем (плитка показывает «запрещено»).
constexpr bool kObdAllowed = true;
constexpr bool kObdDefaultOn = false;
// Не больше стольких кадров за любую секунду (запросы + Flow Control), только 0x7DF / 0x7E0–0x7E7
constexpr uint8_t kObdMaxTxPerSec = 8;
// После отката в LISTEN_ONLY из-за ошибок шины — повтор не раньше чем через, мс
constexpr uint32_t kObdRetryMs = 60000;
// После стольких откатов — только чтение, пока запросы не выключат и не включат снова
constexpr uint8_t kObdMaxFallbacks = 3;

// --- Защита матрицы от остаточного изображения (ui/screen_guard) ---
// Заставка: нет кадров CAN и нажатий столько мс — экран чёрный, подсветка выключена. 0 — не включать.
constexpr uint32_t kSaverAfterMs = 2 * 60 * 1000;
// Команда «wipe [минуты]»: смена полноэкранного цвета, мс, и длительность по умолчанию, мин.
constexpr uint32_t kWipeStepMs = 1500;
constexpr uint32_t kWipeDefaultMin = 5;

// --- Уведомление о новой ошибке (ui/notify) ---
constexpr uint32_t kNotifyShowMs = 10000;  // некритичные закрываются сами

// Дамп всех кадров CAN в Serial в формате candump -L (читается SavvyCAN / can-utils)
constexpr bool kSerialDump = true;
// Период строки "# P1 alive ..." в Serial (комментарий, не кадр candump)
constexpr uint32_t kAliveMs = 5000;

}  // namespace cfg
