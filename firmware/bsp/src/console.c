/*
 * console.c - Text output on UART0.
 */
#include "console.h"

#include "uart.h"

#define CONSOLE_UART      UART_0
#define CONSOLE_BAUDRATE  115200u

void console_init(void)
{
    uart_init(CONSOLE_UART, CONSOLE_BAUDRATE);
}

void console_putc(char c)
{
    uart_putc(CONSOLE_UART, (uint8_t)c);
}

void console_puts(const char *s)
{
    while (*s != '\0') {
        if (*s == '\n') {
            console_putc('\r');
        }
        console_putc(*s++);
    }
}

void console_put_hex32(uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    console_puts("0x");
    for (int shift = 28; shift >= 0; shift -= 4) {
        console_putc(digits[(value >> shift) & 0xFu]);
    }
}

void console_put_u32(uint32_t value)
{
    char buf[10]; /* 4294967295 has 10 digits */
    int len = 0;
    do {
        buf[len++] = (char)('0' + (value % 10u));
        value /= 10u;
    } while (value != 0u);
    while (len > 0) {
        console_putc(buf[--len]);
    }
}
