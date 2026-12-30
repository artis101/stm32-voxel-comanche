#include "terrain_gen.h"

#define PI_F     3.14159265359f
#define TWO_PI_F 6.28318530718f

static inline float t_abs(float x) {
    return x >= 0.0f ? x : -x;
}

static inline float t_clamp(float x, float lo, float hi) {
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

static inline float t_sqrt(float x) {
    if (x <= 0.0f) return 0.0f;
#if defined(__arm__) && defined(__ARM_FP)
    float y;
    __asm__("vsqrt.f32 %0, %1" : "=t"(y) : "t"(x));
    return y;
#else
    float g = x * 0.5f;
    if (g < 1.0f) g = 1.0f;
    for (int i = 0; i < 8; i++) {
        g = 0.5f * (g + x / g);
    }
    return g;
#endif
}

static inline float t_sin(float x) {
    int k = (int)(x * (1.0f / TWO_PI_F) + (x >= 0.0f ? 0.5f : -0.5f));
    x -= (float)k * TWO_PI_F;
    if (x >  1.57079632679f) x =  PI_F - x;
    if (x < -1.57079632679f) x = -PI_F - x;
    float x2 = x * x;
    return x * (1.0f - x2 * (0.16666667f - x2 * (0.00833333f - x2 * 0.00019841f)));
}

static inline uint16_t t_rgb565_u8(int r, int g, int b) {
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return (uint16_t)(((uint16_t)(r >> 3) << 11) |
                      ((uint16_t)(g >> 2) << 5)  |
                      ((uint16_t)(b >> 3)));
}

static inline uint32_t rng_next(uint32_t *state) {
    uint32_t x = *state;
    if (x == 0U) x = 0x19920901U;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

/* Periodic 2D value noise on a 256x256 torus.
 * freq_shift: 1->2, 2->4, 3->8, 4->16 */
static inline float noise2d_periodic(const uint8_t *perm, int x, int y,
                                     int freq_shift, uint8_t seed_salt) {
    int cell_shift = 8 - freq_shift;
    int freq_mask  = (1 << freq_shift) - 1;
    int cell_mask  = (1 << cell_shift) - 1;
    float inv_cell = 1.0f / (float)(1 << cell_shift);

    int ix0 = (x >> cell_shift) & freq_mask;
    int iy0 = (y >> cell_shift) & freq_mask;
    int ix1 = (ix0 + 1) & freq_mask;
    int iy1 = (iy0 + 1) & freq_mask;

    float tx = (float)(x & cell_mask) * inv_cell;
    float ty = (float)(y & cell_mask) * inv_cell;
    /* Quintic smoothstep (6t^5 - 15t^4 + 10t^3) for C2-smooth rounded domes! */
    float sx = tx * tx * tx * (tx * (tx * 6.0f - 15.0f) + 10.0f);
    float sy = ty * ty * ty * (ty * (ty * 6.0f - 15.0f) + 10.0f);

    uint8_t py0 = perm[(iy0 + seed_salt) & 255];
    uint8_t py1 = perm[(iy1 + seed_salt) & 255];
    float v00 = (float)perm[(ix0 + py0) & 255];
    float v10 = (float)perm[(ix1 + py0) & 255];
    float v01 = (float)perm[(ix0 + py1) & 255];
    float v11 = (float)perm[(ix1 + py1) & 255];

    float a = v00 + (v10 - v00) * sx;
    float b = v01 + (v11 - v01) * sx;
    return (a + (b - a) * sy) * (1.0f / 255.0f);
}

static inline float dist_wrap_256(float a, float b) {
    float d = t_abs(a - b);
    return (d > 128.0f) ? (256.0f - d) : d;
}

/* Separable toroidal 1-2-1 smoothing pass using a 256-byte line buffer */
static void smooth_heightmap_toroidal(uint8_t *hm) {
    uint8_t line[256];

    for (int y = 0; y < 256; y++) {
        uint8_t *row = &hm[y << 8];
        for (int x = 0; x < 256; x++) {
            uint32_t sum = (uint32_t)row[(x - 1) & 255] +
                           ((uint32_t)row[x] << 1) +
                           (uint32_t)row[(x + 1) & 255];
            line[x] = (uint8_t)((sum + 2U) >> 2);
        }
        for (int x = 0; x < 256; x++) row[x] = line[x];
    }

    for (int x = 0; x < 256; x++) {
        for (int y = 0; y < 256; y++) {
            uint32_t sum = (uint32_t)hm[(((y - 1) & 255) << 8) | x] +
                           ((uint32_t)hm[(y << 8) | x] << 1) +
                           (uint32_t)hm[(((y + 1) & 255) << 8) | x];
            line[y] = (uint8_t)((sum + 2U) >> 2);
        }
        for (int y = 0; y < 256; y++) hm[(y << 8) | x] = line[y];
    }
}

typedef struct {
    uint8_t r, g, b;
} RGB8;

/* Smoothly graduated biome palette: zero hard horizontal seams! */
typedef struct {
    const char *name;
    RGB8 fog, glint, sun_core, sun_halo;
    RGB8 sky_top, sky_mid, sky_hor;
    RGB8 water_d, water_m, water_l;
    RGB8 bank_d,  bank_m,  bank_l;   /* band 2: canyon gorge wall / bank */
    RGB8 val_d,   val_m,   val_l;    /* band 3: lush green valley floor */
    RGB8 trans_d, trans_m, trans_l;  /* band 7: olive/moss transition */
    RGB8 hill_d,  hill_m,  hill_l;   /* band 11: warm brown rounded hill domes */
    RGB8 ridge_d, ridge_m, ridge_l;  /* band 15: weathered high ridges */
} BiomeDef;

static const BiomeDef g_biomes[NUM_BIOMES] = {
    { /* SEC 01: Classic Comanche Valley (emerald floor, rounded brown hills, turquoise gorge) */
        "SEC 01 VALLEY",
        {178,198,224}, {180,236,248}, {255,250,214}, {244,212,156},
        { 90,130,204}, {132,168,222}, {178,198,224},
        { 14, 62, 74}, { 16,118,128}, { 38,166,172},
        { 34, 52, 30}, { 64, 96, 44}, {104,134, 68}, /* blends seamlessly into valley */
        { 26, 54, 22}, { 56,104, 34}, { 98,144, 54},
        { 38, 48, 24}, { 80, 88, 42}, {122,124, 64},
        { 46, 34, 24}, { 98, 74, 50}, {148,116, 80},
        { 68, 56, 44}, {126,106, 84}, {176,154,126},
    },
    { /* SEC 02: Red Rock Canyon (terracotta domes, warm desert floor, oasis river) */
        "SEC 02 CANYON",
        {238,190,152}, {255,238,196}, {255,248,200}, {255,176,106},
        { 86, 60,122}, {198,124, 96}, {238,190,152},
        { 16, 58, 74}, { 28,112,130}, { 64,166,176},
        { 72, 48, 30}, {138, 92, 54}, {188,132, 82}, /* blends seamlessly into valley */
        { 78, 52, 30}, {148, 98, 56}, {198,142, 88},
        { 76, 44, 28}, {152, 88, 52}, {204,132, 82},
        { 72, 36, 26}, {148, 76, 48}, {206,118, 78},
        { 98, 66, 48}, {182,130, 94}, {232,182,140},
    },
    { /* SEC 03: Arctic Fjord (smooth rolling snow domes, slate basins, icy water) */
        "SEC 03 ARCTIC",
        {188,214,238}, {232,248,255}, {244,252,255}, {160,214,250},
        { 40, 74,132}, {112,158,208}, {188,214,238},
        { 10, 32, 62}, { 24, 68,116}, { 58,132,180},
        { 48, 64, 84}, { 98,124,152}, {156,184,212}, /* blends seamlessly into basin */
        { 48, 64, 84}, { 98,124,152}, {156,184,212},
        { 68, 88,112}, {128,156,186}, {188,212,234},
        { 94,116,144}, {164,190,216}, {224,238,250},
        {118,142,172}, {194,216,238}, {250,254,255},
    },
    { /* SEC 04: Volcanic Caldera (obsidian domes, glowing molten lava gorge) */
        "SEC 04 MAGMA",
        {138, 62, 54}, {255,244,140}, {255,212,120}, {255, 96, 36},
        { 28, 16, 44}, { 98, 36, 48}, {138, 62, 54},
        {162, 26,  6}, {242,108, 14}, {255,232,110},
        { 32, 20, 20}, { 68, 44, 40}, {118, 74, 62}, /* smooth dark basalt -> valley (no orange fence!) */
        { 30, 22, 24}, { 64, 46, 44}, {114, 76, 66},
        { 38, 28, 28}, { 80, 56, 52}, {138, 90, 76},
        { 46, 34, 34}, { 96, 68, 60}, {158,108, 90},
        { 64, 52, 52}, {128, 98, 90}, {192,150,136},
    },
};

static inline RGB8 lerp_rgb(RGB8 a, RGB8 b, int t, int max_t) {
    return (RGB8){
        (uint8_t)(a.r + ((b.r - a.r) * t) / max_t),
        (uint8_t)(a.g + ((b.g - a.g) * t) / max_t),
        (uint8_t)(a.b + ((b.b - a.b) * t) / max_t),
    };
}

static void fill_ramp(uint16_t *pal, int band, RGB8 dark, RGB8 mid, RGB8 lit) {
    uint16_t *dst = &pal[band * 16];
    for (int s = 0; s < 16; s++) {
        RGB8 c = (s < 8) ? lerp_rgb(dark, mid, s, 8) : lerp_rgb(mid, lit, s - 8, 7);
        dst[s] = t_rgb565_u8(c.r, c.g, c.b);
    }
}

static void build_biome(uint32_t biome_id, uint16_t *pal, BiomeConfig *out) {
    const BiomeDef *d = &g_biomes[biome_id % NUM_BIOMES];
    out->name        = d->name;
    out->fog_color   = t_rgb565_u8(d->fog.r, d->fog.g, d->fog.b);
    out->glint_color = t_rgb565_u8(d->glint.r, d->glint.g, d->glint.b);
    out->sun_core    = t_rgb565_u8(d->sun_core.r, d->sun_core.g, d->sun_core.b);
    out->sun_halo    = t_rgb565_u8(d->sun_halo.r, d->sun_halo.g, d->sun_halo.b);

    for (int i = 0; i < 240; i++) {
        RGB8 c = (i < 130) ? lerp_rgb(d->sky_top, d->sky_mid, i, 130)
                           : lerp_rgb(d->sky_mid, d->sky_hor, i - 130, 109);
        out->sky_lut[i] = t_rgb565_u8(c.r, c.g, c.b);
    }

    /* Bands 0..1: turquoise river / molten lava */
    fill_ramp(pal, 0, d->water_d, d->water_m, d->water_l);
    fill_ramp(pal, 1, d->water_d, d->water_m, d->water_l);
    /* Band 2: canyon gorge wall / bank */
    fill_ramp(pal, 2, d->bank_d, d->bank_m, d->bank_l);
    /* Bands 3..7: smooth interpolation from valley floor -> olive transition */
    for (int b = 3; b <= 7; b++) {
        int t = b - 3;
        fill_ramp(pal, b,
                  lerp_rgb(d->val_d, d->trans_d, t, 4),
                  lerp_rgb(d->val_m, d->trans_m, t, 4),
                  lerp_rgb(d->val_l, d->trans_l, t, 4));
    }
    /* Bands 8..11: smooth interpolation from olive transition -> brown hill domes */
    for (int b = 8; b <= 11; b++) {
        int t = b - 7;
        fill_ramp(pal, b,
                  lerp_rgb(d->trans_d, d->hill_d, t, 4),
                  lerp_rgb(d->trans_m, d->hill_m, t, 4),
                  lerp_rgb(d->trans_l, d->hill_l, t, 4));
    }
    /* Bands 12..15: smooth interpolation from brown hill domes -> pale high ridges */
    for (int b = 12; b <= 15; b++) {
        int t = b - 11;
        fill_ramp(pal, b,
                  lerp_rgb(d->hill_d, d->ridge_d, t, 4),
                  lerp_rgb(d->hill_m, d->ridge_m, t, 4),
                  lerp_rgb(d->hill_l, d->ridge_l, t, 4));
    }
}

void terrain_generate(uint8_t *heightmap,
                      uint8_t *shademap_packed,
                      uint16_t *palette256,
                      BiomeConfig *out_biome,
                      uint32_t biome_id,
                      uint32_t seed) {
    uint8_t perm[256];
    uint32_t rng = seed ? seed : 0x19920901U;
    for (int i = 0; i < 256; i++) perm[i] = (uint8_t)i;
    for (int i = 255; i > 0; i--) {
        int j = (int)(rng_next(&rng) % (uint32_t)(i + 1));
        uint8_t tmp = perm[i];
        perm[i] = perm[j];
        perm[j] = tmp;
    }

    float p1 = (float)(rng_next(&rng) & 255U) * (TWO_PI_F / 256.0f);
    float p2 = (float)(rng_next(&rng) & 255U) * (TWO_PI_F / 256.0f);
    float p3 = (float)(rng_next(&rng) & 255U) * (TWO_PI_F / 256.0f);

    uint32_t b = biome_id % NUM_BIOMES;

    /* Narrow sinuous winding river gorge (matches Comanche reference) */
    float rx1[256];
    float cw1[256];
    for (int i = 0; i < 256; i++) {
        float ang = (float)i * (TWO_PI_F / 256.0f);
        rx1[i] = 128.0f + 44.0f * t_sin(ang + p1) + 16.0f * t_sin(ang * 2.0f + p2);
        cw1[i] = 11.5f + 3.5f * t_sin(ang * 3.0f + p3);
    }

    /* Pass 1: pure smooth low-frequency fBm — ZERO ridged spikes, ZERO n32/n64! */
    for (int y = 0; y < 256; y++) {
        float rxc = rx1[y];
        float w1  = cw1[y];
        float inv_w1_2 = 1.0f / (w1 * w1);
        uint8_t *hrow = &heightmap[y << 8];

        for (int x = 0; x < 256; x++) {
            float n2  = noise2d_periodic(perm, x, y, 1,  7);
            float n4  = noise2d_periodic(perm, x, y, 2, 29);
            float n8  = noise2d_periodic(perm, x, y, 3, 67);
            float n16 = noise2d_periodic(perm, x, y, 4, 113);

            float fbm = n2 * 0.34f + n4 * 0.42f + n8 * 0.18f + n16 * 0.06f;

            /* Smooth S-curve creates wide green valleys + broad rounded hill domes */
            float t = t_clamp((fbm - 0.24f) * 1.92f, 0.0f, 1.0f);
            float hill = t * t * (3.0f - 2.0f * t);
            /* Slight bias keeps valley floors spacious and hilltops plump & rounded */
            float h = 0.20f + 0.78f * (hill * hill * 0.55f + hill * 0.45f);

            /* Gentle mesa plateau flattening in Red Rock Canyon */
            if (b == 1U && h > 0.78f) {
                h = 0.78f + (h - 0.78f) * 0.22f;
            }

            /* Narrow winding river canyon gorge sliced smoothly through the hills */
            float dx = dist_wrap_256((float)x, rxc);
            float d2 = dx * dx * inv_w1_2;
            float gorge = d2 / (0.85f + d2);
            h = h * (0.04f + 0.96f * gorge);

            int hi = (int)(h * 224.0f);
            if (hi < 0) hi = 0;
            else if (hi > 220) hi = 220;
            hrow[x] = (uint8_t)hi;
        }
    }

    /* Four passes of toroidal smoothing -> velvety rounded Comanche domes!
     * Keep the riverbed continuously below TERRAIN_WATER_LEVEL (28) so bilinear
     * water-plane intersection in voxel_asm.S produces razor-smooth shorelines. */
    smooth_heightmap_toroidal(heightmap);
    smooth_heightmap_toroidal(heightmap);
    smooth_heightmap_toroidal(heightmap);
    smooth_heightmap_toroidal(heightmap);

    for (int i = 0; i < 65536; i++) {
        if (heightmap[i] > 220U) {
            heightmap[i] = 220U;
        }
    }

    /* Pass 2: Smooth directional dome shading + 36-step soft ray-cast shadows */
    const float lx = -0.64f, ly = -0.52f, lz = 0.56f;

    for (int y = 0; y < 256; y++) {
        int ym = (y - 1) & 255;
        int yp = (y + 1) & 255;
        uint8_t *srow = &shademap_packed[y << 7];

        for (int x = 0; x < 256; x++) {
            int xm = (x - 1) & 255;
            int xp = (x + 1) & 255;
            int h0 = (int)heightmap[(y << 8) | x];
            int ray_start_h = (h0 < TERRAIN_WATER_LEVEL) ? TERRAIN_WATER_LEVEL : h0;

            /* 36-step soft shadow ray along (-1, -1) toward sun */
            int max_occ = 0;
            for (int step = 2; step <= 38; step++) {
                int sx = (x - step) & 255;
                int sy = (y - step) & 255;
                int ray_h = ray_start_h + step;
                int diff = (int)heightmap[(sy << 8) | sx] - ray_h;
                if (diff > max_occ) {
                    max_occ = diff;
                    if (max_occ >= 18) {
                        max_occ = 18;
                        break;
                    }
                }
            }
            float shadow = 1.0f - (float)max_occ * (0.48f / 18.0f);

            /* Very subtle micro-texture (no vertical striping!) */
            uint8_t mn = perm[(x * 3 + perm[(y * 5) & 255]) & 255];
            float jitter = ((float)mn * (1.0f / 255.0f) - 0.5f) * 0.08f;

            float shade_f;
            if (h0 <= TERRAIN_WATER_LEVEL) {
                /* Continuous depth directly from smooth underwater heightfield */
                float depth = t_clamp((float)(TERRAIN_WATER_LEVEL - h0) * (1.0f / 22.0f), 0.0f, 1.0f);
                if (b == 3U) {
                    /* Magma: hot glowing core in the deep center, cooler edges */
                    shade_f = (0.30f + 0.66f * depth + jitter * 0.5f);
                } else {
                    /* Rivers: bright shallow banks fading smoothly to deep center */
                    shade_f = (0.78f - 0.42f * depth + jitter * 0.4f) * (0.64f + 0.36f * shadow);
                }
            } else {
                float dhdx = (float)((int)heightmap[(y << 8) | xp] - (int)heightmap[(y << 8) | xm]) * 0.85f;
                float dhdy = (float)((int)heightmap[(yp << 8) | x] - (int)heightmap[(ym << 8) | x]) * 0.85f;
                float nx = -dhdx, ny = -dhdy, nz = 1.4f;
                float nlen = t_sqrt(nx * nx + ny * ny + nz * nz);
                float ndl = t_clamp((nx * lx + ny * ly + nz * lz) / nlen, 0.0f, 1.0f);
                shade_f = (0.24f + 0.82f * ndl) * shadow + jitter;
            }

            int si = (int)(t_clamp(shade_f, 0.0f, 1.0f) * 15.0f + 0.5f);
            if (si < 0) si = 0;
            if (si > 15) si = 15;

            if ((x & 1) == 0) {
                srow[x >> 1] = (uint8_t)si;
            } else {
                srow[x >> 1] |= (uint8_t)(si << 4);
            }
        }
    }

    build_biome(biome_id, palette256, out_biome);
}
