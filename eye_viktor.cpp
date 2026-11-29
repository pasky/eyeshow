#include "eye_viktor.h"
#include "board_config.h"
#include "display_amoled.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// ============================================================================
// Arcane Evolved Viktor Eye — Seamless Opalescent Glass & Flowing Gold Core
//
// Designed to sit behind a 3D-printed Viktor mask cutout:
//   - Silky vortex-warped liquid-gold ribbons & glowing incandescent heart
//   - Painterly opalescent glass refraction (pale sky-cyan, pearl-white,
//     soft rose-peach) curving along the hemisphere
//   - Seamless transition from glowing orb -> soft pearlescent edge -> velvety
//     warm amber halo fading cleanly to pure AMOLED black (NO dark inner ring!)
//   - Brightness modality: calm resting glow (~50% brightness) that smoothly
//     swells to ~2x intensity (100% brightness) periodically for a short while
// ============================================================================

static constexpr int W  = EYE_DISP_W;          // 456
static constexpr int H  = EYE_DISP_H;          // 280
static constexpr int CX = W / 2;               // 228
static constexpr int CY = H / 2;               // 140

// Orb & bloom geometry (pixels)
static constexpr int ORB_R    = 90;            // Translucent opalescent orb radius (180px diameter)
static constexpr int ORB_R2   = ORB_R * ORB_R; // 8100
static constexpr int ORB_HALF = ORB_R * 2;     // 180 half-pixel steps (0.5px precision)
static constexpr int HALO_R   = 134;           // Soft warm amber halo fading to pure AMOLED black
static constexpr int HALO_R2  = HALO_R * HALO_R;

// Precomputed LUTs
static uint8_t  s_r_half_lut[ORB_R2 + 4];      // Exact 0.5px radius (0..180) indexed by r2
static uint8_t  s_sqrt_lut[16384];             // Coarse sqrt(i * 2) for column bounds
static uint8_t  s_noise_a[128 * 128];          // Smooth silky painterly swirl field (16 KB)
static uint8_t  s_noise_b[128 * 128];          // Flowing luminous caustic ribbons (16 KB)

// Half-pixel radial profiles inside the glass sphere (0..180)
static uint16_t s_refract_scale[ORB_HALF + 4]; // 3D spherical refraction map (8.8 fixed)
static int16_t  s_twist_cos[ORB_HALF + 4];     // Smooth radial vortex twist cos (fixed 128)
static int16_t  s_twist_sin[ORB_HALF + 4];     // Smooth radial vortex twist sin (fixed 128)
static uint8_t  s_core_base[ORB_HALF + 4];     // Base solar core luminance (0..255)
static uint8_t  s_opal_mask[ORB_HALF + 4];     // Opalescent thin-film crescent profile (0..255)
static uint8_t  s_rim_weight[ORB_HALF + 4];    // Soft translucent pearlescent edge sheen (0..255)
static uint8_t  s_edge_alpha[ORB_HALF + 4];    // Smooth anti-aliased blend into outer amber halo (0..16)

// Palettes (big-endian RGB565)
static uint16_t s_fire_pal[256];               // Warm amber -> molten gold -> radiant yellow -> incandescent white
static uint16_t s_opal_pal[256];               // Pale aqua-cyan <-> pearl-white <-> soft rose-peach <-> warm gold
static uint16_t s_halo_pal[128];               // Velvety warm golden-amber glow outside orb -> pure black

// Per-frame outer halo LUT indexed directly by (r2 - ORB_R2) >> 6 (zero radial banding!)
static constexpr int HALO_R2_SPAN = (HALO_R2 - ORB_R2 + 63) >> 6;
static uint16_t s_halo_r2_col[HALO_R2_SPAN + 4];

typedef struct {
    ViktorMode mode;

    float gaze_x;
    float gaze_y;
    float target_x;
    float target_y;
    float vel_x;
    float vel_y;

    uint32_t next_gaze_ms;
    float breathe_phase;
    float swirl_t;
    bool  was_touched;

    // Smooth periodic 2x intensity swell envelope
    bool     swell_active;
    float    swell_t;
    float    swell_val;         // 0.0 .. 1.0
    uint32_t next_swell_ms;

    uint8_t out_brightness;

    // Integer snapshot for fast strip rendering
    int orb_cx;
    int orb_cy;
    int core_off_x;
    int core_off_y;
    int drift1_x;
    int drift1_y;
    int drift2_x;
    int drift2_y;
    int cos_a;
    int sin_a;
    int opal_phase;
    int energy_boost;
} ViktorEyeState;

