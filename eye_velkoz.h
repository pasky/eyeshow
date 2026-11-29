#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "touch_ft3168.h"

typedef enum {
    VELKOZ_MODE_SCANNING = 0,  // Analytical Void saccades + periodic Disintegration flare (default)
    VELKOZ_MODE_CENTERED = 1,  // Locked dead-center for cosplay prop alignment
    VELKOZ_MODE_FRENZY   = 2,  // Wide restless gaze, heightened Void lightning, faster surges
    VELKOZ_MODE_COUNT
} VelkozMode;

void eye_velkoz_init(void);
void eye_velkoz_set_mode(VelkozMode mode);
VelkozMode eye_velkoz_get_mode(void);
void eye_velkoz_trigger_surge(void);
bool eye_velkoz_consume_surge_started(void);
void eye_velkoz_set_audio_levels(uint8_t bass, uint8_t mid, uint8_t high);
uint8_t eye_velkoz_get_brightness(void);

void eye_velkoz_update(uint32_t dt_ms, uint32_t now_ms, const TouchPoint *touch);
void eye_velkoz_render_strip(uint16_t *buf, int py_start, int strip_h, void *ctx);
