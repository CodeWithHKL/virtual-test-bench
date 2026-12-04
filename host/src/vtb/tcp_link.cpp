// vtb/tcp_link.cpp - POSIX socket implementation of the device link.
#include "vtb/tcp_link.hpp"

#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <format>
#include <memory>

#include "vtb/errors.hpp"

namespace vtb {
namespace {

using Clock = std::chrono::steady_clock;

/// One connection attempt over every address `host` resolves to.
/// Returns the socket, or -1 and sets `error`.
int connect_once(const std::string& host, std::uint16_t port, std::string& error)
{
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    const std::string service = std::to_string(port);
    if (const int rc = ::getaddrinfo(host.c_str(), service.c_str(), &hints, &found); rc != 0) {
        error = ::gai_strerror(rc);
        return -1;
    }
    const std::unique_ptr<addrinfo, decltype(&::freeaddrinfo)> guard(found, &::freeaddrinfo);

    for (const addrinfo* ai = found; ai != nullptr; ai = ai->ai_next) {
        const int fd = ::socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
        if (fd < 0) {
            error = std::strerror(errno);
            continue;
        }
        if (::connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
            // Send small frames at once instead of batching them.
            const int one = 1;
            ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
            return fd;
        }
        error = std::strerror(errno);
        ::close(fd);
    }
    return -1;
}

}  // namespace

TcpLink::TcpLink(const std::string& host, std::uint16_t port, std::chrono::milliseconds connect_timeout,
                 FrameHandler on_frame, ClosedHandler on_closed)
    : on_frame_(std::move(on_frame)), on_closed_(std::move(on_closed))
{
    const auto deadline = Clock::now() + connect_timeout;
    std::string error;
    while ((fd_ = connect_once(host, port, error)) < 0) {
        if (Clock::now() >= deadline) {
            throw LinkClosedError(std::format("cannot connect to {}:{} within {} ms: {}", host, port,
                                              connect_timeout.count(), error));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
    }
    open_ = true;
    rx_thread_ = std::jthread([this](const std::stop_token& stop) { receive_loop(stop); });
}

TcpLink::~TcpLink()
{
    // The thread sees the stop request within one 50 ms poll.
    rx_thread_.request_stop();
    if (rx_thread_.joinable()) {
        rx_thread_.join();
    }
    ::close(fd_);
}

void TcpLink::send(std::span<const std::uint8_t> bytes)
{
    std::lock_guard lock(send_mutex_);
    while (!bytes.empty()) {
        if (!open_) {
            throw LinkClosedError("device link is closed");
        }
        // MSG_NOSIGNAL turns a closed peer into EPIPE instead of SIGPIPE.
        const ssize_t sent = ::send(fd_, bytes.data(), bytes.size(), MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw LinkClosedError(std::format("send failed: {}", std::strerror(errno)));
        }
        bytes = bytes.subspan(static_cast<std::size_t>(sent));
    }
}

FrameDecoder::Counters TcpLink::rx_counters() const
{
    std::lock_guard lock(counters_mutex_);
    return rx_counters_;
}

void TcpLink::receive_loop(const std::stop_token& stop)
{
    FrameDecoder decoder;  // only this thread touches it
    std::array<std::uint8_t, 512> buffer{};
    auto last_byte = Clock::now();

    const auto publish_counters = [&] {
        std::lock_guard lock(counters_mutex_);
        rx_counters_ = decoder.counters();
    };

    while (!stop.stop_requested()) {
        pollfd pfd{fd_, POLLIN, 0};
        const int ready = ::poll(&pfd, 1, 50);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (ready == 0) {
            // Drop a half-received frame after silence so it can't mix with the next one.
            if (decoder.busy() && Clock::now() - last_byte > kInterByteTimeout) {
                decoder.drop_partial();
                publish_counters();
            }
            continue;
        }

        const ssize_t received = ::recv(fd_, buffer.data(), buffer.size(), 0);
        if (received == 0) {
            break;  // peer closed, e.g. QEMU exited
        }
        if (received < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                continue;
            }
            break;
        }
        last_byte = Clock::now();
        decoder.feed(std::span(buffer.data(), static_cast<std::size_t>(received)),
                     [this](Frame&& frame) { on_frame_(std::move(frame)); });
        publish_counters();
    }

    open_ = false;
    on_closed_();
}

}  // namespace vtb