static ViktorEyeState s_eye;

// Deterministic PRNG
static uint32_t s_rng = 0x56494B35u;
static inline uint32_t fast_rand(void) {
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}
static inline float rand_f(float lo, float hi) {
    return lo + (hi - lo) * ((float)(fast_rand() & 0xFFFFu) / 65535.0f);
}

static inline uint8_t clamp_u8(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint8_t)v;
}

static inline float smoothstep01(float t) {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    return t * t * (3.0f - 2.0f * t);
}

static inline uint16_t lerp_rgb565_be(uint8_t r0, uint8_t g0, uint8_t b0,
                                      uint8_t r1, uint8_t g1, uint8_t b1,
                                      float t) {
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    uint8_t r = (uint8_t)(r0 + (r1 - r0) * t + 0.5f);
    uint8_t g = (uint8_t)(g0 + (g1 - g0) * t + 0.5f);
    uint8_t b = (uint8_t)(b0 + (b1 - b0) * t + 0.5f);
    return rgb565_be(r, g, b);
}

// Fast BE RGB565 alpha blend (alpha 0..16)
static inline uint16_t blend_be_16(uint16_t bg_be, uint16_t fg_be, int alpha16) {
    if (alpha16 <= 0) return bg_be;
    if (alpha16 >= 16) return fg_be;
    uint16_t bg = (uint16_t)((bg_be >> 8) | (bg_be << 8));
    uint16_t fg = (uint16_t)((fg_be >> 8) | (fg_be << 8));
    int inv = 16 - alpha16;
    int r = (((bg >> 11) & 0x1F) * inv + ((fg >> 11) & 0x1F) * alpha16) >> 4;
    int g = (((bg >> 5) & 0x3F) * inv + ((fg >> 5) & 0x3F) * alpha16) >> 4;
    int b = ((bg & 0x1F) * inv + (fg & 0x1F) * alpha16) >> 4;
    uint16_t c = (uint16_t)((r << 11) | (g << 5) | b);
    return (uint16_t)((c >> 8) | (c << 8));
}

// Tileable smooth value noise (power-of-2 period)
static inline float hash2_tile(int x, int y, int period, uint32_t seed) {
    uint32_t xi = (uint32_t)(x & (period - 1));
    uint32_t yi = (uint32_t)(y & (period - 1));
    uint32_t h = xi * 374761393u + yi * 668265263u + seed * 1442695041u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return (float)(h & 0xFFFFu) / 65535.0f;
}

static float value_noise_tile(float x, float y, int period, uint32_t seed) {
    int x0 = (int)floorf(x);
    int y0 = (int)floorf(y);
    float fx = x - (float)x0;
    float fy = y - (float)y0;
    float ux = fx * fx * fx * (fx * (fx * 6.0f - 15.0f) + 10.0f);
    float uy = fy * fy * fy * (fy * (fy * 6.0f - 15.0f) + 10.0f);

    float v00 = hash2_tile(x0,     y0,     period, seed);
    float v10 = hash2_tile(x0 + 1, y0,     period, seed);
    float v01 = hash2_tile(x0,     y0 + 1, period, seed);
    float v11 = hash2_tile(x0 + 1, y0 + 1, period, seed);

    float vx0 = v00 + (v10 - v00) * ux;
    float vx1 = v01 + (v11 - v01) * ux;
    return vx0 + (vx1 - vx0) * uy;
}

static float smooth_fbm_tile(float u, float v, int base_period, uint32_t seed) {
    float sum = 0.0f;
    float amp = 0.60f;
    float norm = 0.0f;
    int p = base_period;
    for (int oct = 0; oct < 3; oct++) {
        sum += amp * value_noise_tile(u * (float)p, v * (float)p, p, seed + (uint32_t)oct * 23u);
        norm += amp;
        amp *= 0.42f;
        p <<= 1;
    }
    return sum / norm;
}

