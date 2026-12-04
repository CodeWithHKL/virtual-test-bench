// tests/fake_device.cpp - In-process stand-in for the firmware.
#include "fake_device.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstring>
#include <stdexcept>
#include <vector>

#include "vtb/messages.h"
#include "vtb/protocol.h"

namespace vtb::testing {
namespace {

using std::chrono::milliseconds;

constexpr std::array<std::int32_t, 3> kDefaultValues{25000, 55000, 3300};
constexpr std::array<std::int32_t, 3> kMin{-40000, 0, 3000};
constexpr std::array<std::int32_t, 3> kMax{125000, 100000, 3600};

}  // namespace

FakeDevice::FakeDevice()
{
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) {
        throw std::runtime_error("FakeDevice: socket() failed");
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;  // let the OS pick a free port
    if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || ::listen(listen_fd_, 1) != 0) {
        ::close(listen_fd_);
        throw std::runtime_error(std::string("FakeDevice: bind/listen failed: ") + std::strerror(errno));
    }
    socklen_t len = sizeof addr;
    ::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len);
    port_ = ntohs(addr.sin_port);

    reboot(VTB_RESET_POWER_ON);
    boot_count_ = 1;
    thread_ = std::jthread([this](const std::stop_token& stop) { serve(stop); });
}

FakeDevice::~FakeDevice()
{
    thread_.request_stop();
    if (thread_.joinable()) {
        thread_.join();
    }
    ::close(listen_fd_);
}

void FakeDevice::drop_next_requests(int count)
{
    std::lock_guard lock(mutex_);
    drop_requests_ = count;
}

void FakeDevice::send_stale_response_first(bool enable)
{
    std::lock_guard lock(mutex_);
    stale_first_ = enable;
}

void FakeDevice::set_byte_by_byte(bool enable)
{
    std::lock_guard lock(mutex_);
    byte_by_byte_ = enable;
}

void FakeDevice::set_reply_delay(milliseconds delay)
{
    std::lock_guard lock(mutex_);
    reply_delay_ = delay;
}

void FakeDevice::disconnect()
{
    std::lock_guard lock(mutex_);
    disconnect_requested_ = true;
}

void FakeDevice::set_reading(std::uint8_t sensor, std::uint8_t status, std::int32_t value_milli)
{
    std::lock_guard lock(mutex_);
    sensors_.at(sensor).status = status;
    sensors_.at(sensor).value = value_milli;
}

int FakeDevice::requests_received() const
{
    std::lock_guard lock(mutex_);
    return requests_;
}

std::uint32_t FakeDevice::boot_count() const
{
    std::lock_guard lock(mutex_);
    return boot_count_;
}

void FakeDevice::reboot(std::uint8_t reason)
{
    for (std::size_t i = 0; i < sensors_.size(); ++i) {
        sensors_[i] = Sensor{VTB_STATUS_OK, kDefaultValues[i], 0};
    }
    ++boot_count_;
    reset_reason_ = reason;
    boot_time_ = Clock::now();
    stream_period_ = milliseconds{0};
    tx_frames_ = 0;
    nacks_ = 0;
    hung_until_.reset();
    reset_decoder_ = true;  // a reboot clears the receive counters too
}

void FakeDevice::serve(const std::stop_token& stop)
{
    while (!stop.stop_requested()) {
        pollfd pfd{listen_fd_, POLLIN, 0};
        if (::poll(&pfd, 1, 20) <= 0) {
            continue;
        }
        const int fd = ::accept4(listen_fd_, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0) {
            continue;
        }
        serve_client(fd, stop);
        ::close(fd);
    }
}

