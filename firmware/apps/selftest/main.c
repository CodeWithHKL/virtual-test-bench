/*
 * main.c - Boot self-test.
 *
 * Checks the startup code and interrupts, then exits QEMU with 0 (pass) or
 * 1 (fail).
 */
#include <stdbool.h>
#include <stdint.h>

#include "board.h"
#include "semihosting.h"
#include "systick.h"
#include "console.h"

#ifndef VTB_VERSION
#define VTB_VERSION "dev"
#endif

/* volatile so the checks read what Reset_Handler wrote, not a folded constant. */
volatile uint32_t g_data_check = 0xC0FFEE42u; /* goes in .data */
volatile uint32_t g_bss_check;                /* goes in .bss  */

static unsigned s_failures;

static void check(const char *name, bool ok)
{
    console_puts("[test] ");
    console_puts(name);
    console_puts(" ... ");
    console_puts(ok ? "PASS\n" : "FAIL\n");
    if (!ok) {
        s_failures++;
    }
}

/* Decode the CPUID register (ARMv7-M ARM, B3.2.3). */
static uint32_t print_cpu_info(void)
{
    const uint32_t cpuid = SCB_CPUID;
    const uint32_t implementer = (cpuid >> 24) & 0xFFu;
    const uint32_t variant     = (cpuid >> 20) & 0xFu;
    const uint32_t partno      = (cpuid >> 4) & 0xFFFu;
    const uint32_t revision    = cpuid & 0xFu;

    console_puts("[boot] CPUID=");
    console_put_hex32(cpuid);
    console_puts(implementer == 0x41u ? " (ARM " : " (unknown vendor ");
    switch (partno) {
    case 0xC20: console_puts("Cortex-M0"); break;
    case 0xC23: console_puts("Cortex-M3"); break;
    case 0xC24: console_puts("Cortex-M4"); break;
    case 0xC27: console_puts("Cortex-M7"); break;
    default:    console_puts("unknown core"); break;
    }
    console_puts(" r");
    console_put_u32(variant);
    console_puts("p");
    console_put_u32(revision);
    console_puts(")\n");
    return partno;
}

int main(void)
{
    console_init();
    console_puts("\n[boot] Virtual Test Bench firmware v" VTB_VERSION "\n");

    const uint32_t partno = print_cpu_info();

    check(".data initialised from flash", g_data_check == 0xC0FFEE42u);
    check(".bss zeroed", g_bss_check == 0u);
    check("CPU is a Cortex-M3", partno == 0xC23u);

    /* Hangs if interrupts are broken, and the run script's timeout fails the test. */
    systick_init(1000u); /* 1 ms per tick */
    systick_delay_ms(100u);
    check("SysTick interrupt reached 100 ticks", systick_ms() >= 100u);

#ifdef VTB_INJECT_FAULT
    /* The fault test build checks that the HardFault handler reports crashes. */
    console_puts("[boot] injecting fault: executing an undefined instruction\n");
    __asm volatile("udf #0");
#endif

    if (s_failures != 0u) {
        console_puts("[boot] ");
        console_put_u32(s_failures);
        console_puts(" check(s) FAILED\n");
        return VTB_EXIT_TEST_FAILED;
    }
    console_puts("[boot] all checks passed\n");
    return VTB_EXIT_PASS;
}
