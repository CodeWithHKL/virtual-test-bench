/*
 * reset.c - Reset control and reset-reason tracking.
 */
#include "reset.h"

#include <stdbool.h>

#include "board.h"

#define RESET_RECORD_MAGIC 0x5AFEB007u

/*
 * In .noinit, so Reset_Handler leaves it alone and it survives a reset.
 * RAM is random at power-up (zeros under QEMU), so the record only counts
 * if the magic and the check value both match.
 */
typedef struct {
    uint32_t magic;
    uint32_t boot_count;
    uint32_t pending_reason;
    uint32_t check;
} reset_record_t;

__attribute__((section(".noinit"))) static volatile reset_record_t s_record;

static reset_reason_t s_last_reason = RESET_REASON_POWER_ON;
static uint32_t s_boot_count;

static uint32_t record_check(void)
{
    return ~(s_record.magic ^ s_record.boot_count ^ s_record.pending_reason);
}

static void record_seal(void)
{
    s_record.check = record_check();
}

void reset_init(void)
{
    const bool valid = (s_record.magic == RESET_RECORD_MAGIC) &&
                       (s_record.check == record_check()) &&
                       (s_record.pending_reason <= RESET_REASON_UNKNOWN);
    if (valid) {
        s_last_reason = (reset_reason_t)s_record.pending_reason;
        s_record.boot_count++;
    } else {
        s_last_reason = RESET_REASON_POWER_ON;
        s_record.magic = RESET_RECORD_MAGIC;
        s_record.boot_count = 1u;
    }
    s_boot_count = s_record.boot_count;

    /* Any reset nobody records a reason for (lockup, debugger) is unknown. */
    s_record.pending_reason = RESET_REASON_UNKNOWN;
    record_seal();
}

reset_reason_t reset_last_reason(void)
{
    return s_last_reason;
}

uint32_t reset_boot_count(void)
{
    return s_boot_count;
}

const char *reset_reason_name(reset_reason_t reason)
{
    switch (reason) {
    case RESET_REASON_POWER_ON: return "power-on";
    case RESET_REASON_SOFTWARE: return "software";
    case RESET_REASON_WATCHDOG: return "watchdog";
    case RESET_REASON_UNKNOWN:  return "unknown";
    }
    return "?";
}

void reset_set_pending_reason(reset_reason_t reason)
{
    s_record.pending_reason = (uint32_t)reason;
    record_seal();
}

void reset_system(reset_reason_t reason)
{
    reset_set_pending_reason(reason);
    cpu_disable_irq();
    cpu_dsb(); /* make sure the record is written before the reset */

    /* AIRCR needs the key 0x05FA in the top half. Bit 2 is SYSRESETREQ. */
    SCB_AIRCR = (0x05FAu << 16) | (1u << 2);
    cpu_dsb();
    for (;;) {
        /* Wait for the reset to take effect. */
    }
}
