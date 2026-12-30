#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include "lcd.h"
#include "fmath.h"
#include "terrain_gen.h"
#include "font8x8.h"
#include "game.h"
#include "cockpit.h"

#define NEAR_STEPS 34U
#define FAR_STEPS  46U
#define NUM_STEPS  (NEAR_STEPS + FAR_STEPS)
#define HUD_BYTES  (VIEW_H / 8)
#define HUD_COLOR  0x07E0
#define HUD_SHAD   0x00C0

static uint16_t g_fb[LCD_H][LCD_W];
static uint16_t g_win_y0 = 0;

/* Host LCD stubs so src/cockpit.c renders bit-identically into g_fb */
void lcd_set_y_window(uint16_t y0, uint16_t y1) {
    (void)y1;
    g_win_y0 = y0;
}

void lcd_blit_2col_h(uint16_t x, const uint16_t *col_l, const uint16_t *col_r, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        uint32_t y = g_win_y0 + i;
        if (y < LCD_H && x + 1 < LCD_W) {
            g_fb[y][x]     = col_l[i];
            g_fb[y][x + 1] = col_r[i];
        }
    }
}

void lcd_blit_2col(uint16_t x, const uint16_t *col_l, const uint16_t *col_r) {
    lcd_blit_2col_h(x, col_l, col_r, VIEW_H);
}

typedef struct {
    int32_t  u, v, du_q, dv_q, cam_h_q8, horizon;
    const uint32_t *steps;
    uint32_t num_steps, water_anim;
    const uint16_t *palette;
    uint32_t fog_half, glint_half;
    uint8_t *col_z;
} VoxelColArgs;

static int voxel_render_col_emu(uint16_t *col_buf,
                                const uint8_t *hmap,
                                const uint8_t *shademap_packed,
                                const VoxelColArgs *args) {
    int32_t u = args->u, v = args->v;
    int32_t du_q = args->du_q, dv_q = args->dv_q;
    int32_t cam_h_q8 = args->cam_h_q8, horizon = args->horizon;
    const uint32_t *steps = args->steps;
    uint32_t near_steps = args->num_steps & 0xFFFFU;
    uint32_t total_steps = near_steps + (args->num_steps >> 16);
    uint32_t water_anim = args->water_anim;
    const uint16_t *palette = args->palette;
    uint32_t fog_half = args->fog_half, glint_half = args->glint_half;
    uint8_t *col_z = args->col_z;

    int y_top = VIEW_H;
    for (uint32_t i = 0; i < total_steps; i++) {
        uint32_t sw = steps[i];
        uint32_t mul = (sw >> 16) & 0x1FU;
        u = (int32_t)((uint32_t)u + (uint32_t)(du_q * (int32_t)mul));
        v = (int32_t)((uint32_t)v + (uint32_t)(dv_q * (int32_t)mul));

        uint32_t ix = ((uint32_t)u >> 16) & 0xFFU;
        uint32_t iy = ((uint32_t)v >> 16) & 0xFFU;
        uint32_t idx00 = ix | (iy << 8);
        int32_t h00 = hmap[idx00];
        int32_t h_q8;
        int is_water;
        if (i < near_steps) {
            uint32_t fx = ((uint32_t)u >> 12) & 0xFU;
            uint32_t fy = ((uint32_t)v >> 12) & 0xFU;
            uint32_t ix1 = (ix + 1U) & 0xFFU;
            uint32_t iy1 = (iy + 1U) & 0xFFU;
            int32_t h10 = hmap[ix1 | (iy << 8)];
            int32_t h01 = hmap[ix | (iy1 << 8)];
            int32_t h11 = hmap[ix1 | (iy1 << 8)];
            int32_t h_top = (h00 << 4) + (h10 - h00) * (int32_t)fx;
            int32_t h_bot = (h01 << 4) + (h11 - h01) * (int32_t)fx;
            h_q8 = (h_top << 4) + (h_bot - h_top) * (int32_t)fy;
            if (h_q8 <= 0x1C00) { h_q8 = 0x1C00; is_water = 1; }
            else is_water = 0;
        } else {
            if (h00 <= 28) { h_q8 = 0x1C00; is_water = 1; }
            else { h_q8 = h00 << 8; is_water = 0; }
        }

        int32_t inv_z = (int32_t)(sw & 0xFFFFU);
        int32_t sy = horizon + (((cam_h_q8 - h_q8) * inv_z) >> 16);
        if (sy >= y_top) continue;
        if (sy < 0) sy = 0;

        int32_t h_int = (int32_t)((uint32_t)h_q8 >> 8);
        uint32_t sh = shademap_packed[idx00 >> 1];
        if (idx00 & 1U) sh >>= 4;
        sh &= 0x0FU;

        uint32_t band;
        if (is_water) band = 0x10U;
        else {
            band = (uint32_t)h_int & 0xF0U;
            if (band < 0x20U) band = 0x20U;
        }

        uint32_t col = palette[band | sh];
        if (is_water) {
            uint32_t rip = ((ix * 5U) ^ (iy * 27U)) + water_anim;
            if ((rip & 15U) == 0U) col = glint_half + ((col & 0xF7DEU) >> 1);
        }

        uint32_t fog = (sw >> 21) & 0x7U;
        if (fog != 0U) {
            uint32_t orig = col;
            col = fog_half + ((col & 0xF7DEU) >> 1);
            if (fog == 1U) col = ((col & 0xF7DEU) >> 1) + ((orig & 0xF7DEU) >> 1);
            else if (fog >= 3U) {
                col = fog_half + ((col & 0xF7DEU) >> 1);
                if (fog >= 4U) col = fog_half + ((col & 0xF7DEU) >> 1);
            }
        }

        uint8_t z_u8 = (uint8_t)(sw >> 24);
        for (int y = sy; y < y_top; y++) {
            col_buf[y] = (uint16_t)col;
            col_z[y] = z_u8;
        }
        y_top = sy;
        if (y_top == 0) break;
    }
    return y_top;
}

