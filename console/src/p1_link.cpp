#include "p1_link.h"

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

#include "board_config.h"

namespace p1_link {
namespace {

bool s_ready = false;
uint16_t s_seq = 0;
volatile uint32_t s_fails = 0;

void onSent(const esp_now_send_info_t*, esp_now_send_status_t status) {
    if (status != ESP_NOW_SEND_SUCCESS) s_fails = s_fails + 1;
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

uint16_t lastSeq() { return s_seq; }
uint32_t failCount() { return s_fails; }

}  // namespace p1_link
