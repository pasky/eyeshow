#include "board_config.h"

#if EYE_TARGET_VELKOZ && BOARD_HAS_AUDIO

#include "audio_velkoz.h"
#include "touch_ft3168.h"

#include <Arduino.h>
#include <Wire.h>
#include <LittleFS.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/i2s_std.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "bootloader_random.h"

// ============================================================================
// .adp Container Format (16-byte little-endian header + IMA-ADPCM blocks)
//   Bytes  0..3 : magic = "VADP"
//   Bytes  4..7 : sample_rate (16000, 22050, or 24000 Hz)
//   Bytes  8..11: total_samples (mono PCM samples)
//   Bytes 12..13: block_align (bytes per IMA-ADPCM block, e.g. 256 -> 505 samples)
//   Bytes 14..15: flags (0)
// ============================================================================
typedef struct __attribute__((packed)) {
    char     magic[4];
    uint32_t sample_rate;
    uint32_t total_samples;
    uint16_t block_align;
    uint16_t flags;
} AdpHeader;

static constexpr uint32_t DEFAULT_SAMPLE_RATE = 24000;
static constexpr size_t   MAX_BLOCK_ALIGN     = 512;
static constexpr size_t   MAX_BLOCK_SAMPLES   = (MAX_BLOCK_ALIGN - 4) * 2 + 1;
static constexpr int      MAX_CLIPS           = 96;
static constexpr int      MAX_PATH_LEN        = 48;

