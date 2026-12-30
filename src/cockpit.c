#include "cockpit.h"
#include "fmath.h"

/*
 * 16-color CRT / MFD palette:
 *   0: CRT black-green   1: dark grid green   2: mid phosphor     3: bright green
 *   4: warning red       5: dark red bg       6: amber/orange     7: blazing yellow
 *   8: cyan radar        9: white hot        10: horizon sky     11: horizon ground
 *  12: bezel dark       13: bezel light      14: dim bar slot    15: pure black
 */
const uint16_t g_mfd_pal[16] = {
    0x0040, 0x0240, 0x04A0, 0x07E0,
    0xF800, 0x4000, 0xFC00, 0xFFE0,
    0x07FF, 0xFFFF, 0x19CE, 0x4A04,
    0x18E3, 0x52AA, 0x0180, 0x0000
};

/* Minimal 4x5 uppercase/digit micro-font (only characters actually used!) */
static const uint8_t *micro_glyph(char ch) {
    static const uint8_t g_digits[10][5] = {
        { 0xE, 0xA, 0xA, 0xA, 0xE }, { 0x4, 0xC, 0x4, 0x4, 0xE },
        { 0xE, 0x2, 0xE, 0x8, 0xE }, { 0xE, 0x2, 0x6, 0x2, 0xE },
        { 0xA, 0xA, 0xE, 0x2, 0x2 }, { 0xE, 0x8, 0xE, 0x2, 0xE },
        { 0xE, 0x8, 0xE, 0xA, 0xE }, { 0xE, 0x2, 0x2, 0x4, 0x4 },
        { 0xE, 0xA, 0xE, 0xA, 0xE }, { 0xE, 0xA, 0xE, 0x2, 0xE }
    };
    static const uint8_t g_sp[5] = { 0, 0, 0, 0, 0 };
    static const uint8_t g_A[5]  = { 0x4, 0xA, 0xE, 0xA, 0xA };
    static const uint8_t g_C[5]  = { 0xE, 0x8, 0x8, 0x8, 0xE };
    static const uint8_t g_F[5]  = { 0xE, 0x8, 0xC, 0x8, 0x8 };
    static const uint8_t g_G[5]  = { 0xE, 0x8, 0xB, 0xA, 0xE };
    static const uint8_t g_H[5]  = { 0xA, 0xA, 0xE, 0xA, 0xA };
    static const uint8_t g_I[5]  = { 0xE, 0x4, 0x4, 0x4, 0xE };
    static const uint8_t g_K[5]  = { 0xA, 0xA, 0xC, 0xA, 0xA };
    static const uint8_t g_L[5]  = { 0x8, 0x8, 0x8, 0x8, 0xE };
    static const uint8_t g_N[5]  = { 0x9, 0xD, 0xB, 0x9, 0x9 };
    static const uint8_t g_O[5]  = { 0xE, 0xA, 0xA, 0xA, 0xE };
    static const uint8_t g_P[5]  = { 0xE, 0xA, 0xE, 0x8, 0x8 };
    static const uint8_t g_R[5]  = { 0xE, 0xA, 0xC, 0xA, 0xA };
    static const uint8_t g_S[5]  = { 0xE, 0x8, 0xE, 0x2, 0xE };
    static const uint8_t g_T[5]  = { 0xE, 0x4, 0x4, 0x4, 0x4 };
    static const uint8_t g_U[5]  = { 0xA, 0xA, 0xA, 0xA, 0xE };
    static const uint8_t g_W[5]  = { 0xA, 0xA, 0xE, 0xE, 0xA };

    if (ch >= '0' && ch <= '9') return g_digits[ch - '0'];
    switch (ch) {
        case 'A': return g_A; case 'C': return g_C; case 'F': return g_F;
        case 'G': return g_G; case 'H': return g_H; case 'I': return g_I;
        case 'K': return g_K; case 'L': return g_L; case 'N': return g_N;
        case 'O': return g_O; case 'P': return g_P; case 'R': return g_R;
        case 'S': return g_S; case 'T': return g_T; case 'U': return g_U;
        case 'W': return g_W;
        default:  return g_sp;
    }
}

/* Shared column-major 8-bit scratch buffer (max MFD = 120 x 38 = 4,560 B) */
static uint8_t g_mfd_px[MFD_C_W * MFD_C_H];
static uint32_t g_radar_sweep = 0U;

