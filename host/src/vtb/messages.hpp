// vtb/messages.hpp - Typed message payloads and human-readable names.
//
// Decodes the layouts in vtb/messages.h into structs and maps codes to names
// ("STUCK", "watchdog", ...) and back.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "vtb/messages.h"

namespace vtb {

/// Sensor values travel as integer milli-units.
inline constexpr double kMilliPerUnit = 1000.0;

struct DeviceInfo {
    std::uint8_t protocol_version = 0;
    std::uint8_t fw_major = 0;
    std::uint8_t fw_minor = 0;
    std::uint8_t fw_patch = 0;
    std::uint8_t sensor_count = 0;
    std::uint8_t reset_reason = 0;
    std::uint32_t boot_count = 0;
    std::uint32_t uptime_ms = 0;

    [[nodiscard]] std::string firmware_version() const;
};

struct Reading {
    std::uint8_t sensor = 0;
    std::uint8_t status = 0;
    std::int32_t value_milli = 0;
    std::uint32_t timestamp_ms = 0;
    std::uint32_t sample_count = 0;
};

struct Stats {
    std::uint32_t rx_frames = 0;
    std::uint32_t rx_crc_errors = 0;
    std::uint32_t rx_len_errors = 0;
    std::uint32_t rx_timeouts = 0;
    std::uint32_t rx_overflows = 0;
    std::uint32_t tx_frames = 0;
    std::uint32_t nacks = 0;
    std::uint32_t sensor_samples = 0;
    std::uint16_t stack_free_sensor = 0;      // words
    std::uint16_t stack_free_comm = 0;
    std::uint16_t stack_free_supervisor = 0;
};

struct TelemetryEntry {
    std::uint8_t status = 0;
    std::int32_t value_milli = 0;
};

struct Telemetry {
    std::uint32_t timestamp_ms = 0;
    std::array<TelemetryEntry, VTB_SENSOR_COUNT> sensors{};
};

// ---- Payload decoding (ProtocolError on a wrong size) ------------------------
[[nodiscard]] DeviceInfo decode_info(std::span<const std::uint8_t> payload);
[[nodiscard]] Reading decode_reading(std::span<const std::uint8_t> payload);
[[nodiscard]] Stats decode_stats(std::span<const std::uint8_t> payload);
[[nodiscard]] Telemetry decode_telemetry(std::span<const std::uint8_t> payload);

// ---- Names ---------------------------------------------------------------------
// *_name() never fails and returns e.g. "status 9" for unknown codes.
// parse_*() ignore case and return nullopt for unknown names.

struct SensorSpec {
    std::uint8_t id;
    std::string_view name;
    std::string_view unit;
};

inline constexpr std::array<SensorSpec, VTB_SENSOR_COUNT> kSensors{{
    {VTB_SENSOR_TEMPERATURE, "temperature", "°C"},
    {VTB_SENSOR_HUMIDITY, "humidity", "%RH"},
    {VTB_SENSOR_SUPPLY, "supply", "V"},
}};

[[nodiscard]] std::string sensor_name(std::uint8_t id);
[[nodiscard]] std::string_view sensor_unit(std::uint8_t id);
[[nodiscard]] std::optional<std::uint8_t> parse_sensor(std::string_view name);

[[nodiscard]] std::string status_name(std::uint8_t status);
[[nodiscard]] std::optional<std::uint8_t> parse_status(std::string_view name);

[[nodiscard]] std::string fault_mode_name(std::uint8_t mode);
[[nodiscard]] std::optional<std::uint8_t> parse_fault_mode(std::string_view name);

[[nodiscard]] std::string reset_reason_name(std::uint8_t reason);
[[nodiscard]] std::optional<std::uint8_t> parse_reset_reason(std::string_view name);

[[nodiscard]] std::string nack_name(std::uint8_t code);
[[nodiscard]] std::optional<std::uint8_t> parse_nack(std::string_view name);

[[nodiscard]] std::string message_type_name(std::uint8_t type);
[[nodiscard]] std::optional<std::uint8_t> parse_message_type(std::string_view name);

/// Case-insensitive ASCII comparison.
[[nodiscard]] bool iequals(std::string_view a, std::string_view b) noexcept;

}  // namespace vtb
