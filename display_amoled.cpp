#include "display_amoled.h"
#include "esp_lcd_sh8601.h"

#include <string.h>
#include "Arduino.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"

#define LCD_HOST SPI2_HOST

static esp_lcd_panel_io_handle_t s_io_handle = NULL;
static esp_lcd_panel_handle_t s_panel_handle = NULL;
static SemaphoreHandle_t s_dma_done_sem = NULL;
static uint16_t *s_strip_buf[2] = {NULL, NULL};
static bool s_dma_in_flight = false;
static uint32_t s_last_cpu_us = 0;
static uint32_t s_last_dma_us = 0;
static uint32_t s_dma_timeouts = 0;

static const uint8_t s_cmd_00[] = {0x00};
static const uint8_t s_cmd_80[] = {0x80};
static const uint8_t s_cmd_20[] = {0x20};
static const uint8_t s_cmd_ff[] = {0xFF};

// Verified Waveshare ESP32-C6-Touch-AMOLED (CO5300) init sequence
static const sh8601_lcd_init_cmd_t s_lcd_init_cmds[] = {
    {0x11, s_cmd_00, 0, 80},   // Sleep Out
    {0xC4, s_cmd_80, 1, 0},    // Set SPI mode / QSPI write
#if BOARD_WAVESHARE_C6_AMOLED_1_64
    {0x35, s_cmd_00, 1, 0},    // Tearing Effect Line ON
#endif
    {0x53, s_cmd_20, 1, 1},    // CTRL Display
    {0x63, s_cmd_ff, 1, 1},    // HBM brightness
    {0x51, s_cmd_00, 1, 1},    // Initial brightness = 0
    {0x29, s_cmd_00, 0, 10},   // Display ON
    {0x51, s_cmd_ff, 1, 0},    // Brightness = 255
};

static bool IRAM_ATTR on_color_trans_done(
    esp_lcd_panel_io_handle_t panel_io,
    esp_lcd_panel_io_event_data_t *edata,
    void *user_ctx)
{
    (void)panel_io;
    (void)edata;
    (void)user_ctx;
    BaseType_t high_task_awoken = pdFALSE;
    if (s_dma_done_sem) {
        xSemaphoreGiveFromISR(s_dma_done_sem, &high_task_awoken);
    }
    return high_task_awoken == pdTRUE;
}

bool display_init(void) {
    s_dma_done_sem = xSemaphoreCreateBinary();
    if (!s_dma_done_sem) {
        Serial.println("[display] Failed to create DMA semaphore");
        return false;
    }

    const size_t strip_bytes = (size_t)PANEL_PHYS_W * PANEL_STRIP_H * sizeof(uint16_t);
    s_strip_buf[0] = (uint16_t *)heap_caps_malloc(strip_bytes, MALLOC_CAP_DMA);
    s_strip_buf[1] = (uint16_t *)heap_caps_malloc(strip_bytes, MALLOC_CAP_DMA);
    if (!s_strip_buf[0] || !s_strip_buf[1]) {
        Serial.println("[display] Failed to allocate DMA strip buffers");
        return false;
    }

    spi_bus_config_t buscfg;
    memset(&buscfg, 0, sizeof(buscfg));
    buscfg.data0_io_num = PIN_LCD_DATA0;
    buscfg.data1_io_num = PIN_LCD_DATA1;
    buscfg.sclk_io_num = PIN_LCD_PCLK;
    buscfg.data2_io_num = PIN_LCD_DATA2;
    buscfg.data3_io_num = PIN_LCD_DATA3;
    buscfg.data4_io_num = -1;
    buscfg.data5_io_num = -1;
    buscfg.data6_io_num = -1;
    buscfg.data7_io_num = -1;
    buscfg.max_transfer_sz = strip_bytes + 64;

    esp_err_t err = spi_bus_initialize(LCD_HOST, &buscfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        Serial.printf("[display] spi_bus_initialize failed: %d\n", (int)err);
        return false;
    }

    esp_lcd_panel_io_spi_config_t io_config;
    memset(&io_config, 0, sizeof(io_config));
    io_config.cs_gpio_num = (gpio_num_t)PIN_LCD_CS;
    io_config.dc_gpio_num = GPIO_NUM_NC;
    io_config.spi_mode = 0;
    io_config.pclk_hz = 40 * 1000 * 1000;
    io_config.trans_queue_depth = 10;
    io_config.on_color_trans_done = on_color_trans_done;
    io_config.user_ctx = NULL;
    io_config.lcd_cmd_bits = 32;
    io_config.lcd_param_bits = 8;
    io_config.flags.quad_mode = 1;

    err = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_config, &s_io_handle);
    if (err != ESP_OK) {
        Serial.printf("[display] esp_lcd_new_panel_io_spi failed: %d\n", (int)err);
        return false;
    }

    sh8601_vendor_config_t vendor_config;
    memset(&vendor_config, 0, sizeof(vendor_config));
    vendor_config.init_cmds = s_lcd_init_cmds;
    vendor_config.init_cmds_size = sizeof(s_lcd_init_cmds) / sizeof(s_lcd_init_cmds[0]);
    vendor_config.flags.use_qspi_interface = 1;

    esp_lcd_panel_dev_config_t panel_config;
    memset(&panel_config, 0, sizeof(panel_config));
    panel_config.reset_gpio_num = (gpio_num_t)PIN_LCD_RST;
    panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    panel_config.bits_per_pixel = 16;
    panel_config.vendor_config = &vendor_config;

    err = esp_lcd_new_panel_sh8601(s_io_handle, &panel_config, &s_panel_handle);
    if (err != ESP_OK) {
        Serial.printf("[display] esp_lcd_new_panel_sh8601 failed: %d\n", (int)err);
        return false;
    }

    esp_lcd_panel_set_gap(s_panel_handle, PANEL_X_GAP, PANEL_Y_GAP);
    esp_lcd_panel_reset(s_panel_handle);
    esp_lcd_panel_init(s_panel_handle);
    esp_lcd_panel_disp_on_off(s_panel_handle, true);

    s_dma_in_flight = false;
    Serial.printf("[display] AMOLED initialized (%dx%d physical, %dx%d logical, x_gap=0x%02x)\n",
                  PANEL_PHYS_W, PANEL_PHYS_H, EYE_DISP_W, EYE_DISP_H, PANEL_X_GAP);
    return true;
}