static inline void mfd_px(int x, int y, int w, int h, uint8_t c) {
    if ((unsigned)x < (unsigned)w && (unsigned)y < (unsigned)h) {
        g_mfd_px[x * h + y] = c;
    }
}

static void mfd_fill(int w, int h, uint8_t c) {
    int n = w * h;
    for (int i = 0; i < n; i++) g_mfd_px[i] = c;
}

static void mfd_rect(int x0, int y0, int rw, int rh, int w, int h, uint8_t c) {
    for (int x = x0; x < x0 + rw; x++) {
        for (int y = y0; y < y0 + rh; y++) {
            mfd_px(x, y, w, h, c);
        }
    }
}

static void mfd_line(int x0, int y0, int x1, int y1, int w, int h, uint8_t c) {
    int dx = x1 - x0;
    int dy = y1 - y0;
    int adx = dx < 0 ? -dx : dx;
    int ady = dy < 0 ? -dy : dy;
    int steps = adx > ady ? adx : ady;
    if (steps == 0) { mfd_px(x0, y0, w, h, c); return; }
    for (int s = 0; s <= steps; s++) {
        mfd_px(x0 + (dx * s) / steps, y0 + (dy * s) / steps, w, h, c);
    }
}

static void mfd_str(int x, int y, const char *s, int w, int h, uint8_t c) {
    while (*s) {
        const uint8_t *g = micro_glyph(*s++);
        for (int ry = 0; ry < 5; ry++) {
            uint8_t row = g[ry];
            for (int rx = 0; rx < 4; rx++) {
                if (row & (8U >> rx)) mfd_px(x + rx, y + ry, w, h, c);
            }
        }
        x += 5;
    }
}

static void mfd_fmt_uint(char *out, uint32_t val, int digits) {
    for (int i = digits - 1; i >= 0; i--) {
        out[i] = (char)('0' + (val % 10U));
        val /= 10U;
    }
    out[digits] = '\0';
}

/* ============================================================================
 * Static sleek metallic RAH-66 cockpit panel (y = 192..239)
 * ============================================================================ */
static int in_bezel(int x, int y, int rx, int ry, int rw, int rh) {
    if (x >= rx - 2 && x < rx + rw + 2 && y >= ry - 2 && y < ry + rh + 2) {
        if (x >= rx && x < rx + rw && y >= ry && y < ry + rh) return 2;
        if (y == ry - 2 || x == rx - 2) return 3;
        return 1;
    }
    return 0;
}

void cockpit_render_static_col(int x, uint16_t *out48) {
    for (int y = 0; y < COCKPIT_H; y++) {
        uint16_t col = 0x2144;
        if (y == 0) col = 0x52AA;
        else if (y == 1) col = 0x39E7;
        else if (y >= 46) col = 0x10A2;

        /* Angled metallic dividers framing center panel */
        int slope_l = 80 + (y >> 2);
        int slope_r = 239 - (y >> 2);
        if (x == slope_l || x == slope_r) col = 0x4A69;
        else if (x == slope_l + 1 || x == slope_r - 1) col = 0x10A2;

        /* Recessed MFD bezels */
        int b = in_bezel(x, y, MFD_L_X, MFD_L_Y, MFD_L_W, MFD_L_H);
        if (!b) b = in_bezel(x, y, MFD_C_X, MFD_C_Y, MFD_C_W, MFD_C_H);
        if (!b) b = in_bezel(x, y, MFD_R_X, MFD_R_Y, MFD_R_W, MFD_R_H);
        if (b == 1) col = 0x6B6D;
        else if (b == 3) col = 0x1082;
        else if (b == 2) col = g_mfd_pal[0];

        out48[y] = col;
    }
}

void cockpit_draw_static(void) {
    _Alignas(4) uint16_t cl[COCKPIT_H];
    _Alignas(4) uint16_t cr[COCKPIT_H];
    lcd_set_y_window(COCKPIT_Y, (uint16_t)(LCD_H - 1U));
    for (uint16_t x = 0; x < LCD_W; x += 2U) {
        cockpit_render_static_col((int)x, cl);
        cockpit_render_static_col((int)(x + 1U), cr);
        lcd_blit_2col_h(x, cl, cr, COCKPIT_H);
    }
}

/* ============================================================================
 * Minimalist MFD builders
 * ============================================================================ */