static void build_luts(void) {
    // 1. Sub-pixel exact radius LUT inside ORB_R (0.5px steps: 0..180)
    for (int r2 = 0; r2 <= ORB_R2; r2++) {
        int rh = (int)(sqrtf((float)r2) * 2.0f + 0.5f);
        if (rh > ORB_HALF) rh = ORB_HALF;
        s_r_half_lut[r2] = (uint8_t)rh;
    }

    for (int i = 0; i < 16384; i++) {
        s_sqrt_lut[i] = (uint8_t)(sqrtf((float)(i * 2)) + 0.5f);
    }

    // 2. Silky painterly domain-warped fields (128x128 tileable)
    for (int y = 0; y < 128; y++) {
        float v = (float)y / 128.0f;
        for (int x = 0; x < 128; x++) {
            float u = (float)x / 128.0f;

            float wx = smooth_fbm_tile(u, v, 4, 13u) - 0.5f;
            float wy = smooth_fbm_tile(u + 0.41f, v + 0.67f, 4, 37u) - 0.5f;
            float f1 = smooth_fbm_tile(u + wx * 0.32f, v + wy * 0.32f, 4, 59u);
            f1 = f1 * f1 * (3.0f - 2.0f * f1);
            s_noise_a[y * 128 + x] = clamp_u8((int)(f1 * 255.0f + 0.5f));

            float wx2 = smooth_fbm_tile(u + 0.23f, v + 0.79f, 4, 83u) - 0.5f;
            float wy2 = smooth_fbm_tile(u + 0.69f, v + 0.17f, 4, 107u) - 0.5f;
            float f2 = smooth_fbm_tile(u + wx2 * 0.36f, v + wy2 * 0.36f, 4, 149u);
            float ribbon = 1.0f - fabsf(f2 * 2.0f - 1.0f);
            ribbon = ribbon * ribbon * (3.0f - 2.0f * ribbon);
            float mix2 = 0.42f * f2 + 0.58f * ribbon;
            s_noise_b[y * 128 + x] = clamp_u8((int)(mix2 * 255.0f + 0.5f));
        }
    }

    // 3. Sub-pixel 3D glass sphere profiles (seamless, ZERO dark meniscus ring!)
    auto gauss = [](float x, float mu, float sig) -> float {
        float d = (x - mu) / sig;
        return expf(-0.5f * d * d);
    };

    for (int rh = 0; rh <= ORB_HALF; rh++) {
        float rn = (float)rh / (float)ORB_HALF;
        if (rn > 0.999f) rn = 0.999f;

        float refract = (rn < 0.002f) ? 1.0f : (asinf(rn) / (1.5707963f * rn));
        s_refract_scale[rh] = (uint16_t)(refract * 192.0f + 0.5f);

        float twist = 1.35f * (1.0f - rn) * (1.0f - rn * 0.4f);
        s_twist_cos[rh] = (int16_t)(cosf(twist) * 128.0f);
        s_twist_sin[rh] = (int16_t)(sinf(twist) * 128.0f);

        // Smooth monotonic falloff from incandescent white-gold heart -> rich amber edge
        // Matches outer halo brightness seamlessly at rn = 1.0 (no dark dip!)
        float core = 0.0f;
        if (rn < 0.34f) {
            float u = rn / 0.34f;
            core = 250.0f - 24.0f * (u * u);
        } else if (rn < 0.84f) {
            float u = (rn - 0.34f) / 0.50f;
            float s = smoothstep01(u);
            core = 226.0f - 114.0f * s;
        } else {
            float u = (rn - 0.84f) / 0.16f;
            core = 112.0f - 28.0f * smoothstep01(u);
        }
        s_core_base[rh] = clamp_u8((int)(core + 0.5f));

        // Opalescent thin-film crescent profile across curved outer hemisphere
        float opal = gauss(rn, 0.75f, 0.165f) * 240.0f;
        if (rn < 0.36f) opal *= (rn / 0.36f);
        if (rn > 0.94f) opal *= fmaxf(0.0f, 1.0f - (rn - 0.94f) / 0.06f);
        s_opal_mask[rh] = clamp_u8((int)(opal + 0.5f));

        // Very subtle, soft pearlescent glass edge sheen (gentle, NOT a hard ring!)
        float rim = gauss(rn, 0.945f, 0.026f) * 118.0f;
        s_rim_weight[rh] = clamp_u8((int)(rim + 0.5f));

        // Smooth 7-pixel feather from orb edge into the warm amber halo (completely seamless!)
        float edge_a = 16.0f;
        if (rn > 0.92f) {
            float u = (rn - 0.92f) / 0.08f;
            edge_a = 16.0f * (1.0f - smoothstep01(u));
            if (edge_a < 0.0f) edge_a = 0.0f;
        }
        s_edge_alpha[rh] = (uint8_t)(edge_a + 0.5f);
    }

    // 4. Molten Solar-Gold Palette
    for (int i = 0; i < 256; i++) {
        if (i < 44) {
            float t = (float)i / 43.0f;
            s_fire_pal[i] = lerp_rgb565_be(56, 26, 4, 168, 82, 12, t);
        } else if (i < 116) {
            float t = (float)(i - 44) / 72.0f;
            s_fire_pal[i] = lerp_rgb565_be(168, 82, 12, 252, 170, 24, t);
        } else if (i < 190) {
            float t = (float)(i - 116) / 74.0f;
            s_fire_pal[i] = lerp_rgb565_be(252, 170, 24, 255, 236, 88, t);
        } else if (i < 232) {
            float t = (float)(i - 190) / 42.0f;
            s_fire_pal[i] = lerp_rgb565_be(255, 236, 88, 255, 251, 198, t);
        } else {
            float t = (float)(i - 232) / 23.0f;
            s_fire_pal[i] = lerp_rgb565_be(255, 251, 198, 255, 255, 252, t);
        }
    }

    // 5. Opalescent Thin-Film Refraction Palette (cyclical 0..255)
    for (int i = 0; i < 256; i++) {
        if (i < 64) {
            float t = (float)i / 64.0f;
            s_opal_pal[i] = lerp_rgb565_be(116, 222, 238, 244, 250, 255, t);
        } else if (i < 128) {
            float t = (float)(i - 64) / 64.0f;
            s_opal_pal[i] = lerp_rgb565_be(244, 250, 255, 255, 174, 152, t);
        } else if (i < 192) {
            float t = (float)(i - 128) / 64.0f;
            s_opal_pal[i] = lerp_rgb565_be(255, 174, 152, 255, 228, 134, t);
        } else {
            float t = (float)(i - 192) / 64.0f;
            s_opal_pal[i] = lerp_rgb565_be(255, 228, 134, 116, 222, 238, t);
        }
    }

    // 6. Velvety Outer Warm Golden-Amber Halo Palette (matches orb outer edge seamlessly!)
    s_halo_pal[0] = 0;
    for (int i = 1; i < 128; i++) {
        if (i < 64) {
            float u = (float)i / 63.0f;
            s_halo_pal[i] = lerp_rgb565_be(0, 0, 0, 92, 42, 4, u * u);
        } else {
            float u = (float)(i - 64) / 63.0f;
            s_halo_pal[i] = lerp_rgb565_be(92, 42, 4, 224, 134, 22, u);
        }
    }
}

