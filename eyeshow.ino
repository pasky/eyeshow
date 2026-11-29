#include <Arduino.h>
#include "board_config.h"
#include "display_amoled.h"
#include "touch_ft3168.h"
#include "eye_viktor.h"

static bool s_boot_btn_prev = true;
static uint32_t s_boot_btn_debounce_ms = 0;

static uint32_t s_last_frame_ms = 0;
static uint32_t s_fps_window_ms = 0;
static uint32_t s_fps_frames = 0;
static uint8_t  s_last_brig = 255;

static const char *mode_name(ViktorMode m) {
    switch (m) {
        case VIKTOR_MODE_SUBTLE_GAZE: return "subtle-gaze";
        case VIKTOR_MODE_CENTERED:    return "centered";
        case VIKTOR_MODE_ACTIVE_GAZE: return "active-gaze";
        default: return "unknown";
    }
}

void setup() {
    Serial.begin(115200);
    delay(300);
    Serial.println("\n=== EyeShow: Arcane Viktor Mask Eye ===");

    pinMode(PIN_BOOT_BTN, INPUT_PULLUP);

    if (!display_init()) {
        Serial.println("[main] FATAL: AMOLED init failed!");
        while (true) {
            delay(1000);
        }
    }

    touch_init();
    eye_viktor_init();

    // Start at calm resting luminance (~50%), smoothly swelling to 2x periodically
    s_last_brig = eye_viktor_get_brightness();
    display_set_brightness(s_last_brig);

    s_last_frame_ms = millis();
    s_fps_window_ms = s_last_frame_ms;
    Serial.printf("[main] Running (mode=%s)\n", mode_name(eye_viktor_get_mode()));
}

void loop() {
    uint32_t now = millis();
    uint32_t dt = now - s_last_frame_ms;
    s_last_frame_ms = now;

    // BOOT button (GPIO 9) cycles gaze modes (subtle-gaze -> centered -> active-gaze)
    bool btn = digitalRead(PIN_BOOT_BTN);
    if (!btn && s_boot_btn_prev && (now - s_boot_btn_debounce_ms > 250)) {
        s_boot_btn_debounce_ms = now;
        ViktorMode next = (ViktorMode)((eye_viktor_get_mode() + 1) % VIKTOR_MODE_COUNT);
        eye_viktor_set_mode(next);
        Serial.printf("[main] Mode -> %s\n", mode_name(next));
    }
    s_boot_btn_prev = btn;

    // Read capacitive touch (drag to aim/align orb, tap for bright flare)
    TouchPoint tp;
    touch_read(&tp);

    eye_viktor_update(dt, now, &tp);
    uint8_t brig = eye_viktor_get_brightness();
    if (brig != s_last_brig) {
        display_set_brightness(brig);
        s_last_brig = brig;
    }
    display_render_frame(eye_viktor_render_strip, NULL);

    // Periodic FPS telemetry on USB Serial
    s_fps_frames++;
    if (now - s_fps_window_ms >= 3000) {
        float fps = (float)s_fps_frames * 1000.0f / (float)(now - s_fps_window_ms);
        Serial.printf("[main] %.1f FPS | mode=%s | touch=%d (%d,%d)\n",
                      fps, mode_name(eye_viktor_get_mode()),
                      tp.pressed ? 1 : 0, tp.lx, tp.ly);
        s_fps_frames = 0;
        s_fps_window_ms = now;
    }
}
