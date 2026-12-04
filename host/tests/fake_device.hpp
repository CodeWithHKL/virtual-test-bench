// tests/fake_device.hpp - In-process stand-in for the firmware.
//
// A TCP server on 127.0.0.1 using the firmware's parser. Tests run without
// QEMU, and it can misbehave in ways the real firmware rarely does, such as
// lost requests, stale SEQs and one-byte-at-a-time responses.
#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>

#include "vtb/frame.hpp"

namespace vtb::testing {

class FakeDevice {
public:
    FakeDevice();  // starts listening on an ephemeral port
    ~FakeDevice();

    FakeDevice(const FakeDevice&) = delete;
    FakeDevice& operator=(const FakeDevice&) = delete;

    [[nodiscard]] std::uint16_t port() const noexcept { return port_; }

    // ---- Misbehaviour ----------------------------------------------------------------
    void drop_next_requests(int count);           // ignore the next `count` valid requests
    void send_stale_response_first(bool enable);  // answer with a wrong SEQ before the real answer
    void set_byte_by_byte(bool enable);           // send responses one byte at a time
    void set_reply_delay(std::chrono::milliseconds delay);
    void disconnect();                            // close the connection, like QEMU exiting

    // ---- State -----------------------------------------------------------------------------
    void set_reading(std::uint8_t sensor, std::uint8_t status, std::int32_t value_milli);
    [[nodiscard]] int requests_received() const;
    [[nodiscard]] std::uint32_t boot_count() const;

    static constexpr std::chrono::milliseconds kHangTime{600};  // "watchdog" reboot after a hang

private:
    using Clock = std::chrono::steady_clock;

    struct Sensor {
        std::uint8_t status;
        std::int32_t value;
        std::uint32_t samples;
    };

    void serve(const std::stop_token& stop);
    void serve_client(int fd, const std::stop_token& stop);
    Frame respond(const Frame& request);  // called with mutex_ held
    void send_frame(int fd, const Frame& frame);
    void reboot(std::uint8_t reason);     // called with mutex_ held

    int listen_fd_ = -1;
    std::uint16_t port_ = 0;

    mutable std::mutex mutex_;
    // Behaviour
    int drop_requests_ = 0;
    bool stale_first_ = false;
    bool byte_by_byte_ = false;
    std::chrono::milliseconds reply_delay_{0};
    bool disconnect_requested_ = false;
    // Device state
    std::array<Sensor, 3> sensors_{};
    std::uint32_t boot_count_ = 1;
    std::uint8_t reset_reason_ = 0;
    Clock::time_point boot_time_ = Clock::now();
    std::chrono::milliseconds stream_period_{0};
    int requests_ = 0;
    std::uint32_t tx_frames_ = 0;
    std::uint32_t nacks_ = 0;
    FrameDecoder::Counters rx_{};
    // Things that happen after a response has been sent
    std::optional<Clock::time_point> hung_until_;
    std::optional<std::uint8_t> pending_reboot_;
    bool crash_pending_ = false;
    bool reset_decoder_ = false;

    std::jthread thread_;  // last, so it starts after everything above
};

}  // namespace vtb::testing