static uint8_t     g_heightmap[65536];
static uint8_t     g_shademap[32768];
static uint8_t     g_hud[LCD_W][HUD_BYTES];
static uint8_t     g_hud_col_dirty[LCD_W];
static uint16_t    g_palette[256];
static BiomeConfig g_biome;
static uint32_t    g_steps[NUM_STEPS];
static GameState   g_game;
static uint16_t    g_col_buf[LCD_H];
static uint16_t    g_col_buf_r[LCD_H];
static uint8_t     g_col_z[VIEW_H];

static void init_step_table(void) {
    float z = 4.0f;
    for (uint32_t i = 0; i < NUM_STEPS; i++) {
        uint32_t mul;
        if      (i < 10U) mul = 3U;
        else if (i < 22U) mul = 4U;
        else if (i < 34U) mul = 6U;
        else if (i < 46U) mul = 8U;
        else if (i < 58U) mul = 12U;
        else if (i < 70U) mul = 16U;
        else              mul = 24U;
        z += (float)mul * 0.25f;
        uint32_t inv_z_q8 = (uint32_t)((58.0f / z) * 256.0f);
        if (inv_z_q8 > 0xFFFFU) inv_z_q8 = 0xFFFFU;
        uint32_t fog = 0U;
        if      (z > 175.0f) fog = 4U;
        else if (z > 142.0f) fog = 3U;
        else if (z > 112.0f) fog = 2U;
        else if (z > 86.0f)  fog = 1U;
        uint32_t z_u8 = (uint32_t)(z + 0.5f);
        if (z_u8 < 4U) z_u8 = 4U;
        if (z_u8 > 250U) z_u8 = 250U;
        g_steps[i] = inv_z_q8 | (mul << 16) | (fog << 21) | (z_u8 << 24);
    }
}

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
                for (int sy = 0; sy < scale; sy++)
                    for (int sx = 0; sx < scale; sx++)
                        hud_px(x0 + gx * scale + sx, y0 + gy * scale + sy);
            }
        }
    }
}
static void hud_str_centered_scaled(int y, const char *s, int scale) {
    int len = 0; const char *p = s; while (*p++) len++;
    int x = (LCD_W - len * 8 * scale) / 2;
    while (*s) { hud_char_scaled(x, y, *s++, scale); x += 8 * scale; }
}
static void hud_clear(void) {
    for (int x = 0; x < LCD_W; x++) {
        g_hud_col_dirty[x] = 0;
        for (int b = 0; b < HUD_BYTES; b++) g_hud[x][b] = 0;
    }
}
static void hud_apply_col(uint16_t x, uint16_t *buf) {
    const uint8_t *hcol = g_hud[x];
    const uint8_t *hleft = (x > 0U) ? g_hud[x - 1U] : 0;
    uint8_t prev_msb = 0U;
    for (int by = 0; by < HUD_BYTES; by++) {
        uint8_t cur = hcol[by];
        uint8_t left = hleft ? hleft[by] : 0U;
        uint8_t above = (uint8_t)((cur << 1) | prev_msb);
        prev_msb = (uint8_t)(cur >> 7);
        uint8_t shad = (uint8_t)((left | above) & (uint8_t)~cur);
        if ((cur | shad) == 0U) continue;
        int ybase = by << 3;
        while (shad) { int bit = __builtin_ctz(shad); buf[ybase + bit] = HUD_SHAD; shad &= (uint8_t)(shad - 1U); }
        while (cur)  { int bit = __builtin_ctz(cur);  buf[ybase + bit] = HUD_COLOR; cur &= (uint8_t)(cur - 1U); }
    }
}