// Standard IMA-ADPCM tables (zero FPU, pure integer decode!)
static const int8_t kImaIndexTable[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

static const int16_t kImaStepTable[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

static i2s_chan_handle_t s_i2s_tx = NULL;
static uint32_t s_cur_sample_rate = 0;
static uint8_t  s_es8311_addr     = ES8311_I2C_ADDR;
static uint8_t  s_vol_reg         = 0xC4; // ~+2.5 dB punchy on 8-ohm 2W cavity speaker
static bool     s_audio_ready     = false;
static bool     s_fs_ready        = false;
static volatile bool s_is_playing = false;

// Real-time 3-band equalizer state (lock-free single-writer/single-reader via volatile bytes)
static volatile uint8_t s_eq_cur_bass  = 0;
static volatile uint8_t s_eq_cur_mid   = 0;
static volatile uint8_t s_eq_cur_high  = 0;
static volatile uint8_t s_eq_peak_bass = 0;
static volatile uint8_t s_eq_peak_mid  = 0;
static volatile uint8_t s_eq_peak_high = 0;

static QueueHandle_t s_play_queue = NULL;

// Auto-discovered clip pools from LittleFS
static char    s_voice_paths[MAX_CLIPS][MAX_PATH_LEN];
static uint8_t s_voice_order[MAX_CLIPS];
static int     s_voice_count = 0;
static int     s_voice_pos   = 0;
static int     s_last_voice  = -1;

static char s_surge_paths[MAX_CLIPS][MAX_PATH_LEN];
static int  s_surge_count = 0;
static int  s_last_surge  = -1;

static bool s_has_boot    = false;

static uint32_t s_audio_rng = 0x56414450u;
static void seed_audio_rng(void) {
    // Enable ESP32-C6 hardware thermal/SAR-ADC entropy source (works even with Wi-Fi/BLE off!)
    bootloader_random_enable();
    uint32_t seed = 0x56414450u ^ (uint32_t)esp_timer_get_time();
    for (int i = 0; i < 8; i++) {
        seed ^= esp_random();
        seed = (seed << 7) | (seed >> 25);
        delayMicroseconds(50);
    }
    bootloader_random_disable();
    s_audio_rng = (seed != 0) ? seed : 0x56414450u;
}

static inline uint32_t audio_rand(void) {
    // Mix in live timer + hardware RNG on every draw so repeats never lock into a fixed boot sequence
    s_audio_rng ^= esp_random() ^ (uint32_t)esp_timer_get_time();
    s_audio_rng ^= s_audio_rng << 13;
    s_audio_rng ^= s_audio_rng >> 17;
    s_audio_rng ^= s_audio_rng << 5;
    return s_audio_rng;
}

static void shuffle_voice_bag(void) {
    if (s_voice_count <= 0) return;
    for (int i = 0; i < s_voice_count; i++) {
        s_voice_order[i] = (uint8_t)i;
    }
    // Fisher-Yates shuffle: plays EVERY voice line once before any line can repeat!
    for (int i = s_voice_count - 1; i > 0; i--) {
        int j = (int)(audio_rand() % (uint32_t)(i + 1));
        uint8_t tmp = s_voice_order[i];
        s_voice_order[i] = s_voice_order[j];
        s_voice_order[j] = tmp;
    }
    // Avoid immediate back-to-back repeat across bag reshuffle boundary
    if (s_voice_count > 1 && (int)s_voice_order[0] == s_last_voice) {
        int swap_i = 1 + (int)(audio_rand() % (uint32_t)(s_voice_count - 1));
        uint8_t tmp = s_voice_order[0];
        s_voice_order[0] = s_voice_order[swap_i];
        s_voice_order[swap_i] = tmp;
    }
    s_voice_pos = 0;
}

// ============================================================================
// Standalone Lightweight ES8311 I2C Driver (verified from Waveshare 08_Audio_Test)
// ============================================================================
static bool es8311_write_reg(uint8_t reg, uint8_t val) {
    i2c_bus_lock();
    Wire.beginTransmission(s_es8311_addr);
    Wire.write(reg);
    Wire.write(val);
    uint8_t err = Wire.endTransmission();
    i2c_bus_unlock();
    return err == 0;
}

static bool es8311_probe(void) {
    const uint8_t addrs[2] = { ES8311_I2C_ADDR, (uint8_t)(ES8311_I2C_ADDR + 1) };
    for (int i = 0; i < 2; i++) {
        i2c_bus_lock();
        Wire.beginTransmission(addrs[i]);
        uint8_t err = Wire.endTransmission();
        i2c_bus_unlock();
        if (err == 0) {
            s_es8311_addr = addrs[i];
            return true;
        }
    }
    return false;
}

static bool es8311_set_sample_rate(uint32_t rate) {
    // MCLK = 256 * rate for 16000 / 22050 / 24000 / 44100 / 48000 Hz
    // Verified directly against Waveshare es8311.c coeff_div[] table!
    uint8_t dac_osr = (rate <= 16000) ? 0x20 : 0x10;

    bool ok = true;
    ok &= es8311_write_reg(0x02, 0x00); // pre_div=1, pre_multi=1
    ok &= es8311_write_reg(0x05, 0x00); // adc_div=1, dac_div=1
    ok &= es8311_write_reg(0x03, 0x10); // single-speed, adc_osr=0x10
    ok &= es8311_write_reg(0x04, dac_osr);
    ok &= es8311_write_reg(0x07, 0x00); // lrck_h
    ok &= es8311_write_reg(0x08, 0xFF); // lrck_l (256 MCLK / LRCK)
    ok &= es8311_write_reg(0x06, 0x03); // bclk_div=4 -> reg 3
    return ok;
}

static bool es8311_init_hw(uint32_t rate) {
    if (!es8311_probe()) {
        Serial.println("[audio] ES8311 not detected on I2C (0x18/0x19)");
        return false;
    }

    // Official Waveshare/Espressif ES8311 init sequence (Slave, MCLK=256*Fs, 16-bit Philips I2S)
    es8311_write_reg(0x44, 0x08); // I2C noise immunity (written twice per datasheet/es8311.c)
    es8311_write_reg(0x44, 0x08);

    es8311_write_reg(0x01, 0x30);
    es8311_write_reg(0x02, 0x00);
    es8311_write_reg(0x03, 0x10);
    es8311_write_reg(0x16, 0x24);
    es8311_write_reg(0x04, 0x10);
    es8311_write_reg(0x05, 0x00);
    es8311_write_reg(0x0B, 0x00);
    es8311_write_reg(0x0C, 0x00);
    es8311_write_reg(0x10, 0x1F);
    es8311_write_reg(0x11, 0x7F);
    es8311_write_reg(0x00, 0x80); // Chip power on, I2S slave mode

    es8311_write_reg(0x01, 0x3F); // Use external MCLK pin, enable clocks
    es8311_write_reg(0x06, 0x03); // SCLK non-inverted, div=4
    es8311_write_reg(0x13, 0x10);
    es8311_write_reg(0x1B, 0x0A);
    es8311_write_reg(0x1C, 0x6A);
    es8311_write_reg(0x44, 0x58); // Internal DAC reference

    // 16-bit I2S Normal (Philips) format: DAC SDP unmuted (0x0C), ADC SDP muted (0x4C)
    es8311_write_reg(0x09, 0x0C);
    es8311_write_reg(0x0A, 0x4C);

    es8311_set_sample_rate(rate);

    // Start analog DAC output path
    es8311_write_reg(0x0E, 0x02);
    es8311_write_reg(0x12, 0x00); // Enable DAC
    es8311_write_reg(0x14, 0x1A);
    es8311_write_reg(0x0D, 0x01); // Power up system
    es8311_write_reg(0x15, 0x40);
    es8311_write_reg(0x37, 0x08); // DAC soft ramp rate
    es8311_write_reg(0x45, 0x00);

    // Start muted with configured volume; playback task unmutes cleanly around clips
    es8311_write_reg(0x32, s_vol_reg);
    es8311_write_reg(0x31, 0x60); // Muted while idle
    Serial.printf("[audio] ES8311 initialized @ I2C 0x%02x (%lu Hz)\n",
                  s_es8311_addr, (unsigned long)rate);
    return true;
}

static bool i2s_reconfigure_rate(uint32_t rate) {
    if (!s_i2s_tx) return false;
    if (rate == s_cur_sample_rate) return true;

    i2s_channel_disable(s_i2s_tx);
    i2s_std_clk_config_t clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(rate);
    clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    esp_err_t err = i2s_channel_reconfig_std_clock(s_i2s_tx, &clk_cfg);
    i2s_channel_enable(s_i2s_tx);

    if (err != ESP_OK) {
        Serial.printf("[audio] I2S reconfig %lu Hz failed: %d\n", (unsigned long)rate, (int)err);
        return false;
    }
    es8311_set_sample_rate(rate);
    s_cur_sample_rate = rate;
    return true;
}

static bool i2s_init_hw(uint32_t rate) {
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num  = 6;
    chan_cfg.dma_frame_num = 256;
    chan_cfg.auto_clear    = true;

    esp_err_t err = i2s_new_channel(&chan_cfg, &s_i2s_tx, NULL);
    if (err != ESP_OK) {
        Serial.printf("[audio] i2s_new_channel failed: %d\n", (int)err);
        return false;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = (gpio_num_t)PIN_I2S_MCLK,
            .bclk = (gpio_num_t)PIN_I2S_BCLK,
            .ws   = (gpio_num_t)PIN_I2S_WS,
            .dout = (gpio_num_t)PIN_I2S_DOUT,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv   = false,
            },
        },
    };
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;

    err = i2s_channel_init_std_mode(s_i2s_tx, &std_cfg);
    if (err != ESP_OK) {
        Serial.printf("[audio] i2s_channel_init_std_mode failed: %d\n", (int)err);
        return false;
    }

    err = i2s_channel_enable(s_i2s_tx);
    if (err != ESP_OK) {
        Serial.printf("[audio] i2s_channel_enable failed: %d\n", (int)err);
        return false;
    }

    s_cur_sample_rate = rate;
    return true;
}

