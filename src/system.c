#include "system.h"
#include "regs.h"

volatile uint32_t g_ms = 0;

void SysTick_Handler(void) {
    g_ms++;
}

uint32_t millis(void) {
    return g_ms;
}

void delay_ms(uint32_t ms) {
    uint32_t start = g_ms;
    while ((uint32_t)(g_ms - start) < ms) {
        __asm__ volatile("nop");
    }
}

void led_set(int on) {
    /* Black Pill PC13 onboard LED is active LOW */
    if (on) {
        GPIOC->BSRR = (1U << (16 + 13));
    } else {
        GPIOC->BSRR = (1U << 13);
    }
}

void system_init(void) {
    /* Enable PWR clock and select Voltage Scale 1 (required for 100 MHz) */
    RCC_APB1ENR |= (1U << 28);
    (void)RCC_APB1ENR;
    PWR_CR |= (3U << 14);
    (void)PWR_CR;

    /* Try 25 MHz HSE crystal first */
    RCC_CR |= (1U << 16); /* HSEON */
    uint32_t timeout = 500000U;
    while (((RCC_CR & (1U << 17)) == 0U) && (--timeout != 0U)) {
    }

    int use_hse = (timeout != 0U);

    /* Ensure PLL is disabled before reconfiguring */
    RCC_CR &= ~(1U << 24);
    while ((RCC_CR & (1U << 25)) != 0U) {
    }

    /* PLL: VCO_in = 1 MHz, VCO_out = 200 MHz, SYSCLK = 100 MHz (max spec!) */
    if (use_hse) {
        /* PLLM=25, PLLN=200, PLLP=0 (/2), PLLSRC=1 (HSE), PLLQ=5 */
        RCC_PLLCFGR = (25U << 0) | (200U << 6) | (0U << 16) | (1U << 22) | (5U << 24);
    } else {
        /* Fallback to 16 MHz HSI: PLLM=16, PLLN=200, PLLP=0 (/2), PLLSRC=0 (HSI), PLLQ=5 */
        RCC_PLLCFGR = (16U << 0) | (200U << 6) | (0U << 16) | (0U << 22) | (5U << 24);
    }

    /* Enable PLL and wait for lock */
    RCC_CR |= (1U << 24); /* PLLON */
    while ((RCC_CR & (1U << 25)) == 0U) {
    }

    /* Flash: 3 wait states @ 100 MHz, prefetch + I-cache + D-cache */
    FLASH_ACR = 3U | (1U << 8) | (1U << 9) | (1U << 10);

    /* Bus prescalers: HCLK = 100 MHz (/1), APB1 = 50 MHz (/2), APB2 = 100 MHz (/1) */
    uint32_t cfgr = RCC_CFGR;
    cfgr &= ~((0xFU << 4) | (0x7U << 10) | (0x7U << 13));
    cfgr |= (4U << 10); /* PPRE1 = /2 */
    RCC_CFGR = cfgr;

    /* Switch SYSCLK to PLL */
    cfgr = RCC_CFGR;
    cfgr &= ~0x3U;
    cfgr |= 0x2U;
    RCC_CFGR = cfgr;
    while ((RCC_CFGR & (0x3U << 2)) != (0x2U << 2)) {
    }

    /* SysTick: 1 kHz @ 100 MHz */
    SYST_RVR = 100000U - 1U;
    SYST_CVR = 0U;
    SYST_CSR = 7U; /* ENABLE | TICKINT | CLKSOURCE (CPU) */

    /* Enable GPIOC clock and configure PC13 LED output */
    RCC_AHB1ENR |= (1U << 2);
    (void)RCC_AHB1ENR;
    GPIOC->MODER = (GPIOC->MODER & ~(0x3U << 26)) | (0x1U << 26);
    GPIOC->OTYPER &= ~(1U << 13);
    GPIOC->OSPEEDR &= ~(0x3U << 26);
    led_set(0);
}
