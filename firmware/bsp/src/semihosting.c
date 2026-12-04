/*
 * semihosting.c - ARM semihosting calls.
 *
 * Operation number in r0, argument pointer in r1, then bkpt 0xAB. The host
 * writes the result back to r0.
 */
#include "semihosting.h"

#include <stdint.h>

#define SYS_EXIT_EXTENDED            0x20u
#define ADP_STOPPED_APPLICATION_EXIT 0x20026u

static int semihost_call(uint32_t op, void *args)
{
    register uint32_t r0 __asm__("r0") = op;
    register void *r1 __asm__("r1") = args;
    __asm volatile("bkpt 0xAB" : "+r"(r0) : "r"(r1) : "memory");
    return (int)r0;
}

void semihost_exit(int code)
{
    /* SYS_EXIT_EXTENDED takes {reason, exit code} and QEMU exits with that code. */
    uint32_t block[2] = { ADP_STOPPED_APPLICATION_EXIT, (uint32_t)code };
    (void)semihost_call(SYS_EXIT_EXTENDED, block);

    /* Only reached if no host is listening (e.g. real hardware). */
    for (;;) {
    }
}
