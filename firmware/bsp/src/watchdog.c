/*
 * watchdog.c - Driver for the ARM CMSDK APB watchdog.
 *
 * Register layout (ARM CoreLink CMSDK, "APB watchdog"):
 *
 *   Offset  Name     Description
 *   0x000   LOAD     value the counter restarts from
 *   0x004   VALUE    current counter value (counts down at 25 MHz)
 *   0x008   CTRL     bit0 INTEN (interrupt on timeout), bit1 RESEN (reset on 2nd timeout)
 *   0x00C   INTCLR   write any value: clear the interrupt and reload the counter
 *   0x010   RIS      raw interrupt status
 *   0xC00   LOCK     write 0x1ACCE551 to unlock writes, anything else to lock
 */
#include "watchdog.h"

#include <stdbool.h>

#include "board.h"
#include "console.h"
#include "reset.h"

#define WDOG_REG(offset)   (*(volatile uint32_t *)(BOARD_WATCHDOG_BASE + (offset)))
#define WDOG_LOAD          WDOG_REG(0x000u)
#define WDOG_CTRL          WDOG_REG(0x008u)
#define WDOG_INTCLR        WDOG_REG(0x00Cu)
#define WDOG_LOCK          WDOG_REG(0xC00u)

#define WDOG_CTRL_INTEN    (1u << 0)
#define WDOG_CTRL_RESEN    (1u << 1)
#define WDOG_UNLOCK_KEY    0x1ACCE551u

/* Set by the NMI handler, read and cleared by watchdog_feed(). */
static volatile bool s_barked;

void watchdog_start(uint32_t timeout_ms)
{
    WDOG_LOCK = WDOG_UNLOCK_KEY;
    WDOG_LOAD = (BOARD_SYSCLK_HZ / 1000u) * timeout_ms;
    WDOG_CTRL = WDOG_CTRL_INTEN | WDOG_CTRL_RESEN;
    WDOG_LOCK = 0u;
}

void watchdog_feed(void)
{
    WDOG_LOCK = WDOG_UNLOCK_KEY;
    WDOG_INTCLR = 1u;
    WDOG_LOCK = 0u;

    if (s_barked) {
        /* Fed between the bark and the bite, so no reset. */
        s_barked = false;
        reset_set_pending_reason(RESET_REASON_UNKNOWN);
        console_puts("[wdog] fed in time, reset cancelled\n");
    }
}

/*
 * The watchdog is wired to NMI, so this runs even with interrupts masked.
 * It only records the reason. No RTOS calls here, so the raw console is used.
 */
void NMI_Handler(void)
{
    if (!s_barked) {
        s_barked = true;
        reset_set_pending_reason(RESET_REASON_WATCHDOG);
        console_puts("\n[wdog] watchdog expired: system will reset unless fed\n");
    }
}
