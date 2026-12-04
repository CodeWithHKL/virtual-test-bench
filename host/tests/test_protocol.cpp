// Unit tests for the firmware's protocol code (firmware/lib/protocol), run on the PC.
#include <gtest/gtest.h>

#include <cstring>
#include <optional>
#include <vector>

#include "vtb/frame.hpp"
#include "vtb/messages.h"
#include "vtb/protocol.h"

namespace vtb {
namespace {

std::vector<Frame> decode_all(FrameDecoder& decoder, std::span<const std::uint8_t> bytes)
{
    std::vector<Frame> frames;
    decoder.feed(bytes, [&](Frame&& f) { frames.push_back(std::move(f)); });
    return frames;
}

std::vector<std::uint8_t> payload_of_size(std::size_t n)
{
    std::vector<std::uint8_t> p(n);
    for (std::size_t i = 0; i < n; ++i) {
        p[i] = static_cast<std::uint8_t>(i * 7 + 1);
    }
    return p;
}

// ---- CRC ------------------------------------------------------------------------------

TEST(Crc16, MatchesTheStandardCheckValue)
{
    // Standard check value for CRC-16/CCITT-FALSE.
    const char* text = "123456789";
    EXPECT_EQ(vtb_crc16(VTB_CRC16_INIT, reinterpret_cast<const std::uint8_t*>(text), std::strlen(text)), 0x29B1);
}

TEST(Crc16, CanBeComputedInPieces)
{
    const std::vector<std::uint8_t> data = payload_of_size(40);
    const std::uint16_t whole = vtb_crc16(VTB_CRC16_INIT, data.data(), data.size());
    const std::uint16_t first = vtb_crc16(VTB_CRC16_INIT, data.data(), 13);
    EXPECT_EQ(vtb_crc16(first, data.data() + 13, data.size() - 13), whole);
}

// ---- Encoder ------------------------------------------------------------------------------

TEST(FrameEncode, HasTheDocumentedLayout)
{
    const std::vector<std::uint8_t> bytes = encode(Frame{VTB_MSG_PING, 0x42, {0xAB, 0xCD}});
    ASSERT_EQ(bytes.size(), 2 + VTB_FRAME_OVERHEAD);
    EXPECT_EQ(bytes[0], VTB_SOF);
    EXPECT_EQ(bytes[1], 2);     // LEN
    EXPECT_EQ(bytes[2], 0x42);  // SEQ
    EXPECT_EQ(bytes[3], VTB_MSG_PING);
    EXPECT_EQ(bytes[4], 0xAB);
    EXPECT_EQ(bytes[5], 0xCD);
    const std::uint16_t crc = vtb_crc16(VTB_CRC16_INIT, &bytes[1], 5);  // LEN..PAYLOAD
    EXPECT_EQ(bytes[6], crc & 0xFF);  // little-endian
    EXPECT_EQ(bytes[7], crc >> 8);
}

TEST(FrameEncode, RejectsOversizedPayload)
{
    EXPECT_THROW((void)encode(Frame{VTB_MSG_PING, 0, payload_of_size(VTB_MAX_PAYLOAD + 1)}), std::invalid_argument);

    vtb_frame_t raw{};
    raw.len = VTB_MAX_PAYLOAD + 1;
    std::uint8_t out[VTB_MAX_FRAME + 1];
    EXPECT_EQ(vtb_frame_encode(&raw, out, sizeof out), 0u);
}

TEST(FrameEncode, RejectsTooSmallOutputBuffer)
{
    vtb_frame_t raw{};
    raw.len = 10;
    std::uint8_t out[10 + VTB_FRAME_OVERHEAD - 1];
    EXPECT_EQ(vtb_frame_encode(&raw, out, sizeof out), 0u);
}

// ---- Parser -------------------------------------------------------------------------------

TEST(FrameParser, RoundTripsEveryPayloadLength)
{
    FrameDecoder decoder;
    for (std::size_t len = 0; len <= VTB_MAX_PAYLOAD; ++len) {
        const Frame sent{0x03, static_cast<std::uint8_t>(len), payload_of_size(len)};
        const std::vector<Frame> got = decode_all(decoder, encode(sent));
        ASSERT_EQ(got.size(), 1u) << "payload length " << len;
        EXPECT_EQ(got[0], sent);
    }
    EXPECT_EQ(decoder.counters().frames, VTB_MAX_PAYLOAD + 1);
}

TEST(FrameParser, DetectsEverySingleBitError)
{
    // Flip every bit outside SOF. No corrupted frame may be accepted.
    const Frame original{VTB_MSG_READ_SENSOR, 9, {0x10, 0x20, 0x30, 0x40}};
    const std::vector<std::uint8_t> good = encode(original);
    for (std::size_t byte = 1; byte < good.size(); ++byte) {
        for (int bit = 0; bit < 8; ++bit) {
            std::vector<std::uint8_t> bad = good;
            bad[byte] = static_cast<std::uint8_t>(bad[byte] ^ (1u << bit));
            FrameDecoder decoder;
            EXPECT_TRUE(decode_all(decoder, bad).empty()) << "byte " << byte << " bit " << bit;

            // After the inter-byte timeout, the next good frame gets through.
            decoder.drop_partial();
            const std::vector<Frame> after = decode_all(decoder, good);
            ASSERT_EQ(after.size(), 1u) << "byte " << byte << " bit " << bit;
            EXPECT_EQ(after[0], original);
        }
    }
}

TEST(FrameParser, SkipsGarbageBeforeStartOfFrame)
{
    std::vector<std::uint8_t> bytes = {0x00, 0xFF, 0x13, 0x37};
    const Frame frame{VTB_MSG_GET_INFO, 1, {}};
    const std::vector<std::uint8_t> encoded = encode(frame);
    bytes.insert(bytes.end(), encoded.begin(), encoded.end());
    FrameDecoder decoder;
    const std::vector<Frame> got = decode_all(decoder, bytes);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0], frame);
}