void FakeDevice::serve_client(int fd, const std::stop_token& stop)
{
    FrameDecoder decoder;
    auto last_byte = Clock::now();
    auto next_telemetry = Clock::now();
    std::uint8_t telemetry_seq = 0;
    std::array<std::uint8_t, 256> buffer{};

    while (!stop.stop_requested()) {
        const auto now = Clock::now();
        std::vector<Frame> to_send;
        {
            std::lock_guard lock(mutex_);
            if (disconnect_requested_ || crash_pending_) {
                disconnect_requested_ = false;
                crash_pending_ = false;
                return;
            }
            if (pending_reboot_) {
                reboot(*pending_reboot_);
                pending_reboot_.reset();
            }
            if (hung_until_ && now >= *hung_until_) {
                reboot(VTB_RESET_WATCHDOG);
            }
            if (reset_decoder_) {
                decoder = FrameDecoder{};
                reset_decoder_ = false;
            }
            if (!hung_until_ && stream_period_.count() > 0 && now >= next_telemetry) {
                next_telemetry = now + stream_period_;
                Frame t{VTB_MSG_TELEMETRY, telemetry_seq++, std::vector<std::uint8_t>(VTB_TELEMETRY_SIZE)};
                const auto uptime = static_cast<std::uint32_t>(
                    std::chrono::duration_cast<milliseconds>(now - boot_time_).count());
                vtb_put_u32(&t.payload[VTB_TELEMETRY_TIMESTAMP_MS], uptime);
                for (std::size_t i = 0; i < sensors_.size(); ++i) {
                    const std::size_t at = VTB_TELEMETRY_SENSORS + i * VTB_TELEMETRY_ENTRY_SIZE;
                    t.payload[at] = sensors_[i].status;
                    vtb_put_i32(&t.payload[at + 1], sensors_[i].value);
                }
                to_send.push_back(std::move(t));
            }
        }
        for (const Frame& f : to_send) {
            send_frame(fd, f);
        }

        pollfd pfd{fd, POLLIN, 0};
        const int ready = ::poll(&pfd, 1, 5);
        if (ready <= 0) {
            if (decoder.busy() && Clock::now() - last_byte > milliseconds{50}) {
                decoder.drop_partial();  // inter-byte timeout, like the firmware
            }
        } else {
            const ssize_t n = ::recv(fd, buffer.data(), buffer.size(), 0);
            if (n <= 0) {
                return;  // client went away
            }
            last_byte = Clock::now();
            {
                std::lock_guard lock(mutex_);
                if (hung_until_) {
                    continue;  // a hung device doesn't read its UART
                }
            }
            std::vector<Frame> requests;
            decoder.feed(std::span(buffer.data(), static_cast<std::size_t>(n)),
                         [&](Frame&& f) { requests.push_back(std::move(f)); });
            {
                std::lock_guard lock(mutex_);
                rx_ = decoder.counters();  // GET_STATS counts the request asking for them
            }

            for (const Frame& request : requests) {
                milliseconds delay{0};
                bool stale = false;
                Frame response;
                {
                    std::lock_guard lock(mutex_);
                    ++requests_;
                    if (drop_requests_ > 0) {
                        --drop_requests_;
                        continue;
                    }
                    delay = reply_delay_;
                    stale = stale_first_;
                    response = respond(request);
                }
                if (delay.count() > 0) {
                    std::this_thread::sleep_for(delay);
                }
                if (stale) {
                    Frame old = response;
                    old.seq = static_cast<std::uint8_t>(request.seq - 1);
                    send_frame(fd, old);
                }
                send_frame(fd, response);
            }
        }
        std::lock_guard lock(mutex_);
        rx_ = decoder.counters();
    }
}

