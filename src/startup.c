#include <stdint.h>
#include "regs.h"
#include "system.h"

extern uint32_t _estack;
extern uint32_t _sidata;
extern uint32_t _sdata;
extern uint32_t _edata;
extern uint32_t _sbss;
extern uint32_t _ebss;

extern int main(void);

void Reset_Handler(void);
void Default_Handler(void);
void SysTick_Handler(void);

void *memset(void *dst, int c, unsigned int n) {
    uint8_t *p = (uint8_t *)dst;
    while (n--) *p++ = (uint8_t)c;
    return dst;
}

void *memcpy(void *dst, const void *src, unsigned int n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
    return dst;
}

void Default_Handler(void) {
    /* Rapid ~10 Hz PC13 LED blink so a fault is immediately distinguishable from heartbeat */
    RCC_AHB1ENR |= (1U << 2);
    (void)RCC_AHB1ENR;
    GPIOC->MODER = (GPIOC->MODER & ~(0x3U << 26)) | (0x1U << 26);
    while (1) {
        GPIOC->BSRR = (1U << (16 + 13)); /* LED ON (active LOW) */
        for (volatile uint32_t i = 0; i < 600000U; i++) __asm__ volatile("nop");
        GPIOC->BSRR = (1U << 13);        /* LED OFF */
        for (volatile uint32_t i = 0; i < 600000U; i++) __asm__ volatile("nop");
    }
}

void Reset_Handler(void) {
    /* Enable FPU (CP10 & CP11 full access) before any float instructions */
    SCB_CPACR |= (0xFU << 20);
    __asm__ volatile("dsb" ::: "memory");
    __asm__ volatile("isb" ::: "memory");

    /* Copy .data (including .ramfunc Thumb-2 assembly!) from FLASH to SRAM */
    uint32_t *src = &_sidata;
    uint32_t *dst = &_sdata;
    while (dst < &_edata) {
        *dst++ = *src++;
    }

    /* Zero .bss */
    dst = &_sbss;
    while (dst < &_ebss) {
        *dst++ = 0U;
    }

    system_init();
    (void)main();

    while (1) {
        __asm__ volatile("wfi");
    }
}

typedef void (*isr_fn)(void);

__attribute__((section(".isr_vector"), used))
const isr_fn g_vectors[16 + 86] = {
    (isr_fn)(uintptr_t)&_estack, /* 0: Initial Stack Pointer (0x20020000) */
    Reset_Handler,               /* 1: Reset */
    Default_Handler,             /* 2: NMI */
    Default_Handler,             /* 3: HardFault */
    Default_Handler,             /* 4: MemManage */
    Default_Handler,             /* 5: BusFault */
    Default_Handler,             /* 6: UsageFault */
    0, 0, 0, 0,                  /* 7-10: Reserved */
    Default_Handler,             /* 11: SVCall */
    Default_Handler,             /* 12: DebugMon */
    0,                           /* 13: Reserved */
    Default_Handler,             /* 14: PendSV */
    SysTick_Handler,             /* 15: SysTick */
    [16 ... 101] = Default_Handler,
};