static void build_hud(const GameState *gs) {
    hud_clear();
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
    if (gs->lock_valid) {
        int lx = gs->lock_sx, ly = gs->lock_sy, r = 9;
        hud_hline(lx - r, lx - r + 3, ly - r); hud_vline(lx - r, ly - r, ly - r + 3);
        hud_hline(lx + r - 3, lx + r, ly - r); hud_vline(lx + r, ly - r, ly - r + 3);
        hud_hline(lx - r, lx - r + 3, ly + r); hud_vline(lx - r, ly + r - 3, ly + r);
        hud_hline(lx + r - 3, lx + r, ly + r); hud_vline(lx + r, ly + r - 3, ly + r);
    }
    if (gs->sector_clear_timer > 0) hud_str_centered_scaled(62, "CLEAR!", 2);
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

static void save_ppm(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P6\n%d %d\n255\n", LCD_W, LCD_H);
    for (int y = 0; y < LCD_H; y++) {
        for (int x = 0; x < LCD_W; x++) {
            uint16_t c = g_fb[y][x];
            uint8_t rgb[3] = {
                (uint8_t)(((c >> 11) & 0x1FU) * 255U / 31U),
                (uint8_t)(((c >> 5)  & 0x3FU) * 255U / 63U),
                (uint8_t)(( c        & 0x1FU) * 255U / 31U)
            };
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
}

static void render_frame_to_fb(uint32_t frame, uint32_t fps_val) {
    float fwd_x = f_cos(g_game.yaw), fwd_y = f_sin(g_game.yaw);
    float right_x = -fwd_y, right_y = fwd_x;
    int roll_fp = (g_game.roll_px * 256) / 160;
    game_prepare_render(&g_game, fwd_x, fwd_y, right_x, right_y, roll_fp, frame);
    build_hud(&g_game);

    float sun_rel = wrap_pi((5.0f * PI_F / 4.0f) - g_game.yaw);
    int sun_screen_x = 160 + (int)(sun_rel * 210.0f);

    int32_t u0 = (int32_t)(g_game.cam_x * 65536.0f);
    int32_t v0 = (int32_t)(g_game.cam_y * 65536.0f);
    int32_t cam_h_q8 = (int32_t)(g_game.cam_h * 256.0f);

    float left_dx = fwd_x - right_x * 0.72f, left_dy = fwd_y - right_y * 0.72f;
    float right_dx = fwd_x + right_x * 0.72f, right_dy = fwd_y + right_y * 0.72f;
    int32_t cur_du = (int32_t)(left_dx * 65536.0f), cur_dv = (int32_t)(left_dy * 65536.0f);
    int32_t inc_du2 = (int32_t)(((right_dx - left_dx) / (float)LCD_W) * 65536.0f) * 2;
    int32_t inc_dv2 = (int32_t)(((right_dy - left_dy) / (float)LCD_W) * 65536.0f) * 2;

    VoxelColArgs args = {
        .cam_h_q8 = cam_h_q8, .steps = g_steps,
        .num_steps = NEAR_STEPS | (FAR_STEPS << 16), .water_anim = frame >> 1,
        .palette = g_palette, .fog_half = half565(g_biome.fog_color),
        .glint_half = half565(g_biome.glint_color), .col_z = g_col_z
    };

    lcd_set_y_window(0, VIEW_H - 1);
    for (uint16_t x = 0; x < LCD_W; x += 2U) {
        uint16_t col_idx = x >> 1;
        int col_hor = (int)g_game.base_horizon + (((int)x - 160) * roll_fp >> 8);
        args.u = u0 + cur_du * 4; args.v = v0 + cur_dv * 4;
        args.du_q = cur_du >> 2; args.dv_q = cur_dv >> 2; args.horizon = col_hor;

        int y_sky = voxel_render_col_emu(g_col_buf, g_heightmap, g_shademap, &args);
        if (y_sky > 0) {
            uint32_t grad_step = (col_hor > 10) ? (((uint32_t)(LCD_H - 1) << 16) / (uint32_t)col_hor) : 0U;
            uint32_t acc = (col_hor > 10) ? 0U : ((uint32_t)(LCD_H - 1) << 16);
            int sun_dx = (int)x - sun_screen_x;
            for (int y = 0; y < y_sky; y++) {
                uint32_t gy = acc >> 16; if (gy > 239U) gy = 239U;
                g_col_buf[y] = (sun_dx <= -34 || sun_dx >= 34)
                    ? g_biome.sky_lut[gy]
                    : sun_blend(g_biome.sky_lut[gy], y, col_hor, sun_dx);
                g_col_z[y] = 255U;
                acc += grad_step;
            }
        }
        for (int y = 0; y < VIEW_H; y++) g_col_buf_r[y] = g_col_buf[y];
        if (g_game.col_mask[col_idx] != 0ULL) {
            game_draw_sprites_col(&g_game, col_idx, (int)x, g_col_buf, g_col_z);
            game_draw_sprites_col(&g_game, col_idx, (int)(x + 1U), g_col_buf_r, g_col_z);
        }
        game_draw_canopy_col(&g_game, (int)x, g_col_buf);
        game_draw_canopy_col(&g_game, (int)(x + 1U), g_col_buf_r);
        if (g_hud_col_dirty[x])      hud_apply_col(x, g_col_buf);
        if (g_hud_col_dirty[x + 1U]) hud_apply_col((uint16_t)(x + 1U), g_col_buf_r);
        lcd_blit_2col(x, g_col_buf, g_col_buf_r);
        cur_du += inc_du2; cur_dv += inc_dv2;
    }
    cockpit_draw_static();
    cockpit_update_mfd(&g_game, fps_val, 0);
    cockpit_update_mfd(&g_game, fps_val, 1);
    cockpit_update_mfd(&g_game, fps_val, 2);
}

static void sim_biome(uint32_t biome_id, uint32_t seed, uint32_t pick_frame, const char *path) {
    terrain_generate(g_heightmap, g_shademap, g_palette, &g_biome, biome_id, seed);
    game_init_boot(&g_game, seed);
    game_init_sector(&g_game, g_heightmap, seed);
    for (uint32_t f = 0; f <= pick_frame + 120; f++) {
        ControlInput in;
        game_compute_ai_input(&g_game, g_heightmap, &in, 0.033f, f);
        game_update(&g_game, g_heightmap, &in, 0.033f, f);
        if (f >= pick_frame) {
            int n_proj = 0, n_part = 0;
            for (int i = 0; i < MAX_PROJ_ENTS; i++) if (g_game.projs[i].alive) n_proj++;
            for (int i = 0; i < MAX_PARTICLES; i++) if (g_game.parts[i].alive) n_part++;
            if ((n_proj >= 2 && n_part >= 2) || f == pick_frame + 120) {
                render_frame_to_fb(f, 30);
                save_ppm(path);
                printf("Saved %s (frame=%u spr=%u proj=%d part=%d kills=%u score=%u)\n",
                       path, f, g_game.num_draw_spr, n_proj, n_part, g_game.kills, g_game.score);
                break;
            }
        }
    }
}

int main(int argc, char **argv) {
    const char *dir = (argc > 1) ? argv[1] : ".";
    init_step_table();
    char path[512];
    uint32_t seed = 0x19920901U;
    const char *names[4] = { "valley", "canyon", "arctic", "magma" };
    for (uint32_t b = 0; b < 4; b++) {
        snprintf(path, sizeof(path), "%s/%s.ppm", dir, names[b]);
        sim_biome(b, seed, (b == 0) ? 28 : 40, path);
        seed = seed * 1664525U + 1013904223U;
    }
    return 0;
}