void display_set_brightness(uint8_t level) {
    if (!s_io_handle) return;
    if (s_dma_in_flight) {
        xSemaphoreTake(s_dma_done_sem, pdMS_TO_TICKS(100));
        s_dma_in_flight = false;
    }
    uint32_t lcd_cmd = (0x02U << 24) | (0x51U << 8);
    esp_lcd_panel_io_tx_param(s_io_handle, lcd_cmd, &level, 1);
}

void display_get_last_stats(uint32_t *cpu_us, uint32_t *dma_us, uint32_t *timeouts) {
    if (cpu_us)   *cpu_us   = s_last_cpu_us;
    if (dma_us)   *dma_us   = s_last_dma_us;
    if (timeouts) *timeouts = s_dma_timeouts;
}

void display_render_frame(StripRenderFn render_fn, void *ctx) {
    if (!s_panel_handle || !render_fn) return;

    uint32_t cpu_acc = 0;
    uint32_t dma_acc = 0;
    int cur = 0;
    for (int py = 0; py < PANEL_PHYS_H; py += PANEL_STRIP_H) {
        int h = PANEL_STRIP_H;
        if (py + h > PANEL_PHYS_H) {
            h = PANEL_PHYS_H - py;
        }

        // Render into inactive buffer while DMA may still be sending the previous strip
        uint32_t tc0 = micros();
        render_fn(s_strip_buf[cur], py, h, ctx);
        cpu_acc += (micros() - tc0);

        // Wait for previous DMA transfer before issuing next QSPI transaction
        uint32_t td0 = micros();
        if (s_dma_in_flight) {
            if (xSemaphoreTake(s_dma_done_sem, pdMS_TO_TICKS(100)) != pdTRUE) {
                s_dma_timeouts++;
            }
            s_dma_in_flight = false;
        }

        esp_lcd_panel_draw_bitmap(s_panel_handle, 0, py, PANEL_PHYS_W, py + h, s_strip_buf[cur]);
        dma_acc += (micros() - td0);
        s_dma_in_flight = true;
        cur ^= 1;
    }

    // Wait for final strip of frame to finish so brightness/state ops are safe
    if (s_dma_in_flight) {
        uint32_t td0 = micros();
        if (xSemaphoreTake(s_dma_done_sem, pdMS_TO_TICKS(100)) != pdTRUE) {
            s_dma_timeouts++;
        }
        dma_acc += (micros() - td0);
        s_dma_in_flight = false;
    }
    s_last_cpu_us = cpu_acc;
    s_last_dma_us = dma_acc;
}
