// Unit tests for DeviceClient and TcpLink, against the in-process FakeDevice.
#include <gtest/gtest.h>

#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>

#include <chrono>
#include <thread>

#include "fake_device.hpp"
#include "vtb/device_client.hpp"
#include "vtb/errors.hpp"
#include "vtb/messages.h"

namespace vtb {
namespace {

using namespace std::chrono_literals;
using testing::FakeDevice;

class DeviceClientTest : public ::testing::Test {
protected:
    FakeDevice fake_;
    DeviceClient client_{"127.0.0.1", fake_.port(), 2s};
    const RequestOptions fast_{100ms, 2};
};

TEST_F(DeviceClientTest, PingEchoesThePayload)
{
    const std::uint8_t payload[] = {'h', 'i'};
    EXPECT_NO_THROW(client_.ping(payload));
    EXPECT_EQ(client_.counters().requests, 1u);
    EXPECT_EQ(client_.counters().retries, 0u);
}

TEST_F(DeviceClientTest, DecodesInfo)
{
    const DeviceInfo info = client_.info();
    EXPECT_EQ(info.protocol_version, VTB_PROTOCOL_VERSION);
    EXPECT_EQ(info.firmware_version(), "9.8.7");
    EXPECT_EQ(info.boot_count, 1u);
}

TEST_F(DeviceClientTest, RetriesALostRequest)
{
    fake_.drop_next_requests(1);
    EXPECT_NO_THROW((void)client_.info(fast_));
    EXPECT_EQ(client_.counters().retries, 1u);
    EXPECT_EQ(client_.counters().timeouts, 1u);
}

TEST_F(DeviceClientTest, GivesUpAfterTheLastRetry)
{
    fake_.drop_next_requests(100);
    EXPECT_THROW((void)client_.info(fast_), TimeoutError);
    EXPECT_EQ(client_.counters().timeouts, 3u);  // first attempt + 2 retries
}

TEST_F(DeviceClientTest, NackBecomesAnException)
{
    try {
        (void)client_.read_sensor(9);
        FAIL() << "expected a NackError";
    } catch (const NackError& e) {
        EXPECT_EQ(e.request_type(), VTB_MSG_READ_SENSOR);
        EXPECT_EQ(e.code(), VTB_NACK_BAD_ARGUMENT);
    }
}

TEST_F(DeviceClientTest, TransactReturnsNacksWithoutThrowing)
{
    const Reply reply = client_.transact(0x55, {});
    EXPECT_TRUE(reply.nack);
    EXPECT_EQ(reply.nack_code, VTB_NACK_UNKNOWN_TYPE);
}

TEST_F(DeviceClientTest, IgnoresResponsesWithAnOldSequenceNumber)
{
    fake_.send_stale_response_first(true);
    const Reading r = client_.read_sensor(VTB_SENSOR_HUMIDITY);
    EXPECT_EQ(r.sensor, VTB_SENSOR_HUMIDITY);
    EXPECT_GE(client_.counters().stale_responses, 1u);
}

TEST_F(DeviceClientTest, AcceptsAResponseThatArrivesOneByteAtATime)
{
    fake_.set_byte_by_byte(true);
    const Stats s = client_.stats();
    EXPECT_EQ(s.stack_free_comm, 200);
}

TEST_F(DeviceClientTest, LateResponseToAnEarlierAttemptStillCounts)
{
    // The answer to attempt 1 arrives during attempt 2 and is accepted, as the SEQ matches.
    fake_.set_reply_delay(150ms);
    EXPECT_NO_THROW((void)client_.info(RequestOptions{100ms, 2}));
}

TEST_F(DeviceClientTest, TelemetryIsKeptApartFromResponses)
{
    client_.stream(50);
    // Requests keep working while telemetry is flowing.
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(client_.read_sensor(VTB_SENSOR_SUPPLY).value_milli, 3300);
    }
    const auto t = client_.next_telemetry(1s);
    ASSERT_TRUE(t.has_value());
    EXPECT_EQ(t->sensors[VTB_SENSOR_TEMPERATURE].value_milli, 25000);
    client_.stream(0);
}

TEST_F(DeviceClientTest, NoticesWhenTheDeviceDisconnects)
{
    EXPECT_TRUE(client_.is_open());
    fake_.disconnect();
    EXPECT_TRUE(client_.wait_disconnected(2s));
    EXPECT_THROW((void)client_.info(fast_), LinkClosedError);
}

TEST_F(DeviceClientTest, RawBytesWithABadCrcGetNoAnswer)
{
    std::vector<std::uint8_t> bytes = encode(Frame{VTB_MSG_PING, client_.allocate_seq(), {'x'}});
    bytes.back() = static_cast<std::uint8_t>(bytes.back() ^ 0xFF);
    client_.send_raw(bytes);
    EXPECT_EQ(client_.count_responses(150ms), 0u);
    EXPECT_EQ(client_.stats().rx_crc_errors, 1u);
}

TEST(TcpLink, ConnectFailsAfterTheTimeout)
{
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr);
    socklen_t len = sizeof addr;
    ::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len);
    const std::uint16_t port = ntohs(addr.sin_port);
    ::close(fd);

    const auto t0 = std::chrono::steady_clock::now();
    EXPECT_THROW(DeviceClient("127.0.0.1", port, 300ms), LinkClosedError);
    EXPECT_GE(std::chrono::steady_clock::now() - t0, 300ms);
}

}  // namespace
}  // namespace vtb
