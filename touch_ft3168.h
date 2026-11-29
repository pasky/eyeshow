#pragma once

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    bool pressed;
    int16_t lx;   // Landscape X: 0 .. EYE_DISP_W - 1
    int16_t ly;   // Landscape Y: 0 .. EYE_DISP_H - 1
} TouchPoint;

bool touch_init(void);
bool touch_read(TouchPoint *out);
