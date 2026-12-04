// Unit tests for the firmware's sensor simulation and diagnostics
// (firmware/lib/sensing), run on the PC.
#include <gtest/gtest.h>

#include <climits>

#include "vtb/messages.h"
#include "vtb/sensor_diag.h"
#include "vtb/sim_sensor.h"

namespace {

// Same temperature config as apps/sensor_node/sensors.c.
constexpr sim_sensor_profile_t kTemperature{25000, 2000, 60000, 50};
constexpr sensor_diag_limits_t kTemperatureLimits{-40000, 125000, 5000, 20};

// ---- Simulated sensor -----------------------------------------------------------------

TEST(SimSensor, SameSeedGivesTheSameSignal)
{
    sim_sensor_t a;
    sim_sensor_t b;
    sim_sensor_init(&a, &kTemperature, 1234);
    sim_sensor_init(&b, &kTemperature, 1234);
    for (std::uint32_t t = 0; t < 10000; t += 100) {
        std::int32_t va = 0;
        std::int32_t vb = 0;
        ASSERT_TRUE(sim_sensor_read(&a, t, &va));
        ASSERT_TRUE(sim_sensor_read(&b, t, &vb));
        ASSERT_EQ(va, vb) << "t=" << t;
    }
}

TEST(SimSensor, StaysWithinWavePlusNoise)
{
    sim_sensor_t s;
    sim_sensor_init(&s, &kTemperature, 42);
    for (std::uint32_t t = 0; t < 120000; t += 100) {
        std::int32_t v = 0;
        ASSERT_TRUE(sim_sensor_read(&s, t, &v));
        ASSERT_GE(v, 25000 - 2000 - 50);
        ASSERT_LE(v, 25000 + 2000 + 50);
    }
}

TEST(SimSensor, StuckFaultFreezesTheLastValue)
{
    sim_sensor_t s;
    sim_sensor_init(&s, &kTemperature, 7);
    std::int32_t before = 0;
    ASSERT_TRUE(sim_sensor_read(&s, 100, &before));
    ASSERT_TRUE(sim_sensor_set_fault(&s, VTB_FAULT_STUCK, 0));
    for (std::uint32_t t = 200; t < 5000; t += 100) {
        std::int32_t v = 0;
        ASSERT_TRUE(sim_sensor_read(&s, t, &v));
        EXPECT_EQ(v, before);
    }
}

TEST(SimSensor, OfflineFaultStopsResponding)
{
    sim_sensor_t s;
    sim_sensor_init(&s, &kTemperature, 7);
    ASSERT_TRUE(sim_sensor_set_fault(&s, VTB_FAULT_OFFLINE, 0));
    std::int32_t v = 12345;
    EXPECT_FALSE(sim_sensor_read(&s, 100, &v));
    EXPECT_EQ(v, 12345) << "the output must be left untouched";
}

TEST(SimSensor, ForcedValueIsReportedExactly)
{
    sim_sensor_t s;
    sim_sensor_init(&s, &kTemperature, 7);
    ASSERT_TRUE(sim_sensor_set_fault(&s, VTB_FAULT_FORCED_VALUE, 200000));
    std::int32_t v = 0;
    ASSERT_TRUE(sim_sensor_read(&s, 100, &v));
    EXPECT_EQ(v, 200000);
}

TEST(SimSensor, DriftAccumulatesWithTime)
{
    constexpr sim_sensor_profile_t flat{1000, 0, 0, 0};  // no wave, no noise
    sim_sensor_t s;
    sim_sensor_init(&s, &flat, 7);
    std::int32_t v = 0;
    ASSERT_TRUE(sim_sensor_read(&s, 0, &v));
    ASSERT_TRUE(sim_sensor_set_fault(&s, VTB_FAULT_DRIFT, 500));  // +500 per second
    for (std::uint32_t t = 100; t <= 10000; t += 100) {
        ASSERT_TRUE(sim_sensor_read(&s, t, &v));
    }
    EXPECT_EQ(v, 1000 + 5000);  // 10 s * 500 / s
}

TEST(SimSensor, RejectsUnknownFaultMode)
{
    sim_sensor_t s;
    sim_sensor_init(&s, &kTemperature, 7);
    EXPECT_FALSE(sim_sensor_set_fault(&s, VTB_FAULT_SENSOR_MAX + 1, 0));
    EXPECT_FALSE(sim_sensor_set_fault(&s, VTB_FAULT_HANG_TASK, 0)) << "system faults are not sensor faults";
}

// ---- Diagnostics -----------------------------------------------------------------------

class SensorDiagTest : public ::testing::Test {
protected:
    void SetUp() override { sensor_diag_init(&diag_, &kTemperatureLimits); }
    std::uint8_t eval(std::int32_t value, bool responded = true)
    {
        return sensor_diag_evaluate(&diag_, responded, value);
    }
    sensor_diag_t diag_{};
};

TEST_F(SensorDiagTest, NormalSignalIsOk)
{
    for (std::int32_t v = 24000; v < 26000; v += 100) {
        EXPECT_EQ(eval(v), VTB_STATUS_OK) << v;
    }
}

TEST_F(SensorDiagTest, NoResponseIsOffline) { EXPECT_EQ(eval(0, false), VTB_STATUS_OFFLINE); }

TEST_F(SensorDiagTest, RangeIsInclusive)
{
    EXPECT_EQ(eval(125000), VTB_STATUS_OK);
    sensor_diag_init(&diag_, &kTemperatureLimits);
    EXPECT_EQ(eval(125001), VTB_STATUS_OUT_OF_RANGE);
    sensor_diag_init(&diag_, &kTemperatureLimits);
    EXPECT_EQ(eval(-40000), VTB_STATUS_OK);
    sensor_diag_init(&diag_, &kTemperatureLimits);
    EXPECT_EQ(eval(-40001), VTB_STATUS_OUT_OF_RANGE);
}

TEST_F(SensorDiagTest, StepAboveTheLimitIsASpike)
{
    EXPECT_EQ(eval(25000), VTB_STATUS_OK);
    EXPECT_EQ(eval(30000), VTB_STATUS_OK) << "a step of exactly max_step is allowed";
    EXPECT_EQ(eval(35001), VTB_STATUS_SPIKE);
    EXPECT_EQ(eval(35002), VTB_STATUS_OK) << "the next small step is fine again";
    EXPECT_EQ(eval(30001), VTB_STATUS_SPIKE) << "falling steps count too";
}

TEST_F(SensorDiagTest, OutOfRangeWinsOverSpike)
{
    EXPECT_EQ(eval(25000), VTB_STATUS_OK);
    EXPECT_EQ(eval(200000), VTB_STATUS_OUT_OF_RANGE);
}

TEST_F(SensorDiagTest, BecomesStuckAtExactlyTheThreshold)
{
    for (int i = 1; i < 20; ++i) {
        EXPECT_EQ(eval(25000), VTB_STATUS_OK) << "sample " << i;
    }
    EXPECT_EQ(eval(25000), VTB_STATUS_STUCK) << "sample 20";
    EXPECT_EQ(eval(25001), VTB_STATUS_OK) << "any change clears it";
}

TEST(SensorDiag, ExtremeValuesDoNotOverflow)
{
    // INT32_MAX - INT32_MIN needs 64 bits.
    constexpr sensor_diag_limits_t wide{INT32_MIN, INT32_MAX, 10, 0};
    sensor_diag_t diag;
    sensor_diag_init(&diag, &wide);
    EXPECT_EQ(sensor_diag_evaluate(&diag, true, INT32_MIN), VTB_STATUS_OK);
    EXPECT_EQ(sensor_diag_evaluate(&diag, true, INT32_MAX), VTB_STATUS_SPIKE);
}

// ---- Simulation and diagnostics together ---------------------------------------------------

TEST(SensorPipeline, StuckSensorIsFlaggedAfterTwentyIdenticalSamples)
{
    sim_sensor_t sensor;
    sensor_diag_t diag;
    sim_sensor_init(&sensor, &kTemperature, 0x9E3779B9u);
    sensor_diag_init(&diag, &kTemperatureLimits);

    std::uint32_t t = 0;
    std::int32_t v = 0;
    for (; t < 1000; t += 100) {  // healthy for 1 s
        ASSERT_TRUE(sim_sensor_read(&sensor, t, &v));
        ASSERT_EQ(sensor_diag_evaluate(&diag, true, v), VTB_STATUS_OK);
    }
    ASSERT_TRUE(sim_sensor_set_fault(&sensor, VTB_FAULT_STUCK, 0));
    int frozen_samples = 0;
    std::uint8_t status = VTB_STATUS_OK;
    while (status == VTB_STATUS_OK && frozen_samples < 100) {
        ASSERT_TRUE(sim_sensor_read(&sensor, t += 100, &v));
        status = sensor_diag_evaluate(&diag, true, v);
        ++frozen_samples;
    }
    EXPECT_EQ(status, VTB_STATUS_STUCK);
    // The last healthy sample plus 19 frozen ones make 20 identical values.
    EXPECT_EQ(frozen_samples, 19);
}

}  // namespace
