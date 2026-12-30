#include <stdint.h>
#include "regs.h"
#include "system.h"
#include "lcd.h"
#include "fmath.h"
#include "terrain_gen.h"
#include "font8x8.h"
#include "game.h"
#include "cockpit.h"

#define NEAR_STEPS 34U
#define FAR_STEPS  46U
#define NUM_STEPS  (NEAR_STEPS + FAR_STEPS)
#define HUD_BYTES  (VIEW_H / 8) /* 24 bytes per vertical column (192 px tall) */
#define BANNER_BYTES (LCD_H / 8) /* 30 bytes for full-screen sector banner */
#define HUD_COLOR  0x07E0      /* Bright phosphor RAH-66 green */
#define HUD_SHAD   0x00C0      /* Dark green-black drop shadow for crisp contrast */
#define SECTOR_MS  45000U      /* Max time per sector if enemies remain */

/* Must match src/voxel_asm.S offsets byte-for-byte (52 bytes)! */
typedef struct {
    int32_t  u;              /* +0  */
    int32_t  v;              /* +4  */
    int32_t  du_q;           /* +8  : quarter-voxel step dU = du/4 */
    int32_t  dv_q;           /* +12 : quarter-voxel step dV = dv/4 */
    int32_t  cam_h_q8;       /* +16 : Q8 camera altitude (cam_h * 256) */
    int32_t  horizon;        /* +20 */
    const uint32_t *steps;   /* +24 : [15:0]=inv_z, [20:16]=mul, [23:21]=fog, [31:24]=z_u8 */
    uint32_t num_steps;      /* +28 */
    uint32_t water_anim;     /* +32 */
    const uint16_t *palette; /* +36 */
    uint32_t fog_half;       /* +40 */
    uint32_t glint_half;     /* +44 */
    uint8_t *col_z;          /* +48 : 176-byte per-column Z-buffer */
} VoxelColArgs;

extern int voxel_render_col_asm(uint16_t *col_buf,
                                const uint8_t *hmap,
                                const uint8_t *shademap_packed,
                                const VoxelColArgs *args);

static uint8_t     g_heightmap[65536];
static uint8_t     g_shademap[32768];
static uint8_t     g_hud[LCD_W][HUD_BYTES];
static uint8_t     g_hud_col_dirty[LCD_W];
static uint16_t    g_palette[256];
static BiomeConfig g_biome;
static uint32_t    g_steps[NUM_STEPS];
static GameState   g_game;
_Alignas(4) static uint16_t g_col_buf[LCD_H];
_Alignas(4) static uint16_t g_col_buf_r[LCD_H];
static uint8_t     g_col_z[VIEW_H];

static void init_step_table(void) {
    /* 80 smooth progressive quarter-voxel steps from z = 4.0 to ~209.5:
     *   Near (0..33, bilinear):    dz = 0.75, 1.00, 1.50 -> z = 4 .. 41.5
     *   Far  (34..79, 1-LDRB LOD): dz = 2.00, 3.00, 4.00, 6.00 -> z = 41.5 .. 209.5 */
    float z = 4.0f;
    for (uint32_t i = 0; i < NUM_STEPS; i++) {
        uint32_t mul;
        if      (i < 10U) mul = 3U;  /* dz = 0.75 */
        else if (i < 22U) mul = 4U;  /* dz = 1.00 */
        else if (i < 34U) mul = 6U;  /* dz = 1.50 -> ends at z=41.5 */
        else if (i < 46U) mul = 8U;  /* dz = 2.00 */
        else if (i < 58U) mul = 12U; /* dz = 3.00 */
        else if (i < 70U) mul = 16U; /* dz = 4.00 */
        else              mul = 24U; /* dz = 6.00 -> reaches z=209.5 */

        z += (float)mul * 0.25f;

        uint32_t inv_z_q8 = (uint32_t)((58.0f / z) * 256.0f);
        if (inv_z_q8 > 0xFFFFU) inv_z_q8 = 0xFFFFU;

        uint32_t fog = 0U;
        if      (z > 175.0f) fog = 4U; /* 87.5% haze */
        else if (z > 142.0f) fog = 3U; /* 75% haze */
        else if (z > 112.0f) fog = 2U; /* 50% haze */
        else if (z > 86.0f)  fog = 1U; /* 25% haze */

        uint32_t z_u8 = (uint32_t)(z + 0.5f);
        if (z_u8 < 4U)   z_u8 = 4U;
        if (z_u8 > 250U) z_u8 = 250U;

        g_steps[i] = inv_z_q8 | (mul << 16) | (fog << 21) | (z_u8 << 24);
    }
}

