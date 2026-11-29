#include "board_config.h"

#if EYE_TARGET_VIKTOR

#include "eye_viktor.h"
#include "display_amoled.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// ============================================================================
// Arcane Evolved Viktor Eye — v2 Experiment:
//   Warm True-Gold Core + Rich Ice-Blue / Pearl / Rose-Magenta Iridescence +
//   Organic Metaball Arcane Anomaly Corruption (liquid soap-bubble webbing &
//   prismatic sky-blue / fuchsia-magenta Fortiche edges)
//
// Preserves v1 geometry, seamless amber halo, and calm->2x periodic swell!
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
static uint8_t  s_meta_field[128 * 128];       // Smooth organic metaball Arcane bubble field (16 KB)
static uint8_t  s_meta_hue[128 * 128];         // Smooth chromatic split phase for blue/pink edges (16 KB)

// Half-pixel radial profiles inside the glass sphere (0..180)
static uint16_t s_refract_scale[ORB_HALF + 4]; // 3D spherical refraction map (8.8 fixed)
static int16_t  s_twist_cos[ORB_HALF + 4];     // Smooth radial vortex twist cos (fixed 128)
static int16_t  s_twist_sin[ORB_HALF + 4];     // Smooth radial vortex twist sin (fixed 128)
static uint8_t  s_core_base[ORB_HALF + 4];     // Base solar core luminance (0..255)
static uint8_t  s_opal_mask[ORB_HALF + 4];     // Ice-blue/pearl/rose iridescent crescent profile (0..255)
static uint8_t  s_corrupt_mask[ORB_HALF + 4];  // Outer-hemisphere Arcane anomaly bubble mask (0..255)
static uint8_t  s_rim_weight[ORB_HALF + 4];    // Soft translucent ice-blue glass edge sheen (0..255)
static uint8_t  s_edge_alpha[ORB_HALF + 4];    // Smooth anti-aliased blend into outer amber halo (0..16)

// Palettes (big-endian RGB565)
static uint16_t s_fire_pal[256];               // Warm amber -> rich true gold -> warm cream-white (ZERO green!)
static uint16_t s_opal_pal[256];               // Rich sky-blue / ice-blue -> pearl-white -> Arcane fuchsia-rose
static uint16_t s_halo_pal[128];               // Velvety warm golden-amber glow outside orb -> pure black

// Per-frame outer halo LUT indexed directly by (r2 - ORB_R2) >> 6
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
    uint32_t ext_gaze_until_ms; // External gaze hold (Follower touch or future BLE gyro)
    float breathe_phase;
    float swirl_t;
    bool  was_touched;
    bool  remote_touched;

    // Smooth periodic 2x intensity swell envelope
    bool     swell_active;
    bool     swell_overdrive;   // Occasional blinding solar-yellow blaze that washes out pattern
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
    int swell_i;                // 0..255
    int overdrive_i;            // 0..255 (washes pattern out into pure blazing solar yellow-white)
} ViktorEyeState;

static ViktorEyeState s_eye;

// Deterministic PRNG
static uint32_t s_rng = 0x56494B37u;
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

