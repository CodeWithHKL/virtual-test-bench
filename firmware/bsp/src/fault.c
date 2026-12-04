/*
 * fault.c - HardFault handler that reports what went wrong.
 *
 * Prints the fault status registers and the faulting PC, then exits QEMU
 * with a failure code so CI fails too.
 */
#include "fault.h"

#include "board.h"
#include "semihosting.h"
#include "console.h"

/* Name of each Configurable Fault Status Register (CFSR) bit we decode. */
static const struct {
    uint32_t bit;
    const char *name;
} k_cfsr_bits[] = {
    /* MemManage faults (MMFSR, bits 0-7) */
    { 1u << 0,  "IACCVIOL"    },  /* instruction fetch from a no-execute region */
    { 1u << 1,  "DACCVIOL"    },  /* data access violation */
    { 1u << 3,  "MUNSTKERR"   },
    { 1u << 4,  "MSTKERR"     },
    /* Bus faults (BFSR, bits 8-15) */
    { 1u << 8,  "IBUSERR"     },
    { 1u << 9,  "PRECISERR"   },  /* bad data address, BFAR holds it */
    { 1u << 10, "IMPRECISERR" },
    { 1u << 11, "UNSTKERR"    },
    { 1u << 12, "STKERR"      },  /* stack overflow often shows up here */
    /* Usage faults (UFSR, bits 16-31) */
    { 1u << 16, "UNDEFINSTR"  },  /* undefined instruction */
    { 1u << 17, "INVSTATE"    },  /* e.g. jumping to an even address (no Thumb bit) */
    { 1u << 18, "INVPC"       },
    { 1u << 19, "NOCP"        },  /* no coprocessor */
    { 1u << 24, "UNALIGNED"   },
    { 1u << 25, "DIVBYZERO"   },
};

/*
 * frame points at the registers the CPU stacked on entry
 *   frame[0..3] = r0-r3, frame[4] = r12, frame[5] = lr, frame[6] = pc, frame[7] = xPSR
 *
 * Not static because HardFault_Handler branches to it from assembly.
 */
__attribute__((used, noreturn)) void fault_hardfault_report(const uint32_t *frame)
{
    const uint32_t cfsr = SCB_CFSR;
    const uint32_t hfsr = SCB_HFSR;

    console_init(); /* the fault may happen before main() has called it */

    /* Kept on one line so tests can match it with a single pattern. */
    console_puts("\n[fault] HardFault:");
    for (unsigned i = 0; i < sizeof k_cfsr_bits / sizeof k_cfsr_bits[0]; i++) {
        if (cfsr & k_cfsr_bits[i].bit) {
            console_putc(' ');
            console_puts(k_cfsr_bits[i].name);
        }
    }
    if (hfsr & (1u << 30)) {
        console_puts(" FORCED"); /* a configurable fault was escalated to HardFault */
    }
    if (hfsr & (1u << 1)) {
        console_puts(" VECTTBL"); /* failed to read the vector table */
    }
    console_puts("\n");

    console_puts("[fault]   CFSR="); console_put_hex32(cfsr);
    console_puts(" HFSR=");          console_put_hex32(hfsr);
    console_puts("\n[fault]   PC=");  console_put_hex32(frame[6]);
    console_puts(" LR=");            console_put_hex32(frame[5]);
    console_puts(" xPSR=");          console_put_hex32(frame[7]);
    console_puts("\n");
    if (cfsr & (1u << 15)) {
        console_puts("[fault]   BFAR="); console_put_hex32(SCB_BFAR); console_puts("\n");
    }
    if (cfsr & (1u << 7)) {
        console_puts("[fault]   MMFAR="); console_put_hex32(SCB_MMFAR); console_puts("\n");
    }
    console_puts("[fault]   look up the PC with: arm-none-eabi-addr2line -e <image>.elf <PC>\n");

    semihost_exit(VTB_EXIT_HARDFAULT);
}

/*
 * Bit 2 of EXC_RETURN in LR says whether the frame is on MSP or PSP (tasks).
 * Naked, so no prologue touches the stack before we read it.
 */
__attribute__((naked)) void HardFault_Handler(void)
{
    __asm volatile(
        "tst   lr, #4                 \n"
        "ite   eq                     \n"
        "mrseq r0, msp                \n"
        "mrsne r0, psp                \n"
        "b     fault_hardfault_report \n");
}

void fault_unhandled_exception(uint32_t exception_number)
{
    console_init();
    console_puts("\n[fault] unhandled exception #");
    console_put_u32(exception_number);
    if (exception_number >= 16u) {
        console_puts(" (IRQ ");
        console_put_u32(exception_number - 16u);
        console_puts(")");
    }
    console_puts("\n");
    semihost_exit(VTB_EXIT_UNHANDLED_IRQ);
}

void fault_halt(const char *reason, int exit_code)
{
    cpu_disable_irq();
    console_puts("\n[fault] system halted: ");
    console_puts(reason);
    console_puts("\n");
    semihost_exit(exit_code);
}

void fault_trigger_crash(void)
{
    __asm volatile("udf #0");
    for (;;) {
    }
}