static void build_halo_profile(float swell) {
    float mult = 0.88f + 0.34f * swell;
    for (int i = 0; i <= HALO_R2_SPAN; i++) {
        float rf = sqrtf((float)(ORB_R2 + (i << 6)));
        float u = (rf - (float)ORB_R) / (float)(HALO_R - ORB_R);
        float falloff = 1.0f - u;
        if (falloff < 0.0f) falloff = 0.0f;
        float lum = 108.0f * powf(falloff, 2.25f) * mult;
        if (u >= 0.96f) lum = 0.0f;
        int idx = (int)(lum + 0.5f);
        if (idx > 127) idx = 127;
        if (idx < 0) idx = 0;
        s_halo_r2_col[i] = s_halo_pal[idx];
    }
}

static void start_swell(void) {
    if (!s_eye.swell_active) {
        s_eye.swell_active = true;
        s_eye.swell_t = 0.0f;
    } else if (s_eye.swell_t > 1.6f) {
        s_eye.swell_t = 0.45f;
    }
}

void eye_viktor_init(void) {
    build_luts();
    memset(&s_eye, 0, sizeof(s_eye));
    s_eye.mode = VIKTOR_MODE_SUBTLE_GAZE;
    s_eye.next_gaze_ms = 2200;
    s_eye.next_swell_ms = 4500;
    s_eye.out_brightness = 128;
    build_halo_profile(0.0f);
}

