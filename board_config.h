#pragma once

// ============================================================================
// Board selection
// Currently supported:
//   - BOARD_WAVESHARE_C6_AMOLED_1_64  (SKU 34055, 280x456 CO5300/SH8601 QSPI + FT3168/FT6146)
// Planned next:
//   - BOARD_WAVESHARE_C6_AMOLED_1_43B (SKU 31905, 466x466 CO5300 QSPI)
// ============================================================================

#ifndef BOARD_WAVESHARE_C6_AMOLED_1_64
#define BOARD_WAVESHARE_C6_AMOLED_1_64 1
#endif

#if BOARD_WAVESHARE_C6_AMOLED_1_64

// Native physical AMOLED resolution (portrait panel)
#define PANEL_PHYS_W        280
#define PANEL_PHYS_H        456
#define PANEL_X_GAP         0x14   // 20-pixel column offset for 1.64" CO5300 panel
#define PANEL_Y_GAP         0

// Logical landscape rendering resolution (rotated 90 deg CCW: lx = py, ly = 279 - px)
#define EYE_DISP_W          PANEL_PHYS_H  // 456
#define EYE_DISP_H          PANEL_PHYS_W  // 280

// Strip height in physical Y (must be even and divide PANEL_PHYS_H cleanly: 456 / 38 = 12)
#define PANEL_STRIP_H       38

// QSPI AMOLED pins (verified from waveshareteam/ESP32-C6-Touch-AMOLED-1.64)
#define PIN_LCD_CS          10
#define PIN_LCD_PCLK        11
#define PIN_LCD_DATA0       4
#define PIN_LCD_DATA1       5
#define PIN_LCD_DATA2       7
#define PIN_LCD_DATA3       19
#define PIN_LCD_RST         21

// Capacitive Touch I2C pins (FT3168 / FT6146)
#define PIN_TOUCH_SCL       8
#define PIN_TOUCH_SDA       18
#define TOUCH_I2C_ADDR      0x38

// Onboard BOOT button (active LOW)
#define PIN_BOOT_BTN        9

#endif
