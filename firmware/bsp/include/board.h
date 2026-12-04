/*
 * board.h - Memory map and constants for the MPS2 AN385 board (Cortex-M3).
 *
 * Addresses come from the ARM AN385 application note and the ARMv7-M
 * Architecture Reference Manual.
 */
#ifndef VTB_BOARD_H
#define VTB_BOARD_H

#include <stdint.h>

/* 25 MHz core clock. SysTick and the watchdog count at this rate. */
#define BOARD_SYSCLK_HZ        25000000u

/* ---- Peripherals (AN385) ------------------------------------------------ */
#define BOARD_UART0_BASE       0x40004000u   /* console and log */
#define BOARD_UART1_BASE       0x40005000u   /* binary data link */
#define BOARD_WATCHDOG_BASE    0x40008000u   /* CMSDK APB watchdog, wired to NMI */

/* External interrupt numbers (IRQn), from the AN385 application note. */
#define BOARD_IRQ_UART0_RX     0u
#define BOARD_IRQ_UART0_TX     1u
#define BOARD_IRQ_UART1_RX     2u
#define BOARD_IRQ_UART1_TX     3u

/* ---- Cortex-M3 System Control Space (same on every Cortex-M3) ---------- */
#define SCB_CPUID              (*(volatile const uint32_t *)0xE000ED00u)
#define SCB_AIRCR              (*(volatile uint32_t *)0xE000ED0Cu) /* reset control */
#define SCB_CFSR               (*(volatile uint32_t *)0xE000ED28u) /* Configurable Fault Status */
#define SCB_HFSR               (*(volatile uint32_t *)0xE000ED2Cu) /* HardFault Status */
#define SCB_MMFAR              (*(volatile uint32_t *)0xE000ED34u) /* MemManage Fault Address */
#define SCB_BFAR               (*(volatile uint32_t *)0xE000ED38u) /* BusFault Address */

#define SYST_CSR               (*(volatile uint32_t *)0xE000E010u) /* SysTick Control & Status */
#define SYST_RVR               (*(volatile uint32_t *)0xE000E014u) /* SysTick Reload Value */
#define SYST_CVR               (*(volatile uint32_t *)0xE000E018u) /* SysTick Current Value */

/* ---- NVIC ----------------------------------------------------------------- */
#define NVIC_ISER(n)           (*(volatile uint32_t *)(0xE000E100u + 4u * (n))) /* set-enable */
#define NVIC_ICER(n)           (*(volatile uint32_t *)(0xE000E180u + 4u * (n))) /* clear-enable */
#define NVIC_ICPR(n)           (*(volatile uint32_t *)(0xE000E280u + 4u * (n))) /* clear-pending */
#define NVIC_IPR(irq)          (*(volatile uint8_t  *)(0xE000E400u + (irq)))    /* priority, 1 byte each */

/*
 * A lower number is more urgent. Only the top bits of the priority byte are
 * implemented, so use values like 0x00, 0x20 ... 0xE0.
 */
static inline void nvic_set_priority(uint32_t irq, uint8_t priority) { NVIC_IPR(irq) = priority; }
static inline void nvic_enable_irq(uint32_t irq)  { NVIC_ISER(irq >> 5) = 1u << (irq & 31u); }
static inline void nvic_disable_irq(uint32_t irq) { NVIC_ICER(irq >> 5) = 1u << (irq & 31u); }
static inline void nvic_clear_pending(uint32_t irq) { NVIC_ICPR(irq >> 5) = 1u << (irq & 31u); }

/* ---- CPU instructions ---------------------------------------------------- */
static inline void cpu_wfi(void) { __asm volatile("wfi" ::: "memory"); }
static inline void cpu_dsb(void) { __asm volatile("dsb" ::: "memory"); }
static inline void cpu_disable_irq(void) { __asm volatile("cpsid i" ::: "memory"); }

#endif /* VTB_BOARD_H */