// ============================================================================
// Pure-Integer Block-Framed IMA-ADPCM Decoder (505 mono -> stereo 16-bit PCM)
// ============================================================================
static inline int16_t decode_nibble(uint8_t nibble, int32_t *pred, int *step_idx) {
    int idx = *step_idx;
    int step = kImaStepTable[idx];

    int diff = step >> 3;
    if (nibble & 1) diff += step >> 2;
    if (nibble & 2) diff += step >> 1;
    if (nibble & 4) diff += step;
    if (nibble & 8) diff = -diff;

    int32_t val = *pred + diff;
    if (val >  32767) val =  32767;
    if (val < -32768) val = -32768;
    *pred = val;

    idx += kImaIndexTable[nibble & 0x0F];
    if (idx < 0)  idx = 0;
    if (idx > 88) idx = 88;
    *step_idx = idx;

    return (int16_t)val;
}

static inline uint8_t eq_scale_band(uint32_t avg, uint32_t gate, uint32_t full) {
    if (avg <= gate) return 0;
    uint32_t v = ((avg - gate) * 255u) / full;
    if (v > 255u) v = 255u;
    // Soft-knee musical curve (50% linear + 50% quadratic ease-out) so quiet syllables
    // visibly dance while loud booming peaks stay expressive without pinning flat
    uint32_t inv = 255u - v;
    uint32_t curve = 255u - ((inv * inv) / 255u);
    return (uint8_t)((v + curve) >> 1);
}

