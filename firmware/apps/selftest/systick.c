/*
 * systick.c - SysTick driver.
 */
#include "systick.h"

#include "board.h"

#define SYST_CSR_ENABLE     (1u << 0)
#define SYST_CSR_TICKINT    (1u << 1)  /* raise the SysTick exception at zero */
#define SYST_CSR_CLKSOURCE  (1u << 2)  /* 1 = processor clock */

/* Written by the ISR. Aligned 32-bit access is atomic here, so no lock. */
static volatile uint32_t s_ticks;

void systick_init(uint32_t tick_hz)
{
    SYST_CSR = 0;                                  /* stop while configuring */
    SYST_RVR = (BOARD_SYSCLK_HZ / tick_hz) - 1u;   /* counts N..0 = N+1 cycles */
    SYST_CVR = 0;                                  /* any write clears the counter */
    SYST_CSR = SYST_CSR_CLKSOURCE | SYST_CSR_TICKINT | SYST_CSR_ENABLE;
}

uint32_t systick_ms(void)
{
    return s_ticks;
}

void systick_delay_ms(uint32_t ms)
{
    const uint32_t start = s_ticks;
    /* Unsigned subtraction handles wraparound. */
    while ((uint32_t)(s_ticks - start) < ms) {
        cpu_wfi();
    }
}

void SysTick_Handler(void)
{
    s_ticks++;
}
