/*
 * reset.h - Reset control and "why did we reset?" tracking.
 *
 * The reason is written to a .noinit RAM record just before a reset and
 * read back after the reboot. RAM survives a reset but not a power cycle.
 */
#ifndef VTB_RESET_H
#define VTB_RESET_H

#include <stdint.h>

/* Values match the protocol's reset-reason field (lib/protocol). */
typedef enum {
    RESET_REASON_POWER_ON = 0,  /* no valid record, so first boot */
    RESET_REASON_SOFTWARE = 1,  /* requested by firmware (e.g. a RESET command) */
    RESET_REASON_WATCHDOG = 2,  /* something hung */
    RESET_REASON_UNKNOWN  = 3,  /* reset without a recorded reason */
} reset_reason_t;

/* Call once, first thing in main(). Reads and updates the record. */
void reset_init(void);

reset_reason_t reset_last_reason(void);
uint32_t reset_boot_count(void);
const char *reset_reason_name(reset_reason_t reason);

/* Record the reason for a reset that is about to happen. */
void reset_set_pending_reason(reset_reason_t reason);

/* Reset the whole chip now (via SYSRESETREQ in the AIRCR register). */
__attribute__((noreturn)) void reset_system(reset_reason_t reason);

#endif /* VTB_RESET_H */
