#include "board_config.h"

#if EYE_TARGET_VELKOZ

#include "eye_velkoz.h"
#include "display_amoled.h"

#ifndef DESKTOP_PREVIEW
#include "esp_attr.h"
#else
#define IRAM_ATTR
#endif

#include <math.h>
#include <stdlib.h>
#include <string.h>

// ============================================================================
// Vel'Koz, the Eye of the Void — 466x466 Round AMOLED Authentic 3D Glass Orb
//
// Faithfully captures the official splash art, Wild Rift render, & close-up:
//   - Translucent smoky-purple crystalline glass sphere:
//       * Bright backlit hot-magenta Fresnel rim + glossy milky-lavender
//         curved glass reflections anchored to camera space (s_dome_lut)
//       * Deep, clean velvety Void-purple interior bowl with moody upper
//         shadow recesses, warm lower glow, and silky liquid cloud depth
//   - True 3D Geodesic Spherical Projection (acos(qz)/sin(theta)):
//       * Vertical pointed almond slit: deep smoky dark-violet hollow core
//         inside a razor-thin blazing pure-white outline
//       * Fine, needle-thin 360-degree radial sunburst corona rays (pre-baked
//         in polar (angle, dist) space!) that breathe & shimmer radially
//         without marching/scrolling, curving properly over the 3D sphere!
//   - Crisp 1-pixel procedural 3D electric lightning tendrils arcing across
//     the curved glass surface (drawn directly into strips -> ~0.2ms/frame!)
//   - Razor-thin cinematic camera-space horizontal optical lens flare that
//     erupts into the Life Form Disintegration Ray diamond starburst on surge
// ============================================================================

static constexpr int W  = EYE_DISP_W;          // 466
static constexpr int H  = EYE_DISP_H;          // 466
static constexpr int CX = W / 2;               // 233
static constexpr int CY = H / 2;               // 233
static constexpr int EYE_R  = 233;
static constexpr int EYE_R2 = EYE_R * EYE_R;   // 54289
static constexpr int R2_LUT_SIZE = (EYE_R2 >> 5) + 8; // 1704 entries
static constexpr int DOME_W = 118;             // 4px step camera-space glass dome

// Precomputed HP-SRAM LUTs (~52 KB total)
static uint16_t s_row_halfw[H + 2];            // Exact circle half-width per scanline
static uint8_t  s_z_lut[R2_LUT_SIZE];          // Spherical Z (0..233) indexed by (r2 >> 5)
static uint8_t  s_dome_lut[DOME_W * DOME_W];   // Camera-space backlit Fresnel rim + glossy glass highlights
static uint16_t s_geo_scale[512];              // Exact 3D geodesic scale acos(qz)/sin(theta) * 256
static uint8_t  s_atan_q[64 * 64];             // High-res 1st-quadrant angle (0..63), 2px step -> ZERO blocky rays!
static uint8_t  s_void_tex[128 * 128];         // 16 KB: silky translucent Void depth + ultra-subtle tissue whisper
static uint8_t  s_ray_profile[256];            // 256 B: fine 360-deg radial needle-ray lengths
static uint8_t  s_ray_sharp[256];              // 256 B: secondary radial ray needles
static uint8_t  s_almond_prof[128];            // 128 B: graceful smooth curved cat-eye almond slit
static uint8_t  s_diamond_prof[128];           // 128 B: soft expanded starburst pupil profile

// Per-frame slit width LUT
static uint8_t  s_slit_hw[128];

// Palettes (big-endian RGB565)
static uint16_t s_void_pal[256];               // Deep Void plum -> royal violet -> vivid magenta -> pale lavender -> white
static uint16_t s_flare_pal[64];               // Cool optical blue-violet -> pink-lavender -> blazing white

// Procedural 3D curved surface energy tendrils (organic glowing plasma arcs, NOT jagged zig-zags!)
static constexpr int MAX_BOLTS = 4;
static constexpr int BOLT_PTS  = 17;
typedef struct {
    bool    active;
    float   life;
    float   max_life;
    float   intensity;
    int16_t x[BOLT_PTS];
    int16_t y[BOLT_PTS];
    int16_t min_y;
    int16_t max_y;
    bool    has_branch;
    int16_t bx[7];
    int16_t by[7];
} SurfaceBolt;

static SurfaceBolt s_bolts[MAX_BOLTS];

typedef struct {
    VelkozMode mode;

    // 3D eyeball rotation in radians (yaw = left/right, pitch = up/down)
    float yaw;
    float pitch;
    float target_yaw;
    float target_pitch;
    float vel_yaw;
    float vel_pitch;

    // Pupil aperture & analytical focus constriction
    float pupil_w;
    float target_pupil_w;

    uint32_t next_gaze_ms;
    uint32_t next_micro_ms;
    bool     was_touched;

    // Organic animation clocks
    float plasma_t;
    float breathe_phase;

    // Periodic "Life Form Disintegration Ray" Surge envelope
    bool     surge_active;
    bool     surge_started_event;
    float    surge_t;
    float    charge_val;
    float    burst_val;
    float    bolt_val;
    uint32_t next_surge_ms;
    uint32_t next_bolt_ms;

    // Real-time 3-band voice equalizer modulation (0..1)
    float    audio_bass_in;
    float    audio_mid_in;
    float    audio_high_in;
    float    eq_bass;
    float    eq_mid;
    float    eq_high;
    float    eq_high_prev;
    uint32_t next_voice_bolt_ms;

    uint8_t  out_brightness;

    // Integer per-frame snapshot for ultra-fast strip rendering
    int cy;                 // cos(yaw)   * 256
    int sy;                 // sin(yaw)   * 256
    int cp;                 // cos(pitch) * 256
    int sp;                 // sin(pitch) * 256
    int slit_len;           // Vertical slit half-length (geodesic arc px)
    int d1x_px;             // Smooth 1px drift for silky internal Void depth
    int d1y_px;
    int ray_pulse_a;        // Smooth breathing scale for radial needle rays (fixed 256)
    int ray_pulse_b;        // Secondary out-of-phase needle shimmer (fixed 256)
    int burst_i;            // 0..255 starburst intensity
    int charge_i;           // 0..255 pre-burst charge intensity
    int voice_i;            // 0..255 real-time voice equalizer glow
    int base_boost;         // Breathing, voice & surge luminance lift

    // Projected 2D screen center of the pupil for the straight optical anamorphic lens flare!
    int pupil_scr_x;
    int pupil_scr_y;
    int flare_half_h;       // Tight razor-thin 4px at rest -> 22px on Disintegration burst
    int flare_gain;         // Subtle optical glint at rest -> blinding full-width laser on burst
    int flare_x_shift;      // Horizontal falloff shift
} VelkozEyeState;

static VelkozEyeState s_eye;

// Fast deterministic PRNG
static uint32_t s_rng = 0x564B5A35u; // "VKZ5"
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

static inline uint16_t IRAM_ATTR screen_be_8(uint16_t bg_be, uint16_t fg_be, int alpha8) {
    if (alpha8 <= 0) return bg_be;
    if (alpha8 > 8) alpha8 = 8;
    uint16_t bg = (uint16_t)((bg_be >> 8) | (bg_be << 8));
    uint16_t fg = (uint16_t)((fg_be >> 8) | (fg_be << 8));
    int br = (bg >> 11) & 0x1F, bgc = (bg >> 5) & 0x3F, bb = bg & 0x1F;
    int fr = (fg >> 11) & 0x1F, fgc = (fg >> 5) & 0x3F, fb = fg & 0x1F;
    int sr = br + (((31 - br) * fr * alpha8) >> 8);
    int sg = bgc + (((63 - bgc) * fgc * alpha8) >> 9);
    int sb = bb + (((31 - bb) * fb * alpha8) >> 8);
    if (sr > 31) sr = 31;
    if (sg > 63) sg = 63;
    if (sb > 31) sb = 31;
    uint16_t c = (uint16_t)((sr << 11) | (sg << 5) | sb);
    return (uint16_t)((c >> 8) | (c << 8));
}