static inline void eq_publish(uint8_t bass, uint8_t mid, uint8_t high) {
    s_eq_cur_bass = bass;
    s_eq_cur_mid  = mid;
    s_eq_cur_high = high;
    if (bass > s_eq_peak_bass) s_eq_peak_bass = bass;
    if (mid  > s_eq_peak_mid)  s_eq_peak_mid  = mid;
    if (high > s_eq_peak_high) s_eq_peak_high = high;
}

static void play_adp_clip(const char *path) {
    if (!s_audio_ready || !s_fs_ready || !path || !path[0]) return;

    File f = LittleFS.open(path, "r");
    if (!f) {
        Serial.printf("[audio] Cannot open %s\n", path);
        return;
    }

    AdpHeader hdr;
    if (f.read((uint8_t *)&hdr, sizeof(hdr)) != sizeof(hdr) ||
        memcmp(hdr.magic, "VADP", 4) != 0 ||
        hdr.block_align < 8 || hdr.block_align > MAX_BLOCK_ALIGN ||
        hdr.sample_rate < 8000 || hdr.sample_rate > 48000) {
        Serial.printf("[audio] Invalid .adp header in %s\n", path);
        f.close();
        return;
    }

    i2s_reconfigure_rate(hdr.sample_rate);

    static uint8_t  block_buf[MAX_BLOCK_ALIGN];
    static int16_t  stereo_buf[MAX_BLOCK_SAMPLES * 2];
    static int16_t  silence_buf[256 * 2];
    memset(silence_buf, 0, sizeof(silence_buf));

    s_is_playing = true;
    eq_publish(0, 0, 0);

    // Power up speaker PA and unmute ES8311 cleanly after priming silence
    size_t written = 0;
    i2s_channel_write(s_i2s_tx, silence_buf, sizeof(silence_buf), &written, pdMS_TO_TICKS(100));
    board_set_speaker_pa(true);
    vTaskDelay(pdMS_TO_TICKS(18));
    es8311_write_reg(0x32, s_vol_reg);
    es8311_write_reg(0x31, 0x00); // Unmute DAC

    // Zero-FPU 3-band EQ analyzer + 1-block (~21ms) delay slot for tight I2S DMA lip-sync
    int32_t lp_state = 0;
    int32_t prev_s   = 0;
    uint8_t dly_bass = 0, dly_mid = 0, dly_high = 0;

    uint32_t samples_left = hdr.total_samples;
    while (samples_left > 0) {
        // Check if a newer urgent clip preempted us
        if (uxQueueMessagesWaiting(s_play_queue) > 0) {
            break;
        }

        size_t got = f.read(block_buf, hdr.block_align);
        if (got < 4) break;

        int32_t pred = (int16_t)((uint16_t)block_buf[0] | ((uint16_t)block_buf[1] << 8));
        int step_idx = (int)block_buf[2];
        if (step_idx < 0)  step_idx = 0;
        if (step_idx > 88) step_idx = 88;

        uint32_t sum_bass = 0;
        uint32_t sum_mid  = 0;
        uint32_t sum_high = 0;

        auto accum_eq = [&](int32_t s) {
            lp_state += (s - lp_state) >> 4; // ~240 Hz low-pass (deep Void voice rumble)
            int32_t hp = s - prev_s;         // 1st-order high-pass (consonants & crackle)
            prev_s = s;
            sum_bass += (uint32_t)(lp_state < 0 ? -lp_state : lp_state);
            sum_mid  += (uint32_t)(s < 0 ? -s : s);
            sum_high += (uint32_t)(hp < 0 ? -hp : hp);
        };

        size_t out_n = 0;
        // First sample in block is the explicit 16-bit predictor
        stereo_buf[out_n * 2]     = (int16_t)pred;
        stereo_buf[out_n * 2 + 1] = (int16_t)pred;
        accum_eq(pred);
        out_n++;
        samples_left--;

        for (size_t i = 4; i < got && samples_left > 0; i++) {
            uint8_t byte = block_buf[i];
            int16_t s0 = decode_nibble(byte & 0x0F, &pred, &step_idx);
            stereo_buf[out_n * 2]     = s0;
            stereo_buf[out_n * 2 + 1] = s0;
            accum_eq(s0);
            out_n++;
            samples_left--;

            if (samples_left > 0) {
                int16_t s1 = decode_nibble((byte >> 4) & 0x0F, &pred, &step_idx);
                stereo_buf[out_n * 2]     = s1;
                stereo_buf[out_n * 2 + 1] = s1;
                accum_eq(s1);
                out_n++;
                samples_left--;
            }
        }

        // Publish previous block's EQ levels right as we queue this block into I2S DMA (~21ms sync!)
        uint8_t nb = eq_scale_band(sum_bass / (uint32_t)out_n, 180u, 4200u);
        uint8_t nm = eq_scale_band(sum_mid  / (uint32_t)out_n, 320u, 7600u);
        uint8_t nh = eq_scale_band(sum_high / (uint32_t)out_n, 200u, 4400u);
        eq_publish(dly_bass, dly_mid, dly_high);
        dly_bass = nb;
        dly_mid  = nm;
        dly_high = nh;

        i2s_channel_write(s_i2s_tx, stereo_buf, out_n * 2 * sizeof(int16_t), &written, pdMS_TO_TICKS(200));
    }

    f.close();

    // Flush the final delayed EQ block while trailing silence plays out through DMA, then zero!
    eq_publish(dly_bass, dly_mid, dly_high);
    i2s_channel_write(s_i2s_tx, silence_buf, sizeof(silence_buf), &written, pdMS_TO_TICKS(100));
    eq_publish(0, 0, 0);
    i2s_channel_write(s_i2s_tx, silence_buf, sizeof(silence_buf), &written, pdMS_TO_TICKS(100));
    if (uxQueueMessagesWaiting(s_play_queue) == 0) {
        es8311_write_reg(0x31, 0x60); // Mute DAC
        vTaskDelay(pdMS_TO_TICKS(15));
        board_set_speaker_pa(false);
    }

    s_is_playing = false;
    eq_publish(0, 0, 0);
}

