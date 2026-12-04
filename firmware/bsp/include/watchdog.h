/*
 * watchdog.h - Hardware watchdog (ARM CMSDK APB watchdog).
 *
 * Two stages:
 *   1. First timeout raises an NMI ("bark") and we record the reason.
 *   2. Second timeout resets the chip ("bite") if it still wasn't fed.
 */
#ifndef VTB_WATCHDOG_H
#define VTB_WATCHDOG_H

#include <stdint.h>

/* Start the watchdog. The chip resets ~2 x timeout_ms after the last feed. */
void watchdog_start(uint32_t timeout_ms);

/* Restart the countdown. Call this regularly while the system is healthy. */
void watchdog_feed(void);

#endif /* VTB_WATCHDOG_H */
