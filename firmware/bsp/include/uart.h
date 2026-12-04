/*
 * uart.h - Driver for the ARM CMSDK APB UART (UART0 and UART1 on AN385).
 *
 * Under QEMU each UART goes wherever its -serial option points (terminal,
 * file or TCP socket).
 */
#ifndef VTB_UART_H
#define VTB_UART_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    UART_0 = 0,
    UART_1 = 1,
} uart_id_t;

/* Sets the baud rate and enables the transmitter. */
void uart_init(uart_id_t id, uint32_t baudrate);

void uart_putc(uart_id_t id, uint8_t c);                          /* blocks while TX is full */
void uart_write(uart_id_t id, const uint8_t *data, size_t len);
bool uart_try_getc(uart_id_t id, uint8_t *out);                   /* false if nothing waiting */

/*
 * Turns on the receiver and its interrupt. Set up the NVIC before calling,
 * since a byte can arrive as soon as this returns.
 */
void uart_rx_irq_enable(uart_id_t id);
void uart_rx_irq_clear(uart_id_t id);

#endif /* VTB_UART_H */