/* ============================================================================
 * Column-major 1-bit HUD drawing helpers (VIEW_H = 176)
 * ============================================================================ */
static void hud_px(int x, int y) {
    if ((unsigned)x < LCD_W && (unsigned)y < VIEW_H) {
        g_hud[x][y >> 3] |= (uint8_t)(1U << (y & 7));
        g_hud_col_dirty[x] = 1U;
        if (x + 1 < LCD_W) g_hud_col_dirty[x + 1] = 1U;
    }
}

static void hud_hline(int x0, int x1, int y) {
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    for (int x = x0; x <= x1; x++) hud_px(x, y);
}

static void hud_vline(int x, int y0, int y1) {
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    for (int y = y0; y <= y1; y++) hud_px(x, y);
}

static void hud_char_scaled(int x0, int y0, char ch, int scale) {
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
    if (ch < 0x20 || ch > 0x5F) ch = ' ';
    const uint8_t *g = g_font8x8[(uint8_t)(ch - 0x20)];
    for (int gy = 0; gy < 8; gy++) {
        uint8_t row = g[gy];
        if (!row) continue;
        for (int gx = 0; gx < 8; gx++) {
            if (row & (0x80U >> gx)) {
                for (int sy = 0; sy < scale; sy++) {
                    for (int sx = 0; sx < scale; sx++) {
                        hud_px(x0 + gx * scale + sx, y0 + gy * scale + sy);
                    }
                }
            }
        }
    }
}

static void hud_str_centered_scaled(int y, const char *s, int scale) {
    int len = 0;
    const char *p = s;
    while (*p++) len++;
    int x = (LCD_W - len * 8 * scale) / 2;
    while (*s) {
        hud_char_scaled(x, y, *s++, scale);
        x += 8 * scale;
    }
}

static void fmt_hex8(char *out, uint32_t val) {
    static const char hex[] = "0123456789ABCDEF";
    for (int i = 7; i >= 0; i--) {
        out[i] = hex[val & 0xFU];
        val >>= 4;
    }
    out[8] = '\0';
}

static void hud_clear(void) {
    uint32_t *p = (uint32_t *)g_hud;
    for (uint32_t i = 0; i < (LCD_W * HUD_BYTES) / 4U; i++) {
        p[i] = 0U;
    }
    uint32_t *d = (uint32_t *)g_hud_col_dirty;
    for (uint32_t i = 0; i < LCD_W / 4U; i++) {
        d[i] = 0U;
    }
}

static void hud_apply_col(uint16_t x, uint16_t *buf) {
    const uint8_t *hcol  = g_hud[x];
    const uint8_t *hleft = (x > 0U) ? g_hud[x - 1U] : 0;
    uint8_t prev_msb = 0U;
    for (int by = 0; by < HUD_BYTES; by++) {
        uint8_t cur   = hcol[by];
        uint8_t left  = hleft ? hleft[by] : 0U;
        uint8_t above = (uint8_t)((cur << 1) | prev_msb);
        prev_msb = (uint8_t)(cur >> 7);
        uint8_t shad  = (uint8_t)((left | above) & (uint8_t)~cur);
        if ((cur | shad) == 0U) continue;
        int ybase = by << 3;
        while (shad) {
            int bit = __builtin_ctz((unsigned int)shad);
            buf[ybase + bit] = HUD_SHAD;
            shad = (uint8_t)(shad & (shad - 1U));
        }
        while (cur) {
            int bit = __builtin_ctz((unsigned int)cur);
            buf[ybase + bit] = HUD_COLOR;
            cur = (uint8_t)(cur & (cur - 1U));
        }
    }
}

