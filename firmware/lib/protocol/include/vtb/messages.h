/*
 * vtb/messages.h - Message types and payload layouts for the VTB protocol.
 *
 * Each request gets a response (TYPE | 0x80, same SEQ) or a NACK. With
 * streaming on, the firmware also sends TELEMETRY frames by itself. See
 * docs/protocol.md.
 *
 * Values are integer milli-units (m°C, m%RH, mV), so no floating point.
 */
#ifndef VTB_MESSAGES_H
#define VTB_MESSAGES_H

#define VTB_PROTOCOL_VERSION 1u

/* ---- Message types ------------------------------------------------------- */
enum {
    VTB_MSG_PING        = 0x01, /* req: 0..64 bytes, echoed back in the response */
    VTB_MSG_GET_INFO    = 0x02, /* req: empty                    rsp: VTB_INFO_*      */
    VTB_MSG_READ_SENSOR = 0x03, /* req: u8 sensor id             rsp: VTB_READING_*   */
    VTB_MSG_SET_FAULT   = 0x04, /* req: u8 target, u8 mode, i32 param   rsp: empty    */
    VTB_MSG_GET_STATS   = 0x05, /* req: empty                    rsp: VTB_STATS_*     */
    VTB_MSG_STREAM      = 0x06, /* req: u16 period ms (0 = stop) rsp: empty           */
    VTB_MSG_RESET       = 0x07, /* req: empty                    rsp: empty, then reset */

    VTB_MSG_RESPONSE    = 0x80, /* response type = request type | 0x80 */
    VTB_MSG_TELEMETRY   = 0xC0, /* unsolicited: VTB_TELEMETRY_*  */
    VTB_MSG_NACK        = 0xFF, /* rsp: u8 request type, u8 error code */
};

/* ---- NACK error codes ------------------------------------------------------ */
enum {
    VTB_NACK_UNKNOWN_TYPE = 1,
    VTB_NACK_BAD_LENGTH   = 2,
    VTB_NACK_BAD_ARGUMENT = 3,
};

/* ---- Sensors ------------------------------------------------------------- */
enum {
    VTB_SENSOR_TEMPERATURE = 0,  /* m°C  */
    VTB_SENSOR_HUMIDITY    = 1,  /* m%RH */
    VTB_SENSOR_SUPPLY      = 2,  /* mV   */
    VTB_SENSOR_COUNT       = 3,
};

/* Health of a reading, decided by the firmware's diagnostics. */
enum {
    VTB_STATUS_OK           = 0,
    VTB_STATUS_NOT_READY    = 1,  /* no sample yet */
    VTB_STATUS_OFFLINE      = 2,  /* sensor did not respond */
    VTB_STATUS_OUT_OF_RANGE = 3,  /* outside the sensor's physical range */
    VTB_STATUS_SPIKE        = 4,  /* changed faster than physically plausible */
    VTB_STATUS_STUCK        = 5,  /* identical value for too long */
};

/* ---- Fault injection (SET_FAULT) ---------------------------------------- */
#define VTB_FAULT_TARGET_SYSTEM 0xFFu  /* target byte for system-level faults */

enum {
    /* Sensor faults (target = sensor id) */
    VTB_FAULT_NONE         = 0,     /* clear the fault */
    VTB_FAULT_STUCK        = 1,     /* value freezes */
    VTB_FAULT_NOISY        = 2,     /* add random noise of +/- param */
    VTB_FAULT_OFFLINE      = 3,     /* sensor stops responding */
    VTB_FAULT_FORCED_VALUE = 4,     /* sensor reports exactly param */
    VTB_FAULT_DRIFT        = 5,     /* value drifts by param per second */
    VTB_FAULT_SENSOR_MAX   = VTB_FAULT_DRIFT,

    /* System faults (target = VTB_FAULT_TARGET_SYSTEM) */
    VTB_FAULT_HANG_TASK    = 0x10,  /* sensor task goes into an endless loop */
    VTB_FAULT_CRASH        = 0x11,  /* execute an undefined instruction */
};

/* ---- Reset reasons (GET_INFO) -------------------------------------------- */
enum {
    VTB_RESET_POWER_ON = 0,
    VTB_RESET_SOFTWARE = 1,
    VTB_RESET_WATCHDOG = 2,
    VTB_RESET_UNKNOWN  = 3,
};

/* ---- Payload byte offsets ---------------------------------------------------- */

/* GET_INFO response */
#define VTB_INFO_PROTOCOL_VERSION  0   /* u8  */
#define VTB_INFO_FW_MAJOR          1   /* u8  */
#define VTB_INFO_FW_MINOR          2   /* u8  */
#define VTB_INFO_FW_PATCH          3   /* u8  */
#define VTB_INFO_SENSOR_COUNT      4   /* u8  */
#define VTB_INFO_RESET_REASON      5   /* u8  */
#define VTB_INFO_BOOT_COUNT        6   /* u32 */
#define VTB_INFO_UPTIME_MS         10  /* u32 */
#define VTB_INFO_SIZE              14

/* READ_SENSOR response */
#define VTB_READING_SENSOR_ID      0   /* u8  */
#define VTB_READING_STATUS         1   /* u8  */
#define VTB_READING_VALUE          2   /* i32 */
#define VTB_READING_TIMESTAMP_MS   6   /* u32 */
#define VTB_READING_SAMPLE_COUNT   10  /* u32 */
#define VTB_READING_SIZE           14

/* SET_FAULT request */
#define VTB_FAULT_REQ_TARGET       0   /* u8  */
#define VTB_FAULT_REQ_MODE         1   /* u8  */
#define VTB_FAULT_REQ_PARAM        2   /* i32 */
#define VTB_FAULT_REQ_SIZE         6

/* GET_STATS response. u32 counters, then the u16 minimum free stack (words) per task */
#define VTB_STATS_RX_FRAMES        0
#define VTB_STATS_RX_CRC_ERRORS    4
#define VTB_STATS_RX_LEN_ERRORS    8
#define VTB_STATS_RX_TIMEOUTS      12  /* partial frames dropped after inter-byte timeout */
#define VTB_STATS_RX_OVERFLOWS     16  /* bytes lost because the receive buffer was full */
#define VTB_STATS_TX_FRAMES        20
#define VTB_STATS_NACKS            24
#define VTB_STATS_SENSOR_SAMPLES   28
#define VTB_STATS_STACK_SENSOR     32  /* u16 */
#define VTB_STATS_STACK_COMM       34  /* u16 */
#define VTB_STATS_STACK_SUPERVISOR 36  /* u16 */
#define VTB_STATS_SIZE             38

/* STREAM request */
#define VTB_STREAM_PERIOD_MS       0   /* u16 */
#define VTB_STREAM_SIZE            2
#define VTB_STREAM_MIN_PERIOD_MS   50u
#define VTB_STREAM_MAX_PERIOD_MS   10000u

/* TELEMETRY. u32 timestamp, then u8 status + i32 value per sensor */
#define VTB_TELEMETRY_TIMESTAMP_MS 0
#define VTB_TELEMETRY_SENSORS      4
#define VTB_TELEMETRY_ENTRY_SIZE   5
#define VTB_TELEMETRY_SIZE         (4 + VTB_SENSOR_COUNT * VTB_TELEMETRY_ENTRY_SIZE)

/* NACK */
#define VTB_NACK_REQ_TYPE          0   /* u8 */
#define VTB_NACK_ERROR             1   /* u8 */
#define VTB_NACK_SIZE              2

#endif /* VTB_MESSAGES_H */