static void build_radar_mfd(const GameState *gs) {
    const int w = MFD_L_W, h = MFD_L_H;
    const int cx = w / 2;
    const int cy = h / 2;
    mfd_fill(w, h, 0);

    /* Single outer range ring + faint crosshair */
    for (int a = 0; a < 32; a++) {
        float ang = (float)a * (TWO_PI_F / 32.0f);
        mfd_px(cx + (int)(f_cos(ang) * 16.0f), cy + (int)(f_sin(ang) * 16.0f), w, h, 1);
    }
    mfd_line(cx - 16, cy, cx + 16, cy, w, h, 1);
    mfd_line(cx, cy - 16, cx, cy + 16, w, h, 1);

    /* Rotating radar sweep line */
    g_radar_sweep = (g_radar_sweep + 1U) & 63U;
    float sw_ang = (float)g_radar_sweep * (TWO_PI_F / 64.0f);
    mfd_line(cx, cy, cx + (int)(f_cos(sw_ang) * 16.0f),
                     cy + (int)(f_sin(sw_ang) * 16.0f), w, h, 2);

    float fwd_x = f_cos(gs->yaw), fwd_y = f_sin(gs->yaw);
    float rgt_x = -fwd_y, rgt_y = fwd_x;
    const float scale = 16.0f / 145.0f;

    /* Projectiles (rockets white, flak orange) */
    for (int i = 0; i < MAX_PROJ_ENTS; i++) {
        const Projectile *p = &gs->projs[i];
        if (!p->alive || p->kind == PROJ_GATLING) continue;
        float dx = torus_delta(p->x, gs->cam_x);
        float dy = torus_delta(p->y, gs->cam_y);
        int rx = cx + (int)((dx * rgt_x + dy * rgt_y) * scale);
        int ry = cy - (int)((dx * fwd_x + dy * fwd_y) * scale);
        mfd_px(rx, ry, w, h, (p->kind == PROJ_ROCKET) ? 9 : 6);
    }

    /* Enemy blips */
    for (int i = 0; i < MAX_ENEMIES; i++) {
        const Enemy *e = &gs->enemies[i];
        if (!e->alive) continue;
        float dx = torus_delta(e->x, gs->cam_x);
        float dy = torus_delta(e->y, gs->cam_y);
        int rx = cx + (int)((dx * rgt_x + dy * rgt_y) * scale);
        int ry = cy - (int)((dx * fwd_x + dy * fwd_y) * scale);
        if (rx < 2) rx = 2;
        if (rx > w - 3) rx = w - 3;
        if (ry < 2) ry = 2;
        if (ry > h - 3) ry = h - 3;
        uint8_t c = (e->type == ENEMY_AA_GUN) ? 4 :
                    (e->type == ENEMY_RADAR)  ? 8 : 7;
        mfd_rect(rx - 1, ry - 1, 2, 2, w, h, c);
    }

    /* Player center dot */
    mfd_px(cx, cy - 1, w, h, 9);
    mfd_px(cx, cy, w, h, 3);
}

static void build_status_mfd(const GameState *gs, uint32_t fps) {
    const int w = MFD_C_W, h = MFD_C_H;
    mfd_fill(w, h, 0);
    char buf[8];

    /* Top row: HULL bar + FPS */
    mfd_str(4, 4, "HULL", w, h, 2);
    int segs = (gs->armor + 4) / 10;
    if (segs > 10) segs = 10;
    if (segs < 0)  segs = 0;
    uint8_t hcol = (gs->armor > 55) ? 3 : (gs->armor > 30) ? 7 : 4;
    for (int i = 0; i < 10; i++) {
        mfd_rect(26 + i * 5, 3, 4, 7, w, h, (i < segs) ? hcol : 14);
    }
    mfd_str(86, 4, "FPS", w, h, 2);
    mfd_fmt_uint(buf, fps > 99U ? 99U : fps, 2);
    mfd_str(104, 4, buf, w, h, 7);

    /* Middle row: RKT icons + KIL */
    mfd_str(4, 16, "RKT", w, h, 7);
    int rbars = gs->rockets > 8 ? 8 : gs->rockets;
    for (int i = 0; i < 8; i++) {
        mfd_rect(26 + i * 5, 14, 3, 8, w, h, (i < rbars) ? 6 : 14);
    }
    mfd_str(86, 16, "KIL", w, h, 2);
    mfd_fmt_uint(buf, gs->kills > 99U ? 99U : gs->kills, 2);
    mfd_str(104, 16, buf, w, h, 3);

    /* Bottom row: clean status lamps (LOCK | GUN | WARN) */
    uint8_t lock_bg = gs->lock_valid ? 3 : 14;
    uint8_t lock_fg = gs->lock_valid ? 15 : 2;
    mfd_rect(4, 26, 34, 9, w, h, lock_bg);
    mfd_str(11, 28, "LOCK", w, h, lock_fg);

    mfd_rect(43, 26, 34, 9, w, h, gs->gun_muzzle_frames ? 6 : 14);
    mfd_str(53, 28, "GUN", w, h, gs->gun_muzzle_frames ? 15 : 2);

    uint8_t warn_on = (gs->warn_frames > 0 && ((gs->warn_frames >> 2) & 1U));
    mfd_rect(82, 26, 34, 9, w, h, warn_on ? 4 : 5);
    mfd_str(89, 28, "WARN", w, h, warn_on ? 9 : 4);
}