static void show_sector_banner(const char *sector_name, uint32_t seed) {
    /* Draw full-screen 320x240 banner directly without expanding g_hud */
    hud_clear();
    hud_hline(28, 291, 22);
    hud_hline(28, 291, 154);
    hud_vline(28, 22, 154);
    hud_vline(291, 22, 154);
    hud_str_centered_scaled(38, "COMANCHE F411", 2);
    hud_str_centered_scaled(74, sector_name, 2);

    char sbuf[16];
    sbuf[0] = 'S'; sbuf[1] = 'E'; sbuf[2] = 'E'; sbuf[3] = 'D'; sbuf[4] = ' ';
    fmt_hex8(sbuf + 5, seed);
    hud_str_centered_scaled(108, sbuf, 1);
    hud_str_centered_scaled(130, "DEPLOYING TARGETS...", 1);

    lcd_set_y_window(0U, (uint16_t)(LCD_H - 1U));
    for (uint16_t x = 0; x < LCD_W; x += 2U) {
        const uint8_t *hl = g_hud[x];
        const uint8_t *hr = g_hud[x + 1U];
        for (int y = 0; y < 24; y++) {
            g_col_buf[y] = 0x0020;
            g_col_buf_r[y] = 0x0020;
        }
        for (int by = 0; by < HUD_BYTES; by++) {
            uint8_t ml = hl[by];
            uint8_t mr = hr[by];
            int ybase = 24 + (by << 3);
            for (int bit = 0; bit < 8; bit++) {
                g_col_buf[ybase + bit]   = (ml & (1U << bit)) ? HUD_COLOR : 0x0020;
                g_col_buf_r[ybase + bit] = (mr & (1U << bit)) ? HUD_COLOR : 0x0020;
            }
        }
        for (int y = 24 + VIEW_H; y < LCD_H; y++) {
            g_col_buf[y] = 0x0020;
            g_col_buf_r[y] = 0x0020;
        }
        lcd_blit_2col_h(x, g_col_buf, g_col_buf_r, LCD_H);
    }
}

static void build_hud(const GameState *gs) {
    hud_clear();

    /* Minimal center crosshair at (160, 96) — true boresight */
    const int rcy = 96;
    hud_hline(148, 154, rcy);
    hud_hline(166, 172, rcy);
    hud_vline(160, rcy - 10, rcy - 4);
    hud_vline(160, rcy + 4, rcy + 10);
    hud_px(160, rcy);
    if (gs->on_target) {
        hud_px(159, rcy - 1); hud_px(161, rcy - 1);
        hud_px(159, rcy + 1); hud_px(161, rcy + 1);
    }

    /* Minimal target-lock L-corner brackets */
    if (gs->lock_valid) {
        int lx = gs->lock_sx;
        int ly = gs->lock_sy;
        const int r = 9;
        hud_hline(lx - r, lx - r + 3, ly - r);
        hud_vline(lx - r, ly - r, ly - r + 3);
        hud_hline(lx + r - 3, lx + r, ly - r);
        hud_vline(lx + r, ly - r, ly - r + 3);
        hud_hline(lx - r, lx - r + 3, ly + r);
        hud_vline(lx - r, ly + r - 3, ly + r);
        hud_hline(lx + r - 3, lx + r, ly + r);
        hud_vline(lx + r, ly + r - 3, ly + r);
    }

    if (gs->sector_clear_timer > 0) {
        hud_str_centered_scaled(62, "CLEAR!", 2);
    }
}

static inline uint16_t sun_blend(uint16_t col, int y, int col_horizon, int sun_dx) {
    int dy = y - (col_horizon - 40);
    int d2 = sun_dx * sun_dx + dy * dy;
    if (d2 < 110) return g_biome.sun_core;
    if (d2 < 340) return (uint16_t)(half565(col) + half565(g_biome.sun_halo));
    if (d2 < 860) {
        uint16_t h1 = (uint16_t)(half565(col) + half565(g_biome.sun_halo));
        return (uint16_t)(half565(col) + half565(h1));
    }
    return col;
}

