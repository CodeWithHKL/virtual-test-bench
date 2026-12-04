/*
 * log.h - Thread-safe, timestamped logging to the console (UART0).
 *
 * Supports %d %i %u %x %X %s %c %% with the '0' and '-' flags, a width and
 * the 'l' modifier. Use PRIu32 and friends for fixed-width types. Not for
 * use in interrupt handlers.
 */
#ifndef VTB_LOG_H
#define VTB_LOG_H

#include <inttypes.h>

void log_init(void);
void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif /* VTB_LOG_H */
