// vtb/device_client.hpp - Request/response client for the sensor node.
//
// Matches responses by SEQ and retries on timeout. The receive thread puts
// telemetry in its own queue so it is never taken for a response.
//
//   receive thread   socket -> FrameDecoder -> on_frame() -> responses_ or telemetry_
//   caller thread    request() -> send -> wait on responses_ (with timeout)
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <vector>

#include "vtb/frame.hpp"
#include "vtb/messages.hpp"
#include "vtb/tcp_link.hpp"
#include "vtb/thread_safe_queue.hpp"

namespace vtb {

struct RequestOptions {
    std::chrono::milliseconds timeout{500};  // per attempt
    int retries = 2;                         // extra attempts after the first
};

/// A response or a NACK.
struct Reply {
    bool nack = false;
    std::uint8_t nack_code = 0;
    std::vector<std::uint8_t> payload;  // empty for a NACK
};

/// Health of the link as seen from the PC.
struct LinkCounters {
    std::uint64_t requests = 0;
    std::uint64_t retries = 0;
    std::uint64_t timeouts = 0;          // attempts that got no answer
    std::uint64_t stale_responses = 0;   // late answers to earlier attempts, ignored
    std::uint64_t rx_frames = 0;
    std::uint64_t rx_crc_errors = 0;
    std::uint64_t rx_length_errors = 0;
    std::uint64_t rx_partial_dropped = 0;
    std::uint64_t telemetry_dropped = 0;  // telemetry queue overflowed
};

class DeviceClient {
public:
    /// Connects to the device. Throws LinkClosedError if that fails.
    DeviceClient(const std::string& host, std::uint16_t port,
                 std::chrono::milliseconds connect_timeout = std::chrono::seconds{10});
    ~DeviceClient();

    DeviceClient(const DeviceClient&) = delete;
    DeviceClient& operator=(const DeviceClient&) = delete;

    // ---- Generic requests ---------------------------------------------------
    /// Sends a request and returns the response or NACK. Throws TimeoutError
    /// after all retries, LinkClosedError if the link drops.
    Reply transact(std::uint8_t type, std::span<const std::uint8_t> payload, const RequestOptions& options = {});

    /// Like transact(), but a NACK throws NackError. Returns the response payload.
    std::vector<std::uint8_t> request(std::uint8_t type, std::span<const std::uint8_t> payload,
                                      const RequestOptions& options = {});

    // ---- Typed requests -----------------------------------------------------
    void ping(std::span<const std::uint8_t> payload, const RequestOptions& options = {});
    DeviceInfo info(const RequestOptions& options = {});
    Reading read_sensor(std::uint8_t sensor, const RequestOptions& options = {});
    Stats stats(const RequestOptions& options = {});
    void set_fault(std::uint8_t target, std::uint8_t mode, std::int32_t param, const RequestOptions& options = {});
    void stream(std::uint16_t period_ms, const RequestOptions& options = {});
    /// Not retried, since the device resets right after answering.
    void reset(std::chrono::milliseconds timeout = std::chrono::milliseconds{500});

    // ---- Raw access, for link-level fault injection --------------------------
    std::uint8_t allocate_seq();
    void send_raw(std::span<const std::uint8_t> bytes);
    /// Throws away queued responses and returns how many there were.
    std::size_t discard_responses();
    /// Counts responses that arrive within `window` (they are discarded).
    std::size_t count_responses(std::chrono::milliseconds window);

    // ---- Telemetry ------------------------------------------------------------
    std::optional<Telemetry> next_telemetry(std::chrono::milliseconds timeout);
    std::size_t clear_telemetry();

    // ---- State ------------------------------------------------------------------
    [[nodiscard]] bool is_open() const noexcept;
    /// Waits until the device closes the link (e.g. QEMU exits after a crash).
    bool wait_disconnected(std::chrono::milliseconds timeout) const;
    [[nodiscard]] LinkCounters counters() const;

    /// Prints every frame sent and received to `out` (nullptr = off).
    void set_trace(std::ostream* out) noexcept { trace_.store(out); }

private:
    void on_frame(Frame&& frame);  // runs on the receive thread
    void trace(std::string_view direction, const Frame& frame);

    ThreadSafeQueue<Frame> responses_{64};
    ThreadSafeQueue<Frame> telemetry_{4096};

    mutable std::mutex request_mutex_;  // one request at a time, also guards counters_ and next_seq_
    LinkCounters counters_;
    std::uint8_t next_seq_ = 1;

    std::atomic<std::ostream*> trace_{nullptr};
    std::mutex trace_mutex_;

    // Last, so its receive thread stops before the queues it pushes into go away.
    std::unique_ptr<TcpLink> link_;
};

}  // namespace vtb
