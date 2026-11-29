#include "touch_ft3168.h"
#include "board_config.h"

#include <Arduino.h>
#include <Wire.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static bool s_touch_ready = false;
static SemaphoreHandle_t s_i2c_mutex = NULL;

#if BOARD_HAS_TCA9554_PWR
static uint8_t s_tca_out_cache = TCA9554_PWR_BIT;
static uint8_t s_tca_cfg_cache = (uint8_t)(~TCA9554_PWR_BIT);

static uint8_t tca9554_write_reg(uint8_t reg, uint8_t val) {
    Wire.beginTransmission(TCA9554_I2C_ADDR);
    Wire.write(reg);
    Wire.write(val);
    return Wire.endTransmission();
}

static bool tca9554_read_reg(uint8_t reg, uint8_t *out) {
    Wire.beginTransmission(TCA9554_I2C_ADDR);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom((uint8_t)TCA9554_I2C_ADDR, (uint8_t)1) != 1) return false;
    *out = Wire.read();
    return true;
}
#endif

void i2c_bus_lock(void) {
    if (s_i2c_mutex) {
        xSemaphoreTake(s_i2c_mutex, portMAX_DELAY);
    }
}

void i2c_bus_unlock(void) {
    if (s_i2c_mutex) {
        xSemaphoreGive(s_i2c_mutex);
    }
}

void board_set_speaker_pa(bool enable) {
#if BOARD_HAS_TCA9554_PWR && BOARD_HAS_AUDIO
    i2c_bus_lock();
    if (enable) {
        s_tca_out_cache |= TCA9554_PA_BIT;
    } else {
        s_tca_out_cache &= (uint8_t)(~TCA9554_PA_BIT);
    }
    s_tca_cfg_cache &= (uint8_t)(~TCA9554_PA_BIT);
    tca9554_write_reg(0x01, s_tca_out_cache);
    tca9554_write_reg(0x03, s_tca_cfg_cache);
    i2c_bus_unlock();
#else
    (void)enable;
#endif
}

bool touch_init(void) {
    if (!s_i2c_mutex) {
        s_i2c_mutex = xSemaphoreCreateMutex();
    }

    i2c_bus_lock();
    Wire.begin(PIN_TOUCH_SDA, PIN_TOUCH_SCL);
    Wire.setClock(300000);
    Wire.setTimeOut(10); // Fast non-blocking timeout (10ms) if touch IC is asleep

#if BOARD_HAS_TCA9554_PWR
    // Latch TCA9554 pin 6 HIGH so the 1.43-B stays powered when running on Li-Ion battery.
    // Keep pin 7 (speaker PA) configured as output LOW until audio playback starts.
    uint8_t out_reg = 0;
    if (tca9554_read_reg(0x01, &out_reg)) {
        s_tca_out_cache = out_reg;
    }
    s_tca_out_cache |= TCA9554_PWR_BIT;
#if BOARD_HAS_AUDIO
    s_tca_out_cache &= (uint8_t)(~TCA9554_PA_BIT);
#endif
    uint8_t pwr_err = tca9554_write_reg(0x01, s_tca_out_cache);

    uint8_t cfg_reg = 0xFF;
    if (tca9554_read_reg(0x03, &cfg_reg)) {
        s_tca_cfg_cache = cfg_reg;
    }
    s_tca_cfg_cache &= (uint8_t)(~TCA9554_PWR_BIT);
#if BOARD_HAS_AUDIO
    s_tca_cfg_cache &= (uint8_t)(~TCA9554_PA_BIT);
#endif
    pwr_err |= tca9554_write_reg(0x03, s_tca_cfg_cache);
    Serial.printf("[pwr] TCA9554 battery latch P6=HIGH, PA P7=LOW (err=%u)\n", pwr_err);
#endif

    // Switch FT3168/FT6146 to normal operating mode (reg 0x00 = 0x00).
    // Note: FocalTech touch ICs may NACK while idle/asleep until touched,
    // so keep polling enabled regardless of initial ACK.
    Wire.beginTransmission(TOUCH_I2C_ADDR);
    Wire.write(0x00);
    Wire.write(0x00);
    uint8_t err = Wire.endTransmission();
    i2c_bus_unlock();

    s_touch_ready = true;
    Serial.printf("[touch] FT3168/FT6146 ready (init ack err=%u)\n", err);
    return true;
}

bool touch_read(TouchPoint *out) {
    if (!out) return false;
    out->pressed = false;
    out->lx = 0;
    out->ly = 0;
    if (!s_touch_ready) return false;

    i2c_bus_lock();
    Wire.beginTransmission(TOUCH_I2C_ADDR);
    Wire.write(0x02);
    if (Wire.endTransmission(false) != 0) {
        i2c_bus_unlock();
        return false;
    }

    if (Wire.requestFrom((uint8_t)TOUCH_I2C_ADDR, (uint8_t)5) != 5) {
        i2c_bus_unlock();
        return false;
    }

    uint8_t num_points = Wire.read() & 0x0F;
    uint8_t xh = Wire.read();
    uint8_t xl = Wire.read();
    uint8_t yh = Wire.read();
    uint8_t yl = Wire.read();
    i2c_bus_unlock();

    if (num_points == 0) {
        return false;
    }

    int16_t raw_x = (int16_t)(((xh & 0x0F) << 8) | xl);
    int16_t raw_y = (int16_t)(((yh & 0x0F) << 8) | yl);

    if (raw_x < 0) raw_x = 0;
    if (raw_x >= PANEL_PHYS_W) raw_x = PANEL_PHYS_W - 1;
    if (raw_y < 0) raw_y = 0;
    if (raw_y >= PANEL_PHYS_H) raw_y = PANEL_PHYS_H - 1;

#if PANEL_ROTATE_90_CCW
    // Map portrait panel coordinates to landscape eye coordinates:
    // lx = py, ly = (PANEL_PHYS_W - 1) - px
    out->pressed = true;
    out->lx = raw_y;
    out->ly = (PANEL_PHYS_W - 1) - raw_x;
#else
    // Direct 1:1 coordinates on round 466x466 panel
    out->pressed = true;
    out->lx = raw_x;
    out->ly = raw_y;
#endif
    return true;
}
