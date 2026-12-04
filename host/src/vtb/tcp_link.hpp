// vtb/tcp_link.hpp - TCP connection to the device, with a receive thread.
//
// UART1 is a TCP socket under QEMU. A background thread decodes incoming
// frames and passes them to a callback. Sends run on the caller's thread.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <stop_token>
#include <string>
#include <thread>

#include "vtb/frame.hpp"

namespace vtb {

class TcpLink {
public:
    using FrameHandler = std::function<void(Frame&&)>;
    using ClosedHandler = std::function<void()>;

    /// A frame that stops arriving halfway is dropped after this much silence.
    static constexpr std::chrono::milliseconds kInterByteTimeout{200};

    /// Connects, retrying until `connect_timeout` (QEMU may still be starting).
    /// The handlers run on the receive thread. Throws LinkClosedError.
    TcpLink(const std::string& host, std::uint16_t port, std::chrono::milliseconds connect_timeout,
            FrameHandler on_frame, ClosedHandler on_closed);

    /// Stops the receive thread, then closes the socket.
    ~TcpLink();

    TcpLink(const TcpLink&) = delete;
    TcpLink& operator=(const TcpLink&) = delete;

    /// Sends all bytes. Safe to call from several threads. Throws LinkClosedError.
    void send(std::span<const std::uint8_t> bytes);

    [[nodiscard]] bool is_open() const noexcept { return open_.load(); }

    /// Receive-side parser counters.
    [[nodiscard]] FrameDecoder::Counters rx_counters() const;

private:
    void receive_loop(const std::stop_token& stop);

    int fd_ = -1;
    std::atomic<bool> open_{false};
    FrameHandler on_frame_;
    ClosedHandler on_closed_;
    std::mutex send_mutex_;
    mutable std::mutex counters_mutex_;
    FrameDecoder::Counters rx_counters_;
    std::jthread rx_thread_;  // last, so it starts after everything it uses
};

}  // namespace vtb