TEST(FrameParser, RejectsOversizedLengthAtOnce)
{
    // The parser must not wait for 200 bytes that will never come.
    vtb_parser_t parser;
    vtb_parser_init(&parser);
    EXPECT_EQ(vtb_parser_feed(&parser, VTB_SOF), VTB_PARSE_IDLE);
    EXPECT_EQ(vtb_parser_feed(&parser, 200), VTB_PARSE_ERR_LENGTH);
    EXPECT_FALSE(vtb_parser_busy(&parser));
}

TEST(FrameParser, ReportsCrcErrors)
{
    std::vector<std::uint8_t> bytes = encode(Frame{VTB_MSG_PING, 1, {'x'}});
    bytes.back() = static_cast<std::uint8_t>(bytes.back() ^ 0xFF);
    FrameDecoder decoder;
    EXPECT_TRUE(decode_all(decoder, bytes).empty());
    EXPECT_EQ(decoder.counters().crc_errors, 1u);
}

TEST(FrameParser, DecodesBackToBackFramesFedOneByteAtATime)
{
    std::vector<std::uint8_t> stream;
    std::vector<Frame> sent;
    for (std::uint8_t i = 0; i < 20; ++i) {
        sent.push_back(Frame{VTB_MSG_PING, i, payload_of_size(i)});
        const std::vector<std::uint8_t> bytes = encode(sent.back());
        stream.insert(stream.end(), bytes.begin(), bytes.end());
    }
    FrameDecoder decoder;
    std::vector<Frame> got;
    for (const std::uint8_t b : stream) {
        decoder.feed(std::span(&b, 1), [&](Frame&& f) { got.push_back(std::move(f)); });
    }
    EXPECT_EQ(got, sent);
}

TEST(FrameParser, IsBusyOnlyInsideAFrame)
{
    const std::vector<std::uint8_t> bytes = encode(Frame{VTB_MSG_PING, 1, {1, 2, 3}});
    FrameDecoder decoder;
    EXPECT_FALSE(decoder.busy());
    (void)decode_all(decoder, std::span(bytes).first(3));
    EXPECT_TRUE(decoder.busy());
    decoder.drop_partial();
    EXPECT_FALSE(decoder.busy());
    EXPECT_EQ(decoder.counters().partial_dropped, 1u);
}

}  // namespace
}  // namespace vtb
