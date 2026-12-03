#include "remote.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <freertos/queue.h>
#include <string.h>

#include "../board_config.h"
#include "p1_proto.h"

namespace remote {
namespace {

using input::Event;

QueueHandle_t s_queue;
bool s_running;
bool s_anySender;  // cfg::kRemoteMac = FF:FF:FF:FF:FF:FF

// Счётчики пишутся из задачи Wi-Fi (колбэк), читаются из UI — 32-битные, без мьютекса.
volatile uint32_t s_rejected;
volatile uint32_t s_overflow;

// Дальше — только задача UI (remote::poll).
uint32_t s_rx, s_lost, s_dup, s_lastMs;
bool s_haveSeq;
uint16_t s_lastSeq;
bool s_active;

// Удерживаемое направление для автоповтора
Event s_held = Event::None;
uint32_t s_heldSince, s_nextRepeat;

// Готовые к выдаче события: пакет энкодера ±N даёт N событий
constexpr int kFifoSize = 16;
Event s_fifo[kFifoSize];
int s_head, s_count;

void push(Event ev) {
  if (s_count >= kFifoSize) return;  // крутят быстрее, чем листается экран — лишнее отбрасываем
  s_fifo[(s_head + s_count) % kFifoSize] = ev;
  s_count++;
}

Event pop() {
  if (s_count == 0) return Event::None;
  Event ev = s_fifo[s_head];
  s_head = (s_head + 1) % kFifoSize;
  s_count--;
  return ev;
}

// Колбэк ESP-NOW: задача Wi-Fi, только проверка и копирование в очередь.
void onRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (!p1proto::valid(data, len) ||
      (!s_anySender && memcmp(info->src_addr, cfg::kRemoteMac, 6) != 0)) {
    s_rejected = s_rejected + 1;
    return;
  }
  p1proto::Packet p;
  memcpy(&p, data, sizeof p);
  if (xQueueSend(s_queue, &p, 0) != pdTRUE) s_overflow = s_overflow + 1;
}

// Отправка команд пульту
uint16_t s_txSeq;
volatile bool s_lastTxOk = true;

void onSent(const esp_now_send_info_t*, esp_now_send_status_t status) {
  s_lastTxOk = status == ESP_NOW_SEND_SUCCESS;
}

Event keyEvent(uint8_t key) {
  switch (key) {
    case p1proto::kUp: return Event::Up;
    case p1proto::kDown: return Event::Down;
    case p1proto::kLeft: return Event::Left;
    case p1proto::kRight: return Event::Right;
    case p1proto::kEnter: return Event::Enter;
    case p1proto::kBack: return Event::Back;
    case p1proto::kHome: return Event::Boot;  // «Домой» = следующий экран, как кнопка BOOT
    default: return Event::None;
  }
}

void handle(const p1proto::Packet& p, uint32_t now) {
  // Повторы и потери по seq. После перезагрузки пульта seq начинается заново (большой скачок назад).
  if (s_haveSeq) {
    uint16_t diff = static_cast<uint16_t>(p.seq - s_lastSeq);
    if (diff == 0) {
      s_dup++;
      return;
    }
    if (diff < 0x8000) s_lost += diff - 1u;
  }
  s_haveSeq = true;
  s_lastSeq = p.seq;
  s_rx++;
  s_lastMs = now;

  switch (p.type) {
    case p1proto::kTypeKey: {
      Event ev = keyEvent(p.a);
      if (ev == Event::None) return;
      if (p.b == p1proto::kPress) {
        push(ev);
        s_held = ev;
        s_heldSince = now;
        s_nextRepeat = now + cfg::kRemoteRepeatDelayMs;
      } else if (p.b == p1proto::kRelease) {
        if (s_held == ev) s_held = Event::None;
      } else if (p.b == p1proto::kClick) {
        push(ev);
      }
      break;
    }
    case p1proto::kTypeEncoder: {
      int n = p.b;
      Event ev = n > 0 ? Event::EncCw : Event::EncCcw;
      for (int i = n > 0 ? n : -n; i > 0; i--) push(ev);
      break;
    }
    case p1proto::kTypeMode:
      s_active = p.a != 0;
      if (!s_active) s_held = Event::None;
      break;
    default:
      break;
  }
}

}  // namespace

bool begin() {
  s_anySender = true;
  for (uint8_t b : cfg::kRemoteMac) s_anySender = s_anySender && b == 0xFF;
  s_queue = xQueueCreate(32, sizeof(p1proto::Packet));
  if (!s_queue) return false;

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  if (esp_wifi_set_channel(cfg::kRemoteChannel, WIFI_SECOND_CHAN_NONE) != ESP_OK) return false;
  if (esp_now_init() != ESP_OK) return false;
  if (esp_now_register_recv_cb(onRecv) != ESP_OK) return false;
  esp_now_register_send_cb(onSent);

  // Пульт — адресат команд для Teyes
  esp_now_peer_info_t peer{};
  memcpy(peer.peer_addr, cfg::kRemoteMac, 6);
  peer.channel = cfg::kRemoteChannel;
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  if (esp_now_add_peer(&peer) != ESP_OK) return false;

  s_running = true;
  return true;
}

bool sendCommand(uint8_t cmd, int8_t steps) {
  if (!s_running) return false;
  p1proto::Packet p{p1proto::kMagic0, p1proto::kMagic1, p1proto::kVersion,
                    p1proto::kTypeCommand, ++s_txSeq, cmd, steps};
  return esp_now_send(cfg::kRemoteMac, reinterpret_cast<const uint8_t*>(&p), sizeof p) == ESP_OK;
}

bool lastTxOk() { return s_lastTxOk; }

Event poll(uint32_t now) {
  p1proto::Packet p;
  while (s_queue && xQueueReceive(s_queue, &p, 0) == pdTRUE) handle(p, now);

  if (s_held != Event::None) {
    if (now - s_heldSince >= cfg::kRemoteHoldMaxMs) {
      s_held = Event::None;  // «отпущено» потерялось — не листаем бесконечно
    } else if (static_cast<int32_t>(now - s_nextRepeat) >= 0) {
      s_nextRepeat = now + cfg::kRemoteRepeatPeriodMs;
      push(s_held);
    }
  }
  return pop();
}

Stats stats() {
  return {s_running, s_active, s_rx, s_lost, s_dup, s_rejected, s_overflow, s_lastMs};
}

}  // namespace remote
