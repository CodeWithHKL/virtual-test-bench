/*
 * systick.h - Millisecond tick from the Cortex-M SysTick timer.
 */
#ifndef VTB_SYSTICK_H
#define VTB_SYSTICK_H

#include <stdint.h>

void systick_init(uint32_t tick_hz);
uint32_t systick_ms(void);
void systick_delay_ms(uint32_t ms);

#endif /* VTB_SYSTICK_H */
