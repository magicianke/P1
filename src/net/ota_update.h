// Обновление прошивки по Wi-Fi: плата поднимает свою точку доступа и принимает .bin по HTTP.
// Одинаковый файл в P1 (src/net/) и в пульте (console/src/) — менять синхронно.
//
// Безопасность и надёжность:
//   - режим включается только явным действием пользователя (плитка на P1, кнопки / команда на пульте);
//   - точка доступа с паролем WPA2, через idleTimeoutMs без загрузки режим выключается сам;
//   - прошивка пишется во второй слот OTA и включается только после проверки образа (Update.end);
//     при обрыве плата остаётся на старой прошивке;
//   - образ принимается, только если в запросе dev совпадает с devId (P1 ≠ пульт).
#pragma once
#include <stdint.h>

namespace ota {

struct Config {
  const char* ssid;
  const char* password;       // не короче 8 символов (WPA2)
  uint8_t channel;            // канал Wi-Fi: тот же, что у ESP-NOW, чтобы связь пульт ⇄ P1 не рвалась
  const char* devId;          // «P1» или «P2»: build.ps1 ota шлёт ?dev=...
  uint32_t idleTimeoutMs;     // выключить, если загрузка не началась
  bool sharedAp = false;      // точку доступа с этим ssid уже держит другой модуль (P1: лог по Wi-Fi):
                              // не поднимать и не гасить её, только HTTP-сервер
};

enum class State : uint8_t { Off, Waiting, Receiving, Done, Error };

// Поднять точку доступа и HTTP-сервер (http://192.168.4.1/). false — не удалось.
bool start(const Config& cfg);
// Звать часто из loop(): обслуживает HTTP, таймаут, перезагрузку после успешной загрузки.
void loop();
void stop();

State state();
uint32_t receivedBytes();
const char* lastError();  // текст последней ошибки или ""

}  // namespace ota