static inline float hash2_tile(int ix, int iy, int px, int py, uint32_t seed) {
    uint32_t xi = (uint32_t)(ix & (px - 1));
    uint32_t yi = (uint32_t)(iy & (py - 1));
    uint32_t h = xi * 374761393u + yi * 668265263u + seed * 1442695041u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return (float)(h & 0xFFFFu) / 65535.0f;
}

static float value_noise_tile(float x, float y, int period_x, int period_y, uint32_t seed) {
    int x0 = (int)floorf(x);
    int y0 = (int)floorf(y);
    float fx = x - (float)x0;
    float fy = y - (float)y0;
    float ux = fx * fx * fx * (fx * (fx * 6.0f - 15.0f) + 10.0f);
    float uy = fy * fy * fy * (fy * (fy * 6.0f - 15.0f) + 10.0f);

    float v00 = hash2_tile(x0,     y0,     period_x, period_y, seed);
    float v10 = hash2_tile(x0 + 1, y0,     period_x, period_y, seed);
    float v01 = hash2_tile(x0,     y0 + 1, period_x, period_y, seed);
    float v11 = hash2_tile(x0 + 1, y0 + 1, period_x, period_y, seed);

    float vx0 = v00 + (v10 - v00) * ux;
    float vx1 = v01 + (v11 - v01) * ux;
    return vx0 + (vx1 - vx0) * uy;
}

static float fbm_tile(float u, float v, int px, int py, int octaves, uint32_t seed) {
    float sum = 0.0f;
    float amp = 0.56f;
    float norm = 0.0f;
    for (int oct = 0; oct < octaves; oct++) {
        sum += amp * value_noise_tile(u * (float)px, v * (float)py, px, py, seed + (uint32_t)oct * 31u);
        norm += amp;
        amp *= 0.48f;
        px <<= 1;
        py <<= 1;
    }
    return sum / norm;
}

// Spawn an organic curved 3D electric Void energy tendril hugging the glassy sphere!
// Uses smooth curved bezier-like deflection + tiny electric micro-kinks (matches splash_eye.jpg!)
static void spawn_surface_bolt(float intensity) {
    int slot = -1;
    for (int i = 0; i < MAX_BOLTS; i++) {
        if (!s_bolts[i].active) { slot = i; break; }
    }
    if (slot < 0) slot = (int)(fast_rand() % MAX_BOLTS);

    SurfaceBolt *b = &s_bolts[slot];
    b->active    = true;
    b->max_life  = rand_f(0.22f, 0.44f);
    b->life      = b->max_life;
    b->intensity = intensity;

    // Pick start point near outer glass rim & curve gracefully inward across the sphere
    float a0 = rand_f(0.0f, 6.2831853f);
    float r0 = rand_f(0.78f, 0.96f);
    float a1 = a0 + rand_f(-0.72f, 0.72f);
    float r1 = rand_f(0.26f, 0.56f);

    float x0 = cosf(a0) * r0, y0 = sinf(a0) * r0;
    float z0 = sqrtf(fmaxf(0.02f, 1.0f - x0 * x0 - y0 * y0));
    float x1 = cosf(a1) * r1, y1 = sinf(a1) * r1;
    float z1 = sqrtf(fmaxf(0.02f, 1.0f - x1 * x1 - y1 * y1));

    float tx = -(y1 - y0);
    float ty =  (x1 - x0);
    float tlen = sqrtf(tx * tx + ty * ty) + 0.001f;
    tx /= tlen;
    ty /= tlen;

    // Graceful overall S-curve bow + delicate organic electric crackle (NOT harsh 90-deg zig-zags!)
    float bow1 = rand_f(-0.14f, 0.14f);
    float bow2 = rand_f(-0.06f, 0.06f);
    float walk = 0.0f;

    int16_t miny = H, maxy = 0;
    for (int i = 0; i < BOLT_PTS; i++) {
        float t = (float)i / (float)(BOLT_PTS - 1);
        float px = x0 + (x1 - x0) * t;
        float py = y0 + (y1 - y0) * t;
        float pz = z0 + (z1 - z0) * t;

        float env = sinf(t * 3.14159265f);
        walk = walk * 0.62f + rand_f(-0.024f, 0.024f);
        float off = (bow1 * env + bow2 * sinf(t * 6.2831853f) + walk * env);
        px += tx * off;
        py += ty * off;

        float len = sqrtf(px * px + py * py + pz * pz) + 0.0001f;
        px /= len;
        py /= len;
        int16_t sx = (int16_t)(CX + px * (float)EYE_R + 0.5f);
        int16_t sy = (int16_t)(CY + py * (float)EYE_R + 0.5f);
        b->x[i] = sx;
        b->y[i] = sy;
        if (sy < miny) miny = sy;
        if (sy > maxy) maxy = sy;
    }

    b->has_branch = ((fast_rand() & 1) == 0);
    if (b->has_branch) {
        int mid = BOLT_PTS / 2;
        float bx0 = ((float)b->x[mid] - CX) / (float)EYE_R;
        float by0 = ((float)b->y[mid] - CY) / (float)EYE_R;
        float bang = atan2f(by0 - y0, bx0 - x0) + (((fast_rand() & 1) ? 1.0f : -1.0f) * rand_f(0.35f, 0.75f));
        float blen = rand_f(0.14f, 0.24f);
        float bw = 0.0f;
        for (int i = 0; i < 7; i++) {
            float t = (float)i / 6.0f;
            bw = (i == 0) ? 0.0f : (bw * 0.6f + rand_f(-0.018f, 0.018f));
            float px = bx0 + cosf(bang) * blen * t - sinf(bang) * bw;
            float py = by0 + sinf(bang) * blen * t + cosf(bang) * bw;
            int16_t sx = (int16_t)(CX + px * (float)EYE_R + 0.5f);
            int16_t sy = (int16_t)(CY + py * (float)EYE_R + 0.5f);
            b->bx[i] = sx;
            b->by[i] = sy;
            if (sy < miny) miny = sy;
            if (sy > maxy) maxy = sy;
        }
    }

    b->min_y = miny - 5;
    b->max_y = maxy + 5;
}

