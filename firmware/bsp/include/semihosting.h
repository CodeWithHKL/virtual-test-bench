/*
 * semihosting.h - Talk to the debugger/emulator from firmware.
 *
 * Only used to exit QEMU with an exit code, so tests and CI can see whether
 * the firmware passed.
 *
 * WARNING: on real hardware with no debugger attached, a semihosting call
 * faults.
 */
#ifndef VTB_SEMIHOSTING_H
#define VTB_SEMIHOSTING_H

/* Exit codes reported to QEMU's process exit status. */
enum {
    VTB_EXIT_PASS            = 0,
    VTB_EXIT_TEST_FAILED     = 1,
    VTB_EXIT_UNHANDLED_IRQ   = 2,
    VTB_EXIT_HARDFAULT       = 3,
    VTB_EXIT_ASSERT          = 4,  /* failed assertion or RTOS stack overflow */
};

__attribute__((noreturn)) void semihost_exit(int code);

#endif /* VTB_SEMIHOSTING_H */