static void audio_task(void *arg) {
    (void)arg;
    char req_path[MAX_PATH_LEN];
    for (;;) {
        if (xQueueReceive(s_play_queue, req_path, portMAX_DELAY) == pdTRUE) {
            play_adp_clip(req_path);
        }
    }
}

static bool has_suffix_ci(const char *s, const char *suf) {
    size_t sl = strlen(s), fl = strlen(suf);
    if (sl < fl) return false;
    const char *p = s + sl - fl;
    for (size_t i = 0; i < fl; i++) {
        char a = p[i], b = suf[i];
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return false;
    }
    return true;
}

static bool starts_with_ci(const char *s, const char *pre) {
    while (*pre) {
        char a = *s++, b = *pre++;
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return false;
    }
    return true;
}

static void scan_audio_partition(void) {
    s_voice_count = 0;
    s_surge_count = 0;
    s_has_boot    = false;

    File root = LittleFS.open("/");
    if (!root || !root.isDirectory()) {
        Serial.println("[audio] LittleFS root directory open failed");
        return;
    }

    File entry = root.openNextFile();
    while (entry) {
        if (!entry.isDirectory()) {
            const char *raw_name = entry.name();
            // Strip any leading '/' for prefix matching, store with leading '/'
            const char *base = (raw_name[0] == '/') ? (raw_name + 1) : raw_name;
            if (has_suffix_ci(base, ".adp") && strlen(base) + 2 < MAX_PATH_LEN) {
                char full[MAX_PATH_LEN];
                snprintf(full, sizeof(full), "/%s", base);
                if (strcasecmp(base, "boot.adp") == 0) {
                    s_has_boot = true;
                    // Also include boot quote in the shuffled voice pool!
                    if (s_voice_count < MAX_CLIPS) {
                        strcpy(s_voice_paths[s_voice_count++], full);
                    }
                } else if (starts_with_ci(base, "surge")) {
                    if (s_surge_count < MAX_CLIPS) {
                        strcpy(s_surge_paths[s_surge_count++], full);
                    }
                } else {
                    // voice_*.adp or any custom-named *.adp goes into the voice line pool!
                    if (s_voice_count < MAX_CLIPS) {
                        strcpy(s_voice_paths[s_voice_count++], full);
                    }
                }
            }
        }
        entry = root.openNextFile();
    }
    root.close();

    Serial.printf("[audio] LittleFS mounted (%u/%u KB used): %d voice clips, %d surge SFX, boot=%d\n",
                  (unsigned)(LittleFS.usedBytes() / 1024),
                  (unsigned)(LittleFS.totalBytes() / 1024),
                  s_voice_count, s_surge_count, s_has_boot ? 1 : 0);

    shuffle_voice_bag();
}

