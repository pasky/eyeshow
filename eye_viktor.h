#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "touch_ft3168.h"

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
void eye_viktor_update(uint32_t dt_ms, uint32_t now_ms, const TouchPoint *touch);
void eye_viktor_render_strip(uint16_t *buf, int py_start, int strip_h, void *ctx);
