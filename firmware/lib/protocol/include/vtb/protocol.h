/*
 * vtb/protocol.h - Framing for the Virtual Test Bench binary protocol.
 *
 * Portable C99, shared by the firmware and the PC runner.
 *
 * Frame layout, multi-byte fields little-endian
 *
 *   +------+-----+-----+------+-----------------+--------+--------+
 *   | SOF  | LEN | SEQ | TYPE | PAYLOAD (LEN B) | CRC lo | CRC hi |
 *   | 0xA5 |     |     |      | 0..64 bytes     |        |        |
 *   +------+-----+-----+------+-----------------+--------+--------+
 *
 *   SOF   start-of-frame marker
 *   LEN   payload length, at most VTB_MAX_PAYLOAD
 *   SEQ   sequence number, copied into the response
 *   TYPE  message type (see vtb/messages.h)
 *   CRC   CRC-16/CCITT-FALSE over LEN, SEQ, TYPE and PAYLOAD
 *
 * LEN is range-checked so a corrupt length can't stall the parser. The caller
 * adds an inter-byte timeout for truncated frames.
 */
#ifndef VTB_PROTOCOL_H
#define VTB_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VTB_SOF              0xA5u
#define VTB_MAX_PAYLOAD      64u
#define VTB_FRAME_OVERHEAD   6u    /* SOF + LEN + SEQ + TYPE + CRC(2) */
#define VTB_MAX_FRAME        (VTB_MAX_PAYLOAD + VTB_FRAME_OVERHEAD)

typedef struct {
    uint8_t type;
    uint8_t seq;
    uint8_t len;
    uint8_t payload[VTB_MAX_PAYLOAD];
} vtb_frame_t;

/* CRC-16/CCITT-FALSE. Poly 0x1021, init 0xFFFF, no reflection, no final XOR. */
#define VTB_CRC16_INIT 0xFFFFu
uint16_t vtb_crc16(uint16_t crc, const uint8_t *data, size_t len);

/* Encode a frame into `out`. Returns the number of bytes written, 0 on error. */
size_t vtb_frame_encode(const vtb_frame_t *frame, uint8_t *out, size_t out_size);

/* ---- Byte-at-a-time parser ---------------------------------------------- */

typedef enum {
    VTB_PARSE_IDLE,        /* byte consumed, no complete frame yet */
    VTB_PARSE_FRAME,       /* a valid frame is ready in parser->frame */
    VTB_PARSE_ERR_CRC,     /* CRC mismatch, frame dropped */
    VTB_PARSE_ERR_LENGTH,  /* LEN > VTB_MAX_PAYLOAD, frame dropped */
} vtb_parse_result_t;

typedef enum {
    VTB_STATE_SOF,
    VTB_STATE_LEN,
    VTB_STATE_SEQ,
    VTB_STATE_TYPE,
    VTB_STATE_PAYLOAD,
    VTB_STATE_CRC_LO,
    VTB_STATE_CRC_HI,
} vtb_parse_state_t;

typedef struct {
    vtb_parse_state_t state;
    uint8_t pos;          /* payload bytes received so far */
    uint8_t crc_lo;
    vtb_frame_t frame;
} vtb_parser_t;

void vtb_parser_init(vtb_parser_t *parser);
vtb_parse_result_t vtb_parser_feed(vtb_parser_t *parser, uint8_t byte);

/* True while a frame is partly received. */
bool vtb_parser_busy(const vtb_parser_t *parser);

/* ---- Little-endian field helpers ----------------------------------------- */

static inline void vtb_put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static inline void vtb_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static inline void vtb_put_i32(uint8_t *p, int32_t v) { vtb_put_u32(p, (uint32_t)v); }

static inline uint16_t vtb_get_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static inline uint32_t vtb_get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline int32_t vtb_get_i32(const uint8_t *p) { return (int32_t)vtb_get_u32(p); }

#ifdef __cplusplus
}
#endif

#endif /* VTB_PROTOCOL_H */
