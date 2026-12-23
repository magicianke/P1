// Одинаковый файл в P1 (src/net/) и в пульте (console/src/) — менять синхронно.
#include "ota_update.h"

#include <Arduino.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>

namespace ota {
namespace {

WebServer* s_server = nullptr;
Config s_cfg{};
State s_state = State::Off;
uint32_t s_bytes = 0;
uint32_t s_startMs = 0;
uint32_t s_doneMs = 0;
bool s_reject = false;
char s_error[48] = "";

void setError(const char* e) {
  snprintf(s_error, sizeof(s_error), "%s", e);
  s_state = State::Error;
}

void handleRoot() {
  char page[640];
  snprintf(page, sizeof(page),
           "<!DOCTYPE html><html><head><meta charset='utf-8'>"
           "<meta name='viewport' content='width=device-width'><title>%s</title></head><body>"
           "<h3>Обновление прошивки: %s</h3>"
           "<form method='POST' action='/update?dev=%s' enctype='multipart/form-data'>"
           "<input type='file' name='firmware' accept='.bin'> <input type='submit' value='Загрузить'>"
           "</form><p>Файл: build\\*.ino.bin этой платы. После загрузки плата перезагрузится.</p>"
           "</body></html>",
           s_cfg.ssid, s_cfg.devId, s_cfg.devId);
  s_server->send(200, "text/html; charset=utf-8", page);
}

// Тело POST /update по кускам: проверка адресата, запись во второй слот
void handleUpload() {
  HTTPUpload& up = s_server->upload();
  switch (up.status) {
    case UPLOAD_FILE_START:
      s_reject = s_server->arg("dev") != s_cfg.devId;
      s_bytes = 0;
      s_startMs = millis();  // таймаут простоя — от последней попытки
      s_error[0] = 0;
      if (s_reject) {
        setError("прошивка не для этой платы");
        return;
      }
      if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
        setError("Update.begin");
        s_reject = true;
        return;
      }
      s_state = State::Receiving;
      break;
    case UPLOAD_FILE_WRITE:
      if (s_reject) return;
      if (Update.write(up.buf, up.currentSize) != up.currentSize) {
        Update.abort();
        setError("ошибка записи");
        s_reject = true;
        return;
      }
      s_bytes += up.currentSize;
      break;
    case UPLOAD_FILE_END:
      if (s_reject) return;
      // end(true): размер по факту; образ проверяется, слот включается только если он цел
      if (Update.end(true)) {
        s_state = State::Done;
        s_doneMs = millis();
      } else {
        setError("образ не прошёл проверку");
      }
      break;
    case UPLOAD_FILE_ABORTED:
      if (!s_reject) Update.abort();
      setError("загрузка прервана");
      break;
  }
}

void handleUploadDone() {
  if (s_state == State::Done) {
    s_server->send(200, "text/plain; charset=utf-8", "OK: прошивка записана, перезагрузка\n");
  } else {
    char msg[80];
    snprintf(msg, sizeof(msg), "ОШИБКА: %s\n", s_error[0] ? s_error : "нет данных");
    s_server->send(400, "text/plain; charset=utf-8", msg);
  }
}

}  // namespace

bool start(const Config& cfg) {
  if (s_state != State::Off) return true;
  s_cfg = cfg;
  // AP + STA: интерфейс STA и ESP-NOW на том же канале продолжают работать
  if (!cfg.sharedAp) {
    WiFi.mode(WIFI_AP_STA);
    if (!WiFi.softAP(cfg.ssid, cfg.password, cfg.channel)) return false;
  }
  if (!s_server) {
    s_server = new WebServer(80);
    s_server->on("/", HTTP_GET, handleRoot);
    s_server->on("/update", HTTP_POST, handleUploadDone, handleUpload);
  }
  s_server->begin();
  s_state = State::Waiting;
  s_startMs = millis();
  s_bytes = 0;
  s_error[0] = 0;
  return true;
}

void stop() {
  if (s_state == State::Off) return;
  if (s_server) s_server->stop();
  if (!s_cfg.sharedAp) {
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);
  }
  s_state = State::Off;
}

void loop() {
  if (s_state == State::Off) return;
  s_server->handleClient();
  const uint32_t now = millis();
  // Успех: дать ответу уйти и перезагрузиться в новую прошивку
  if (s_state == State::Done && now - s_doneMs > 1000) ESP.restart();
  // Никто не начал загрузку — выключить точку доступа
  if ((s_state == State::Waiting || s_state == State::Error) && now - s_startMs > s_cfg.idleTimeoutMs) stop();
}

State state() { return s_state; }
uint32_t receivedBytes() { return s_bytes; }
const char* lastError() { return s_error; }

}  // namespace ota