static void load_sector(uint32_t biome_id, uint32_t seed) {
    static const char *const names[NUM_BIOMES] = {
        "SEC 01 VALLEY",
        "SEC 02 CANYON",
        "SEC 03 ARCTIC",
        "SEC 04 MAGMA"
    };
    show_sector_banner(names[biome_id % NUM_BIOMES], seed);
    terrain_generate(g_heightmap, g_shademap, g_palette, &g_biome, biome_id, seed);
    lcd_reassert();
    cockpit_draw_static();
    game_init_sector(&g_game, g_heightmap, seed);
}

int main(void) {
    lcd_init();
    init_step_table();

    uint32_t biome_id = 0U;
    uint32_t seed     = 0x19920901U;
    game_init_boot(&g_game, seed);
    load_sector(biome_id, seed);

    uint32_t frame = 0;
    uint32_t fps_frames = 0;
    uint32_t fps_t0 = millis();
    uint32_t prev_ms = fps_t0;
    uint32_t sector_t0 = fps_t0;
    uint32_t fps_val = 0;

    while (1) {
        uint32_t now = millis();
        if (g_game.sector_advance || (uint32_t)(now - sector_t0) >= SECTOR_MS) {
            biome_id = (biome_id + 1U) % NUM_BIOMES;
            seed = seed * 1664525U + 1013904223U;
            load_sector(biome_id, seed);
            fps_frames = 0;
            fps_t0 = millis();
            prev_ms = fps_t0;
            sector_t0 = fps_t0;
            now = fps_t0;
        }

        uint32_t dt_ms = (uint32_t)(now - prev_ms);
        prev_ms = now;
        float dt = (float)dt_ms * 0.001f;
        if (dt < 0.015f) dt = 0.033f;

        ControlInput input;
        game_compute_ai_input(&g_game, g_heightmap, &input, dt, frame);
        game_update(&g_game, g_heightmap, &input, dt, frame);

        float fwd_x = f_cos(g_game.yaw);
        float fwd_y = f_sin(g_game.yaw);
        float right_x = -fwd_y;
        float right_y =  fwd_x;

        int shake_y = 0;
        if (g_game.shake_frames > 0) {
            shake_y = ((frame & 1U) ? 2 : -2);
        }
        int roll_fp = (g_game.roll_px * 256) / 160;

        game_prepare_render(&g_game, fwd_x, fwd_y, right_x, right_y, roll_fp, frame);
        build_hud(&g_game);

        float sun_rel = (5.0f * PI_F / 4.0f) - g_game.yaw;
        sun_rel = wrap_pi(sun_rel);
        int sun_screen_x = 160 + (int)(sun_rel * 210.0f);

        int32_t u0 = (int32_t)(g_game.cam_x * 65536.0f);
        int32_t v0 = (int32_t)(g_game.cam_y * 65536.0f);
        int32_t cam_h_q8 = (int32_t)(g_game.cam_h * 256.0f);

        const float fov_scale = 0.72f;
        float left_dx  = fwd_x - right_x * fov_scale;
        float left_dy  = fwd_y - right_y * fov_scale;
        float right_dx = fwd_x + right_x * fov_scale;
        float right_dy = fwd_y + right_y * fov_scale;

        float step_dx = (right_dx - left_dx) / (float)LCD_W;
        float step_dy = (right_dy - left_dy) / (float)LCD_W;

        int32_t cur_du = (int32_t)(left_dx * 65536.0f);
        int32_t cur_dv = (int32_t)(left_dy * 65536.0f);
        int32_t inc_du2 = (int32_t)(step_dx * 65536.0f) * 2;
        int32_t inc_dv2 = (int32_t)(step_dy * 65536.0f) * 2;

        VoxelColArgs args;
        args.cam_h_q8   = cam_h_q8;
        args.steps      = g_steps;
        args.num_steps  = NEAR_STEPS | (FAR_STEPS << 16);
        args.water_anim = frame >> 1;
        args.palette    = g_palette;
        args.fog_half   = half565(g_biome.fog_color);
        args.glint_half = half565(g_biome.glint_color);
        args.col_z      = g_col_z;

        lcd_begin_frame();

        /* Render 160 smooth terrain columns (2 px wide, 176 px tall) + 3D sprites + 320px HUD */
        for (uint16_t x = 0; x < LCD_W; x += 2U) {
            uint16_t col_idx = x >> 1;
            int col_hor = (int)g_game.base_horizon + shake_y + (((int)x - 160) * roll_fp >> 8);
            args.u       = u0 + cur_du * 4;
            args.v       = v0 + cur_dv * 4;
            args.du_q    = cur_du >> 2;
            args.dv_q    = cur_dv >> 2;
            args.horizon = col_hor;

            int y_sky = voxel_render_col_asm(g_col_buf, g_heightmap, g_shademap, &args);

            /* Fixed-point sky gradient + far Z fill */
            if (y_sky > 0) {
                uint32_t grad_step = (col_hor > 10)
                    ? (((uint32_t)(LCD_H - 1) << 16) / (uint32_t)col_hor)
                    : 0U;
                uint32_t acc = (col_hor > 10) ? 0U : ((uint32_t)(LCD_H - 1) << 16);
                int sun_dx = (int)x - sun_screen_x;
                if (sun_dx <= -34 || sun_dx >= 34) {
                    for (int y = 0; y < y_sky; y++) {
                        uint32_t gy = acc >> 16;
                        if (gy > 239U) gy = 239U;
                        g_col_buf[y] = g_biome.sky_lut[gy];
                        g_col_z[y] = 255U;
                        acc += grad_step;
                    }
                } else {
                    for (int y = 0; y < y_sky; y++) {
                        uint32_t gy = acc >> 16;
                        if (gy > 239U) gy = 239U;
                        g_col_buf[y] = sun_blend(g_biome.sky_lut[gy], y, col_hor, sun_dx);
                        g_col_z[y] = 255U;
                        acc += grad_step;
                    }
                }
            }

            int need_split = (g_game.col_mask[col_idx] != 0ULL) ||
                             g_hud_col_dirty[x] || g_hud_col_dirty[x + 1U] ||
                             (x < 16U || x >= LCD_W - 16U) ||
                             (g_game.hit_marker_frames > 0 && x >= 150U && x <= 172U) ||
                             (g_game.gun_muzzle_frames > 0 && x >= 118U && x <= 204U);

            if (need_split) {
                uint32_t *dst = (uint32_t *)g_col_buf_r;
                const uint32_t *src = (const uint32_t *)g_col_buf;
                for (int i = 0; i < VIEW_H / 2; i++) dst[i] = src[i];

                if (g_game.col_mask[col_idx] != 0ULL) {
                    game_draw_sprites_col(&g_game, col_idx, (int)x, g_col_buf, g_col_z);
                    game_draw_sprites_col(&g_game, col_idx, (int)(x + 1U), g_col_buf_r, g_col_z);
                }
                game_draw_canopy_col(&g_game, (int)x, g_col_buf);
                game_draw_canopy_col(&g_game, (int)(x + 1U), g_col_buf_r);

                if (g_hud_col_dirty[x])      hud_apply_col(x, g_col_buf);
                if (g_hud_col_dirty[x + 1U]) hud_apply_col((uint16_t)(x + 1U), g_col_buf_r);
                lcd_blit_2col(x, g_col_buf, g_col_buf_r);
            } else {
                game_draw_canopy_col(&g_game, (int)x, g_col_buf);
                lcd_blit_2col(x, g_col_buf, g_col_buf);
            }

            cur_du += inc_du2;
            cur_dv += inc_dv2;
        }

        /* Staggered live MFD update: 1 panel per frame (Radar -> Status -> Attitude) */
        cockpit_update_mfd(&g_game, fps_val, frame % 3U);

        frame++;
        fps_frames++;
        now = millis();
        if ((uint32_t)(now - fps_t0) >= 500U) {
            fps_val = (fps_frames * 1000U) / (now - fps_t0);
            if (fps_val > 99U) fps_val = 99U;
            fps_frames = 0;
            fps_t0 = now;
            led_set((int)(frame & 1U));
        }

        /* Fast self-healing against momentary jumper-wire glitches */
        if ((frame & 63U) == 0U) {
            lcd_reassert();
        }
        if ((frame & 127U) == 0U) {
            cockpit_draw_static();
        }
    }
}