// Screen-style luminous blend on BE RGB565 (keeps blue+gold bright & cool, NEVER muddy green!)
static inline uint16_t screen_be_16(uint16_t bg_be, uint16_t fg_be, int alpha16) {
    if (alpha16 <= 0) return bg_be;
    if (alpha16 > 16) alpha16 = 16;
    uint16_t bg = (uint16_t)((bg_be >> 8) | (bg_be << 8));
    uint16_t fg = (uint16_t)((fg_be >> 8) | (fg_be << 8));
    int br = (bg >> 11) & 0x1F, bgc = (bg >> 5) & 0x3F, bb = bg & 0x1F;
    int fr = (fg >> 11) & 0x1F, fgc = (fg >> 5) & 0x3F, fb = fg & 0x1F;
    int sr = br + (((31 - br) * fr * alpha16) >> 9);
    int sg = bgc + (((63 - bgc) * fgc * alpha16) >> 10);
    int sb = bb + (((31 - bb) * fb * alpha16) >> 9);
    if (sr > 31) sr = 31;
    if (sg > 63) sg = 63;
    if (sb > 31) sb = 31;
    uint16_t c = (uint16_t)((sr << 11) | (sg << 5) | sb);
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

    // 2. Smooth domain-warped painterly golden flow field (128x128 tileable)
    for (int y = 0; y < 128; y++) {
        float v = (float)y / 128.0f;
        for (int x = 0; x < 128; x++) {
            float u = (float)x / 128.0f;
            float wx = smooth_fbm_tile(u, v, 4, 13u) - 0.5f;
            float wy = smooth_fbm_tile(u + 0.41f, v + 0.67f, 4, 37u) - 0.5f;
            float f1 = smooth_fbm_tile(u + wx * 0.32f, v + wy * 0.32f, 4, 59u);
            f1 = f1 * f1 * (3.0f - 2.0f * f1);
            s_noise_a[y * 128 + x] = clamp_u8((int)(f1 * 255.0f + 0.5f));
        }
    }

    // 3. Smooth Organic Metaball Arcane Anomaly Field (128x128 tileable)!
    //    Produces smooth rounded liquid bubbles & gooey concave webbing
    //    (just like the Fortiche Arcane Anomaly sphere — ZERO jagged cracks!)
    static constexpr int NBUBS = 20;
    float bx[NBUBS], by[NBUBS], br[NBUBS];
    for (int i = 0; i < NBUBS; i++) {
        bx[i] = hash2_tile(i, 1, 32, 701u);
        by[i] = hash2_tile(i, 2, 32, 809u);
        // Mix of medium hero bubbles and smaller satellite droplets (classic Arcane Anomaly motif!)
        float sz = hash2_tile(i, 3, 32, 911u);
        br[i] = (i < 7) ? (0.085f + 0.045f * sz) : (0.042f + 0.032f * sz);
    }

    for (int y = 0; y < 128; y++) {
        float v = (float)y / 128.0f;
        for (int x = 0; x < 128; x++) {
            float u = (float)x / 128.0f;
            // Gentle liquid warp so bubbles stretch organically along curves
            float wu = u + (smooth_fbm_tile(u, v, 4, 503u) - 0.5f) * 0.09f;
            float wv = v + (smooth_fbm_tile(u + 0.31f, v + 0.57f, 4, 607u) - 0.5f) * 0.09f;
            wu -= floorf(wu);
            wv -= floorf(wv);

            float field = 0.0f;
            for (int i = 0; i < NBUBS; i++) {
                float dx = wu - bx[i];
                float dy = wv - by[i];
                if (dx >  0.5f) dx -= 1.0f;
                if (dx < -0.5f) dx += 1.0f;
                if (dy >  0.5f) dy -= 1.0f;
                if (dy < -0.5f) dy += 1.0f;
                float d2 = dx * dx + dy * dy;
                // Smooth compact-support metaball kernel (infinitely smooth rounded bubbles!)
                float r2 = br[i] * br[i];
                if (d2 < r2 * 3.6f) {
                    float q = 1.0f - d2 / (r2 * 3.6f);
                    field += q * q * q * 1.45f;
                }
            }
            // Map field: 0 = liquid webbing between bubbles, ~95..140 = glowing prismatic rim, >140 = bright bubble interior!
            int fval = (int)(field * 125.0f + 0.5f);
            s_meta_field[y * 128 + x] = clamp_u8(fval);

            // Smooth spatial chromatic-split map for blue vs magenta bubble edges
            float h = smooth_fbm_tile(u + 0.17f, v + 0.43f, 4, 997u);
            s_meta_hue[y * 128 + x] = clamp_u8((int)(h * 255.0f + 0.5f));
        }
    }

    // 4. Sub-pixel 3D glass sphere profiles (seamless, ZERO dark meniscus ring!)
    auto gauss = [](float x, float mu, float sig) -> float {
        float d = (x - mu) / sig;
        return expf(-0.5f * d * d);
    };

    for (int rh = 0; rh <= ORB_HALF; rh++) {
        float rn = (float)rh / (float)ORB_HALF;
        if (rn > 0.999f) rn = 0.999f;

        float refract = (rn < 0.002f) ? 1.0f : (asinf(rn) / (1.5707963f * rn));
        s_refract_scale[rh] = (uint16_t)(refract * 196.0f + 0.5f);

        float twist = 1.25f * (1.0f - rn) * (1.0f - rn * 0.4f);
        s_twist_cos[rh] = (int16_t)(cosf(twist) * 128.0f);
        s_twist_sin[rh] = (int16_t)(sinf(twist) * 128.0f);

        // Smooth warm solar-gold falloff (matches amber halo seamlessly at edge)
        float core = 0.0f;
        if (rn < 0.34f) {
            float u = rn / 0.34f;
            core = 250.0f - 24.0f * (u * u);
        } else if (rn < 0.84f) {
            float u = (rn - 0.34f) / 0.50f;
            core = 226.0f - 114.0f * smoothstep01(u);
        } else {
            float u = (rn - 0.84f) / 0.16f;
            core = 112.0f - 26.0f * smoothstep01(u);
        }
        s_core_base[rh] = clamp_u8((int)(core + 0.5f));

        // Rich ice-blue / pearl / rose iridescent crescent along curved outer hemisphere
        float opal = gauss(rn, 0.77f, 0.165f) * 250.0f;
        if (rn < 0.38f) opal *= (rn / 0.38f);
        if (rn > 0.94f) opal *= fmaxf(0.0f, 1.0f - (rn - 0.94f) / 0.06f);
        s_opal_mask[rh] = clamp_u8((int)(opal + 0.5f));

        // Arcane Anomaly liquid-bubble corruption zone:
        // Keeps the blazing white-gold heart pure (rn < 0.36), blooms cleanly across rn = 0.48..0.92!
        float corr = gauss(rn, 0.73f, 0.175f) * 255.0f;
        if (rn < 0.36f) corr = 0.0f;
        else if (rn < 0.50f) corr *= smoothstep01((rn - 0.36f) / 0.14f);
        if (rn > 0.93f) corr *= fmaxf(0.0f, 1.0f - (rn - 0.93f) / 0.07f);
        s_corrupt_mask[rh] = clamp_u8((int)(corr + 0.5f));

        // Soft cool ice-blue/pearl glass edge sheen
        float rim = gauss(rn, 0.945f, 0.026f) * 136.0f;
        s_rim_weight[rh] = clamp_u8((int)(rim + 0.5f));

        // Smooth 7-pixel feather into warm amber halo
        float edge_a = 16.0f;
        if (rn > 0.92f) {
            float u = (rn - 0.92f) / 0.08f;
            edge_a = 16.0f * (1.0f - smoothstep01(u));
            if (edge_a < 0.0f) edge_a = 0.0f;
        }
        s_edge_alpha[rh] = (uint8_t)(edge_a + 0.5f);
    }

    // 5. Warm True-Gold Solar Palette (ZERO green! Pure honey-gold -> warm cream-white)
    for (int i = 0; i < 256; i++) {
        if (i < 44) {
            float t = (float)i / 43.0f;
            s_fire_pal[i] = lerp_rgb565_be(62, 24, 6, 180, 78, 12, t);
        } else if (i < 118) {
            float t = (float)(i - 44) / 74.0f;
            s_fire_pal[i] = lerp_rgb565_be(180, 78, 12, 255, 158, 28, t);
        } else if (i < 192) {
            float t = (float)(i - 118) / 74.0f;
            s_fire_pal[i] = lerp_rgb565_be(255, 158, 28, 255, 222, 92, t);
        } else if (i < 232) {
            float t = (float)(i - 192) / 40.0f;
            s_fire_pal[i] = lerp_rgb565_be(255, 222, 92, 255, 246, 204, t);
        } else {
            float t = (float)(i - 232) / 23.0f;
            s_fire_pal[i] = lerp_rgb565_be(255, 246, 204, 255, 254, 252, t);
        }
    }

    // 6. Rich Blue-Dominant Arcane Opal Palette (cyclical 0..255, ZERO green!)
    //    ~55% rich cerulean/ice-blue + ~25% cool pearl-white + ~20% Arcane fuchsia-lavender accents
    for (int i = 0; i < 256; i++) {
        if (i < 84) {
            float t = (float)i / 84.0f;
            // Deep luminous Arcane cerulean -> bright electric sky/ice blue
            s_opal_pal[i] = lerp_rgb565_be(62, 148, 255, 134, 212, 255, t);
        } else if (i < 148) {
            float t = (float)(i - 84) / 64.0f;
            // Electric ice-blue -> cool moonlit pearl-white
            s_opal_pal[i] = lerp_rgb565_be(134, 212, 255, 232, 244, 255, t);
        } else if (i < 196) {
            float t = (float)(i - 148) / 48.0f;
            // Cool pearl -> delicate Arcane rose-magenta
            s_opal_pal[i] = lerp_rgb565_be(232, 244, 255, 246, 124, 214, t);
        } else {
            float t = (float)(i - 196) / 60.0f;
            // Arcane rose-magenta -> periwinkle-blue -> cerulean (NEVER touches green!)
            s_opal_pal[i] = lerp_rgb565_be(246, 124, 214, 62, 148, 255, t);
        }
    }

    // 7. Velvety Outer Warm Amber Halo Palette
    s_halo_pal[0] = 0;
    for (int i = 1; i < 128; i++) {
        if (i < 64) {
            float u = (float)i / 63.0f;
            s_halo_pal[i] = lerp_rgb565_be(0, 0, 0, 96, 40, 4, u * u);
        } else {
            float u = (float)(i - 64) / 63.0f;
            s_halo_pal[i] = lerp_rgb565_be(96, 40, 4, 228, 128, 22, u);
        }
    }
}

