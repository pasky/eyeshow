#pragma once

#include <stdint.h>
#include <stdbool.h>

typedef enum {
    SYNC_ROLE_LEADER   = 0,
    SYNC_ROLE_FOLLOWER = 1,
} SyncRole;

typedef enum {
    SYNC_MSG_STATE = 0,          // Leader -> Followers: authoritative eye state
    SYNC_MSG_EVENT_SWELL = 1,    // Follower -> Leader: trigger 2x Arcane swell
    SYNC_MSG_EVENT_MODE  = 2,    // Follower -> Leader: cycle gaze mode
    SYNC_MSG_EVENT_TOUCH = 3,    // Follower -> Leader: gaze target from touch
} SyncMsgType;

typedef struct __attribute__((packed)) {
    uint32_t magic;              // 0x45594531 ("EYE1")
    uint8_t  version;            // 1
    uint8_t  msg_type;           // SyncMsgType
    uint8_t  mode;               // ViktorMode
    uint8_t  flags;              // bit0 = swell_active, bit1 = touched
    uint32_t seq;                // Monotonic sequence number
    float    target_x;           // Gaze target X
    float    target_y;           // Gaze target Y
    float    swell_t;            // Elapsed seconds in current 2x swell
    float    swell_val;          // 0.0 .. 1.0 smooth swell intensity
    float    swirl_t;            // Internal liquid-gold swirl clock
    float    breathe_phase;      // Subtle breathing oscillator phase
} EyeSyncPacket;

// Initialize Wi-Fi STA + ESP-NOW broadcast peer (zero-config, fixed channel)
bool sync_init(void);

// Returns current elected role (higher MAC = Leader; auto-fallback to Leader on timeout)
SyncRole sync_get_role(uint32_t now_ms);

// Returns own MAC as formatted string (e.g. "98:A3:16:A6:EB:3C")
const char *sync_get_mac_str(void);

// Leader: broadcast current eye state to all listening eyes
void sync_send_state(const EyeSyncPacket *pkt);

// Follower: forward local tap / BOOT press / touch drag to Leader so both eyes react together
void sync_send_event(SyncMsgType evt, float tx, float ty, uint8_t flags = 0);

// Poll latest incoming Leader state (returns true if new packet arrived since last poll)
bool sync_poll_leader_state(EyeSyncPacket *out);

// Leader: poll latest incoming Follower event (returns true if an event arrived)
bool sync_poll_follower_event(EyeSyncPacket *out);

// Telemetry helpers
uint32_t sync_get_rx_count(void);
uint32_t sync_get_tx_count(void);