bool audio_velkoz_init(void) {
    seed_audio_rng();

    // 1. Mount dedicated 13.5 MB LittleFS audio partition (do NOT auto-format on fail so we spot flash issues cleanly)
    if (LittleFS.begin(false, "/littlefs", 4, "spiffs")) {
        s_fs_ready = true;
        scan_audio_partition();
    } else {
        Serial.println("[audio] LittleFS audio partition empty/unformatted (run 'make flash-velkoz-audio')");
        s_fs_ready = false;
    }

    // 2. Start I2S clocks FIRST, then initialize ES8311 DAC over I2C
    if (!i2s_init_hw(DEFAULT_SAMPLE_RATE)) {
        return false;
    }
    if (!es8311_init_hw(DEFAULT_SAMPLE_RATE)) {
        return false;
    }

    s_play_queue = xQueueCreate(2, MAX_PATH_LEN);
    if (!s_play_queue) {
        return false;
    }

    s_audio_ready = true;
    xTaskCreate(audio_task, "velkoz_audio", 4096, NULL, 2, NULL);
    return true;
}

void audio_velkoz_set_volume(uint8_t vol_pct) {
    if (vol_pct > 100) vol_pct = 100;
    // Map 0..100% -> ES8311 DAC reg 0x40..0xCE (-63.5 dB .. +7.5 dB, clean & loud without clipping)
    s_vol_reg = (vol_pct == 0) ? 0x00 : (uint8_t)(0x64 + ((uint16_t)vol_pct * 106u) / 100u);
    if (s_audio_ready) {
        es8311_write_reg(0x32, s_vol_reg);
    }
}

