#ifndef LCD_DRIVER_H
#define LCD_DRIVER_H

#include <stdint.h>

#define LCD_W     320
#define LCD_H     240
#define VIEW_H    192
#define COCKPIT_Y 192
#define COCKPIT_H 48

void lcd_init(void);
void lcd_reassert(void);
void lcd_set_y_window(uint16_t y0, uint16_t y1);
void lcd_begin_frame(void);
void lcd_fill(uint16_t color);
void lcd_blit_2col(uint16_t x, const uint16_t *col_l, const uint16_t *col_r);
void lcd_blit_2col_h(uint16_t x, const uint16_t *col_l, const uint16_t *col_r, uint32_t count);

/* Raw Thumb-2 ART I-Cache pixel pusher */
extern void lcd_push_2col_asm(const uint16_t *col_l, const uint16_t *col_r, uint32_t count);

#endif /* LCD_DRIVER_H */
