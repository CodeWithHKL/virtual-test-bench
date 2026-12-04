/*
 * uart.c - Register-level driver for the ARM CMSDK APB UART.
 *
 * Register layout (ARM CoreLink CMSDK, "APB UART"):
 *
 *   Offset  Name       Description
 *   0x00    DATA       write: byte to transmit / read: received byte
 *   0x04    STATE      bit0 TX buffer full, bit1 RX buffer full
 *   0x08    CTRL       bit0 TX enable, bit1 RX enable,
 *                      bit2 TX interrupt enable, bit3 RX interrupt enable
 *   0x0C    INTSTATUS  read: pending interrupts / write 1: clear
 *   0x10    BAUDDIV    baud rate divider (minimum 16)
 */
#include "uart.h"

#include "board.h"

typedef struct {
    volatile uint32_t DATA;
    volatile uint32_t STATE;
    volatile uint32_t CTRL;
    volatile uint32_t INTSTATUS;
    volatile uint32_t BAUDDIV;
} cmsdk_uart_t;

static cmsdk_uart_t *const k_uarts[] = {
    [UART_0] = (cmsdk_uart_t *)BOARD_UART0_BASE,
    [UART_1] = (cmsdk_uart_t *)BOARD_UART1_BASE,
};

#define UART_STATE_TX_FULL   (1u << 0)
#define UART_STATE_RX_FULL   (1u << 1)
#define UART_CTRL_TX_EN      (1u << 0)
#define UART_CTRL_RX_EN      (1u << 1)
#define UART_CTRL_RX_INT_EN  (1u << 3)
#define UART_INT_RX          (1u << 1)

void uart_init(uart_id_t id, uint32_t baudrate)
{
    cmsdk_uart_t *const uart = k_uarts[id];
    /* QEMU ignores the rate, real hardware doesn't. */
    uart->BAUDDIV = BOARD_SYSCLK_HZ / baudrate;
    /* TX only. uart_rx_irq_enable() turns on RX. */
    uart->CTRL = UART_CTRL_TX_EN;
}

void uart_putc(uart_id_t id, uint8_t c)
{
    cmsdk_uart_t *const uart = k_uarts[id];
    while (uart->STATE & UART_STATE_TX_FULL) {
        /* Wait until the transmit buffer has room. */
    }
    uart->DATA = c;
}

void uart_write(uart_id_t id, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        uart_putc(id, data[i]);
    }
}

bool uart_try_getc(uart_id_t id, uint8_t *out)
{
    cmsdk_uart_t *const uart = k_uarts[id];
    if (!(uart->STATE & UART_STATE_RX_FULL)) {
        return false;
    }
    *out = (uint8_t)(uart->DATA & 0xFFu);
    return true;
}

void uart_rx_irq_enable(uart_id_t id)
{
    /*
     * Enable RX and its interrupt in one write. The UART only interrupts for
     * bytes that arrive after the interrupt is on. A byte landing between two
     * separate writes sets RX_FULL with no interrupt, nobody reads it, and the
     * link stays dead. The integration test hit this right after resets.
     */
    k_uarts[id]->CTRL |= UART_CTRL_RX_EN | UART_CTRL_RX_INT_EN;
}

void uart_rx_irq_clear(uart_id_t id)
{
    k_uarts[id]->INTSTATUS = UART_INT_RX; /* write 1 to clear */
}