Frame FakeDevice::respond(const Frame& req)
{
    const auto ok = [&](std::vector<std::uint8_t> payload) {
        return Frame{static_cast<std::uint8_t>(req.type | VTB_MSG_RESPONSE), req.seq, std::move(payload)};
    };
    const auto nack = [&](std::uint8_t code) {
        ++nacks_;
        return Frame{VTB_MSG_NACK, req.seq, {req.type, code}};
    };
    const std::size_t len = req.payload.size();

    switch (req.type) {
    case VTB_MSG_PING:
        return ok(req.payload);

    case VTB_MSG_GET_INFO: {
        if (len != 0) {
            return nack(VTB_NACK_BAD_LENGTH);
        }
        std::vector<std::uint8_t> p(VTB_INFO_SIZE);
        p[VTB_INFO_PROTOCOL_VERSION] = VTB_PROTOCOL_VERSION;
        p[VTB_INFO_FW_MAJOR] = 9;
        p[VTB_INFO_FW_MINOR] = 8;
        p[VTB_INFO_FW_PATCH] = 7;
        p[VTB_INFO_SENSOR_COUNT] = VTB_SENSOR_COUNT;
        p[VTB_INFO_RESET_REASON] = reset_reason_;
        vtb_put_u32(&p[VTB_INFO_BOOT_COUNT], boot_count_);
        vtb_put_u32(&p[VTB_INFO_UPTIME_MS],
                    static_cast<std::uint32_t>(
                        std::chrono::duration_cast<milliseconds>(Clock::now() - boot_time_).count()));
        return ok(std::move(p));
    }

    case VTB_MSG_READ_SENSOR: {
        if (len != 1) {
            return nack(VTB_NACK_BAD_LENGTH);
        }
        const std::uint8_t id = req.payload[0];
        if (id >= sensors_.size()) {
            return nack(VTB_NACK_BAD_ARGUMENT);
        }
        Sensor& s = sensors_[id];
        ++s.samples;
        std::vector<std::uint8_t> p(VTB_READING_SIZE);
        p[VTB_READING_SENSOR_ID] = id;
        p[VTB_READING_STATUS] = s.status;
        vtb_put_i32(&p[VTB_READING_VALUE], s.value);
        vtb_put_u32(&p[VTB_READING_TIMESTAMP_MS], 0);
        vtb_put_u32(&p[VTB_READING_SAMPLE_COUNT], s.samples);
        return ok(std::move(p));
    }

    case VTB_MSG_SET_FAULT: {
        if (len != VTB_FAULT_REQ_SIZE) {
            return nack(VTB_NACK_BAD_LENGTH);
        }
        const std::uint8_t target = req.payload[VTB_FAULT_REQ_TARGET];
        const std::uint8_t mode = req.payload[VTB_FAULT_REQ_MODE];
        const std::int32_t param = vtb_get_i32(&req.payload[VTB_FAULT_REQ_PARAM]);
        if (target == VTB_FAULT_TARGET_SYSTEM) {
            if (mode == VTB_FAULT_HANG_TASK) {
                hung_until_ = Clock::now() + kHangTime;
            } else if (mode == VTB_FAULT_CRASH) {
                crash_pending_ = true;
            } else {
                return nack(VTB_NACK_BAD_ARGUMENT);
            }
            return ok({});
        }
        if (target >= sensors_.size() || mode > VTB_FAULT_SENSOR_MAX) {
            return nack(VTB_NACK_BAD_ARGUMENT);
        }
        Sensor& s = sensors_[target];
        switch (mode) {
        case VTB_FAULT_NONE:
            s.status = VTB_STATUS_OK;
            s.value = kDefaultValues[target];
            break;
        case VTB_FAULT_STUCK: s.status = VTB_STATUS_STUCK; break;
        case VTB_FAULT_NOISY: s.status = VTB_STATUS_SPIKE; break;
        case VTB_FAULT_OFFLINE: s.status = VTB_STATUS_OFFLINE; break;
        case VTB_FAULT_FORCED_VALUE:
            s.value = param;
            s.status = static_cast<std::uint8_t>((param < kMin[target] || param > kMax[target]) ? VTB_STATUS_OUT_OF_RANGE
                                                                                         : VTB_STATUS_OK);
            break;
        default: break;  // drift has no visible effect in the fake
        }
        return ok({});
    }

    case VTB_MSG_GET_STATS: {
        if (len != 0) {
            return nack(VTB_NACK_BAD_LENGTH);
        }
        std::vector<std::uint8_t> p(VTB_STATS_SIZE);
        vtb_put_u32(&p[VTB_STATS_RX_FRAMES], static_cast<std::uint32_t>(rx_.frames));
        vtb_put_u32(&p[VTB_STATS_RX_CRC_ERRORS], static_cast<std::uint32_t>(rx_.crc_errors));
        vtb_put_u32(&p[VTB_STATS_RX_LEN_ERRORS], static_cast<std::uint32_t>(rx_.length_errors));
        vtb_put_u32(&p[VTB_STATS_RX_TIMEOUTS], static_cast<std::uint32_t>(rx_.partial_dropped));
        vtb_put_u32(&p[VTB_STATS_TX_FRAMES], tx_frames_ + 1);
        vtb_put_u32(&p[VTB_STATS_NACKS], nacks_);
        vtb_put_u16(&p[VTB_STATS_STACK_SENSOR], 100);
        vtb_put_u16(&p[VTB_STATS_STACK_COMM], 200);
        vtb_put_u16(&p[VTB_STATS_STACK_SUPERVISOR], 150);
        return ok(std::move(p));
    }

    case VTB_MSG_STREAM: {
        if (len != VTB_STREAM_SIZE) {
            return nack(VTB_NACK_BAD_LENGTH);
        }
        const std::uint16_t period = vtb_get_u16(req.payload.data());
        if (period != 0 && (period < VTB_STREAM_MIN_PERIOD_MS || period > VTB_STREAM_MAX_PERIOD_MS)) {
            return nack(VTB_NACK_BAD_ARGUMENT);
        }
        stream_period_ = milliseconds{period};
        return ok({});
    }

    case VTB_MSG_RESET:
        pending_reboot_ = VTB_RESET_SOFTWARE;
        return ok({});

    default:
        return nack(VTB_NACK_UNKNOWN_TYPE);
    }
}

void FakeDevice::send_frame(int fd, const Frame& frame)
{
    const std::vector<std::uint8_t> bytes = encode(frame);
    bool one_by_one = false;
    {
        std::lock_guard lock(mutex_);
        ++tx_frames_;
        one_by_one = byte_by_byte_;
    }
    if (one_by_one) {
        for (const std::uint8_t b : bytes) {
            ::send(fd, &b, 1, MSG_NOSIGNAL);
            std::this_thread::sleep_for(milliseconds{1});
        }
    } else {
        ::send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL);
    }
}

}  // namespace vtb::testing
