#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "board_config.h"

// Callback that fills one physical strip:
//   py_start .. py_start + strip_h - 1  (physical Y, corresponds to landscape X)
//   px = 0 .. PANEL_PHYS_W - 1          (physical X, corresponds to landscape Y = PANEL_PHYS_W - 1 - px)
// Buffer layout: buf[row * PANEL_PHYS_W + px] where row = py - py_start
// Pixels are big-endian (byte-swapped) RGB565.
typedef void (*StripRenderFn)(uint16_t *buf, int py_start, int strip_h, void *ctx);

bool display_init(void);
void display_set_brightness(uint8_t level);
void display_render_frame(StripRenderFn render_fn, void *ctx);
void display_get_last_stats(uint32_t *cpu_us, uint32_t *dma_us, uint32_t *timeouts);

// Convert 8-bit RGB to byte-swapped (big-endian) RGB565 for CO5300/SH8601 QSPI
static inline uint16_t rgb565_be(uint8_t r, uint8_t g, uint8_t b) {
    uint16_t c = ((uint16_t)(r & 0xF8) << 8) | ((uint16_t)(g & 0xFC) << 3) | (b >> 3);
    return (uint16_t)((c >> 8) | (c << 8));
}
