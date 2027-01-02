#include "lcd.h"
#include "regs.h"
#include "system.h"

/*
 * Verified STM32F411CE <-> Anet ET4 320x240 8-bit 8080 Parallel LCD Pinout:
 *   PA0..PA7 : DB0..DB7 (data bus)
 *   PB0      : CS  (active LOW)
 *   PB1      : DC/RS (0 = command, 1 = data)
 *   PB9      : WR  (active LOW write strobe)
 *   PB10     : RST (active LOW reset)
 */

#define PIN_CS_LOW()   (GPIOB->BSRR = (1U << (16 + 0)))
#define PIN_CS_HIGH()  (GPIOB->BSRR = (1U << 0))
#define PIN_DC_LOW()   (GPIOB->BSRR = (1U << (16 + 1)))
#define PIN_DC_HIGH()  (GPIOB->BSRR = (1U << 1))
#define PIN_WR_LOW()   (GPIOB->BSRR = (1U << (16 + 9)))
#define PIN_WR_HIGH()  (GPIOB->BSRR = (1U << 9))
#define PIN_RST_LOW()  (GPIOB->BSRR = (1U << (16 + 10)))
#define PIN_RST_HIGH() (GPIOB->BSRR = (1U << 10))

static inline void delay_nops_4(void) {
    __asm__ volatile("nop\nnop\nnop\nnop" ::: "memory");
}

static inline void lcd_write8_cmd(uint8_t byte) {
    GPIOA->BSRR = 0x00FF0000U | (uint32_t)byte;
    delay_nops_4();
    PIN_WR_LOW();
    delay_nops_4();
    PIN_WR_HIGH();
    delay_nops_4();
}

static inline void lcd_cmd(uint8_t cmd) {
    PIN_DC_LOW();
    delay_nops_4();
    lcd_write8_cmd(cmd);
    PIN_DC_HIGH();
    delay_nops_4();
}

static void lcd_send_config(void) {
    lcd_cmd(0x3A);         /* COLMOD */
    lcd_write8_cmd(0x55);  /* 16-bit RGB565 */

    lcd_cmd(0x36);         /* MADCTL */
    lcd_write8_cmd(0xA0);  /* Landscape 320x240 */

    lcd_cmd(0x20);         /* INVOFF */
    lcd_cmd(0x13);         /* NORON */
    delay_ms(10);
    lcd_cmd(0x29);         /* DISPON */
    delay_ms(10);
}

static void lcd_send_config_fast(void) {
    /* Zero-stall register reassert (display already awake) */
    lcd_cmd(0x3A);         /* COLMOD */
    lcd_write8_cmd(0x55);  /* 16-bit RGB565 */
    lcd_cmd(0x36);         /* MADCTL */
    lcd_write8_cmd(0xA0);  /* Landscape 320x240 */
    lcd_cmd(0x20);         /* INVOFF */
    lcd_cmd(0x13);         /* NORON */
    lcd_cmd(0x29);         /* DISPON */
}

void lcd_set_y_window(uint16_t y0, uint16_t y1) {
    PIN_CS_LOW();
    lcd_cmd(0x2B);
    lcd_write8_cmd((uint8_t)(y0 >> 8));
    lcd_write8_cmd((uint8_t)(y0 & 0xFFU));
    lcd_write8_cmd((uint8_t)(y1 >> 8));
    lcd_write8_cmd((uint8_t)(y1 & 0xFFU));
    PIN_CS_HIGH();
}

void lcd_begin_frame(void) {
    lcd_set_y_window(0U, (uint16_t)(VIEW_H - 1U));
}

void lcd_init(void) {
    RCC_AHB1ENR |= (1U << 0) | (1U << 1);
    (void)RCC_AHB1ENR;

    /* PA0..PA7: output, push-pull, MEDIUM speed (01), no pull */
    GPIOA->MODER   = (GPIOA->MODER   & 0xFFFF0000U) | 0x00005555U;
    GPIOA->OSPEEDR = (GPIOA->OSPEEDR & 0xFFFF0000U) | 0x00005555U;
    GPIOA->OTYPER &= ~0x000000FFU;
    GPIOA->PUPDR  &= ~0x0000FFFFU;

    /* PB0, PB1, PB9, PB10: output, push-pull, MEDIUM speed (01), no pull */
    const uint32_t pb_mode_mask = (0x3U << 0) | (0x3U << 2) | (0x3U << 18) | (0x3U << 20);
    const uint32_t pb_out_val   = (0x1U << 0) | (0x1U << 2) | (0x1U << 18) | (0x1U << 20);
    const uint32_t pb_pin_mask  = (1U << 0) | (1U << 1) | (1U << 9) | (1U << 10);

    GPIOB->MODER   = (GPIOB->MODER   & ~pb_mode_mask) | pb_out_val;
    GPIOB->OSPEEDR = (GPIOB->OSPEEDR & ~pb_mode_mask) | pb_out_val;
    GPIOB->OTYPER &= ~pb_pin_mask;
    GPIOB->PUPDR  &= ~pb_mode_mask;

    GPIOB->BSRR = pb_pin_mask;
    delay_ms(10);

    PIN_RST_LOW();
    delay_ms(25);
    PIN_RST_HIGH();
    delay_ms(150);

    PIN_CS_LOW();
    delay_nops_4();
    lcd_cmd(0x11); /* SLPOUT */
    delay_ms(120);
    lcd_send_config();
    PIN_CS_HIGH();

    lcd_fill(0x0000);
}

void lcd_reassert(void) {
    PIN_CS_LOW();
    delay_nops_4();
    lcd_send_config_fast();
    PIN_CS_HIGH();
}

void lcd_fill(uint16_t color) {
    _Alignas(4) static uint16_t strip[LCD_H];
    for (int i = 0; i < LCD_H; i++) strip[i] = color;
    lcd_set_y_window(0U, (uint16_t)(LCD_H - 1U));
    for (uint16_t x = 0; x < LCD_W; x += 2U) {
        lcd_blit_2col_h(x, strip, strip, LCD_H);
    }
}

void lcd_blit_2col_h(uint16_t x, const uint16_t *col_l, const uint16_t *col_r, uint32_t count) {
    uint16_t x1 = (uint16_t)(x + 1U);
    PIN_CS_LOW();
    lcd_cmd(0x2A); /* CASET: 2-column vertical strip [x, x+1] */
    lcd_write8_cmd((uint8_t)(x >> 8));
    lcd_write8_cmd((uint8_t)(x & 0xFFU));
    lcd_write8_cmd((uint8_t)(x1 >> 8));
    lcd_write8_cmd((uint8_t)(x1 & 0xFFU));

    lcd_cmd(0x2C); /* RAMWR */
    lcd_push_2col_asm(col_l, col_r, count);
    PIN_CS_HIGH();
}

void lcd_blit_2col(uint16_t x, const uint16_t *col_l, const uint16_t *col_r) {
    lcd_blit_2col_h(x, col_l, col_r, VIEW_H);
}