static void build_luts(void) {
    // 1. Exact circular scanline bounds for 466x466 round AMOLED
    for (int y = 0; y <= H; y++) {
        int dy = y - CY;
        int rem = EYE_R2 - dy * dy;
        s_row_halfw[y] = (rem > 0) ? (uint16_t)sqrtf((float)rem) : 0;
    }

    // 2. Spherical Z LUT indexed by (r2 >> 5)
    for (int i = 0; i < R2_LUT_SIZE; i++) {
        int r2 = i << 5;
        if (r2 >= EYE_R2) {
            s_z_lut[i] = 0;
            continue;
        }
        int zi = (int)(sqrtf((float)(EYE_R2 - r2)) + 0.5f);
        if (zi > EYE_R) zi = EYE_R;
        s_z_lut[i] = (uint8_t)zi;
    }

    // 2b. Precomputed Camera-Space Translucent Glass Dome (118x118, 4px step):
    //     Bright backlit hot-magenta Fresnel rim + glossy milky-lavender curved glass shoulders
    //     + soft wet upper-left cornea sheen!
    for (int gy = 0; gy < DOME_W; gy++) {
        float dy = (float)(gy * 4 + 2 - CY);
        for (int gx = 0; gx < DOME_W; gx++) {
            float dx = (float)(gx * 4 + 2 - CX);
            float r  = sqrtf(dx * dx + dy * dy);
            float rn = r / (float)EYE_R;
            if (rn >= 1.0f) {
                s_dome_lut[gy * DOME_W + gx] = 0;
                continue;
            }
            float edge_taper = (rn > 0.975f) ? fmaxf(0.0f, 1.0f - (rn - 0.975f) / 0.025f) : 1.0f;

            // Broad luminous backlit violet-magenta Fresnel rim
            float fresnel = powf(fmaxf(0.0f, (rn - 0.56f) / 0.44f), 2.30f) * edge_taper;
            float adx = fabsf(dx);
            float rim_hemi = 0.72f + 0.14f * (adx / (float)EYE_R) - 0.08f * (dy / (float)EYE_R);
            if (rim_hemi < 0.52f) rim_hemi = 0.52f;
            if (rim_hemi > 1.0f)  rim_hemi = 1.0f;
            float add = fresnel * rim_hemi * 118.0f;

            // Crisp glossy thin glass rim sheen right along the outer glass curve (rn = 0.91..0.97)
            float d_edge = (rn - 0.94f) / 0.028f;
            float glass_edge = expf(-0.5f * d_edge * d_edge) * edge_taper;
            float top_left = fmaxf(0.25f, 0.65f - 0.35f * (dx + dy) / (float)EYE_R);
            add += glass_edge * top_left * 52.0f;

            // Soft curved milky-lavender glass reflections on left & right shoulders (close-up look!)
            float d_sh = (rn - 0.855f) / 0.088f;
            float sh = expf(-0.5f * d_sh * d_sh) * edge_taper;
            if (dy < 72.0f && dy > -145.0f && adx > 92.0f) {
                float sw = fminf(1.0f, (adx - 92.0f) / 125.0f);
                float vy = 1.0f - fabsf(dy + 34.0f) / 112.0f;
                if (vy < 0.0f) vy = 0.0f;
                add += sh * sw * smoothstep01(vy) * 44.0f;
            }
            s_dome_lut[gy * DOME_W + gx] = clamp_u8((int)(add + 0.5f));
        }
    }

    // 3. Exact 3D Geodesic Arc-Length Scale LUT: acos(qz/R) / sin(acos(qz/R)) * 256
    for (int i = 0; i < 512; i++) {
        int qz = i - 256;
        float cn = (float)qz / (float)EYE_R;
        if (cn >  0.9995f) cn =  0.9995f;
        if (cn < -0.92f)   cn = -0.92f;
        float theta = acosf(cn);
        float s = sinf(theta);
        float scale = (s < 0.002f) ? 1.0f : (theta / s);
        int sc = (int)(scale * 256.0f + 0.5f);
        if (sc > 960) sc = 960;
        s_geo_scale[i] = (uint16_t)sc;
    }

    // 4. High-res 64x64 1st-quadrant atan2 LUT (0..63 -> 0..pi/2, 2px precision -> silky smooth rays!)
    for (int qy = 0; qy < 64; qy++) {
        for (int qx = 0; qx < 64; qx++) {
            float a = (qx == 0 && qy == 0) ? 0.0f : atan2f((float)qy, (float)qx);
            int ai = (int)(a * (63.0f / 1.5707963f) + 0.5f);
            if (ai > 63) ai = 63;
            s_atan_q[(qy << 6) | qx] = (uint8_t)ai;
        }
    }

    // 5. Soft, painterly 360-degree radial corona wisps (NO harsh sea-urchin spikes!)
    //    Lower-frequency organic light plumes that blend smoothly like an airbrushed plasma halo
    //    (matches the dreamy glowing corona in splash_eye.jpg, velkoz.mp4, and the close-up!)
    for (int i = 0; i < 256; i++) {
        float ang = (float)i * (6.2831853f / 256.0f);
        float eq = fabsf(cosf(ang));
        float eq_env = 0.42f + 0.58f * powf(eq, 1.15f);

        // Smooth organic plasma plumes (gentle harmonics 9..27 -> silky feathered rays, zero aliasing!)
        float r_a = 0.0f;
        r_a += 0.40f * sinf(ang * 9.0f  + 0.3f);
        r_a += 0.34f * sinf(ang * 15.0f - 1.1f);
        r_a += 0.26f * sinf(ang * 23.0f + 2.3f);
        r_a = fmaxf(0.0f, r_a * 0.46f + 0.54f);
        r_a = powf(r_a, 1.45f) * eq_env;

        float r_b = 0.0f;
        r_b += 0.40f * sinf(ang * 12.0f + 1.8f);
        r_b += 0.34f * sinf(ang * 19.0f - 0.5f);
        r_b += 0.26f * sinf(ang * 29.0f + 0.9f);
        r_b = fmaxf(0.0f, r_b * 0.46f + 0.54f);
        r_b = powf(r_b, 1.60f) * eq_env;

        s_ray_profile[i] = clamp_u8((int)(r_a * 255.0f + 0.5f));
        s_ray_sharp[i]   = clamp_u8((int)(r_b * 255.0f + 0.5f));
    }

    // 6. 128x128 Silky Smoky Translucent Void Depth + Ultra-Subtle Organic Whisper (16 KB)
    //    Clean, dreamy, velvety clouds (NOT noisy, NOT busy Voronoi grid!)
    static constexpr int GRID = 4;
    float cx[GRID * GRID], cy[GRID * GRID];
    for (int gy = 0; gy < GRID; gy++) {
        for (int gx = 0; gx < GRID; gx++) {
            int idx = gy * GRID + gx;
            float jx = hash2_tile(gx, gy, 16, 16, 101u) * 0.78f + 0.11f;
            float jy = hash2_tile(gx, gy, 16, 16, 211u) * 0.78f + 0.11f;
            cx[idx] = ((float)gx + jx) / (float)GRID;
            cy[idx] = ((float)gy + jy) / (float)GRID;
        }
    }

    for (int y = 0; y < 128; y++) {
        float v = (float)y / 128.0f;
        for (int x = 0; x < 128; x++) {
            float u = (float)x / 128.0f;
            float wx = (fbm_tile(u, v, 2, 2, 3, 307u) - 0.5f) * 0.24f;
            float wy = (fbm_tile(u + 0.37f, v + 0.61f, 2, 2, 3, 409u) - 0.5f) * 0.24f;
            float cloud = fbm_tile(u + wx, v + wy, 2, 2, 3, 503u);
            cloud = smoothstep01((cloud - 0.14f) / 0.72f);

            float wu = u + wx * 0.75f;
            float wv = v + wy * 0.75f;
            wu -= floorf(wu);
            wv -= floorf(wv);

            float d1 = 9.0f, d2 = 9.0f;
            for (int k = 0; k < GRID * GRID; k++) {
                float dx = wu - cx[k];
                float dy = wv - cy[k];
                if (dx >  0.5f) dx -= 1.0f;
                if (dx < -0.5f) dx += 1.0f;
                if (dy >  0.5f) dy -= 1.0f;
                if (dy < -0.5f) dy += 1.0f;
                float d = sqrtf(dx * dx + dy * dy);
                if (d < d1) { d2 = d1; d1 = d; }
                else if (d < d2) { d2 = d; }
            }
            float vein = 1.0f - smoothstep01((d2 - d1) / 0.095f);

            // 88% silky translucent smoky clouds + 12% ultra-subtle organic whisper
            float combined = cloud * 0.88f + vein * 0.12f;
            s_void_tex[(y << 7) | x] = clamp_u8((int)(combined * 255.0f + 0.5f));
        }
    }

    // 7. Graceful smooth curved cat-eye almond slit (smooth rounded middle + sharp pointed tips!)
    //    and soft curved flare profile for Disintegration burst (NO harsh polygonal diamond!)
    for (int i = 0; i < 128; i++) {
        float t = (float)i / 127.0f;
        // Smooth curved lens/almond: round full curve at equator, tapering cleanly to sharp tips
        float almond = powf(fmaxf(0.0f, 1.0f - t * t), 1.15f);
        float burst_p = powf(fmaxf(0.0f, 1.0f - t * t), 1.55f);
        s_almond_prof[i]  = clamp_u8((int)(almond * 255.0f + 0.5f));
        s_diamond_prof[i] = clamp_u8((int)(burst_p * 255.0f + 0.5f));
    }

    // 8. Official Vel'Koz Void Palette (exact splash & close-up tones: smoky plum -> royal violet -> vivid magenta -> pale lavender -> pure white!)
    for (int i = 0; i < 256; i++) {
        if (i < 24) {
            float t = (float)i / 23.0f;
            s_void_pal[i] = lerp_rgb565_be(18, 3, 30, 52, 8, 84, t);
        } else if (i < 68) {
            float t = (float)(i - 24) / 44.0f;
            s_void_pal[i] = lerp_rgb565_be(52, 8, 84, 126, 16, 184, t);
        } else if (i < 128) {
            float t = (float)(i - 68) / 60.0f;
            s_void_pal[i] = lerp_rgb565_be(126, 16, 184, 224, 26, 242, t);
        } else if (i < 184) {
            float t = (float)(i - 128) / 56.0f;
            s_void_pal[i] = lerp_rgb565_be(224, 26, 242, 255, 96, 250, t);
        } else if (i < 230) {
            float t = (float)(i - 184) / 46.0f;
            s_void_pal[i] = lerp_rgb565_be(255, 96, 250, 255, 212, 255, t);
        } else {
            float t = (float)(i - 230) / 25.0f;
            s_void_pal[i] = lerp_rgb565_be(255, 212, 255, 255, 254, 255, t);
        }
    }

    // 9. Cinematic Camera-Space Anamorphic Lens Flare Palette (cool blue-violet tail -> pink -> blazing white)
    for (int i = 0; i < 64; i++) {
        if (i < 22) {
            float t = (float)i / 21.0f;
            s_flare_pal[i] = lerp_rgb565_be(42, 34, 152, 138, 102, 255, t);
        } else if (i < 46) {
            float t = (float)(i - 22) / 24.0f;
            s_flare_pal[i] = lerp_rgb565_be(138, 102, 255, 255, 168, 255, t);
        } else {
            float t = (float)(i - 46) / 17.0f;
            s_flare_pal[i] = lerp_rgb565_be(255, 168, 255, 255, 254, 255, t);
        }
    }
}

