/*
 * comm.c - Comm task that runs the binary protocol on UART1.
 *
 *   UART1 RX interrupt ──bytes──► stream buffer ──► comm task ──► parser
 *                                                                   │
 *   UART1 TX ◄──────────── response / NACK / telemetry ◄──── dispatch
 *
 * The ISR only moves bytes into the buffer. Everything else runs in the task.
 */
#include "comm.h"

#include <stdbool.h>
#include <string.h>

#include "stream_buffer.h"
#include "task.h"

#include "vtb/messages.h"
#include "vtb/protocol.h"

#include "board.h"
#include "fault.h"
#include "log.h"
#include "reset.h"
#include "sensors.h"
#include "supervisor.h"
#include "uart.h"

#define LINK_UART              UART_1
#define LINK_BAUDRATE          115200u
#define LINK_IRQ               BOARD_IRQ_UART1_RX

#define COMM_PRIORITY          2
#define COMM_STACK_WORDS       384u
#define RX_BUFFER_BYTES        256u
#define POLL_INTERVAL_MS       50u   /* also the longest gap between check-ins */
#define INTER_BYTE_TIMEOUT_MS  50u   /* drop a partial frame after this much silence */

_Static_assert((int)VTB_RESET_POWER_ON == (int)RESET_REASON_POWER_ON &&
               (int)VTB_RESET_SOFTWARE == (int)RESET_REASON_SOFTWARE &&
               (int)VTB_RESET_WATCHDOG == (int)RESET_REASON_WATCHDOG &&
               (int)VTB_RESET_UNKNOWN == (int)RESET_REASON_UNKNOWN,
               "protocol reset reasons must match reset.h");

typedef struct {
    uint32_t rx_frames;
    uint32_t rx_crc_errors;
    uint32_t rx_len_errors;
    uint32_t rx_timeouts;
    volatile uint32_t rx_overflows;  /* written by the interrupt handler */
    uint32_t tx_frames;
    uint32_t nacks;
} comm_stats_t;

/* What to do after the response has been sent. */
typedef enum {
    POST_NONE,
    POST_RESET,
    POST_HANG,
    POST_CRASH,
} post_action_t;

static comm_stats_t s_stats;

static StreamBufferHandle_t s_rx_stream;
static StaticStreamBuffer_t s_rx_stream_struct;
static uint8_t s_rx_stream_storage[RX_BUFFER_BYTES + 1u];

static TaskHandle_t s_task;
static StaticTask_t s_task_tcb;
static StackType_t s_task_stack[COMM_STACK_WORDS];

static uint16_t s_stream_period_ms;   /* 0 = telemetry off */
static TickType_t s_next_telemetry;
static uint8_t s_telemetry_seq;

/* ---- Receive interrupt ------------------------------------------------------ */

void UART1_RX_IRQHandler(void)
{
    BaseType_t higher_priority_task_woken = pdFALSE;
    uint8_t byte;

    /*
     * Clear before draining, so a byte that arrives mid-drain raises the
     * interrupt again instead of waiting for the next one.
     */
    uart_rx_irq_clear(LINK_UART);
    while (uart_try_getc(LINK_UART, &byte)) {
        if (xStreamBufferSendFromISR(s_rx_stream, &byte, 1, &higher_priority_task_woken) != 1u) {
            s_stats.rx_overflows++;
        }
    }
    portYIELD_FROM_ISR(higher_priority_task_woken);
}

/* ---- Sending ------------------------------------------------------------------ */

static void send_frame(const vtb_frame_t *frame)
{
    uint8_t buf[VTB_MAX_FRAME];
    const size_t n = vtb_frame_encode(frame, buf, sizeof buf);
    configASSERT(n > 0u);
    uart_write(LINK_UART, buf, n);
    s_stats.tx_frames++;
}

static void make_nack(vtb_frame_t *rsp, const vtb_frame_t *req, uint8_t error)
{
    rsp->type = VTB_MSG_NACK;
    rsp->len = VTB_NACK_SIZE;
    rsp->payload[VTB_NACK_REQ_TYPE] = req->type;
    rsp->payload[VTB_NACK_ERROR] = error;
    s_stats.nacks++;
}

static void send_telemetry(void)
{
    vtb_frame_t frame = { .type = VTB_MSG_TELEMETRY, .seq = s_telemetry_seq++, .len = VTB_TELEMETRY_SIZE };
    vtb_put_u32(&frame.payload[VTB_TELEMETRY_TIMESTAMP_MS], (uint32_t)xTaskGetTickCount());
    for (uint8_t id = 0; id < VTB_SENSOR_COUNT; id++) {
        sensor_reading_t r;
        sensors_get(id, &r);
        uint8_t *entry = &frame.payload[VTB_TELEMETRY_SENSORS + id * VTB_TELEMETRY_ENTRY_SIZE];
        entry[0] = r.status;
        vtb_put_i32(&entry[1], r.value);
    }
    send_frame(&frame);
}

/* ---- Request handlers ------------------------------------------------------- */

