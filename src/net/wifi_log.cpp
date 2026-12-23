#include "wifi_log.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <freertos/semphr.h>
#include <string.h>

#include "../board_config.h"

namespace wifilog {
namespace {

SemaphoreHandle_t s_lock;
char* s_buf;
size_t s_cap;
size_t s_head;  // куда пишем
size_t s_tail;  // откуда читаем
size_t s_used;
bool s_reading;  // клиент подключён: не вытеснять, а отбрасывать новое
Stats s_stats;
WiFiServer* s_server;
void (*s_onLine)(const char*);  // строки от клиента (команды «time ...»)
char s_in[64];
size_t s_inLen;

// Принять строки от клиента: команды из tools/wifi_log.ps1
void readCommands(WiFiClient& client) {
  while (client.available() > 0) {
    int c = client.read();
    if (c < 0) break;
    if (c == '\n' || c == '\r') {
      s_in[s_inLen] = 0;
      if (s_inLen && s_onLine) s_onLine(s_in);
      s_inLen = 0;
    } else if (s_inLen < sizeof(s_in) - 1) {
      s_in[s_inLen++] = (char)c;
    }
  }
}

// Вытеснить старое до конца строки, чтобы клиент не получил обрывок
void dropOldest(size_t need) {
  while (s_used > 0) {
    char c = s_buf[s_tail];
    s_tail = (s_tail + 1) % s_cap;
    s_used--;
    if (c == '\n' && s_cap - s_used >= need) break;
  }
}

// Скопировать до max байт из начала кольца (без удаления)
size_t peek(char* out, size_t max) {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  size_t n = s_used < max ? s_used : max;
  size_t first = s_cap - s_tail < n ? s_cap - s_tail : n;
  memcpy(out, s_buf + s_tail, first);
  memcpy(out + first, s_buf, n - first);
  xSemaphoreGive(s_lock);
  return n;
}

void consume(size_t n) {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  if (n > s_used) n = s_used;
  s_tail = (s_tail + n) % s_cap;
  s_used -= n;
  xSemaphoreGive(s_lock);
}

void setReading(bool r) {
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_reading = r;
  s_stats.client = r;
  xSemaphoreGive(s_lock);
}

// Задача отправки: один клиент, при обрыве ждём следующего
void txTask(void*) {
  static char chunk[4096];
  WiFiClient client;
  for (;;) {
    if (!client || !client.connected()) {
      if (s_stats.client) {
        client.stop();
        setReading(false);
        Serial.println("# P1 wifilog: клиент отключился");
      }
      WiFiClient c = s_server->accept();
      if (!c) {
        vTaskDelay(pdMS_TO_TICKS(100));
        continue;
      }
      client = c;
      client.setNoDelay(true);
      xSemaphoreTake(s_lock, portMAX_DELAY);
      s_stats.sent = 0;
      s_stats.sessions++;
      xSemaphoreGive(s_lock);
      setReading(true);
      char hello[96];
      int n = snprintf(hello, sizeof(hello), "# P1 wifilog session %lu, uptime %lus, buffered %u\n",
                       (unsigned long)s_stats.sessions, (unsigned long)(millis() / 1000), (unsigned)s_used);
      client.write((const uint8_t*)hello, n);
      Serial.print(hello);
    }
    readCommands(client);
    size_t n = peek(chunk, sizeof(chunk));
    if (n == 0) {
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    size_t w = client.write((const uint8_t*)chunk, n);
    if (w > 0) {
      consume(w);
      xSemaphoreTake(s_lock, portMAX_DELAY);
      s_stats.sent += w;
      xSemaphoreGive(s_lock);
    } else {
      vTaskDelay(pdMS_TO_TICKS(20));
    }
  }
}

}  // namespace

bool begin() {
  if (s_server) return true;
  s_lock = xSemaphoreCreateMutex();
  s_cap = cfg::kWifiLogBufBytes;
  s_buf = (char*)heap_caps_malloc(s_cap, MALLOC_CAP_SPIRAM);
  if (!s_buf) return false;
  // AP + STA: STA остаётся для ESP-NOW (пульт), точка — на том же канале
  WiFi.mode(WIFI_AP_STA);
  if (!WiFi.softAP(cfg::kOtaSsid, cfg::kOtaPassword, cfg::kRemoteChannel)) return false;
  s_server = new WiFiServer(cfg::kWifiLogPort);
  s_server->begin();
  s_server->setNoDelay(true);
  s_stats.running = true;
  // Ядро 1, низкий приоритет: приём CAN (ядро 0) важнее
  xTaskCreatePinnedToCore(txTask, "wifilog", 6144, nullptr, 1, nullptr, 1);
  return true;
}

void write(const char* s, size_t n) {
  if (!s_buf || n == 0 || n >= s_cap) return;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  if (s_cap - s_used < n) {
    if (s_reading) {
      s_stats.dropped++;
      xSemaphoreGive(s_lock);
      return;
    }
    dropOldest(n);
  }
  size_t first = s_cap - s_head < n ? s_cap - s_head : n;
  memcpy(s_buf + s_head, s, first);
  memcpy(s_buf, s + first, n - first);
  s_head = (s_head + n) % s_cap;
  s_used += n;
  xSemaphoreGive(s_lock);
}

void onLine(void (*handler)(const char* line)) { s_onLine = handler; }

Stats stats() {
  if (!s_lock) return Stats{};
  xSemaphoreTake(s_lock, portMAX_DELAY);
  Stats s = s_stats;
  s.buffered = s_used;
  xSemaphoreGive(s_lock);
  s.stations = s.running ? WiFi.softAPgetStationNum() : 0;
  return s;
}

}  // namespace wifilog
