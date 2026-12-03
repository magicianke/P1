#include "p1_link.h"

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <freertos/queue.h>
#include <string.h>

#include "board_config.h"

namespace p1_link {
namespace {

bool s_ready = false;
uint16_t s_seq = 0;
volatile uint32_t s_fails = 0;
volatile uint32_t s_rx = 0;
QueueHandle_t s_cmdQueue = nullptr;
uint16_t s_lastRxSeq = 0;
bool s_haveRxSeq = false;

void onSent(const esp_now_send_info_t*, esp_now_send_status_t status) {
    if (status != ESP_NOW_SEND_SUCCESS) s_fails = s_fails + 1;
}

// Приём (задача Wi-Fi): только COMMAND от P1, копия в очередь. Остальное — не наше.
void onRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
    if (!p1proto::valid(data, len) || data[3] != p1proto::kTypeCommand) return;
    static const uint8_t kAny[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    if (memcmp(cfg::kP1Mac, kAny, 6) != 0 && memcmp(info->src_addr, cfg::kP1Mac, 6) != 0) return;
    p1proto::Packet p;
    memcpy(&p, data, sizeof p);
    xQueueSend(s_cmdQueue, &p, 0);
}

bool send(uint8_t type, uint8_t a, int8_t b) {
    if (!s_ready) return false;
    p1proto::Packet p{p1proto::kMagic0, p1proto::kMagic1, p1proto::kVersion, type, ++s_seq, a, b};
    return esp_now_send(cfg::kP1Mac, reinterpret_cast<const uint8_t*>(&p), sizeof p) == ESP_OK;
}

}  // namespace

bool begin() {
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    if (esp_wifi_set_channel(cfg::kEspNowChannel, WIFI_SECOND_CHAN_NONE) != ESP_OK) return false;
    if (esp_now_init() != ESP_OK) return false;
    esp_now_register_send_cb(onSent);
    s_cmdQueue = xQueueCreate(16, sizeof(p1proto::Packet));
    if (!s_cmdQueue || esp_now_register_recv_cb(onRecv) != ESP_OK) return false;

    esp_now_peer_info_t peer{};
    memcpy(peer.peer_addr, cfg::kP1Mac, 6);
    peer.channel = cfg::kEspNowChannel;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;
    if (esp_now_add_peer(&peer) != ESP_OK) return false;

    s_ready = true;
    return true;
}

bool ready() { return s_ready; }

bool sendKey(p1proto::Key key, p1proto::KeyState state) {
    return send(p1proto::kTypeKey, key, state);
}

bool sendEncoder(int8_t delta, bool pushHeld) {
    return send(p1proto::kTypeEncoder, pushHeld ? p1proto::kEncFlagPushHeld : 0, delta);
}

bool sendMode(bool p1Active) { return send(p1proto::kTypeMode, p1Active ? 1 : 0, 0); }

bool pollCommand(p1proto::Command& cmd, int8_t& steps) {
    p1proto::Packet p;
    while (s_cmdQueue && xQueueReceive(s_cmdQueue, &p, 0) == pdTRUE) {
        // Повтор того же пакета (ACK потерялся, Wi-Fi переслал) — пропускаем
        if (s_haveRxSeq && p.seq == s_lastRxSeq) continue;
        s_haveRxSeq = true;
        s_lastRxSeq = p.seq;
        s_rx = s_rx + 1;
        cmd = static_cast<p1proto::Command>(p.a);
        steps = p.b;
        return true;
    }
    return false;
}

uint32_t rxCount() { return s_rx; }

uint16_t lastSeq() { return s_seq; }
uint32_t failCount() { return s_fails; }

}  // namespace p1_link