void eye_viktor_set_mode(ViktorMode mode) {
    s_eye.mode = mode;
    if (mode == VIKTOR_MODE_CENTERED) {
        s_eye.target_x = 0.0f;
        s_eye.target_y = 0.0f;
    }
    start_swell();
}

ViktorMode eye_viktor_get_mode(void) {
    return s_eye.mode;
}

void eye_viktor_trigger_flare(void) {
    start_swell();
}

uint8_t eye_viktor_get_brightness(void) {
    return s_eye.out_brightness;
}

void eye_viktor_update(uint32_t dt_ms, uint32_t now_ms, const TouchPoint *touch) {
    float dt = (float)dt_ms * 0.001f;
    if (dt > 0.08f) dt = 0.08f;

    bool touched = (touch != NULL && touch->pressed);
    if (touched) {
        if (!s_eye.was_touched) {
            start_swell();
        }
        float tx = ((float)touch->lx - (float)CX) * 0.55f;
        float ty = ((float)touch->ly - (float)CY) * 0.42f;
        if (tx > 84.0f)  tx = 84.0f;
        if (tx < -84.0f) tx = -84.0f;
        if (ty > 36.0f)  ty = 36.0f;
        if (ty < -36.0f) ty = -36.0f;
        s_eye.target_x = tx;
        s_eye.target_y = ty;
        s_eye.next_gaze_ms = now_ms + 2400;
    } else if (s_eye.mode == VIKTOR_MODE_CENTERED) {
        s_eye.target_x = 0.0f;
        s_eye.target_y = 0.0f;
    } else {
        if (now_ms >= s_eye.next_gaze_ms) {
            float max_x = (s_eye.mode == VIKTOR_MODE_ACTIVE_GAZE) ? 60.0f : 24.0f;
            float max_y = (s_eye.mode == VIKTOR_MODE_ACTIVE_GAZE) ? 22.0f : 10.0f;

            if ((fast_rand() % 100) < 44) {
                s_eye.target_x = rand_f(-3.5f, 3.5f);
                s_eye.target_y = rand_f(-2.0f, 2.0f);
                s_eye.next_gaze_ms = now_ms + (uint32_t)rand_f(2200.0f, 4800.0f);
            } else {
                s_eye.target_x = rand_f(-max_x, max_x);
                s_eye.target_y = rand_f(-max_y, max_y);
                s_eye.next_gaze_ms = now_ms + (uint32_t)rand_f(1400.0f, 3400.0f);
            }
        }
    }
    s_eye.was_touched = touched;

    // Smooth calm spring-damped gaze
    float stiffness = touched ? 95.0f : 30.0f;
    float damping   = touched ? 17.5f : 11.0f;
    float ax = (s_eye.target_x - s_eye.gaze_x) * stiffness - s_eye.vel_x * damping;
    float ay = (s_eye.target_y - s_eye.gaze_y) * stiffness - s_eye.vel_y * damping;
    s_eye.vel_x += ax * dt;
    s_eye.vel_y += ay * dt;
    s_eye.gaze_x += s_eye.vel_x * dt;
    s_eye.gaze_y += s_eye.vel_y * dt;

    // --- Smooth Periodic 2x Intensity Swell ---
    // Resting baseline: ~128 brightness (~50% max, subtle ±6 breath)
    // Every ~8.5..15.5s: smoothly ramps up to 255 (~2x intensity) over 0.9s,
    // holds briefly for 0.65s, then smoothly eases back down over 1.85s.
    if (!s_eye.swell_active && now_ms >= s_eye.next_swell_ms) {
        start_swell();
    }

    if (s_eye.swell_active) {
        s_eye.swell_t += dt;
        const float t_rise = 0.90f;
        const float t_hold = 0.65f;
        const float t_fall = 1.85f;
        if (s_eye.swell_t < t_rise) {
            s_eye.swell_val = smoothstep01(s_eye.swell_t / t_rise);
        } else if (s_eye.swell_t < t_rise + t_hold) {
            s_eye.swell_val = 1.0f;
        } else if (s_eye.swell_t < t_rise + t_hold + t_fall) {
            float u = (s_eye.swell_t - (t_rise + t_hold)) / t_fall;
            s_eye.swell_val = 1.0f - smoothstep01(u);
        } else {
            s_eye.swell_val = 0.0f;
            s_eye.swell_active = false;
            s_eye.next_swell_ms = now_ms + (uint32_t)rand_f(8500.0f, 15500.0f);
        }
    } else {
        s_eye.swell_val = 0.0f;
    }

    s_eye.breathe_phase = fmodf(s_eye.breathe_phase + dt * 0.90f, 6.2831853f);
    float micro_breath = sinf(s_eye.breathe_phase);

    float brig = 128.0f + 6.0f * micro_breath + 127.0f * s_eye.swell_val;
    if (brig > 255.0f) brig = 255.0f;
    if (brig < 115.0f) brig = 115.0f;
    s_eye.out_brightness = (uint8_t)(brig + 0.5f);

    build_halo_profile(s_eye.swell_val);

    float flow_speed = 1.0f + s_eye.swell_val * 1.4f;
    s_eye.swirl_t += dt * flow_speed;

    s_eye.orb_cx = CX + (int)(s_eye.gaze_x + 0.5f);
    s_eye.orb_cy = CY + (int)(s_eye.gaze_y + 0.5f);

    s_eye.core_off_x = (int)(3.0f * sinf(s_eye.swirl_t * 0.48f) - 1.0f);
    s_eye.core_off_y = (int)(2.5f * cosf(s_eye.swirl_t * 0.39f) - 8.0f);

    s_eye.drift1_x = ((int)(s_eye.swirl_t * 5.2f)) & 127;
    s_eye.drift1_y = ((int)(s_eye.swirl_t * 3.4f)) & 127;
    s_eye.drift2_x = ((int)(-s_eye.swirl_t * 4.1f)) & 127;
    s_eye.drift2_y = ((int)(s_eye.swirl_t * 6.0f)) & 127;

    float ang = s_eye.swirl_t * 0.20f;
    s_eye.cos_a = (int)(cosf(ang) * 128.0f);
    s_eye.sin_a = (int)(sinf(ang) * 128.0f);

    s_eye.opal_phase   = ((int)(s_eye.swirl_t * 8.0f)) & 255;
    s_eye.energy_boost = (int)(-6.0f + 4.0f * micro_breath + 38.0f * s_eye.swell_val);
}

