#ifndef SYSTEM_H
#define SYSTEM_H

#include <stdint.h>

void system_init(void);
uint32_t millis(void);
void delay_ms(uint32_t ms);
void led_set(int on);

#endif /* SYSTEM_H */
