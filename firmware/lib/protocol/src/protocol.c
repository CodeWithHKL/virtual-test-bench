/*
 * protocol.c - Frame encoder, CRC and parser for the VTB protocol.
 */
#include "vtb/protocol.h"

#include <string.h>

uint16_t vtb_crc16(uint16_t crc, const uint8_t *data, size_t len)
{
    /* Bitwise. Slower than a lookup table but 512 bytes smaller. */
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)(data[i] << 8);
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static uint16_t frame_crc(const vtb_frame_t *frame)
{
    const uint8_t header[3] = { frame->len, frame->seq, frame->type };
    uint16_t crc = vtb_crc16(VTB_CRC16_INIT, header, sizeof header);
    return vtb_crc16(crc, frame->payload, frame->len);
}

size_t vtb_frame_encode(const vtb_frame_t *frame, uint8_t *out, size_t out_size)
{
    const size_t total = (size_t)frame->len + VTB_FRAME_OVERHEAD;
    if (frame->len > VTB_MAX_PAYLOAD || out_size < total) {
        return 0;
    }
    out[0] = VTB_SOF;
    out[1] = frame->len;
    out[2] = frame->seq;
    out[3] = frame->type;
    memcpy(&out[4], frame->payload, frame->len);
    vtb_put_u16(&out[4 + frame->len], frame_crc(frame));
    return total;
}

void vtb_parser_init(vtb_parser_t *parser)
{
    memset(parser, 0, sizeof *parser);
    parser->state = VTB_STATE_SOF;
}

bool vtb_parser_busy(const vtb_parser_t *parser)
{
    return parser->state != VTB_STATE_SOF;
}

vtb_parse_result_t vtb_parser_feed(vtb_parser_t *parser, uint8_t byte)
{
    switch (parser->state) {
    case VTB_STATE_SOF:
        /* Skip bytes until SOF. This is how we resync after noise. */
        if (byte == VTB_SOF) {
            parser->state = VTB_STATE_LEN;
        }
        return VTB_PARSE_IDLE;

    case VTB_STATE_LEN:
        if (byte > VTB_MAX_PAYLOAD) {
            parser->state = VTB_STATE_SOF;
            return VTB_PARSE_ERR_LENGTH;
        }
        parser->frame.len = byte;
        parser->pos = 0;
        parser->state = VTB_STATE_SEQ;
        return VTB_PARSE_IDLE;

    case VTB_STATE_SEQ:
        parser->frame.seq = byte;
        parser->state = VTB_STATE_TYPE;
        return VTB_PARSE_IDLE;

    case VTB_STATE_TYPE:
        parser->frame.type = byte;
        parser->state = (parser->frame.len > 0u) ? VTB_STATE_PAYLOAD : VTB_STATE_CRC_LO;
        return VTB_PARSE_IDLE;

    case VTB_STATE_PAYLOAD:
        parser->frame.payload[parser->pos++] = byte;
        if (parser->pos == parser->frame.len) {
            parser->state = VTB_STATE_CRC_LO;
        }
        return VTB_PARSE_IDLE;

    case VTB_STATE_CRC_LO:
        parser->crc_lo = byte;
        parser->state = VTB_STATE_CRC_HI;
        return VTB_PARSE_IDLE;

    case VTB_STATE_CRC_HI: {
        parser->state = VTB_STATE_SOF;
        const uint16_t received = (uint16_t)(parser->crc_lo | (byte << 8));
        return (received == frame_crc(&parser->frame)) ? VTB_PARSE_FRAME : VTB_PARSE_ERR_CRC;
    }
    }

    /* Only reached if the state got corrupted. Start over. */
    parser->state = VTB_STATE_SOF;
    return VTB_PARSE_IDLE;
}
