// vtb/messages.cpp - Payload decoding and name tables.
#include "vtb/messages.hpp"

#include <algorithm>
#include <cctype>
#include <format>

#include "vtb/errors.hpp"
#include "vtb/protocol.h"

namespace vtb {
namespace {

struct Named {
    std::uint8_t value;
    std::string_view name;
};

constexpr std::array kStatuses{
    Named{VTB_STATUS_OK, "OK"},
    Named{VTB_STATUS_NOT_READY, "NOT_READY"},
    Named{VTB_STATUS_OFFLINE, "OFFLINE"},
    Named{VTB_STATUS_OUT_OF_RANGE, "OUT_OF_RANGE"},
    Named{VTB_STATUS_SPIKE, "SPIKE"},
    Named{VTB_STATUS_STUCK, "STUCK"},
};

constexpr std::array kFaultModes{
    Named{VTB_FAULT_NONE, "none"},
    Named{VTB_FAULT_STUCK, "stuck"},
    Named{VTB_FAULT_NOISY, "noisy"},
    Named{VTB_FAULT_OFFLINE, "offline"},
    Named{VTB_FAULT_FORCED_VALUE, "forced"},
    Named{VTB_FAULT_DRIFT, "drift"},
};

constexpr std::array kResetReasons{
    Named{VTB_RESET_POWER_ON, "power_on"},
    Named{VTB_RESET_SOFTWARE, "software"},
    Named{VTB_RESET_WATCHDOG, "watchdog"},
    Named{VTB_RESET_UNKNOWN, "unknown"},
};

constexpr std::array kNacks{
    Named{VTB_NACK_UNKNOWN_TYPE, "UNKNOWN_TYPE"},
    Named{VTB_NACK_BAD_LENGTH, "BAD_LENGTH"},
    Named{VTB_NACK_BAD_ARGUMENT, "BAD_ARGUMENT"},
};

constexpr std::array kMessageTypes{
    Named{VTB_MSG_PING, "PING"},
    Named{VTB_MSG_GET_INFO, "GET_INFO"},
    Named{VTB_MSG_READ_SENSOR, "READ_SENSOR"},
    Named{VTB_MSG_SET_FAULT, "SET_FAULT"},
    Named{VTB_MSG_GET_STATS, "GET_STATS"},
    Named{VTB_MSG_STREAM, "STREAM"},
    Named{VTB_MSG_RESET, "RESET"},
    Named{VTB_MSG_TELEMETRY, "TELEMETRY"},
    Named{VTB_MSG_NACK, "NACK"},
};

template <std::size_t N>
std::string name_of(const std::array<Named, N>& table, std::uint8_t value, std::string_view kind)
{
    const auto it = std::ranges::find(table, value, &Named::value);
    return it != table.end() ? std::string(it->name) : std::format("{} {}", kind, value);
}

template <std::size_t N>
std::optional<std::uint8_t> value_of(const std::array<Named, N>& table, std::string_view name)
{
    const auto it = std::ranges::find_if(table, [name](const Named& n) { return iequals(n.name, name); });
    return it != table.end() ? std::optional(it->value) : std::nullopt;
}

void require_size(std::span<const std::uint8_t> payload, std::size_t expected, std::string_view what)
{
    if (payload.size() != expected) {
        throw ProtocolError(std::format("{} payload is {} bytes, expected {}", what, payload.size(), expected));
    }
}

}  // namespace

std::string DeviceInfo::firmware_version() const
{
    return std::format("{}.{}.{}", fw_major, fw_minor, fw_patch);
}

DeviceInfo decode_info(std::span<const std::uint8_t> p)
{
    require_size(p, VTB_INFO_SIZE, "GET_INFO response");
    DeviceInfo info;
    info.protocol_version = p[VTB_INFO_PROTOCOL_VERSION];
    info.fw_major = p[VTB_INFO_FW_MAJOR];
    info.fw_minor = p[VTB_INFO_FW_MINOR];
    info.fw_patch = p[VTB_INFO_FW_PATCH];
    info.sensor_count = p[VTB_INFO_SENSOR_COUNT];
    info.reset_reason = p[VTB_INFO_RESET_REASON];
    info.boot_count = vtb_get_u32(&p[VTB_INFO_BOOT_COUNT]);
    info.uptime_ms = vtb_get_u32(&p[VTB_INFO_UPTIME_MS]);
    return info;
}

Reading decode_reading(std::span<const std::uint8_t> p)
{
    require_size(p, VTB_READING_SIZE, "READ_SENSOR response");
    Reading r;
    r.sensor = p[VTB_READING_SENSOR_ID];
    r.status = p[VTB_READING_STATUS];
    r.value_milli = vtb_get_i32(&p[VTB_READING_VALUE]);
    r.timestamp_ms = vtb_get_u32(&p[VTB_READING_TIMESTAMP_MS]);
    r.sample_count = vtb_get_u32(&p[VTB_READING_SAMPLE_COUNT]);
    return r;
}

Stats decode_stats(std::span<const std::uint8_t> p)
{
    require_size(p, VTB_STATS_SIZE, "GET_STATS response");
    Stats s;
    s.rx_frames = vtb_get_u32(&p[VTB_STATS_RX_FRAMES]);
    s.rx_crc_errors = vtb_get_u32(&p[VTB_STATS_RX_CRC_ERRORS]);
    s.rx_len_errors = vtb_get_u32(&p[VTB_STATS_RX_LEN_ERRORS]);
    s.rx_timeouts = vtb_get_u32(&p[VTB_STATS_RX_TIMEOUTS]);
    s.rx_overflows = vtb_get_u32(&p[VTB_STATS_RX_OVERFLOWS]);
    s.tx_frames = vtb_get_u32(&p[VTB_STATS_TX_FRAMES]);
    s.nacks = vtb_get_u32(&p[VTB_STATS_NACKS]);
    s.sensor_samples = vtb_get_u32(&p[VTB_STATS_SENSOR_SAMPLES]);
    s.stack_free_sensor = vtb_get_u16(&p[VTB_STATS_STACK_SENSOR]);
    s.stack_free_comm = vtb_get_u16(&p[VTB_STATS_STACK_COMM]);
    s.stack_free_supervisor = vtb_get_u16(&p[VTB_STATS_STACK_SUPERVISOR]);
    return s;
}

Telemetry decode_telemetry(std::span<const std::uint8_t> p)
{
    require_size(p, VTB_TELEMETRY_SIZE, "TELEMETRY");
    Telemetry t;
    t.timestamp_ms = vtb_get_u32(&p[VTB_TELEMETRY_TIMESTAMP_MS]);
    for (std::size_t i = 0; i < t.sensors.size(); ++i) {
        const std::size_t at = VTB_TELEMETRY_SENSORS + i * VTB_TELEMETRY_ENTRY_SIZE;
        t.sensors[i].status = p[at];
        t.sensors[i].value_milli = vtb_get_i32(&p[at + 1]);
    }
    return t;
}

std::string sensor_name(std::uint8_t id)
{
    return id < kSensors.size() ? std::string(kSensors[id].name) : std::format("sensor {}", id);
}

std::string_view sensor_unit(std::uint8_t id) { return id < kSensors.size() ? kSensors[id].unit : ""; }

std::optional<std::uint8_t> parse_sensor(std::string_view name)
{
    const auto it = std::ranges::find_if(kSensors, [name](const SensorSpec& s) { return iequals(s.name, name); });
    return it != kSensors.end() ? std::optional(it->id) : std::nullopt;
}

std::string status_name(std::uint8_t status) { return name_of(kStatuses, status, "status"); }
std::optional<std::uint8_t> parse_status(std::string_view name) { return value_of(kStatuses, name); }

std::string fault_mode_name(std::uint8_t mode) { return name_of(kFaultModes, mode, "fault mode"); }
std::optional<std::uint8_t> parse_fault_mode(std::string_view name) { return value_of(kFaultModes, name); }

std::string reset_reason_name(std::uint8_t reason) { return name_of(kResetReasons, reason, "reset reason"); }
std::optional<std::uint8_t> parse_reset_reason(std::string_view name) { return value_of(kResetReasons, name); }

std::string nack_name(std::uint8_t code) { return name_of(kNacks, code, "NACK code"); }
std::optional<std::uint8_t> parse_nack(std::string_view name) { return value_of(kNacks, name); }

std::string message_type_name(std::uint8_t type)
{
    const auto it = std::ranges::find(kMessageTypes, type, &Named::value);
    return it != kMessageTypes.end() ? std::string(it->name) : std::format("0x{:02X}", type);
}

std::optional<std::uint8_t> parse_message_type(std::string_view name) { return value_of(kMessageTypes, name); }

bool iequals(std::string_view a, std::string_view b) noexcept
{
    return std::ranges::equal(a, b, [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
    });
}

}  // namespace vtb
