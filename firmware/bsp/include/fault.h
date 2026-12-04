/*
 * fault.h - Fault and unexpected-exception reporting.
 */
#ifndef VTB_FAULT_H
#define VTB_FAULT_H

#include <stdint.h>

/* Called by Default_Handler for any exception that has no handler. */
__attribute__((noreturn)) void fault_unhandled_exception(uint32_t exception_number);

/* Print a message and stop the system (exits QEMU with `exit_code`). */
__attribute__((noreturn)) void fault_halt(const char *reason, int exit_code);

/* Deliberately execute an undefined instruction (fault-injection tests). */
__attribute__((noreturn)) void fault_trigger_crash(void);

#endif /* VTB_FAULT_H */
