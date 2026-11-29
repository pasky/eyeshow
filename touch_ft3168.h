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

// Thread-safe I2C bus lock & TCA9554 speaker PA control (shared with ES8311 audio)
void i2c_bus_lock(void);
void i2c_bus_unlock(void);
void board_set_speaker_pa(bool enable);
