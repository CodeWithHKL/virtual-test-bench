// vtb/frame.hpp - C++ view of protocol frames, built on the firmware's C code.
//
// Wraps the firmware's own encoder and parser (firmware/lib/protocol), so both
// sides always agree on the wire format.
#pragma once

#include <concepts>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "vtb/protocol.h"

namespace vtb {

/// One protocol frame.
struct Frame {
    std::uint8_t type = 0;
    std::uint8_t seq = 0;
    std::vector<std::uint8_t> payload;

    bool operator==(const Frame&) const = default;
};

/// Frame -> bytes on the wire. Throws std::invalid_argument if the payload is
/// longer than VTB_MAX_PAYLOAD.
[[nodiscard]] std::vector<std::uint8_t> encode(const Frame& frame);

/// Bytes as "A5 03 01 ...", for traces and error messages.
[[nodiscard]] std::string to_hex(std::span<const std::uint8_t> bytes);

/// Turns a byte stream into frames, using the firmware's C parser.
class FrameDecoder {
public:
    struct Counters {
        std::uint64_t frames = 0;
        std::uint64_t crc_errors = 0;
        std::uint64_t length_errors = 0;
        std::uint64_t partial_dropped = 0;  // incomplete frames dropped by drop_partial()
    };

    FrameDecoder() noexcept;

    /// Feeds bytes and calls `on_frame(Frame&&)` for every valid frame.
    template <std::invocable<Frame&&> OnFrame>
    void feed(std::span<const std::uint8_t> bytes, OnFrame&& on_frame)
    {
        for (const std::uint8_t byte : bytes) {
            switch (vtb_parser_feed(&parser_, byte)) {
            case VTB_PARSE_FRAME:
                ++counters_.frames;
                on_frame(to_frame(parser_.frame));
                break;
            case VTB_PARSE_ERR_CRC:
                ++counters_.crc_errors;
                break;
            case VTB_PARSE_ERR_LENGTH:
                ++counters_.length_errors;
                break;
            case VTB_PARSE_IDLE:
                break;
            }
        }
    }

    /// True while part of a frame has been received.
    [[nodiscard]] bool busy() const noexcept { return vtb_parser_busy(&parser_); }

    /// Forgets a partly received frame after an inter-byte timeout.
    void drop_partial() noexcept;

    [[nodiscard]] const Counters& counters() const noexcept { return counters_; }

private:
    static Frame to_frame(const vtb_frame_t& raw);

    vtb_parser_t parser_{};
    Counters counters_;
};

}  // namespace vtb
