#ifndef COCKPIT_PANEL_H
#define COCKPIT_PANEL_H

#include <stdint.h>
#include "lcd.h"
#include "game.h"

/* Minimalist MFD rectangles inside the 320x48 cockpit (y = 192..239) */
#define MFD_L_X 12
#define MFD_L_Y 5   /* relative to COCKPIT_Y -> screen y 197..234 */
#define MFD_L_W 48
#define MFD_L_H 38

#define MFD_C_X 100
#define MFD_C_Y 5   /* relative to COCKPIT_Y -> screen y 197..234 */
#define MFD_C_W 120
#define MFD_C_H 38

#define MFD_R_X 260
#define MFD_R_Y 5   /* relative to COCKPIT_Y -> screen y 197..234 */
#define MFD_R_W 48
#define MFD_R_H 38

/* Renders one column (48 pixels) of the static metallic RAH-66 cockpit panel */
void cockpit_render_static_col(int x, uint16_t *out48);

/* Draws full static cockpit panel to LCD (call once per sector load & periodically) */
void cockpit_draw_static(void);

/* Updates one MFD per frame (phase = 0: Radar, 1: Status, 2: Attitude) */
void cockpit_update_mfd(const GameState *gs, uint32_t fps, uint32_t phase);

/* Builds an MFD into internal buffer and returns pointer + dims */
const uint8_t *cockpit_build_mfd(const GameState *gs, uint32_t fps, uint32_t phase,
                                 int *out_x, int *out_y, int *out_w, int *out_h);

/* 16-entry RGB565 CRT/cockpit palette for MFD buffers */
extern const uint16_t g_mfd_pal[16];

#endif /* COCKPIT_PANEL_H */
