#pragma once

// ============================================================================
// Target & Board selection
//   - EYE_TARGET_VIKTOR -> BOARD_WAVESHARE_C6_AMOLED_1_64  (SKU 34055, 280x456 CO5300 QSPI)
//   - EYE_TARGET_VELKOZ -> BOARD_WAVESHARE_C6_AMOLED_1_43B (SKU 31905, 466x466 round CO5300 QSPI)
// ============================================================================

#if !defined(EYE_TARGET_VIKTOR) && !defined(EYE_TARGET_VELKOZ)
#define EYE_TARGET_VIKTOR 1
#endif

#ifndef EYE_TARGET_VIKTOR
#define EYE_TARGET_VIKTOR 0
#endif

#ifndef EYE_TARGET_VELKOZ
#define EYE_TARGET_VELKOZ 0
#endif

#if EYE_TARGET_VELKOZ
  #ifndef BOARD_WAVESHARE_C6_AMOLED_1_43B
  #define BOARD_WAVESHARE_C6_AMOLED_1_43B 1
  #endif
  #ifndef BOARD_WAVESHARE_C6_AMOLED_1_64
  #define BOARD_WAVESHARE_C6_AMOLED_1_64  0
  #endif
#else
  #ifndef BOARD_WAVESHARE_C6_AMOLED_1_64
  #define BOARD_WAVESHARE_C6_AMOLED_1_64  1
  #endif
  #ifndef BOARD_WAVESHARE_C6_AMOLED_1_43B
  #define BOARD_WAVESHARE_C6_AMOLED_1_43B 0
  #endif
#endif

#if BOARD_WAVESHARE_C6_AMOLED_1_64

// Native physical AMOLED resolution (portrait panel)
#define PANEL_PHYS_W        280
#define PANEL_PHYS_H        456
#define PANEL_X_GAP         0x14   // 20-pixel column offset for 1.64" CO5300 panel
#define PANEL_Y_GAP         0
#define PANEL_ROTATE_90_CCW 1      // Logical landscape: lx = py, ly = 279 - px

// Logical rendering resolution
#define EYE_DISP_W          PANEL_PHYS_H  // 456
#define EYE_DISP_H          PANEL_PHYS_W  // 280

// Strip height in physical Y (must be even; 456 / 38 = 12 strips)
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
#define BOARD_HAS_TCA9554_PWR 0
#define BOARD_HAS_AUDIO       0

#elif BOARD_WAVESHARE_C6_AMOLED_1_43B

// Native physical AMOLED resolution (1.43" round 466x466 panel)
#define PANEL_PHYS_W        466
#define PANEL_PHYS_H        466
#define PANEL_X_GAP         0x06   // 6-pixel column offset for 1.43" CO5300 panel
#define PANEL_Y_GAP         0
#define PANEL_ROTATE_90_CCW 0      // Direct 1:1 coordinates: lx = px, ly = py

// Logical rendering resolution
#define EYE_DISP_W          PANEL_PHYS_W  // 466
#define EYE_DISP_H          PANEL_PHYS_H  // 466

// Strip height in physical Y (must be even; 466 = 17*26 + 24, all strips even, ~48.5 KB DMA)
#define PANEL_STRIP_H       26

// QSPI AMOLED pins (verified from waveshareteam/ESP32-C6-Touch-AMOLED-1.43 user_config.h)
#define PIN_LCD_CS          10
#define PIN_LCD_PCLK        11
#define PIN_LCD_DATA0       4
#define PIN_LCD_DATA1       5
#define PIN_LCD_DATA2       6
#define PIN_LCD_DATA3       7
#define PIN_LCD_RST         3

// Capacitive Touch I2C pins (FT6146, shared with TCA9554 / QMI8658 / PCF85063)
#define PIN_TOUCH_SCL       8
#define PIN_TOUCH_SDA       18
#define TOUCH_I2C_ADDR      0x38

// Onboard BOOT button (active LOW)
#define PIN_BOOT_BTN        9

// TCA9554 I/O expander (addr 0x20):
//   P6 = HIGH latches Li-Ion battery power ON
//   P7 = HIGH enables onboard speaker PA amplifier
#define BOARD_HAS_TCA9554_PWR 1
#define TCA9554_I2C_ADDR      0x20
#define TCA9554_PWR_BIT       (1u << 6)
#define TCA9554_PA_BIT        (1u << 7)

// Onboard ES8311 audio codec + I2S speaker output (verified from waveshareteam/ESP32-C6-Touch-AMOLED-1.43)
#define BOARD_HAS_AUDIO       1
#define ES8311_I2C_ADDR       0x18
#define PIN_I2S_MCLK          19
#define PIN_I2S_BCLK          21
#define PIN_I2S_WS            22
#define PIN_I2S_DOUT          23
#define PIN_I2S_DIN           20

#else
#error "No valid Waveshare AMOLED board selected in board_config.h"
#endif
