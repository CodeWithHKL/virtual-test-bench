/*
 * startup.c - Vector table and reset handler, written in C.
 */
#include <stdint.h>

#include "fault.h"
#include "semihosting.h"

/* Symbols defined by the linker script (linker/mps2_an385.ld). */
extern uint32_t _sidata; /* start of .data initial values, in flash */
extern uint32_t _sdata;  /* start of .data in RAM */
extern uint32_t _edata;  /* end of .data in RAM */
extern uint32_t _sbss;   /* start of .bss */
extern uint32_t _ebss;   /* end of .bss */
extern uint32_t _estack; /* top of the stack (initial SP) */

int main(void);

__attribute__((noreturn)) void Reset_Handler(void);
void Default_Handler(void);

/* Every handler falls back to Default_Handler unless another file defines it. */
#define WEAK_DEFAULT __attribute__((weak, alias("Default_Handler")))

void NMI_Handler(void)        WEAK_DEFAULT;
void HardFault_Handler(void)  WEAK_DEFAULT;
void MemManage_Handler(void)  WEAK_DEFAULT;
void BusFault_Handler(void)   WEAK_DEFAULT;
void UsageFault_Handler(void) WEAK_DEFAULT;
void SVC_Handler(void)        WEAK_DEFAULT;
void DebugMon_Handler(void)   WEAK_DEFAULT;
void PendSV_Handler(void)     WEAK_DEFAULT;
void SysTick_Handler(void)    WEAK_DEFAULT;

/* AN385 external interrupts (IRQ numbers from the AN385 application note). */
void UART0_RX_IRQHandler(void) WEAK_DEFAULT;  /* IRQ 0 */
void UART0_TX_IRQHandler(void) WEAK_DEFAULT;  /* IRQ 1 */
void UART1_RX_IRQHandler(void) WEAK_DEFAULT;  /* IRQ 2 */
void UART1_TX_IRQHandler(void) WEAK_DEFAULT;  /* IRQ 3 */
void TIMER0_IRQHandler(void)   WEAK_DEFAULT;  /* IRQ 8 */
void TIMER1_IRQHandler(void)   WEAK_DEFAULT;  /* IRQ 9 */

typedef void (*vector_t)(void);

#define VTB_NUM_IRQS 32

/*
 * The linker script places .isr_vector at address 0. `used` keeps it, since
 * no code references it. The IRQ range is filled with Default_Handler and
 * then overridden entry by entry, hence -Woverride-init is off here.
 */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"
__attribute__((section(".isr_vector"), used))
const vector_t g_vector_table[16 + VTB_NUM_IRQS] = {
    /* ---- Cortex-M3 system exceptions ---- */
    [0]  = (vector_t)(uintptr_t)&_estack, /* initial stack pointer (not a function) */
    [1]  = Reset_Handler,
    [2]  = NMI_Handler,
    [3]  = HardFault_Handler,
    [4]  = MemManage_Handler,
    [5]  = BusFault_Handler,
    [6]  = UsageFault_Handler,
    /* 7-10 reserved */
    [11] = SVC_Handler,       /* FreeRTOS uses this to start the first task */
    [12] = DebugMon_Handler,
    /* 13 reserved */
    [14] = PendSV_Handler,    /* FreeRTOS switches tasks here */
    [15] = SysTick_Handler,   /* periodic tick */

    /* ---- External interrupts (IRQ n is at index 16 + n) ---- */
    [16 ... 16 + VTB_NUM_IRQS - 1] = Default_Handler,
    [16 + 0] = UART0_RX_IRQHandler,
    [16 + 1] = UART0_TX_IRQHandler,
    [16 + 2] = UART1_RX_IRQHandler,
    [16 + 3] = UART1_TX_IRQHandler,
    [16 + 8] = TIMER0_IRQHandler,
    [16 + 9] = TIMER1_IRQHandler,
};
#pragma GCC diagnostic pop

void Reset_Handler(void)
{
    /* Copy .data from flash to RAM. */
    uint32_t *src = &_sidata;
    uint32_t *dst = &_sdata;
    while (dst < &_edata) {
        *dst++ = *src++;
    }

    /* Zero .bss. */
    for (dst = &_sbss; dst < &_ebss;) {
        *dst++ = 0;
    }

    /*
     * No static constructors, so __libc_init_array() is skipped. Returning
     * from main() ends the QEMU run with main()'s value as the exit code.
     */
    const int rc = main();
    semihost_exit(rc);
}

/* Any exception without its own handler ends up here. */
void Default_Handler(void)
{
    uint32_t ipsr;
    __asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    fault_unhandled_exception(ipsr & 0x1FFu);
}