static void build_attitude_mfd(const GameState *gs) {
    const int w = MFD_R_W, h = MFD_R_H;
    mfd_fill(w, h, 0);

    int cx = w / 2;
    int cy = h / 2;
    int pitch_off = (int)((gs->base_horizon - 94.0f) * 0.30f);
    if (pitch_off < -12) pitch_off = -12;
    if (pitch_off >  12) pitch_off =  12;
    for (int x = 3; x < w - 3; x++) {
        int hor_y = cy + pitch_off + (((x - cx) * gs->roll_px) >> 6);
        for (int y = 3; y < h - 3; y++) {
            mfd_px(x, y, w, h, (y < hor_y) ? 10 : 11);
        }
        if (hor_y >= 3 && hor_y < h - 3) mfd_px(x, hor_y, w, h, 3);
    }
    /* Crisp aircraft center wings symbol */
    mfd_line(cx - 11, cy, cx - 3, cy, w, h, 7);
    mfd_line(cx + 3, cy, cx + 11, cy, w, h, 7);
    mfd_px(cx, cy, w, h, 9);

    /* Minimal frame border */
    mfd_line(2, 2, w - 3, 2, w, h, 2);
    mfd_line(2, h - 3, w - 3, h - 3, w, h, 2);
    mfd_line(2, 2, 2, h - 3, w, h, 2);
    mfd_line(w - 3, 2, w - 3, h - 3, w, h, 2);
}

const uint8_t *cockpit_build_mfd(const GameState *gs, uint32_t fps, uint32_t phase,
                                 int *out_x, int *out_y, int *out_w, int *out_h) {
    if (phase == 0U) {
        build_radar_mfd(gs);
        *out_x = MFD_L_X; *out_y = MFD_L_Y; *out_w = MFD_L_W; *out_h = MFD_L_H;
    } else if (phase == 1U) {
        build_status_mfd(gs, fps);
        *out_x = MFD_C_X; *out_y = MFD_C_Y; *out_w = MFD_C_W; *out_h = MFD_C_H;
    } else {
        build_attitude_mfd(gs);
        *out_x = MFD_R_X; *out_y = MFD_R_Y; *out_w = MFD_R_W; *out_h = MFD_R_H;
    }
    return g_mfd_px;
}

void cockpit_update_mfd(const GameState *gs, uint32_t fps, uint32_t phase) {
    int mx, my, mw, mh;
    const uint8_t *buf = cockpit_build_mfd(gs, fps, phase, &mx, &my, &mw, &mh);
    _Alignas(4) uint16_t cl[MFD_L_H];
    _Alignas(4) uint16_t cr[MFD_L_H];

    lcd_set_y_window((uint16_t)(COCKPIT_Y + my), (uint16_t)(COCKPIT_Y + my + mh - 1));
    for (int x = 0; x < mw; x += 2) {
        const uint8_t *bl = buf + x * mh;
        const uint8_t *br = buf + (x + 1) * mh;
        for (int y = 0; y < mh; y++) {
            cl[y] = g_mfd_pal[bl[y] & 0x0FU];
            cr[y] = g_mfd_pal[br[y] & 0x0FU];
        }
        lcd_blit_2col_h((uint16_t)(mx + x), cl, cr, (uint32_t)mh);
    }
}