static void build_halo_profile(float swell, float overdrive) {
    float mult = 0.88f + 0.34f * swell + 0.38f * overdrive;
    for (int i = 0; i <= HALO_R2_SPAN; i++) {
        float rf = sqrtf((float)(ORB_R2 + (i << 6)));
        float u = (rf - (float)ORB_R) / (float)(HALO_R - ORB_R);
        float falloff = 1.0f - u;
        if (falloff < 0.0f) falloff = 0.0f;
        float lum = 108.0f * powf(falloff, 2.25f - 0.35f * overdrive) * mult;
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
        // 50/50 chance of blinding solar-yellow overdrive that washes out the pattern
        s_eye.swell_overdrive = ((fast_rand() % 100) < 50);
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
    build_halo_profile(0.0f, 0.0f);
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

void eye_viktor_set_external_gaze(float tx, float ty, uint32_t now_ms) {
    if (tx > 84.0f)  tx = 84.0f;
    if (tx < -84.0f) tx = -84.0f;
    if (ty > 36.0f)  ty = 36.0f;
    if (ty < -36.0f) ty = -36.0f;
    s_eye.target_x = tx;
    s_eye.target_y = ty;
    s_eye.ext_gaze_until_ms = now_ms + 300;
    s_eye.next_gaze_ms = now_ms + 2400;
}

void eye_viktor_export_sync(EyeSyncPacket *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->mode          = (uint8_t)s_eye.mode;
    out->flags         = (s_eye.swell_active    ? 0x01 : 0x00)
                       | (s_eye.was_touched     ? 0x02 : 0x00)
                       | (s_eye.swell_overdrive ? 0x04 : 0x00);
    out->target_x      = s_eye.target_x;
    out->target_y      = s_eye.target_y;
    out->swell_t       = s_eye.swell_t;
    out->swell_val     = s_eye.swell_val;
    out->swirl_t       = s_eye.swirl_t;
    out->breathe_phase = s_eye.breathe_phase;
}

void eye_viktor_apply_sync(const EyeSyncPacket *pkt, uint32_t now_ms) {
    if (!pkt) return;
    if (pkt->mode < VIKTOR_MODE_COUNT) {
        s_eye.mode = (ViktorMode)pkt->mode;
    }
    s_eye.target_x        = pkt->target_x;
    s_eye.target_y        = pkt->target_y;
    s_eye.swell_active    = (pkt->flags & 0x01) != 0;
    s_eye.remote_touched  = (pkt->flags & 0x02) != 0;
    s_eye.swell_overdrive = (pkt->flags & 0x04) != 0;
    s_eye.swell_t        = pkt->swell_t;
    s_eye.swell_val      = pkt->swell_val;
    s_eye.next_gaze_ms   = now_ms + 3000;
    s_eye.next_swell_ms  = now_ms + 12000;

    // Gentle phase-lock on fluid swirl & breathing so dropped packets never cause a jump
    float d_swirl = pkt->swirl_t - s_eye.swirl_t;
    if (fabsf(d_swirl) > 0.6f) {
        s_eye.swirl_t = pkt->swirl_t;
    } else {
        s_eye.swirl_t += d_swirl * 0.35f;
    }

    float d_breath = pkt->breathe_phase - s_eye.breathe_phase;
    if (d_breath >  3.14159265f) d_breath -= 6.2831853f;
    if (d_breath < -3.14159265f) d_breath += 6.2831853f;
    s_eye.breathe_phase = fmodf(s_eye.breathe_phase + d_breath * 0.35f + 6.2831853f, 6.2831853f);
}

void eye_viktor_update(uint32_t dt_ms, uint32_t now_ms, const TouchPoint *touch, bool is_follower) {
    float dt = (float)dt_ms * 0.001f;
    if (dt > 0.08f) dt = 0.08f;

    bool touched = (touch != NULL && touch->pressed);
    bool fast_gaze = touched || s_eye.remote_touched || (now_ms < s_eye.ext_gaze_until_ms);

    if (!is_follower) {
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
        } else if (now_ms < s_eye.ext_gaze_until_ms) {
            // Hold external gaze target (from Follower touch or future BLE gyro)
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
        s_eye.remote_touched = false;
    }
    s_eye.was_touched = touched;

    // Smooth calm spring-damped gaze (runs identically on Leader & Follower!)
    float stiffness = fast_gaze ? 95.0f : 30.0f;
    float damping   = fast_gaze ? 17.5f : 11.0f;
    float ax = (s_eye.target_x - s_eye.gaze_x) * stiffness - s_eye.vel_x * damping;
    float ay = (s_eye.target_y - s_eye.gaze_y) * stiffness - s_eye.vel_y * damping;
    s_eye.vel_x += ax * dt;
    s_eye.vel_y += ay * dt;
    s_eye.gaze_x += s_eye.vel_x * dt;
    s_eye.gaze_y += s_eye.vel_y * dt;

    // --- Smooth Periodic 2x Intensity Swell ---
    if (!is_follower && !s_eye.swell_active && now_ms >= s_eye.next_swell_ms) {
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

    float overdrive = s_eye.swell_overdrive
        ? smoothstep01((s_eye.swell_val - 0.12f) / 0.88f)
        : 0.0f;

    build_halo_profile(s_eye.swell_val, overdrive);

    float flow_speed = 1.0f + s_eye.swell_val * 1.6f;
    s_eye.swirl_t += dt * flow_speed;

    s_eye.orb_cx = CX + (int)(s_eye.gaze_x + 0.5f);
    s_eye.orb_cy = CY + (int)(s_eye.gaze_y + 0.5f);

    s_eye.core_off_x = (int)(3.0f * sinf(s_eye.swirl_t * 0.48f) - 1.0f);
    s_eye.core_off_y = (int)(2.5f * cosf(s_eye.swirl_t * 0.39f) - 8.0f);

    s_eye.drift1_x = ((int)(s_eye.swirl_t * 5.0f)) & 127;
    s_eye.drift1_y = ((int)(s_eye.swirl_t * 3.2f)) & 127;
    s_eye.drift2_x = ((int)(-s_eye.swirl_t * 3.6f)) & 127;
    s_eye.drift2_y = ((int)(s_eye.swirl_t * 5.0f)) & 127;

    float ang = s_eye.swirl_t * 0.18f;
    s_eye.cos_a = (int)(cosf(ang) * 128.0f);
    s_eye.sin_a = (int)(sinf(ang) * 128.0f);

    s_eye.opal_phase   = ((int)(s_eye.swirl_t * 7.0f)) & 255;
    s_eye.energy_boost = (int)(-6.0f + 4.0f * micro_breath + 36.0f * s_eye.swell_val + 88.0f * overdrive);
    s_eye.swell_i      = clamp_u8((int)(s_eye.swell_val * 255.0f));
    s_eye.overdrive_i  = clamp_u8((int)(overdrive * 255.0f));
}

// ============================================================================
// High-speed strip renderer: Warm True-Gold + Rich Blue Opal + Metaball Anomaly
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
    const int swell = s_eye.swell_i;
    const int ovd   = s_eye.overdrive_i;
    // Pattern visibility fades smoothly from 256 -> ~20 during blinding solar overdrive!
    const int pat_vis = 256 - ((ovd * 236) >> 8);

    // Arcane Anomaly colors (from the Wild Rune / Anomaly reference)
    const uint16_t rim_ice_be       = rgb565_be(182, 224, 255); // Crisp cool ice-blue glass sheen
    const uint16_t rim_solar_be     = rgb565_be(255, 240, 140); // Blazing golden rim during overdrive
    const uint16_t rim_col_be       = blend_be_16(rim_ice_be, rim_solar_be, ovd >> 4);
    const uint16_t anomaly_void_be  = rgb565_be(42,  40,  78);  // Smooth slate-indigo Anomaly webbing
    const uint16_t anomaly_blue_be  = rgb565_be(78,  190, 255); // Electric Arcane sky-blue rim
    const uint16_t anomaly_pink_be  = rgb565_be(255, 72,  184); // Vivid Arcane fuchsia-magenta rim
    const uint16_t solar_wash_be    = rgb565_be(255, 232, 82);  // Pure radiant solar yellow wash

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

            // 2. Smooth painterly golden swirl + domain-warped organic Metaball field
            const int u1 = (rx + d1x) & 127;
            const int v1 = (ry + d1y) & 127;
            const int n1 = s_noise_a[(v1 << 7) | u1]; // 0..255

            const int warp = (n1 - 128) >> 3;
            const int u2 = (tx + d2x + warp) & 127;
            const int v2 = (ty + d2y - warp) & 127;
            const int m_idx   = (v2 << 7) | u2;
            const int m_field = s_meta_field[m_idx]; // 0 = liquid webbing, >115 = round luminous bubble
            const int m_hue   = s_meta_hue[m_idx];

            // 3. Asymmetric incandescent warm true-gold core (ZERO green!)
            const int cdx = dx - cox;
            const int cdy = dy - coy;
            int cr2 = cdx * cdx + cdy * cdy;
            int crh = (cr2 < ORB_R2) ? s_r_half_lut[cr2] : ORB_HALF;

            // Smooth golden flow + luminous round bubble pockets (softens out during overdrive blaze)
            int bubble_glow = (m_field > 110) ? ((m_field - 110) >> 3) : 0;
            int swirl_delta = ((((n1 - 128) * 5) >> 4) + bubble_glow);
            swirl_delta = (swirl_delta * pat_vis) >> 8;
            int lum = (int)s_core_base[crh] + swirl_delta + boost;

            uint16_t col = s_fire_pal[clamp_u8(lum)];

            // 4. Rich Ice-Blue / Pearl / Rose-Magenta Opalescent Glass Crescent (fades out on overdrive)
            int opal_w = (s_opal_mask[rh] * pat_vis) >> 8;
            if (opal_w > 6) {
                int hemi = 116 + ((-dx * 5 + dy * 7) >> 3);
                if (hemi < 32)  hemi = 32;
                if (hemi > 255) hemi = 255;

                int film_idx = (oph + (rh * 2) + ((dx - dy) >> 1) + (m_hue >> 2)) & 255;
                uint16_t opal_col = s_opal_pal[film_idx];

                int lift_a = (opal_w * hemi) >> 12;
                if (lift_a > 12) lift_a = 12;
                col = screen_be_16(col, opal_col, lift_a);

                int tint_a = (opal_w * hemi * (120 + (n1 >> 1))) >> 20;
                if (tint_a > 12) tint_a = 12;
                if (tint_a > 0) {
                    col = blend_be_16(col, opal_col, tint_a);
                }
            }

            // 5. Skilful Organic Metaball Arcane Anomaly Corruption (drowned out by pure yellow on overdrive)
            int corr_w = (s_corrupt_mask[rh] * pat_vis) >> 8;
            if (corr_w > 12) {
                int cluster = n1 - 108 + (swell >> 3);
                if (cluster > 0) {
                    if (cluster > 155) cluster = 155;
                    int strength = (corr_w * cluster) >> 8;

                    if (m_field < 74) {
                        int depth = 74 - m_field;
                        if (depth > 48) depth = 48;
                        int va = (depth * strength) >> 9;
                        if (va > 10) va = 10;
                        if (va > 0) {
                            col = blend_be_16(col, anomaly_void_be, va);
                        }
                    } else if (m_field < 126) {
                        int d_rim = m_field - 96;
                        if (d_rim < 0) d_rim = -d_rim;
                        int rim_b = 30 - d_rim;
                        if (rim_b > 0) {
                            int pa = (rim_b * strength) >> 8;
                            if (pa > 12) pa = 12;
                            if (pa > 0) {
                                bool is_pink = (((m_hue + oph) & 255) > 168);
                                uint16_t prism_col = is_pink ? anomaly_pink_be : anomaly_blue_be;
                                col = blend_be_16(col, prism_col, pa);
                            }
                        }
                    }
                }
            }

            // During blinding overdrive blaze, smoothly wash the orb into pure radiant solar yellow
            // (ramps smoothly from incandescent white heart outward, zero hard ring!)
            if (ovd > 16 && rh > 42) {
                int r_fade = (rh < 106) ? (rh - 42) : 64; // 0..64 smooth ramp
                int wash_a = (ovd * r_fade * 12) >> 14;   // 0..12
                if (wash_a > 0) {
                    col = blend_be_16(col, solar_wash_be, wash_a);
                }
            }

            // 6. Soft translucent glass edge sheen (shifts ice-pearl -> glowing gold on overdrive)
            int rim_w = s_rim_weight[rh];
            if (rim_w > 8) {
                int rim_dir = 148 + ((-dx * 3 + dy * 2) >> 2);
                if (rim_dir < 52)  rim_dir = 52;
                if (rim_dir > 255) rim_dir = 255;
                int ra = (rim_w * rim_dir) >> 12;
                if (ra > 10) ra = 10;
                col = blend_be_16(col, rim_col_be, ra);
            }

            // 7. Seamless feathered blend into the warm amber outer halo
            uint8_t ea = s_edge_alpha[rh];
            if (ea < 16) {
                col = blend_be_16(s_halo_r2_col[0], col, ea);
            }

            dst[px] = col;
        }
    }
}

#endif // EYE_TARGET_VIKTOR
