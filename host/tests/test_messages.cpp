// Unit tests for payload decoding and the name tables.
#include <gtest/gtest.h>

#include <vector>

#include "vtb/errors.hpp"
#include "vtb/messages.hpp"
#include "vtb/protocol.h"

namespace vtb {
namespace {

TEST(DecodeInfo, ReadsEveryField)
{
    std::vector<std::uint8_t> p(VTB_INFO_SIZE);
    p[VTB_INFO_PROTOCOL_VERSION] = 1;
    p[VTB_INFO_FW_MAJOR] = 0;
    p[VTB_INFO_FW_MINOR] = 2;
    p[VTB_INFO_FW_PATCH] = 0;
    p[VTB_INFO_SENSOR_COUNT] = 3;
    p[VTB_INFO_RESET_REASON] = VTB_RESET_WATCHDOG;
    vtb_put_u32(&p[VTB_INFO_BOOT_COUNT], 3);
    vtb_put_u32(&p[VTB_INFO_UPTIME_MS], 0x01020304);

    const DeviceInfo info = decode_info(p);
    EXPECT_EQ(info.protocol_version, 1);
    EXPECT_EQ(info.firmware_version(), "0.2.0");
    EXPECT_EQ(info.sensor_count, 3);
    EXPECT_EQ(info.reset_reason, VTB_RESET_WATCHDOG);
    EXPECT_EQ(info.boot_count, 3u);
    EXPECT_EQ(info.uptime_ms, 0x01020304u);
}

TEST(DecodeReading, KeepsNegativeValues)
{
    std::vector<std::uint8_t> p(VTB_READING_SIZE);
    p[VTB_READING_SENSOR_ID] = VTB_SENSOR_TEMPERATURE;
    p[VTB_READING_STATUS] = VTB_STATUS_OK;
    vtb_put_i32(&p[VTB_READING_VALUE], -12345);
    const Reading r = decode_reading(p);
    EXPECT_EQ(r.value_milli, -12345);
}

TEST(DecodeTelemetry, ReadsEverySensor)
{
    std::vector<std::uint8_t> p(VTB_TELEMETRY_SIZE);
    vtb_put_u32(&p[0], 1000);
    for (std::size_t i = 0; i < VTB_SENSOR_COUNT; ++i) {
        const std::size_t at = VTB_TELEMETRY_SENSORS + i * VTB_TELEMETRY_ENTRY_SIZE;
        p[at] = static_cast<std::uint8_t>(i);
        vtb_put_i32(&p[at + 1], static_cast<std::int32_t>(i * 1000));
    }
    const Telemetry t = decode_telemetry(p);
    EXPECT_EQ(t.timestamp_ms, 1000u);
    EXPECT_EQ(t.sensors[2].status, 2);
    EXPECT_EQ(t.sensors[2].value_milli, 2000);
}

TEST(Decode, WrongSizeIsAProtocolError)
{
    const std::vector<std::uint8_t> short_payload(3);
    EXPECT_THROW((void)decode_info(short_payload), ProtocolError);
    EXPECT_THROW((void)decode_reading(short_payload), ProtocolError);
    EXPECT_THROW((void)decode_stats(short_payload), ProtocolError);
    EXPECT_THROW((void)decode_telemetry(short_payload), ProtocolError);
}

TEST(Names, RoundTripIgnoringCase)
{
    EXPECT_EQ(parse_sensor("Temperature"), VTB_SENSOR_TEMPERATURE);
    EXPECT_EQ(parse_status("stuck"), VTB_STATUS_STUCK);
    EXPECT_EQ(status_name(VTB_STATUS_OUT_OF_RANGE), "OUT_OF_RANGE");
    EXPECT_EQ(parse_fault_mode("FORCED"), VTB_FAULT_FORCED_VALUE);
    EXPECT_EQ(reset_reason_name(VTB_RESET_POWER_ON), "power_on");
    EXPECT_EQ(parse_message_type("read_sensor"), VTB_MSG_READ_SENSOR);
    EXPECT_EQ(nack_name(VTB_NACK_BAD_LENGTH), "BAD_LENGTH");
}

TEST(Names, UnknownValuesStillGetAName)
{
    EXPECT_EQ(status_name(99), "status 99");
    EXPECT_EQ(sensor_name(7), "sensor 7");
    EXPECT_EQ(message_type_name(0x55), "0x55");
    EXPECT_EQ(parse_sensor("pressure"), std::nullopt);
}

}  // namespace
}  // namespace vtb