bool audio_velkoz_play_file(const char *path) {
    if (!s_audio_ready || !s_fs_ready || !s_play_queue || !path || !path[0]) return false;
    char buf[MAX_PATH_LEN];
    strncpy(buf, path, MAX_PATH_LEN - 1);
    buf[MAX_PATH_LEN - 1] = '\0';
    // Replace any queued clip if busy so interactive taps feel responsive
    if (uxQueueMessagesWaiting(s_play_queue) > 0) {
        char discard[MAX_PATH_LEN];
        xQueueReceive(s_play_queue, discard, 0);
    }
    return xQueueSend(s_play_queue, buf, 0) == pdTRUE;
}

bool audio_velkoz_play_boot(void) {
    if (!s_has_boot) return false;
    // Avoid immediately repeating /boot.adp on the first voice tap after boot
    if (s_voice_count > 1 && s_voice_pos == 0 && strcasecmp(s_voice_paths[s_voice_order[0]], "/boot.adp") == 0) {
        int swap_i = 1 + (int)(audio_rand() % (uint32_t)(s_voice_count - 1));
        uint8_t tmp = s_voice_order[0];
        s_voice_order[0] = s_voice_order[swap_i];
        s_voice_order[swap_i] = tmp;
    }
    Serial.println("[audio] Playing /boot.adp (boot)");
    return audio_velkoz_play_file("/boot.adp");
}

bool audio_velkoz_play_surge(void) {
    if (s_surge_count <= 0) return false;
    int idx = (int)(audio_rand() % (uint32_t)s_surge_count);
    if (s_surge_count > 1 && idx == s_last_surge) {
        idx = (idx + 1) % s_surge_count;
    }
    s_last_surge = idx;
    return audio_velkoz_play_file(s_surge_paths[idx]);
}

bool audio_velkoz_play_voice(void) {
    if (s_voice_count <= 0) return false;
    if (s_voice_pos >= s_voice_count) {
        shuffle_voice_bag();
    }
    int idx = (int)s_voice_order[s_voice_pos++];
    s_last_voice = idx;
    Serial.printf("[audio] Playing %s (%d/%d)\n", s_voice_paths[idx], s_voice_pos, s_voice_count);
    return audio_velkoz_play_file(s_voice_paths[idx]);
}

bool audio_velkoz_is_playing(void) {
    return s_is_playing;
}

void audio_velkoz_get_counts(int *voice_count, int *surge_count) {
    if (voice_count) *voice_count = s_voice_count;
    if (surge_count) *surge_count = s_surge_count;
}

void audio_velkoz_get_levels(AudioLevels *out) {
    if (!out) return;
    if (!s_is_playing) {
        s_eq_peak_bass = 0;
        s_eq_peak_mid  = 0;
        s_eq_peak_high = 0;
        out->bass = 0;
        out->mid  = 0;
        out->high = 0;
        return;
    }
    uint8_t b = s_eq_peak_bass;
    uint8_t m = s_eq_peak_mid;
    uint8_t h = s_eq_peak_high;
    s_eq_peak_bass = s_eq_cur_bass;
    s_eq_peak_mid  = s_eq_cur_mid;
    s_eq_peak_high = s_eq_cur_high;
    if (s_eq_cur_bass > b) b = s_eq_cur_bass;
    if (s_eq_cur_mid  > m) m = s_eq_cur_mid;
    if (s_eq_cur_high > h) h = s_eq_cur_high;
    out->bass = b;
    out->mid  = m;
    out->high = h;
}

#endif // EYE_TARGET_VELKOZ && BOARD_HAS_AUDIO
