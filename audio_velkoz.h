#pragma once

#include <stdint.h>
#include <stdbool.h>

// ============================================================================
// Vel'Koz Onboard Audio Engine (Waveshare ESP32-C6-Touch-AMOLED-1.43-B)
//   - ES8311 DAC over I2S DMA + TCA9554 P7 Speaker PA enable
//   - 4-bit block-framed IMA-ADPCM (.adp) streaming from dedicated 13.5 MB
//     LittleFS flash partition (persists across firmware reflashes!)
//   - Non-blocking background FreeRTOS task -> zero impact on eye FPS!
// ============================================================================

typedef struct {
    uint8_t bass;  // 0..255 low-frequency voice rumble (~<240 Hz)
    uint8_t mid;   // 0..255 overall vocal loudness / syllable energy
    uint8_t high;  // 0..255 high-frequency vocal edge / sibilance / crackle
} AudioLevels;

bool audio_velkoz_init(void);
void audio_velkoz_set_volume(uint8_t vol_pct); // 0..100%

bool audio_velkoz_play_file(const char *path);
bool audio_velkoz_play_boot(void);
bool audio_velkoz_play_surge(void);
bool audio_velkoz_play_voice(void);
bool audio_velkoz_is_playing(void);
void audio_velkoz_get_counts(int *voice_count, int *surge_count);

// Real-time 3-band equalizer levels synchronized to I2S speaker output (captures peaks between video frames)
void audio_velkoz_get_levels(AudioLevels *out);
