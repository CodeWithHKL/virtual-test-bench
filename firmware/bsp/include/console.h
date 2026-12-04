/*
 * console.h - Text output on UART0 (the console/log port).
 *
 * No locking, so these are safe in fault handlers and before the RTOS starts.
 * Tasks should use log_printf() so their lines don't get mixed up.
 */
#ifndef VTB_CONSOLE_H
#define VTB_CONSOLE_H

#include <stdint.h>

void console_init(void);
void console_putc(char c);
void console_puts(const char *s);            /* '\n' is sent as "\r\n" */
void console_put_hex32(uint32_t value);      /* "0x0000ABCD" */
void console_put_u32(uint32_t value);        /* decimal */

#endif /* VTB_CONSOLE_H */