static void rebuild_slit_lut(int slit_len, int half_w_fp8, int burst_i) {
    if (slit_len > 120) slit_len = 120;
    if (slit_len < 30)  slit_len = 30;
    const int inv_len = (127 << 8) / slit_len;
    const int alm_w = 256 - ((burst_i * 100) >> 8);
    const int dia_w = (burst_i * 220) >> 8; // Graceful glowing expansion on burst (no angular polygon!)
    for (int ay = 0; ay < 128; ay++) {
        if (ay >= slit_len) {
            s_slit_hw[ay] = 0;
            continue;
        }
        int ti = (ay * inv_len) >> 8;
        if (ti > 127) ti = 127;
        int prof = ((int)s_almond_prof[ti] * alm_w + (int)s_diamond_prof[ti] * dia_w) >> 8;
        int wi = (half_w_fp8 * prof) >> 16;
        if (wi < 1) wi = 1;
        if (wi > 120) wi = 120;
        s_slit_hw[ay] = (uint8_t)wi;
    }
}

static void start_surge(void) {
    if (!s_eye.surge_active) {
        s_eye.surge_active = true;
        s_eye.surge_started_event = true;
        s_eye.surge_t = 0.0f;
        spawn_surface_bolt(1.0f);
        spawn_surface_bolt(0.85f);
    } else if (s_eye.surge_t > 0.75f) {
        s_eye.surge_t = 0.20f;
    }
}

void eye_velkoz_init(void) {
    build_luts();
    memset(&s_eye, 0, sizeof(s_eye));
    memset(s_bolts, 0, sizeof(s_bolts));
    s_eye.mode = VELKOZ_MODE_SCANNING;
    s_eye.pupil_w = 21.0f;
    s_eye.target_pupil_w = 21.0f;
    s_eye.next_gaze_ms = 2400;
    s_eye.next_micro_ms = 1600;
    s_eye.next_surge_ms = 7500;
    s_eye.next_bolt_ms = 1400;
    s_eye.out_brightness = 152;
    s_eye.cy = 256;
    s_eye.cp = 256;
    s_eye.slit_len = 94;
    s_eye.pupil_scr_x = CX;
    s_eye.pupil_scr_y = CY;
    rebuild_slit_lut(94, 21 << 8, 0);
}

void eye_velkoz_set_mode(VelkozMode mode) {
    s_eye.mode = mode;
    if (mode == VELKOZ_MODE_CENTERED) {
        s_eye.target_yaw = 0.0f;
        s_eye.target_pitch = 0.0f;
    }
    start_surge();
}

VelkozMode eye_velkoz_get_mode(void) {
    return s_eye.mode;
}

void eye_velkoz_trigger_surge(void) {
    start_surge();
}

bool eye_velkoz_consume_surge_started(void) {
    bool ev = s_eye.surge_started_event;
    s_eye.surge_started_event = false;
    return ev;
}

void eye_velkoz_set_audio_levels(uint8_t bass, uint8_t mid, uint8_t high) {
    s_eye.audio_bass_in = (float)bass * (1.0f / 255.0f);
    s_eye.audio_mid_in  = (float)mid  * (1.0f / 255.0f);
    s_eye.audio_high_in = (float)high * (1.0f / 255.0f);
}

uint8_t eye_velkoz_get_brightness(void) {
    return s_eye.out_brightness;
}

