#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "touch_ft3168.h"
#include "sync_espnow.h"

typedef enum {
    VIKTOR_MODE_SUBTLE_GAZE = 0,  // Gentle eerie eye movement + Arcane breathing (default)
    VIKTOR_MODE_CENTERED    = 1,  // Locked dead-center for 3D-printed mask alignment
    VIKTOR_MODE_ACTIVE_GAZE = 2,  // Wider curious eye movement
    VIKTOR_MODE_COUNT
} ViktorMode;

void eye_viktor_init(void);
void eye_viktor_set_mode(ViktorMode mode);
ViktorMode eye_viktor_get_mode(void);
void eye_viktor_trigger_flare(void);
uint8_t eye_viktor_get_brightness(void);

// External gaze override (used by Follower touch forwarding and future BLE Android gyro app)
void eye_viktor_set_external_gaze(float tx, float ty, uint32_t now_ms);

// ESP-NOW Leader/Follower state sync hooks
void eye_viktor_export_sync(EyeSyncPacket *out);
void eye_viktor_apply_sync(const EyeSyncPacket *pkt, uint32_t now_ms);

void eye_viktor_update(uint32_t dt_ms, uint32_t now_ms, const TouchPoint *touch, bool is_follower);
void eye_viktor_render_strip(uint16_t *buf, int py_start, int strip_h, void *ctx);