// ============================================================================
// High-speed seamless opalescent glass-fire orb strip renderer
// ============================================================================
void eye_viktor_render_strip(uint16_t *buf, int py_start, int strip_h, void *ctx) {
    (void)ctx;

    const int ocx   = s_eye.orb_cx;
    const int ocy   = s_eye.orb_cy;
    const int cox   = s_eye.core_off_x;
    const int coy   = s_eye.core_off_y;
    const int d1x   = s_eye.drift1_x;
    const int d1y   = s_eye.drift1_y;
    const int d2x   = s_eye.drift2_x;
    const int d2y   = s_eye.drift2_y;
    const int ca    = s_eye.cos_a;
    const int sa    = s_eye.sin_a;
    const int oph   = s_eye.opal_phase;
    const int boost = s_eye.energy_boost;

    const uint16_t rim_pearl_be = rgb565_be(232, 238, 234);

    for (int row = 0; row < strip_h; row++) {
        const int lx = py_start + row;
        uint16_t *dst = buf + row * PANEL_PHYS_W;

        const int dx = lx - ocx;
        const int dx2 = dx * dx;

        if (dx2 >= HALO_R2) {
            memset(dst, 0, PANEL_PHYS_W * sizeof(uint16_t));
            continue;
        }

        int max_dy = s_sqrt_lut[(HALO_R2 - dx2) >> 1];
        int ly_min = ocy - max_dy;
        int ly_max = ocy + max_dy;
        if (ly_min < 0) ly_min = 0;
        if (ly_max >= H) ly_max = H - 1;

        int px_start = (PANEL_PHYS_W - 1) - ly_max;
        int px_end   = (PANEL_PHYS_W - 1) - ly_min;

        if (px_start > 0) {
            memset(dst, 0, (size_t)px_start * sizeof(uint16_t));
        }
        if (px_end < PANEL_PHYS_W - 1) {
            memset(dst + px_end + 1, 0, (size_t)(PANEL_PHYS_W - 1 - px_end) * sizeof(uint16_t));
        }

        for (int px = px_start; px <= px_end; px++) {
            const int ly = (PANEL_PHYS_W - 1) - px;
            const int dy = ly - ocy;
            const int r2 = dx2 + dy * dy;

            if (r2 >= HALO_R2) {
                dst[px] = 0;
                continue;
            }

            // --- Outside orb: seamless velvety warm amber glow fading to pitch black ---
            if (r2 >= ORB_R2) {
                dst[px] = s_halo_r2_col[(r2 - ORB_R2) >> 6];
                continue;
            }

            const int rh = s_r_half_lut[r2]; // 0 .. ORB_HALF

            // 1. 3D spherical refraction + gentle radial vortex twist
            const int sc = s_refract_scale[rh];
            const int sx = (dx * sc) >> 8;
            const int sy = (dy * sc) >> 8;

            const int tc = s_twist_cos[rh];
            const int ts = s_twist_sin[rh];
            const int tx = (sx * tc - sy * ts) >> 7;
            const int ty = (sx * ts + sy * tc) >> 7;

            const int rx = (tx * ca - ty * sa) >> 7;
            const int ry = (tx * sa + ty * ca) >> 7;

            // 2. Smooth domain-warped silky ribbon sampling
            const int u1 = (rx + d1x) & 127;
            const int v1 = (ry + d1y) & 127;
            const int n1 = s_noise_a[(v1 << 7) | u1];

            const int warp = (n1 - 128) >> 3;
            const int u2 = (tx + d2x + warp) & 127;
            const int v2 = (ty + d2y - warp) & 127;
            const int n2 = s_noise_b[(v2 << 7) | u2];

            // 3. Asymmetric incandescent solar-gold core (NO dark meniscus!)
            const int cdx = dx - cox;
            const int cdy = dy - coy;
            int cr2 = cdx * cdx + cdy * cdy;
            int crh = (cr2 < ORB_R2) ? s_r_half_lut[cr2] : ORB_HALF;

            int swirl_delta = ((n1 - 128) * 3 + (n2 - 128) * 5) >> 4;
            int lum = (int)s_core_base[crh] + swirl_delta + boost;

            uint16_t col = s_fire_pal[clamp_u8(lum)];

            // 4. Opalescent pearl-cyan-rose curved glass refraction crescent
            int opal_w = s_opal_mask[rh];
            if (opal_w > 6) {
                int hemi = 128 + ((-dx * 5 + dy * 6) >> 3);
                if (hemi < 32)  hemi = 32;
                if (hemi > 255) hemi = 255;

                int film_idx = (oph + (rh * 2) + ((dx - dy) >> 1) + ((n2 - 128) >> 1)) & 255;
                uint16_t opal_col = s_opal_pal[film_idx];

                int rib = 104 + ((n2 * 3) >> 2);
                int alpha16 = (opal_w * hemi * rib) >> 20;
                if (alpha16 > 13) alpha16 = 13;
                if (alpha16 > 0) {
                    col = blend_be_16(col, opal_col, alpha16);
                }
            }

            // 5. Soft pearlescent glass edge sheen (gentle, no dark gap!)
            int rim_w = s_rim_weight[rh];
            if (rim_w > 8) {
                int rim_dir = 148 + ((-dx * 3 + dy * 2) >> 2);
                if (rim_dir < 48)  rim_dir = 48;
                if (rim_dir > 255) rim_dir = 255;
                int ra = (rim_w * rim_dir) >> 12;
                if (ra > 9) ra = 9;
                col = blend_be_16(col, rim_pearl_be, ra);
            }

            // 6. Seamless feathered blend into the warm amber outer halo
            uint8_t ea = s_edge_alpha[rh];
            if (ea < 16) {
                col = blend_be_16(s_halo_r2_col[0], col, ea);
            }

            dst[px] = col;
        }
    }
}
