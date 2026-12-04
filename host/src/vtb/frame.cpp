// vtb/frame.cpp - C++ wrappers around the shared C protocol code.
#include "vtb/frame.hpp"

#include <algorithm>
#include <format>
#include <stdexcept>

namespace vtb {

std::vector<std::uint8_t> encode(const Frame& frame)
{
    if (frame.payload.size() > VTB_MAX_PAYLOAD) {
        throw std::invalid_argument(std::format("payload of {} bytes is over the protocol maximum of {}",
                                                frame.payload.size(), VTB_MAX_PAYLOAD));
    }

    vtb_frame_t raw{};
    raw.type = frame.type;
    raw.seq = frame.seq;
    raw.len = static_cast<std::uint8_t>(frame.payload.size());
    std::ranges::copy(frame.payload, raw.payload);

    std::vector<std::uint8_t> out(VTB_MAX_FRAME);
    const std::size_t written = vtb_frame_encode(&raw, out.data(), out.size());
    if (written == 0) {
        throw std::logic_error("vtb_frame_encode rejected a valid frame");
    }
    out.resize(written);
    return out;
}

std::string to_hex(std::span<const std::uint8_t> bytes)
{
    std::string text;
    text.reserve(bytes.size() * 3);
    for (const std::uint8_t byte : bytes) {
        if (!text.empty()) {
            text += ' ';
        }
        text += std::format("{:02X}", byte);
    }
    return text;
}

FrameDecoder::FrameDecoder() noexcept { vtb_parser_init(&parser_); }

void FrameDecoder::drop_partial() noexcept
{
    if (vtb_parser_busy(&parser_)) {
        ++counters_.partial_dropped;
    }
    vtb_parser_init(&parser_);
}

Frame FrameDecoder::to_frame(const vtb_frame_t& raw)
{
    return Frame{raw.type, raw.seq, std::vector<std::uint8_t>(raw.payload, raw.payload + raw.len)};
}

}  // namespace vtb
