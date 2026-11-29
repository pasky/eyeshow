#include <Arduino.h>
#include "board_config.h"
#include "display_amoled.h"
#include "touch_ft3168.h"

#if EYE_TARGET_VIKTOR
#include "sync_espnow.h"
#include "eye_viktor.h"
#elif EYE_TARGET_VELKOZ
#include "eye_velkoz.h"
#if BOARD_HAS_AUDIO
#include "audio_velkoz.h"
#endif
#endif

static bool     s_boot_btn_prev = true;
static uint32_t s_boot_btn_debounce_ms = 0;

static uint32_t s_last_frame_ms = 0;
static uint32_t s_fps_window_ms = 0;
static uint32_t s_fps_frames = 0;
static float    s_prev_fps = 0.0f;
static uint32_t s_min_cpu_us = 0xFFFFFFFFu;
static uint32_t s_prev_min_cpu_us = 0;
static uint8_t  s_last_brig = 128;

#if EYE_TARGET_VIKTOR
static bool     s_touch_prev = false;
static uint32_t s_last_sync_tx_ms = 0;
static constexpr uint32_t SYNC_TX_INTERVAL_MS = 50; // 20 Hz ESP-NOW broadcast

static const char *mode_name(ViktorMode m) {
    switch (m) {
        case VIKTOR_MODE_SUBTLE_GAZE: return "subtle-gaze";
        case VIKTOR_MODE_CENTERED:    return "centered";
        case VIKTOR_MODE_ACTIVE_GAZE: return "active-gaze";
        default: return "unknown";
    }
}
#elif EYE_TARGET_VELKOZ
static constexpr uint32_t VOICE_IDLE_MIN_MS  = 8UL * 60UL * 1000UL;  // 8..12 min (~10 min avg)
static constexpr uint32_t VOICE_IDLE_SPAN_MS = 4UL * 60UL * 1000UL;
static bool     s_vk_touch_prev = false;
static uint32_t s_next_voice_ms = 10UL * 60UL * 1000UL;

static const char *mode_name(VelkozMode m) {
    switch (m) {
        case VELKOZ_MODE_SCANNING: return "scanning";
        case VELKOZ_MODE_CENTERED: return "centered";
        case VELKOZ_MODE_FRENZY:   return "frenzy";
        default: return "unknown";
    }
}
#endif

void setup() {
    Serial.begin(115200);
    delay(300);

#if EYE_TARGET_VIKTOR
    Serial.println("\n=== EyeShow: Arcane Viktor Mask Eye (ESP-NOW Sync) ===");
#elif EYE_TARGET_VELKOZ
    Serial.println("\n=== EyeShow: Vel'Koz, the Eye of the Void (1.43-B Round AMOLED) ===");
#endif

    pinMode(PIN_BOOT_BTN, INPUT_PULLUP);

    if (!display_init()) {
        Serial.println("[main] FATAL: AMOLED init failed!");
        while (true) {
            delay(1000);
        }
    }

    touch_init();

#if EYE_TARGET_VIKTOR
    eye_viktor_init();
    sync_init();

    // Start at calm resting luminance (~50%), smoothly swelling to 2x periodically
    s_last_brig = eye_viktor_get_brightness();
    display_set_brightness(s_last_brig);

    s_last_frame_ms = millis();
    s_fps_window_ms = s_last_frame_ms;
    Serial.printf("[main] Running (mode=%s, MAC=%s)\n",
                  mode_name(eye_viktor_get_mode()), sync_get_mac_str());
#elif EYE_TARGET_VELKOZ
    eye_velkoz_init();
#if BOARD_HAS_AUDIO
    audio_velkoz_init();
    audio_velkoz_set_volume(88);
    audio_velkoz_play_boot();
#endif

    s_last_brig = eye_velkoz_get_brightness();
    display_set_brightness(s_last_brig);

    s_last_frame_ms = millis();
    s_fps_window_ms = s_last_frame_ms;
    Serial.printf("[main] Running (mode=%s, 466x466 round)\n",
                  mode_name(eye_velkoz_get_mode()));
#endif
}

