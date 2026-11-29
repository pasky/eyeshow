#include "board_config.h"

#if EYE_TARGET_VIKTOR

#include "sync_espnow.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <string.h>

static constexpr uint32_t SYNC_MAGIC = 0x45594531u; // "EYE1"
static constexpr uint8_t  SYNC_VER   = 1;
static constexpr uint8_t  SYNC_CH    = 1;           // Fixed Wi-Fi channel for zero-handshake sync
static constexpr uint32_t LEADER_TIMEOUT_MS = 1500; // Auto-promote to Leader if peer silent for 1.5s

static const uint8_t kBroadcastMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static bool     s_ready = false;
static uint64_t s_my_mac_u64 = 0;
static char     s_mac_str[20] = "00:00:00:00:00:00";
static uint32_t s_tx_seq = 0;
static uint32_t s_tx_count = 0;

// Shared state written from Wi-Fi RX task, read from main Arduino loop
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t s_rx_count = 0;
static volatile uint32_t s_last_leader_rx_ms = 0;
static volatile bool     s_has_leader_pkt = false;
static volatile bool     s_has_event_pkt = false;
static EyeSyncPacket     s_leader_pkt;
static EyeSyncPacket     s_event_pkt;

static inline uint64_t mac_to_u64(const uint8_t mac[6]) {
    return ((uint64_t)mac[0] << 40) |
           ((uint64_t)mac[1] << 32) |
           ((uint64_t)mac[2] << 24) |
           ((uint64_t)mac[3] << 16) |
           ((uint64_t)mac[4] << 8)  |
           ((uint64_t)mac[5]);
}

static void on_espnow_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
    if (!info || !data || len != (int)sizeof(EyeSyncPacket)) {
        return;
    }

    EyeSyncPacket pkt;
    memcpy(&pkt, data, sizeof(pkt));
    if (pkt.magic != SYNC_MAGIC || pkt.version != SYNC_VER) {
        return;
    }

    uint64_t src_mac = mac_to_u64(info->src_addr);
    if (src_mac == s_my_mac_u64) {
        return; // Ignore own echoed frames if any
    }

    uint32_t now = millis();

    portENTER_CRITICAL(&s_mux);
    s_rx_count++;

    if (pkt.msg_type == SYNC_MSG_STATE) {
        // Automatic Leader election: strictly higher MAC wins Leadership!
        if (src_mac > s_my_mac_u64) {
            s_leader_pkt = pkt;
            s_has_leader_pkt = true;
            s_last_leader_rx_ms = now;
        }
    } else {
        // Follower event (tap / BOOT press / touch drag) -> forward to Leader loop
        s_event_pkt = pkt;
        s_has_event_pkt = true;
    }
    portEXIT_CRITICAL(&s_mux);
}

bool sync_init(void) {
    WiFi.mode(WIFI_STA);
    WiFi.disconnect(false, true);

    // Fix channel so both eyes always listen on the exact same RF frequency
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_channel(SYNC_CH, WIFI_SECOND_CHAN_NONE);
    esp_wifi_set_promiscuous(false);

    uint8_t mac[6] = {0};
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    s_my_mac_u64 = mac_to_u64(mac);
    snprintf(s_mac_str, sizeof(s_mac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    esp_err_t err = esp_now_init();
    if (err != ESP_OK) {
        Serial.printf("[sync] esp_now_init failed: %d\n", (int)err);
        return false;
    }

    err = esp_now_register_recv_cb(on_espnow_recv);
    if (err != ESP_OK) {
        Serial.printf("[sync] esp_now_register_recv_cb failed: %d\n", (int)err);
        return false;
    }

    esp_now_peer_info_t peer;
    memset(&peer, 0, sizeof(peer));
    memcpy(peer.peer_addr, kBroadcastMac, 6);
    peer.channel = SYNC_CH;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;

    err = esp_now_add_peer(&peer);
    if (err != ESP_OK) {
        Serial.printf("[sync] esp_now_add_peer failed: %d\n", (int)err);
        return false;
    }

    s_ready = true;
    Serial.printf("[sync] ESP-NOW ready on ch %u | MAC=%s\n", SYNC_CH, s_mac_str);
    return true;
}

SyncRole sync_get_role(uint32_t now_ms) {
    if (!s_ready) return SYNC_ROLE_LEADER;
    portENTER_CRITICAL(&s_mux);
    uint32_t last_rx = s_last_leader_rx_ms;
    portEXIT_CRITICAL(&s_mux);

    if (last_rx != 0 && (now_ms - last_rx) < LEADER_TIMEOUT_MS) {
        return SYNC_ROLE_FOLLOWER;
    }
    return SYNC_ROLE_LEADER;
}

const char *sync_get_mac_str(void) {
    return s_mac_str;
}

void sync_send_state(const EyeSyncPacket *in_pkt) {
    if (!s_ready || !in_pkt) return;

    EyeSyncPacket pkt = *in_pkt;
    pkt.magic    = SYNC_MAGIC;
    pkt.version  = SYNC_VER;
    pkt.msg_type = SYNC_MSG_STATE;
    pkt.seq      = ++s_tx_seq;

    if (esp_now_send(kBroadcastMac, (const uint8_t *)&pkt, sizeof(pkt)) == ESP_OK) {
        s_tx_count++;
    }
}

void sync_send_event(SyncMsgType evt, float tx, float ty, uint8_t flags) {
    if (!s_ready) return;

    EyeSyncPacket pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.magic    = SYNC_MAGIC;
    pkt.version  = SYNC_VER;
    pkt.msg_type = (uint8_t)evt;
    pkt.flags    = flags;
    pkt.seq      = ++s_tx_seq;
    pkt.target_x = tx;
    pkt.target_y = ty;

    if (esp_now_send(kBroadcastMac, (const uint8_t *)&pkt, sizeof(pkt)) == ESP_OK) {
        s_tx_count++;
    }
}

bool sync_poll_leader_state(EyeSyncPacket *out) {
    if (!out) return false;
    bool has = false;
    portENTER_CRITICAL(&s_mux);
    if (s_has_leader_pkt) {
        *out = s_leader_pkt;
        s_has_leader_pkt = false;
        has = true;
    }
    portEXIT_CRITICAL(&s_mux);
    return has;
}

bool sync_poll_follower_event(EyeSyncPacket *out) {
    if (!out) return false;
    bool has = false;
    portENTER_CRITICAL(&s_mux);
    if (s_has_event_pkt) {
        *out = s_event_pkt;
        s_has_event_pkt = false;
        has = true;
    }
    portEXIT_CRITICAL(&s_mux);
    return has;
}

uint32_t sync_get_rx_count(void) {
    portENTER_CRITICAL(&s_mux);
    uint32_t c = s_rx_count;
    portEXIT_CRITICAL(&s_mux);
    return c;
}

uint32_t sync_get_tx_count(void) {
    return s_tx_count;
}

#endif // EYE_TARGET_VIKTOR