static post_action_t handle_request(const vtb_frame_t *req, vtb_frame_t *rsp)
{
    rsp->type = (uint8_t)(req->type | VTB_MSG_RESPONSE);
    rsp->seq = req->seq;
    rsp->len = 0;

    switch (req->type) {
    case VTB_MSG_PING:
        memcpy(rsp->payload, req->payload, req->len);
        rsp->len = req->len;
        return POST_NONE;

    case VTB_MSG_GET_INFO: {
        if (req->len != 0u) {
            break;
        }
        uint8_t *p = rsp->payload;
        p[VTB_INFO_PROTOCOL_VERSION] = VTB_PROTOCOL_VERSION;
        p[VTB_INFO_FW_MAJOR] = VTB_VERSION_MAJOR;
        p[VTB_INFO_FW_MINOR] = VTB_VERSION_MINOR;
        p[VTB_INFO_FW_PATCH] = VTB_VERSION_PATCH;
        p[VTB_INFO_SENSOR_COUNT] = VTB_SENSOR_COUNT;
        p[VTB_INFO_RESET_REASON] = (uint8_t)reset_last_reason();
        vtb_put_u32(&p[VTB_INFO_BOOT_COUNT], reset_boot_count());
        vtb_put_u32(&p[VTB_INFO_UPTIME_MS], (uint32_t)xTaskGetTickCount());
        rsp->len = VTB_INFO_SIZE;
        return POST_NONE;
    }

    case VTB_MSG_READ_SENSOR: {
        if (req->len != 1u) {
            break;
        }
        sensor_reading_t r;
        if (!sensors_get(req->payload[0], &r)) {
            make_nack(rsp, req, VTB_NACK_BAD_ARGUMENT);
            return POST_NONE;
        }
        uint8_t *p = rsp->payload;
        p[VTB_READING_SENSOR_ID] = req->payload[0];
        p[VTB_READING_STATUS] = r.status;
        vtb_put_i32(&p[VTB_READING_VALUE], r.value);
        vtb_put_u32(&p[VTB_READING_TIMESTAMP_MS], r.timestamp_ms);
        vtb_put_u32(&p[VTB_READING_SAMPLE_COUNT], r.sample_count);
        rsp->len = VTB_READING_SIZE;
        return POST_NONE;
    }

    case VTB_MSG_SET_FAULT: {
        if (req->len != VTB_FAULT_REQ_SIZE) {
            break;
        }
        const uint8_t target = req->payload[VTB_FAULT_REQ_TARGET];
        const uint8_t mode = req->payload[VTB_FAULT_REQ_MODE];
        const int32_t param = vtb_get_i32(&req->payload[VTB_FAULT_REQ_PARAM]);

        if (target == VTB_FAULT_TARGET_SYSTEM) {
            if (mode == VTB_FAULT_HANG_TASK) {
                return POST_HANG;
            }
            if (mode == VTB_FAULT_CRASH) {
                return POST_CRASH;
            }
        } else if (sensors_set_fault(target, mode, param)) {
            return POST_NONE;
        }
        make_nack(rsp, req, VTB_NACK_BAD_ARGUMENT);
        return POST_NONE;
    }

    case VTB_MSG_GET_STATS: {
        if (req->len != 0u) {
            break;
        }
        uint8_t *p = rsp->payload;
        vtb_put_u32(&p[VTB_STATS_RX_FRAMES], s_stats.rx_frames);
        vtb_put_u32(&p[VTB_STATS_RX_CRC_ERRORS], s_stats.rx_crc_errors);
        vtb_put_u32(&p[VTB_STATS_RX_LEN_ERRORS], s_stats.rx_len_errors);
        vtb_put_u32(&p[VTB_STATS_RX_TIMEOUTS], s_stats.rx_timeouts);
        vtb_put_u32(&p[VTB_STATS_RX_OVERFLOWS], s_stats.rx_overflows);
        /* +1 counts this response, so the totals match what the PC sees. */
        vtb_put_u32(&p[VTB_STATS_TX_FRAMES], s_stats.tx_frames + 1u);
        vtb_put_u32(&p[VTB_STATS_NACKS], s_stats.nacks);
        vtb_put_u32(&p[VTB_STATS_SENSOR_SAMPLES], sensors_total_samples());
        vtb_put_u16(&p[VTB_STATS_STACK_SENSOR], (uint16_t)sensors_stack_free_words());
        vtb_put_u16(&p[VTB_STATS_STACK_COMM], (uint16_t)uxTaskGetStackHighWaterMark(NULL));
        vtb_put_u16(&p[VTB_STATS_STACK_SUPERVISOR], (uint16_t)supervisor_stack_free_words());
        rsp->len = VTB_STATS_SIZE;
        return POST_NONE;
    }

    case VTB_MSG_STREAM: {
        if (req->len != VTB_STREAM_SIZE) {
            break;
        }
        const uint16_t period = vtb_get_u16(&req->payload[VTB_STREAM_PERIOD_MS]);
        if (period != 0u && (period < VTB_STREAM_MIN_PERIOD_MS || period > VTB_STREAM_MAX_PERIOD_MS)) {
            make_nack(rsp, req, VTB_NACK_BAD_ARGUMENT);
            return POST_NONE;
        }
        s_stream_period_ms = period;
        s_next_telemetry = xTaskGetTickCount() + pdMS_TO_TICKS(period);
        log_printf("comm: telemetry %s (%u ms)", period ? "on" : "off", period);
        return POST_NONE;
    }

    case VTB_MSG_RESET:
        if (req->len != 0u) {
            break;
        }
        return POST_RESET;

    default:
        make_nack(rsp, req, VTB_NACK_UNKNOWN_TYPE);
        return POST_NONE;
    }

    /* Each break above means a wrong payload length. */
    make_nack(rsp, req, VTB_NACK_BAD_LENGTH);
    return POST_NONE;
}