void eye_velkoz_update(uint32_t dt_ms, uint32_t now_ms, const TouchPoint *touch) {
    float dt = (float)dt_ms * 0.001f;
    if (dt > 0.08f) dt = 0.08f;

    bool touched = (touch != NULL && touch->pressed);

    // 1. Gaze target selection (Touch > Centered > Calm Analytical Void Observation)
    if (touched) {
        if (!s_eye.was_touched) {
            start_surge();
        }
        float nx = ((float)touch->lx - (float)CX) / (float)EYE_R;
        float ny = ((float)touch->ly - (float)CY) / (float)EYE_R;
        if (nx >  0.88f) nx =  0.88f;
        if (nx < -0.88f) nx = -0.88f;
        if (ny >  0.88f) ny =  0.88f;
        if (ny < -0.88f) ny = -0.88f;
        s_eye.target_yaw   = nx * 0.46f;
        s_eye.target_pitch = ny * 0.38f;
        s_eye.target_pupil_w = 17.0f;
        s_eye.next_gaze_ms = now_ms + 2800;
    } else if (s_eye.mode == VELKOZ_MODE_CENTERED) {
        s_eye.target_yaw = 0.0f;
        s_eye.target_pitch = 0.0f;
        s_eye.target_pupil_w = 21.0f;
    } else {
        bool frenzy = (s_eye.mode == VELKOZ_MODE_FRENZY);
        if (now_ms >= s_eye.next_gaze_ms) {
            float max_yaw   = frenzy ? 0.42f : 0.28f;
            float max_pitch = frenzy ? 0.30f : 0.20f;

            uint32_t r = fast_rand() % 100;
            if (r < 46) {
                s_eye.target_yaw   = rand_f(-0.04f, 0.04f);
                s_eye.target_pitch = rand_f(-0.03f, 0.03f);
                s_eye.target_pupil_w = rand_f(18.5f, 23.0f);
                s_eye.next_gaze_ms = now_ms + (uint32_t)rand_f(frenzy ? 1400.0f : 3600.0f,
                                                               frenzy ? 2800.0f : 6500.0f);
            } else {
                s_eye.target_yaw   = rand_f(-max_yaw, max_yaw);
                s_eye.target_pitch = rand_f(-max_pitch, max_pitch);
                s_eye.target_pupil_w = ((fast_rand() % 100) < 40) ? rand_f(15.0f, 18.5f)
                                                                  : rand_f(20.5f, 24.5f);
                s_eye.next_gaze_ms = now_ms + (uint32_t)rand_f(frenzy ? 900.0f : 2600.0f,
                                                               frenzy ? 2000.0f : 5000.0f);
            }
        } else if (now_ms >= s_eye.next_micro_ms) {
            float micro = frenzy ? 0.024f : 0.014f;
            s_eye.target_yaw   += rand_f(-micro, micro);
            s_eye.target_pitch += rand_f(-micro * 0.75f, micro * 0.75f);
            s_eye.next_micro_ms = now_ms + (uint32_t)rand_f(frenzy ? 900.0f : 2200.0f,
                                                            frenzy ? 1900.0f : 4200.0f);
        }
    }
    s_eye.was_touched = touched;

    // 2. Smooth, calm gliding 3D eyeball rotation
    float stiffness = touched ? 105.0f : ((s_eye.mode == VELKOZ_MODE_FRENZY) ? 68.0f : 28.0f);
    float damping   = touched ? 18.0f  : ((s_eye.mode == VELKOZ_MODE_FRENZY) ? 14.5f : 10.8f);

    float ay = (s_eye.target_yaw   - s_eye.yaw)   * stiffness - s_eye.vel_yaw   * damping;
    float ap = (s_eye.target_pitch - s_eye.pitch) * stiffness - s_eye.vel_pitch * damping;
    s_eye.vel_yaw   += ay * dt;
    s_eye.vel_pitch += ap * dt;
    s_eye.yaw       += s_eye.vel_yaw   * dt;
    s_eye.pitch     += s_eye.vel_pitch * dt;

    if (s_eye.yaw   >  0.50f) s_eye.yaw   =  0.50f;
    if (s_eye.yaw   < -0.50f) s_eye.yaw   = -0.50f;
    if (s_eye.pitch >  0.42f) s_eye.pitch =  0.42f;
    if (s_eye.pitch < -0.42f) s_eye.pitch = -0.42f;

    // 3. Periodic "Life Form Disintegration Ray" Surge Envelope (00:05-00:06 of WR render!)
    if (!s_eye.surge_active && now_ms >= s_eye.next_surge_ms) {
        start_surge();
    }

    if (s_eye.surge_active) {
        s_eye.surge_t += dt;
        const float t_charge = 0.26f;
        const float t_burst  = 0.34f;
        const float t_cool   = 1.35f;

        if (s_eye.surge_t < t_charge) {
            float u = s_eye.surge_t / t_charge;
            s_eye.charge_val = smoothstep01(u);
            s_eye.burst_val  = 0.0f;
            s_eye.bolt_val   = 0.45f * u;
        } else if (s_eye.surge_t < t_charge + t_burst) {
            float u = (s_eye.surge_t - t_charge) / t_burst;
            float peak = (u < 0.35f) ? smoothstep01(u / 0.35f) : 1.0f;
            s_eye.charge_val = 1.0f - u;
            s_eye.burst_val  = peak;
            s_eye.bolt_val   = 0.70f + 0.30f * peak;
            if ((fast_rand() % 5) == 0) spawn_surface_bolt(1.0f);
        } else if (s_eye.surge_t < t_charge + t_burst + t_cool) {
            float u = (s_eye.surge_t - (t_charge + t_burst)) / t_cool;
            s_eye.charge_val = 0.0f;
            s_eye.burst_val  = (u < 0.42f) ? (1.0f - smoothstep01(u / 0.42f)) : 0.0f;
            s_eye.bolt_val   = (1.0f - smoothstep01(u)) * 0.90f;
            if (u < 0.7f && (fast_rand() % 8) == 0) spawn_surface_bolt(0.85f * (1.0f - u));
        } else {
            s_eye.surge_active = false;
            s_eye.charge_val = 0.0f;
            s_eye.burst_val  = 0.0f;
            s_eye.bolt_val   = 0.0f;
            bool frenzy = (s_eye.mode == VELKOZ_MODE_FRENZY);
            s_eye.next_surge_ms = now_ms + (uint32_t)rand_f(frenzy ? 6000.0f : 11000.0f,
                                                            frenzy ? 10500.0f : 18000.0f);
        }
    } else {
        s_eye.charge_val = 0.0f;
        s_eye.burst_val  = 0.0f;
        s_eye.bolt_val   = 0.0f;
    }

    // 4. Crisp ambient 3D surface lightning tendrils arcing occasionally across the glass!
    if (now_ms >= s_eye.next_bolt_ms) {
        spawn_surface_bolt((s_eye.mode == VELKOZ_MODE_FRENZY) ? rand_f(0.65f, 0.95f)
                                                              : rand_f(0.45f, 0.78f));
        s_eye.next_bolt_ms = now_ms + (uint32_t)rand_f(
            (s_eye.mode == VELKOZ_MODE_FRENZY) ? 450.0f : 1100.0f,
            (s_eye.mode == VELKOZ_MODE_FRENZY) ? 1300.0f : 2900.0f);
    }
    for (int i = 0; i < MAX_BOLTS; i++) {
        if (s_bolts[i].active) {
            s_bolts[i].life -= dt;
            if (s_bolts[i].life <= 0.0f) {
                s_bolts[i].active = false;
            }
        }
    }

    // 4b. Real-time 3-band Voice Equalizer ballistics (instant syllable attack, snappy release)
    auto follow_eq = [&](float cur, float target) -> float {
        float rate = (target > cur) ? 34.0f : 11.5f;
        float step = fminf(1.0f, dt * rate);
        float next = cur + (target - cur) * step;
        return (next < 0.008f) ? 0.0f : next;
    };
    s_eye.eq_high_prev = s_eye.eq_high;
    s_eye.eq_bass = follow_eq(s_eye.eq_bass, s_eye.audio_bass_in);
    s_eye.eq_mid  = follow_eq(s_eye.eq_mid,  s_eye.audio_mid_in);
    s_eye.eq_high = follow_eq(s_eye.eq_high, s_eye.audio_high_in);

    float voice_env = fminf(1.0f, s_eye.eq_mid * 0.65f + s_eye.eq_bass * 0.35f + s_eye.eq_high * 0.20f);

    // Sharp vocal consonant / Void static peaks spark an electric surface tendril across the glass!
    if ((s_eye.eq_high - s_eye.eq_high_prev) > 0.24f && s_eye.eq_high > 0.45f && now_ms >= s_eye.next_voice_bolt_ms) {
        spawn_surface_bolt(0.55f + 0.40f * s_eye.eq_high);
        s_eye.next_voice_bolt_ms = now_ms + 280;
    }

    // 5. Breathing, silky internal plasma drift, and radial ray shimmer (NO conveyor-belt marching!)
    s_eye.breathe_phase = fmodf(s_eye.breathe_phase + dt * 1.10f, 6.2831853f);
    float breath = sinf(s_eye.breathe_phase);

    float flow_speed = 1.0f + s_eye.charge_val * 1.6f + s_eye.burst_val * 2.8f + voice_env * 1.4f;
    s_eye.plasma_t += dt * flow_speed;

    float desired_w = s_eye.target_pupil_w
                    + 1.4f * breath
                    - 8.0f * s_eye.charge_val
                    + 9.5f * s_eye.burst_val;
    if (desired_w < 10.5f) desired_w = 10.5f;
    if (desired_w > 36.0f) desired_w = 36.0f;
    s_eye.pupil_w += (desired_w - s_eye.pupil_w) * fminf(1.0f, dt * 10.0f);

    // Add direct instant-attack vocal syllable expansion onto the vertical almond slit!
    float eff_pupil_w = s_eye.pupil_w + 9.5f * s_eye.eq_mid + 2.5f * s_eye.eq_bass;
    if (eff_pupil_w > 38.0f) eff_pupil_w = 38.0f;

    s_eye.burst_i  = clamp_u8((int)(s_eye.burst_val * 255.0f + 0.5f));
    s_eye.charge_i = clamp_u8((int)(s_eye.charge_val * 255.0f + 0.5f));
    s_eye.voice_i  = clamp_u8((int)(voice_env * 255.0f + 0.5f));

    int slit_len = (int)(94.0f + 2.5f * breath + 16.0f * s_eye.burst_val + 11.0f * s_eye.eq_bass + 0.5f);
    s_eye.slit_len = slit_len;
    rebuild_slit_lut(slit_len, (int)(eff_pupil_w * 256.0f + 0.5f), s_eye.burst_i);

    // 6. Hardware AMOLED brightness envelope (pulses physically with Vel'Koz's voice!)
    float brig = 154.0f + 8.0f * breath + 32.0f * s_eye.charge_val + 101.0f * s_eye.burst_val
               + 20.0f * s_eye.bolt_val + 56.0f * voice_env;
    if (brig > 255.0f) brig = 255.0f;
    if (brig < 130.0f) brig = 130.0f;
    s_eye.out_brightness = (uint8_t)(brig + 0.5f);

    // 7. Pack fast integer rendering snapshot
    float cos_y = cosf(s_eye.yaw);
    float sin_y = sinf(s_eye.yaw);
    float cos_p = cosf(s_eye.pitch);
    float sin_p = sinf(s_eye.pitch);

    s_eye.cy = (int)(cos_y * 256.0f);
    s_eye.sy = (int)(sin_y * 256.0f);
    s_eye.cp = (int)(cos_p * 256.0f);
    s_eye.sp = (int)(sin_p * 256.0f);

    // Projected 2D screen position of the pupil center (0, 0, R) after inverse rotation
    // Note: qx = 0, qy = 0 at screen (dx, dy) = (R * sin_y * cos_p, R * sin_p)
    s_eye.pupil_scr_x = CX + (int)(sin_y * cos_p * (float)EYE_R + 0.5f);
    s_eye.pupil_scr_y = CY + (int)(sin_p * (float)EYE_R + 0.5f);

    // Continuous 1-pixel smooth drift for internal Void clouds
    s_eye.d1x_px = ((int)(s_eye.plasma_t * 10.0f)) & 255;
    s_eye.d1y_px = ((int)(s_eye.plasma_t * 13.0f)) & 255;

    // 360-degree Radial Corona Equalizer Plumes:
    //   - Primary plumes pump strongly with deep bass/vowels
    //   - Secondary out-of-phase plumes shimmer rapidly with vocal highs/consonants
    float pa = 0.90f + 0.24f * sinf(s_eye.plasma_t * 3.1f) + 0.85f * s_eye.burst_val
             + 1.15f * s_eye.eq_bass + 0.35f * s_eye.eq_mid;
    float pb = 0.82f + 0.28f * sinf(s_eye.plasma_t * 4.7f + 2.1f) + 0.80f * s_eye.burst_val
             + 1.25f * s_eye.eq_high + 0.45f * s_eye.eq_mid;
    s_eye.ray_pulse_a = (int)(pa * 256.0f);
    s_eye.ray_pulse_b = (int)(pb * 256.0f);

    // Straight camera-space optical anamorphic lens flare:
    // Acts as a sleek horizontal sci-fi vocalizer streak while speaking & erupts on burst!
    int voice_flare_i = clamp_u8((int)((s_eye.eq_mid * 0.55f + s_eye.eq_high * 0.65f) * 255.0f + 0.5f));
    s_eye.flare_half_h  = 6 + ((s_eye.burst_i * 18) >> 8) + ((s_eye.voice_i * 6) >> 8);
    s_eye.flare_gain    = 74 + ((s_eye.charge_i * 50) >> 8) + ((s_eye.burst_i * 181) >> 8)
                        + ((voice_flare_i * 135) >> 8);
    if (s_eye.flare_gain > 255) s_eye.flare_gain = 255;
    s_eye.flare_x_shift = (s_eye.burst_i > 72 || s_eye.voice_i > 120) ? 2 : 1;

    s_eye.base_boost = (int)(4.0f * breath + 16.0f * s_eye.charge_val
                           + 64.0f * s_eye.burst_val + 26.0f * voice_env) >> 1;
}

