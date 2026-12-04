// vtb/device_client.cpp - Request/response matching, retries, telemetry routing.
#include "vtb/device_client.hpp"

#include <format>
#include <thread>

#include "vtb/errors.hpp"
#include "vtb/protocol.h"

namespace vtb {
namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

}  // namespace

DeviceClient::DeviceClient(const std::string& host, std::uint16_t port, milliseconds connect_timeout)
{
    link_ = std::make_unique<TcpLink>(
        host, port, connect_timeout, [this](Frame&& frame) { on_frame(std::move(frame)); },
        [this] {
            // No responses can come now, so wake any waiters.
            responses_.close();
            telemetry_.close();
        });
}

DeviceClient::~DeviceClient() = default;

void DeviceClient::on_frame(Frame&& frame)
{
    trace("<<", frame);
    if (frame.type == VTB_MSG_TELEMETRY) {
        telemetry_.push(std::move(frame));
    } else {
        responses_.push(std::move(frame));
    }
}

void DeviceClient::trace(std::string_view direction, const Frame& frame)
{
    std::ostream* out = trace_.load();
    if (out == nullptr) {
        return;
    }
    std::lock_guard lock(trace_mutex_);  // two threads write traces
    *out << std::format("  {} seq={:3} {:<12} [{}]\n", direction, frame.seq, message_type_name(frame.type),
                        to_hex(frame.payload));
}

Reply DeviceClient::transact(std::uint8_t type, std::span<const std::uint8_t> payload, const RequestOptions& options)
{
    std::lock_guard lock(request_mutex_);
    const std::uint8_t seq = next_seq_++;
    const Frame frame{type, seq, {payload.begin(), payload.end()}};
    const std::vector<std::uint8_t> bytes = encode(frame);
    const auto expected_type = static_cast<std::uint8_t>(type | VTB_MSG_RESPONSE);

    counters_.stale_responses += responses_.clear();
    ++counters_.requests;

    for (int attempt = 0; attempt <= options.retries; ++attempt) {
        if (attempt > 0) {
            ++counters_.retries;
        }
        trace(">>", frame);
        link_->send(bytes);  // retries reuse the SEQ, so an answer to any attempt counts

        const auto deadline = Clock::now() + options.timeout;
        while (Clock::now() < deadline) {
            const auto remaining = std::chrono::duration_cast<milliseconds>(deadline - Clock::now());
            std::optional<Frame> reply = responses_.pop_for(remaining + milliseconds{1});
            if (!reply) {
                if (!link_->is_open()) {
                    throw LinkClosedError(std::format("device link closed while waiting for the {} response",
                                                      message_type_name(type)));
                }
                continue;
            }
            if (reply->seq != seq) {
                ++counters_.stale_responses;
                continue;
            }
            if (reply->type == VTB_MSG_NACK && reply->payload.size() == VTB_NACK_SIZE &&
                reply->payload[VTB_NACK_REQ_TYPE] == type) {
                return Reply{true, reply->payload[VTB_NACK_ERROR], {}};
            }
            if (reply->type == expected_type) {
                return Reply{false, 0, std::move(reply->payload)};
            }
            ++counters_.stale_responses;  // right SEQ but wrong type
        }
        ++counters_.timeouts;
    }
    throw TimeoutError(std::format("no response to {} (seq {}) after {} attempt(s) of {} ms", message_type_name(type),
                                   seq, options.retries + 1, options.timeout.count()));
}

std::vector<std::uint8_t> DeviceClient::request(std::uint8_t type, std::span<const std::uint8_t> payload,
                                                const RequestOptions& options)
{
    Reply reply = transact(type, payload, options);
    if (reply.nack) {
        throw NackError(type, reply.nack_code);
    }
    return std::move(reply.payload);
}

void DeviceClient::ping(std::span<const std::uint8_t> payload, const RequestOptions& options)
{
    const std::vector<std::uint8_t> echo = request(VTB_MSG_PING, payload, options);
    if (!std::ranges::equal(echo, payload)) {
        throw ProtocolError(std::format("PING echo [{}] differs from the request [{}]", to_hex(echo), to_hex(payload)));
    }
}

DeviceInfo DeviceClient::info(const RequestOptions& options)
{
    return decode_info(request(VTB_MSG_GET_INFO, {}, options));
}

Reading DeviceClient::read_sensor(std::uint8_t sensor, const RequestOptions& options)
{
    const std::uint8_t payload[] = {sensor};
    return decode_reading(request(VTB_MSG_READ_SENSOR, payload, options));
}

Stats DeviceClient::stats(const RequestOptions& options)
{
    return decode_stats(request(VTB_MSG_GET_STATS, {}, options));
}

void DeviceClient::set_fault(std::uint8_t target, std::uint8_t mode, std::int32_t param, const RequestOptions& options)
{
    std::uint8_t payload[VTB_FAULT_REQ_SIZE]{};
    payload[VTB_FAULT_REQ_TARGET] = target;
    payload[VTB_FAULT_REQ_MODE] = mode;
    vtb_put_i32(&payload[VTB_FAULT_REQ_PARAM], param);
    request(VTB_MSG_SET_FAULT, payload, options);
}

void DeviceClient::stream(std::uint16_t period_ms, const RequestOptions& options)
{
    std::uint8_t payload[VTB_STREAM_SIZE]{};
    vtb_put_u16(&payload[VTB_STREAM_PERIOD_MS], period_ms);
    request(VTB_MSG_STREAM, payload, options);
}

void DeviceClient::reset(milliseconds timeout)
{
    request(VTB_MSG_RESET, {}, RequestOptions{timeout, 0});
}

std::uint8_t DeviceClient::allocate_seq()
{
    std::lock_guard lock(request_mutex_);
    return next_seq_++;
}

void DeviceClient::send_raw(std::span<const std::uint8_t> bytes) { link_->send(bytes); }

std::size_t DeviceClient::discard_responses() { return responses_.clear(); }

std::size_t DeviceClient::count_responses(milliseconds window)
{
    std::size_t count = 0;
    const auto deadline = Clock::now() + window;
    while (Clock::now() < deadline) {
        const auto remaining = std::chrono::duration_cast<milliseconds>(deadline - Clock::now());
        if (responses_.pop_for(remaining + milliseconds{1})) {
            ++count;
        } else if (!link_->is_open()) {
            break;
        }
    }
    return count;
}

std::optional<Telemetry> DeviceClient::next_telemetry(milliseconds timeout)
{
    std::optional<Frame> frame = telemetry_.pop_for(timeout);
    if (!frame) {
        return std::nullopt;
    }
    return decode_telemetry(frame->payload);
}

std::size_t DeviceClient::clear_telemetry() { return telemetry_.clear(); }

bool DeviceClient::is_open() const noexcept { return link_->is_open(); }

bool DeviceClient::wait_disconnected(milliseconds timeout) const
{
    const auto deadline = Clock::now() + timeout;
    while (link_->is_open()) {
        if (Clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(milliseconds{10});
    }
    return true;
}

LinkCounters DeviceClient::counters() const
{
    LinkCounters c;
    {
        std::lock_guard lock(request_mutex_);
        c = counters_;
    }
    const FrameDecoder::Counters rx = link_->rx_counters();
    c.rx_frames = rx.frames;
    c.rx_crc_errors = rx.crc_errors;
    c.rx_length_errors = rx.length_errors;
    c.rx_partial_dropped = rx.partial_dropped;
    c.telemetry_dropped = telemetry_.dropped();
    return c;
}

}  // namespace vtb