void loop() {
    uint32_t now = millis();
    uint32_t dt = now - s_last_frame_ms;
    s_last_frame_ms = now;

#if EYE_TARGET_VIKTOR
    // 1. Check ESP-NOW role & incoming sync packets
    EyeSyncPacket rx_pkt;
    if (sync_poll_leader_state(&rx_pkt)) {
        eye_viktor_apply_sync(&rx_pkt, now);
    }
    SyncRole role = sync_get_role(now);
    bool is_follower = (role == SYNC_ROLE_FOLLOWER);

    bool force_sync_tx = false;

    // Leader: process any forwarded touch/button events from Follower eye
    if (!is_follower && sync_poll_follower_event(&rx_pkt)) {
        switch ((SyncMsgType)rx_pkt.msg_type) {
            case SYNC_MSG_EVENT_SWELL:
                eye_viktor_trigger_flare();
                force_sync_tx = true;
                break;
            case SYNC_MSG_EVENT_MODE: {
                ViktorMode next = (ViktorMode)((eye_viktor_get_mode() + 1) % VIKTOR_MODE_COUNT);
                eye_viktor_set_mode(next);
                force_sync_tx = true;
                Serial.printf("[main] Follower cycled mode -> %s\n", mode_name(next));
                break;
            }
            case SYNC_MSG_EVENT_TOUCH:
                if (rx_pkt.flags & 0x01) {
                    eye_viktor_trigger_flare();
                }
                eye_viktor_set_external_gaze(rx_pkt.target_x, rx_pkt.target_y, now);
                force_sync_tx = true;
                break;
            default:
                break;
        }
    }

    // 2. Poll BOOT button (GPIO 9): cycles gaze mode across BOTH eyes
    bool btn = digitalRead(PIN_BOOT_BTN);
    if (!btn && s_boot_btn_prev && (now - s_boot_btn_debounce_ms > 250)) {
        s_boot_btn_debounce_ms = now;
        if (is_follower) {
            sync_send_event(SYNC_MSG_EVENT_MODE, 0.0f, 0.0f);
        } else {
            ViktorMode next = (ViktorMode)((eye_viktor_get_mode() + 1) % VIKTOR_MODE_COUNT);
            eye_viktor_set_mode(next);
            force_sync_tx = true;
            Serial.printf("[main] Mode -> %s\n", mode_name(next));
        }
    }
    s_boot_btn_prev = btn;

    // 3. Read capacitive touch
    TouchPoint tp;
    touch_read(&tp);
    if (tp.pressed) {
        if (is_follower) {
            float tx = ((float)tp.lx - (float)(EYE_DISP_W / 2)) * 0.55f;
            float ty = ((float)tp.ly - (float)(EYE_DISP_H / 2)) * 0.42f;
            sync_send_event(SYNC_MSG_EVENT_TOUCH, tx, ty, !s_touch_prev ? 0x01 : 0x00);
        } else if (!s_touch_prev) {
            force_sync_tx = true;
        }
    }
    s_touch_prev = tp.pressed;

    // 4. Advance eye simulation
    eye_viktor_update(dt, now, &tp, is_follower);

    // 5. Leader: broadcast authoritative state at 20 Hz (or immediately on input)
    if (!is_follower && (force_sync_tx || (now - s_last_sync_tx_ms >= SYNC_TX_INTERVAL_MS))) {
        EyeSyncPacket tx_pkt;
        eye_viktor_export_sync(&tx_pkt);
        sync_send_state(&tx_pkt);
        s_last_sync_tx_ms = now;
    }

    // 6. Apply smooth AMOLED brightness & stream frame via double-buffered QSPI DMA
    uint8_t brig = eye_viktor_get_brightness();
    if (brig != s_last_brig) {
        display_set_brightness(brig);
        s_last_brig = brig;
    }
    display_render_frame(eye_viktor_render_strip, NULL);

    // 7. Periodic telemetry on USB Serial
    s_fps_frames++;
    if (now - s_fps_window_ms >= 3000) {
        float fps = (float)s_fps_frames * 1000.0f / (float)(now - s_fps_window_ms);
        Serial.printf("[main] %.1f FPS | %s | mode=%s | brig=%u | tx=%lu rx=%lu | touch=%d\n",
                      fps,
                      is_follower ? "FOLLOWER" : "LEADER",
                      mode_name(eye_viktor_get_mode()),
                      (unsigned)s_last_brig,
                      (unsigned long)sync_get_tx_count(),
                      (unsigned long)sync_get_rx_count(),
                      tp.pressed ? 1 : 0);
        s_fps_frames = 0;
        s_fps_window_ms = now;
    }

#elif EYE_TARGET_VELKOZ
    // 1. Poll BOOT button (GPIO 9): cycles Vel'Koz mode (scanning -> centered -> frenzy)
    bool btn = digitalRead(PIN_BOOT_BTN);
    if (!btn && s_boot_btn_prev && (now - s_boot_btn_debounce_ms > 250)) {
        s_boot_btn_debounce_ms = now;
        VelkozMode next = (VelkozMode)((eye_velkoz_get_mode() + 1) % VELKOZ_MODE_COUNT);
        eye_velkoz_set_mode(next);
        Serial.printf("[main] Vel'Koz mode -> %s\n", mode_name(next));
    }
    s_boot_btn_prev = btn;

    // 2. Read capacitive touch (FT6146 on 1.43-B round glass)
    TouchPoint tp;
    touch_read(&tp);

    // 3. Feed real-time 3-band voice equalizer levels & advance 3D Void eye simulation
#if BOARD_HAS_AUDIO
    AudioLevels lv;
    audio_velkoz_get_levels(&lv);
    eye_velkoz_set_audio_levels(lv.bass, lv.mid, lv.high);
#endif
    eye_velkoz_update(dt, now, &tp);

#if BOARD_HAS_AUDIO
    // Trigger random Vel'Koz voice lines on tap and periodically (eye flares stay silent)
    bool fresh_tap = (tp.pressed && !s_vk_touch_prev);
    s_vk_touch_prev = tp.pressed;

    eye_velkoz_consume_surge_started();
    if (fresh_tap) {
        audio_velkoz_play_voice();
        s_next_voice_ms = now + VOICE_IDLE_MIN_MS + (esp_random() % VOICE_IDLE_SPAN_MS);
    } else if ((int32_t)(now - s_next_voice_ms) >= 0 && !audio_velkoz_is_playing()) {
        // Occasional autonomous Vel'Koz quote (~every 10 minutes)
        audio_velkoz_play_voice();
        s_next_voice_ms = now + VOICE_IDLE_MIN_MS + (esp_random() % VOICE_IDLE_SPAN_MS);
    }
#endif

    // 4. Apply smooth AMOLED brightness & stream frame via double-buffered QSPI DMA
    uint8_t brig = eye_velkoz_get_brightness();
    if (brig != s_last_brig) {
        display_set_brightness(brig);
        s_last_brig = brig;
    }
    display_render_frame(eye_velkoz_render_strip, NULL);

    // 5. Periodic telemetry on USB Serial (tracks previous unthrottled window too!)
    s_fps_frames++;
    {
        uint32_t c_us = 0;
        display_get_last_stats(&c_us, NULL, NULL);
        if (c_us < s_min_cpu_us) s_min_cpu_us = c_us;
    }
    if (now - s_fps_window_ms >= 3000) {
        float fps = (float)s_fps_frames * 1000.0f / (float)(now - s_fps_window_ms);
        uint32_t cpu_us = 0, dma_us = 0, dma_to = 0;
        display_get_last_stats(&cpu_us, &dma_us, &dma_to);
        Serial.printf("[main] %.1f FPS (prev=%.1f FPS, min_cpu=%.1fms) | mode=%s | brig=%u | cpu=%.1fms dma=%.1fms\n",
                      fps,
                      s_prev_fps,
                      (float)s_prev_min_cpu_us * 0.001f,
                      mode_name(eye_velkoz_get_mode()),
                      (unsigned)s_last_brig,
                      (float)cpu_us * 0.001f,
                      (float)dma_us * 0.001f);
        s_prev_fps = fps;
        s_prev_min_cpu_us = s_min_cpu_us;
        s_min_cpu_us = 0xFFFFFFFFu;
        s_fps_frames = 0;
        s_fps_window_ms = now;
    }
#endif
}