// Soft glowing electric tendril rasterizer clipped to the current DMA strip!
// Draws a delicate lavender-white core surrounded by a soft 3px glowing magenta plasma aura!
static void IRAM_ATTR draw_bolt_segment_in_strip(
    uint16_t *buf, int py_start, int strip_h,
    int x0, int y0, int x1, int y1, int alpha_i)
{
    int miny = (y0 < y1) ? y0 : y1;
    int maxy = (y0 > y1) ? y0 : y1;
    if (maxy < py_start - 2 || miny >= py_start + strip_h + 2) return;

    const uint16_t core_col  = rgb565_be(255, 198, 255);
    const uint16_t halo1_col = rgb565_be(224, 68, 255);
    const uint16_t halo2_col = rgb565_be(164, 28, 224);
    int core_a = (alpha_i * 3) >> 2;
    int h1_a   = alpha_i >> 1;
    int h2_a   = alpha_i >> 2;
    if (core_a > 6) core_a = 6;
    if (core_a < 1) core_a = 1;
    if (h1_a < 1) h1_a = 1;

    int dx = abs(x1 - x0);
    int dy = abs(y1 - y0);
    int sx = (x0 < x1) ? 1 : -1;
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx - dy;

    int x = x0, y = y0;
    const int steps = dx + dy + 1;
    for (int s = 0; s <= steps; s++) {
        if (y >= py_start && y < py_start + strip_h && x >= 2 && x < W - 2) {
            int hw = (int)s_row_halfw[y];
            if (x >= CX - hw && x <= CX + hw) {
                uint16_t *row_ptr = buf + (y - py_start) * PANEL_PHYS_W;
                row_ptr[x]     = screen_be_8(row_ptr[x],     core_col,  core_a);
                row_ptr[x - 1] = screen_be_8(row_ptr[x - 1], halo1_col, h1_a);
                row_ptr[x + 1] = screen_be_8(row_ptr[x + 1], halo1_col, h1_a);
                if (h2_a > 0) {
                    row_ptr[x - 2] = screen_be_8(row_ptr[x - 2], halo2_col, h2_a);
                    row_ptr[x + 2] = screen_be_8(row_ptr[x + 2], halo2_col, h2_a);
                }
                if (y > py_start) {
                    uint16_t *up = row_ptr - PANEL_PHYS_W;
                    up[x] = screen_be_8(up[x], halo1_col, h1_a);
                }
                if (y + 1 < py_start + strip_h) {
                    uint16_t *dn = row_ptr + PANEL_PHYS_W;
                    dn[x] = screen_be_8(dn[x], halo1_col, h1_a);
                }
            }
        }
        if (x == x1 && y == y1) break;
        int e2 = err << 1;
        if (e2 > -dy) { err -= dy; x += sx; }
        if (e2 <  dx) { err += dx; y += sy; }
    }
}