static void run_post_action(post_action_t action)
{
    switch (action) {
    case POST_NONE:
        break;
    case POST_RESET:
        log_printf("comm: reset requested");
        vTaskDelay(pdMS_TO_TICKS(10)); /* let the response and log line go out */
        reset_system(RESET_REASON_SOFTWARE);
    case POST_HANG:
        sensors_request_hang();
        break;
    case POST_CRASH:
        log_printf("comm: crash requested");
        fault_trigger_crash();
    }
}

static void handle_byte(vtb_parser_t *parser, uint8_t byte)
{
    switch (vtb_parser_feed(parser, byte)) {
    case VTB_PARSE_IDLE:
        break;
    case VTB_PARSE_ERR_CRC:
        s_stats.rx_crc_errors++;
        break;
    case VTB_PARSE_ERR_LENGTH:
        s_stats.rx_len_errors++;
        break;
    case VTB_PARSE_FRAME: {
        s_stats.rx_frames++;
        vtb_frame_t rsp;
        const post_action_t action = handle_request(&parser->frame, &rsp);
        send_frame(&rsp);
        run_post_action(action);
        break;
    }
    }
}

/* ---- Task ----------------------------------------------------------------- */

static void comm_task(void *arg)
{
    (void)arg;
    vtb_parser_t parser;
    vtb_parser_init(&parser);
    TickType_t last_rx = xTaskGetTickCount();

    /*
     * NVIC first, then the receiver (see uart_rx_irq_enable). Bytes sent
     * before this wait in QEMU's socket buffer and are not lost.
     */
    uart_init(LINK_UART, LINK_BAUDRATE);
    nvic_set_priority(LINK_IRQ, VTB_IRQ_PRIORITY_UART);
    nvic_clear_pending(LINK_IRQ);
    nvic_enable_irq(LINK_IRQ);
    uart_rx_irq_enable(LINK_UART);
    log_printf("comm: link ready on UART1");

    for (;;) {
        supervisor_checkin(SUPERVISOR_COMM_TASK);

        /* Wake for bytes, telemetry or the poll interval, whichever is first. */
        TickType_t wait = pdMS_TO_TICKS(POLL_INTERVAL_MS);
        if (s_stream_period_ms != 0u) {
            const TickType_t now = xTaskGetTickCount();
            const TickType_t until_due = (TickType_t)(s_next_telemetry - now);
            /* As a signed value, <= 0 means already due. */
            wait = ((int32_t)until_due <= 0) ? 0 : (until_due < wait ? until_due : wait);
        }

        uint8_t chunk[32];
        const size_t n = xStreamBufferReceive(s_rx_stream, chunk, sizeof chunk, wait);
        const TickType_t now = xTaskGetTickCount();

        if (n > 0u) {
            last_rx = now;
            for (size_t i = 0; i < n; i++) {
                handle_byte(&parser, chunk[i]);
            }
        } else if (vtb_parser_busy(&parser) &&
                   (now - last_rx) >= pdMS_TO_TICKS(INTER_BYTE_TIMEOUT_MS)) {
            /* Sender stopped mid-frame. Drop it so the next frame parses cleanly. */
            vtb_parser_init(&parser);
            s_stats.rx_timeouts++;
        }

        if (s_stream_period_ms != 0u && (int32_t)(now - s_next_telemetry) >= 0) {
            send_telemetry();
            s_next_telemetry += pdMS_TO_TICKS(s_stream_period_ms);
            if ((int32_t)(now - s_next_telemetry) >= 0) {
                /* More than a period behind, so skip rather than burst. */
                s_next_telemetry = now + pdMS_TO_TICKS(s_stream_period_ms);
            }
        }
    }
}

void comm_init(void)
{
    s_rx_stream = xStreamBufferCreateStatic(RX_BUFFER_BYTES, 1, s_rx_stream_storage, &s_rx_stream_struct);
    s_task = xTaskCreateStatic(comm_task, "comm", COMM_STACK_WORDS, NULL, COMM_PRIORITY,
                               s_task_stack, &s_task_tcb);
    configASSERT(s_rx_stream != NULL && s_task != NULL);
}

UBaseType_t comm_stack_free_words(void)
{
    return uxTaskGetStackHighWaterMark(s_task);
}
