#ifndef REGS_H
#define REGS_H

#include <stdint.h>

#define REG32(addr) (*(volatile uint32_t *)(uintptr_t)(addr))

/* Core / SCB / SysTick */
#define SCB_CPACR      REG32(0xE000ED88UL)
#define SYST_CSR       REG32(0xE000E010UL)
#define SYST_RVR       REG32(0xE000E014UL)
#define SYST_CVR       REG32(0xE000E018UL)

/* FLASH */
#define FLASH_BASE     0x40023C00UL
#define FLASH_ACR      REG32(FLASH_BASE + 0x00UL)

/* PWR */
#define PWR_BASE       0x40007000UL
#define PWR_CR         REG32(PWR_BASE + 0x00UL)

/* RCC */
#define RCC_BASE       0x40023800UL
#define RCC_CR         REG32(RCC_BASE + 0x00UL)
#define RCC_PLLCFGR    REG32(RCC_BASE + 0x04UL)
#define RCC_CFGR       REG32(RCC_BASE + 0x08UL)
#define RCC_AHB1ENR    REG32(RCC_BASE + 0x30UL)
#define RCC_APB1ENR    REG32(RCC_BASE + 0x40UL)

/* GPIO */
typedef struct {
    volatile uint32_t MODER;
    volatile uint32_t OTYPER;
    volatile uint32_t OSPEEDR;
    volatile uint32_t PUPDR;
    volatile uint32_t IDR;
    volatile uint32_t ODR;
    volatile uint32_t BSRR;
    volatile uint32_t LCKR;
    volatile uint32_t AFR[2];
} GPIO_TypeDef;

#define GPIOA          ((GPIO_TypeDef *)0x40020000UL)
#define GPIOB          ((GPIO_TypeDef *)0x40020400UL)
#define GPIOC          ((GPIO_TypeDef *)0x40020800UL)

#endif /* REGS_H */