// ============================================================================
// Ultra-Fast -O3 Single-Pass True 3D Geodesic Sphere Strip Renderer
// ============================================================================
void IRAM_ATTR __attribute__((optimize("O3"))) eye_velkoz_render_strip(
    uint16_t *buf, int py_start, int strip_h, void *ctx)
{
    (void)ctx;

    const int cy_f       = s_eye.cy;
    const int sy_f       = s_eye.sy;
    const int cp_f       = s_eye.cp;
    const int sp_f       = s_eye.sp;
    const int slit_len   = s_eye.slit_len;
    const int d1x_px     = s_eye.d1x_px;
    const int d1y_px     = s_eye.d1y_px;
    const int ray_pa     = s_eye.ray_pulse_a;
    const int ray_pb     = s_eye.ray_pulse_b;
    const int burst_i    = s_eye.burst_i;
    const int voice_i    = s_eye.voice_i;
    const int base_boost = s_eye.base_boost;
    const int core_boost = (burst_i * 155 + voice_i * 120) >> 8;
    const int min_core_v = 54 + ((burst_i * 185 + voice_i * 115) >> 8);
    const int max_ray_v  = 68 + ((burst_i * 72 + voice_i * 72) >> 8);

    const int psx        = s_eye.pupil_scr_x;
    const int psy        = s_eye.pupil_scr_y;
    const int fl_hh      = s_eye.flare_half_h;
    const int fl_gain    = s_eye.flare_gain;
    const int fl_xsh     = s_eye.flare_x_shift;
    const int fl_y_inv   = (256 + fl_hh * 2) / (fl_hh * 4);

    const uint8_t  *z_lut     = s_z_lut;
    const uint16_t *geo_scale = s_geo_scale;
    const uint8_t  *atan_q    = s_atan_q;
    const uint8_t  *void_tex  = s_void_tex;
    const uint8_t  *ray_a_lut = s_ray_profile;
    const uint8_t  *ray_b_lut = s_ray_sharp;
    const uint8_t  *slit_hw   = s_slit_hw;
    const uint16_t *void_pal  = s_void_pal;
    const uint16_t *flare_pal = s_flare_pal;

    const int step_cy = cy_f << 1;
    const int step_sy = sy_f << 1;

    for (int row = 0; row < strip_h; row += 2) {
        const int py = py_start + row;
        uint16_t *dst0 = buf + row * PANEL_PHYS_W;

        const int halfw = (int)s_row_halfw[py];
        if (halfw <= 0) {
            memset(dst0, 0, PANEL_PHYS_W * sizeof(uint16_t));
            if (row + 1 < strip_h) {
                memset(dst0 + PANEL_PHYS_W, 0, PANEL_PHYS_W * sizeof(uint16_t));
            }
            continue;
        }

        const int xs = (CX - halfw) & ~1;
        const int xe = (CX + halfw + 1) & ~1;
        if (xs > 0) memset(dst0, 0, (size_t)xs * sizeof(uint16_t));
        if (xe < W) memset(dst0 + xe, 0, (size_t)(W - xe) * sizeof(uint16_t));

        const int dy   = py - CY;
        const int dy2  = dy * dy;
        const int y_cp = dy * cp_f;
        const int y_sp = dy * sp_f;
        const uint8_t *dome_row = s_dome_lut + (py >> 2) * DOME_W;

        int dx   = xs - CX;
        int r2   = dx * dx + dy2;
        int x_cy = dx * cy_f;
        int x_sy = dx * sy_f;

        uint32_t *dst32 = (uint32_t *)(dst0 + xs);
        const int pairs = (xe - xs) >> 1;

        int prev_lum = 0;
        int px_cur   = xs;

        for (int p = 0; p < pairs; p++, r2 += (dx << 2) + 4, dx += 2, px_cur += 2, x_cy += step_cy, x_sy += step_sy) {
            if (r2 >= EYE_R2) {
                dst32[p] = 0;
                prev_lum = 0;
                continue;
            }

            // 1. Exact 3D Spherical Rotation -> (qx, qy, qz) on unit eyeball sphere
            const int z  = (int)z_lut[r2 >> 5];
            const int qx = (x_cy - z * sy_f) >> 8;
            const int rz = (x_sy + z * cy_f) >> 8;
            const int qy = (y_cp - rz * sp_f) >> 8;
            const int qz = (y_sp + rz * cp_f) >> 8;

            // 2. EXACT Geodesic Arc-Length Sphere Projection (sx, sy)
            int qz_idx = qz + 256;
            if (qz_idx < 0) qz_idx = 0;
            if (qz_idx > 511) qz_idx = 511;
            const int gs = (int)geo_scale[qz_idx];
            const int sx = (qx * gs) >> 8;
            const int sy = (qy * gs) >> 8;

            const int ax = (sx < 0) ? -sx : sx;
            const int ay = (sy < 0) ? -sy : sy;

            // 3. Silky translucent smoky Void interior depth (rigidly mapped on 3D sphere!)
            const int u1 = ((sx + d1x_px) >> 1) & 127;
            const int v1 = ((sy + d1y_px) >> 1) & 127;
            const int cld = (int)void_tex[(v1 << 7) | u1];

            // 4. Vertical Pointed Almond Slit + True 360-deg Radial Needle-Ray Corona!
            int d_slit;
            if (ay < slit_len) {
                d_slit = ax - (int)slit_hw[ay];
            } else {
                const int dt = ay - slit_len;
                d_slit = (ax > dt) ? (ax + (dt >> 1)) : (dt + (ax >> 1));
            }

            int lum;
            if (d_slit <= 0) {
                // INSIDE THE VERTICAL ALMOND SLIT (exact splash_eye.jpg & close-up!):
                // Crisp blazing pure-white outline (~4px), dropping smoothly into a
                // deep smoky plum-violet hollow center core!
                const int depth_in = -d_slit;
                if (depth_in <= 4) {
                    lum = 255;
                } else {
                    int core = 255 - (depth_in - 4) * 18 + core_boost;
                    if (core < min_core_v) core = min_core_v;
                    core += (cld - 128) >> 4;
                    lum = core;
                }
            } else {
                // Smooth velvety magenta aura hugging the almond contour -> rich dark purple interior!
                int aura;
                if (d_slit < 5) {
                    aura = 255 - d_slit * 11;                  // 255 -> 200 crisp blazing slit edge
                } else if (d_slit < 28) {
                    aura = 200 - (((d_slit - 5) * 19) >> 2);   // 200 -> 91 dreamy luminous orchid-pink glow
                } else if (d_slit < 74) {
                    aura = 91 - (((d_slit - 28) * 10) >> 3);   // 91 -> 34 fades smoothly into translucent bowl
                } else {
                    aura = 34;                                 // Lush deep translucent Void-purple interior
                }

                // Soft, dreamy feathered radial corona wisps blending smoothly into the magenta halo!
                // (No hard clipped white spikes — silky airbrushed light plumes!)
                int ray_add = 0;
                if (d_slit < 74) {
                    int qx_a = ax >> 1;
                    int qy_a = ay >> 1;
                    if (qx_a > 63) qx_a = 63;
                    if (qy_a > 63) qy_a = 63;
                    int ang = (int)atan_q[(qy_a << 6) | qx_a];
                    if (sx < 0) ang = 127 - ang;
                    if (sy < 0) ang = 255 - ang;

                    // Combined soft angular plume strength (0..360 when voice or burst peaks!)
                    int plume = (((int)ray_a_lut[ang] * ray_pa) + ((int)ray_b_lut[ang] * ray_pb)) >> 9;
                    if (plume > 360) plume = 360;

                    // Soft radial reach ~26..48px at rest, pulsing outward up to ~59px with voice EQ!
                    int reach = 14 + (plume >> 3);
                    if (d_slit < reach) {
                        int rem = reach - d_slit;
                        // Gentle velvety glow — bright orchid-white near slit, melting into magenta mist!
                        ray_add = (rem * rem) >> 4;
                        if (ray_add > max_ray_v) ray_add = max_ray_v;
                    }
                }

                // Soft starburst radial bloom during Disintegration burst (matches 00:05 WR render!)
                if (burst_i > 12) {
                    int r_approx = (ax > ay) ? (ax + ((ay * 3) >> 3)) : (ay + ((ax * 3) >> 3));
                    if (r_approx < 150) {
                        int b_glow = ((150 - r_approx) * burst_i) >> 8;
                        aura += b_glow;
                    }
                }

                // Delicate thin vertical glowing filament off the pointed top & bottom slit tips
                if (ay >= slit_len && ay < slit_len + 38 && ax < 4) {
                    int seam = ((4 - ax) * (38 - (ay - slit_len))) >> 1;
                    if (seam > 95) seam = 95;
                    aura += seam;
                }

                // Soft moody upper shadow recesses & warm glowing lower bowl on the 3D sphere
                int shade = (sy > 16) ? (((sy - 16) >> 3) < 28 ? ((sy - 16) >> 3) : 28) : 0;
                if (sy < 22 && sy > -145 && ax > 28 && ax < 155) {
                    int dsx = ax - 84;
                    int dsy = sy + 54;
                    int sr  = dsx * dsx + dsy * dsy;
                    if (sr < 4200) shade -= (4200 - sr) >> 7;
                }

                // Silky smoky translucent depth (subtle & glassy, zero noisy blotches!)
                int cloud_mod = ((cld - 118) * 5) >> 4;
                if (d_slit < 12) {
                    cloud_mod = (cloud_mod * d_slit) >> 4;
                }

                lum = aura + ray_add + cloud_mod + shade + base_boost;
                if (lum < 14) lum = 14;
            }

            // 5. Camera-space BRIGHT Backlit Fresnel Rim + Glossy Glass Shoulders (1 byte load!)
            lum += (int)dome_row[px_cur >> 2];

            const int cur_lum = clamp_u8(lum);
            const int mid_lum = (p == 0) ? cur_lum : ((prev_lum + cur_lum) >> 1);
            dst32[p] = (uint32_t)void_pal[mid_lum] | ((uint32_t)void_pal[cur_lum] << 16);
            prev_lum = cur_lum;
        }

        // Fast 32-bit row duplication for py + 1
        if (row + 1 < strip_h) {
            memcpy(dst0 + PANEL_PHYS_W, dst0, PANEL_PHYS_W * sizeof(uint16_t));
        }

        // 6. Razor-Thin Camera-Space Optical Anamorphic Lens Flare (straight horizontal through pupil!)
        //    Applied at FULL 1px vertical resolution only on the narrow band |py - psy| < fl_hh!
        for (int sub = 0; sub < 2 && (row + sub) < strip_h; sub++) {
            const int fy_abs = abs((py + sub) - psy);
            if (fy_abs < fl_hh) {
                uint16_t *f_dst = buf + (row + sub) * PANEL_PHYS_W;
                const int hw_f = (int)s_row_halfw[py + sub];
                const int fxs  = CX - hw_f;
                const int fxe  = CX + hw_f;
                const int fy_w = fl_hh - fy_abs;
                // Sharpen vertical core so resting flare is a razor-thin optical glint!
                const int v_mul = (fy_w * fy_w * fl_y_inv) / fl_hh;
                for (int x = fxs; x <= fxe; x++) {
                    int adx = abs(x - psx);
                    int f_str = fl_gain - (adx >> fl_xsh);
                    if (f_str > 0) {
                        int f_idx = (f_str * v_mul) >> 8;
                        if (f_idx > 63) f_idx = 63;
                        if (f_idx > 3) {
                            f_dst[x] = screen_be_8(f_dst[x], flare_pal[f_idx], (f_idx >> 3) + 1);
                        }
                    }
                }
            }
        }
    }

    // 7. Overlay crisp 1-pixel procedural 3D curved electric lightning tendrils on the glass!
    for (int i = 0; i < MAX_BOLTS; i++) {
        const SurfaceBolt *b = &s_bolts[i];
        if (!b->active) continue;
        if (b->max_y < py_start || b->min_y >= py_start + strip_h) continue;

        float fade = b->life / b->max_life;
        // Quick electric flicker envelope
        int alpha_i = (int)(fade * b->intensity * 9.0f + 0.5f);
        if (alpha_i < 1) continue;

        for (int s = 0; s < BOLT_PTS - 1; s++) {
            // Taper lightning brightness softly at both ends so arcs melt into the glass!
            int end_dist = (s < (BOLT_PTS - 2 - s)) ? s : (BOLT_PTS - 2 - s);
            int seg_a = (end_dist < 2) ? ((alpha_i * (end_dist + 1)) / 3) : alpha_i;
            if (seg_a < 1) seg_a = 1;
            draw_bolt_segment_in_strip(buf, py_start, strip_h,
                                       b->x[s], b->y[s], b->x[s + 1], b->y[s + 1], seg_a);
        }
        if (b->has_branch) {
            for (int s = 0; s < 6; s++) {
                int seg_a = (alpha_i * (6 - s)) / 8;
                if (seg_a < 1) seg_a = 1;
                draw_bolt_segment_in_strip(buf, py_start, strip_h,
                                           b->bx[s], b->by[s], b->bx[s + 1], b->by[s + 1], seg_a);
            }
        }
    }
}

#endif // EYE_TARGET_VELKOZ
