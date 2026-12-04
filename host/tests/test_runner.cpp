// Unit tests for limit evaluation and for running whole plans against the FakeDevice.
#include <gtest/gtest.h>

#include <sstream>

#include "fake_device.hpp"
#include "vtb/plan.hpp"
#include "vtb/runner.hpp"

namespace vtb {
namespace {

using namespace std::chrono_literals;
using testing::FakeDevice;

// ---- evaluate() ---------------------------------------------------------------------------

plan::Expect parse_expect(const std::string& line, const std::string& setup = "read temperature")
{
    const plan::Plan p = plan::parse("plan \"p\"\ntest \"t\"\n  " + setup + "\n  " + line + "\n");
    return std::get<plan::Expect>(p.tests[0].steps.back().action);
}

class EvaluateTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        m_["temperature.value"] = Measurement{25.5, "°C"};
        m_["temperature.status"] = Measurement{std::string("OK"), ""};
        m_["temperature.samples"] = Measurement{3.0, ""};
        vars_["before"] = 2.0;
    }
    CheckOutcome eval(const std::string& line, const std::string& setup = "read temperature")
    {
        return evaluate(parse_expect(line, setup), m_, vars_);
    }
    Measurements m_;
    Variables vars_;
};

TEST_F(EvaluateTest, ComparesNumbers)
{
    EXPECT_TRUE(eval("expect temperature.value > 25").passed);
    EXPECT_FALSE(eval("expect temperature.value < 25").passed);
    EXPECT_TRUE(eval("expect temperature.value == 25.5").passed);
    EXPECT_TRUE(eval("expect temperature.value != 25").passed);
    EXPECT_TRUE(eval("expect temperature.value >= 25.5").passed);
    EXPECT_TRUE(eval("expect temperature.value <= 25.5").passed);
}

TEST_F(EvaluateTest, BetweenIsInclusiveAndShowsTheUnit)
{
    const CheckOutcome o = eval("expect temperature.value between 20 and 25.5");
    EXPECT_TRUE(o.passed);
    EXPECT_EQ(o.measured, "25.5 °C");
    EXPECT_EQ(o.limit, "20 .. 25.5 °C");
    EXPECT_FALSE(eval("expect temperature.value between 26 and 30").passed);
}

TEST_F(EvaluateTest, ComparesNamesIgnoringCase)
{
    EXPECT_TRUE(eval("expect temperature.status == ok").passed);
    EXPECT_TRUE(eval("expect temperature.status != STUCK").passed);
    EXPECT_FALSE(eval("expect temperature.status == STUCK").passed);
}

TEST_F(EvaluateTest, UsesSavedVariablesWithAnOffset)
{
    const std::string setup = "read temperature\n  save temperature.samples as before";
    const CheckOutcome o = eval("expect temperature.samples == before + 1", setup);
    EXPECT_TRUE(o.passed);
    EXPECT_EQ(o.limit, "== 3 (before + 1)");
}

TEST_F(EvaluateTest, NameComparedWithANumberIsAnError)
{
    EXPECT_THROW((void)eval("expect temperature.status == 1"), PlanRuntimeError);
    EXPECT_THROW((void)eval("expect temperature.status > OK"), PlanRuntimeError);
    EXPECT_THROW((void)eval("expect temperature.value == OK"), PlanRuntimeError);
}

TEST(FormatNumber, ShowsAtMostThreeDecimals)
{
    EXPECT_EQ(format_number(25), "25");
    EXPECT_EQ(format_number(25.5), "25.5");
    EXPECT_EQ(format_number(3.3004), "3.3");
    EXPECT_EQ(format_number(-0.0001), "0");
    EXPECT_EQ(format_number(-12.25), "-12.25");
}

// ---- Whole plans against the fake device --------------------------------------------------

class RunPlanTest : public ::testing::Test {
protected:
    RunReport run(const std::string& text, RunOptions options = {})
    {
        const plan::Plan p = plan::parse(text, "test.vtp");
        options.console = &console_;
        return run_plan(p, client_, options);
    }
    FakeDevice fake_;
    DeviceClient client_{"127.0.0.1", fake_.port(), 2s};
    std::ostringstream console_;
};

TEST_F(RunPlanTest, EveryKindOfStepPasses)
{
    const RunReport report = run(R"(plan "all steps"
set response_timeout 200ms

test "identity"
    ping "hello"
    info
    expect info.protocol_version == 1
    expect info.reset_reason == power_on
    expect info.firmware == 9.8.7

test "sensors and faults"
    read supply
    expect supply.value between 3.2 and 3.4
    expect supply.status == OK
    fault temperature forced 200
    wait_status temperature OUT_OF_RANGE within 1s
    expect temperature.value == 200
    fault temperature none
    wait_status temperature OK within 1s

test "nacks and link faults"
    send 0x55
    expect reply.kind == NACK
    expect reply.nack == UNKNOWN_TYPE
    send READ_SENSOR 9
    expect reply.nack == BAD_ARGUMENT
    send PING "abc"
    expect reply.kind == RESPONSE
    expect reply.length == 3
    stats
    save stats.rx_crc_errors as crc_before
    inject crc_error
    expect inject.replies == 0
    inject truncated_frame
    inject length_error
    stats
    expect stats.rx_crc_errors == crc_before + 1
    expect stats.rx_len_errors >= 1
    expect stats.stack_free_comm >= 64

test "telemetry"
    stream 50ms
    telemetry 500ms
    stream off
    expect telemetry.count between 5 and 12
    expect telemetry.not_ok == 0

test "reset and watchdog"
    info
    save info.boot_count as boots
    reset
    wait_reboot within 2s
    expect info.reset_reason == software
    expect info.boot_count == boots + 1
    hang
    wait_reboot within 3s
    expect info.reset_reason == watchdog
    expect reboot.missed_polls >= 1

test "crash"
    crash
    wait_disconnect within 2s
)");
    for (const TestRecord& t : report.tests) {
        EXPECT_EQ(t.verdict, Verdict::Pass) << t.name << ": " << t.error << "\n" << console_.str();
    }
    EXPECT_TRUE(report.all_passed());
    EXPECT_EQ(report.firmware_version, "9.8.7");
}

TEST_F(RunPlanTest, FailedExpectFailsTheTestButTheTestContinues)
{
    const RunReport report = run(R"(plan "p"
test "wrong limit"
    read temperature
    expect temperature.value > 100
    expect temperature.status == OK
test "next"
    ping
)");
    ASSERT_EQ(report.tests.size(), 2u);
    const TestRecord& t = report.tests[0];
    EXPECT_EQ(t.verdict, Verdict::Fail);
    ASSERT_EQ(t.checks.size(), 2u) << "the check after the failed one still ran";
    EXPECT_FALSE(t.checks[0].passed);
    EXPECT_EQ(t.checks[0].line, 4);
    EXPECT_EQ(t.checks[0].measured, "25 °C");
    EXPECT_EQ(t.checks[0].limit, "> 100 °C");
    EXPECT_TRUE(t.checks[1].passed);
    EXPECT_EQ(report.tests[1].verdict, Verdict::Pass);
    EXPECT_NE(console_.str().find("[  FAILED  ] wrong limit"), std::string::npos);
}

TEST_F(RunPlanTest, FailedWaitStopsTheTestAndCleansUp)
{
    const RunReport report = run(R"(plan "p"
test "never stuck"
    fault humidity offline
    wait_status humidity STUCK within 300ms
    expect humidity.value > 1000
test "humidity is back"
    read humidity
    expect humidity.status == OK
)");
    const TestRecord& t = report.tests[0];
    EXPECT_EQ(t.verdict, Verdict::Fail);
    EXPECT_EQ(t.checks.size(), 1u) << "nothing runs after a failed wait";
    EXPECT_EQ(t.checks[0].measured.substr(0, 7), "OFFLINE");
    // The runner cleared the fault, so the next test starts clean.
    EXPECT_EQ(report.tests[1].verdict, Verdict::Pass);
}

TEST_F(RunPlanTest, NoAnswerMarksTheTestAsError)
{
    // Answers come 150 ms late. That passes the 300 ms start-up request but
    // not this plan's 100 ms limit.
    fake_.set_reply_delay(150ms);
    const RunReport report = run(R"(plan "p"
set response_timeout 100ms
set retries 0
test "deaf"
    info
    ping
)");
    ASSERT_EQ(report.tests.size(), 1u);
    EXPECT_EQ(report.tests[0].verdict, Verdict::Error);
    EXPECT_NE(report.tests[0].error.find("line 5: no response to GET_INFO"), std::string::npos)
        << report.tests[0].error;
}

TEST_F(RunPlanTest, FilterSelectsTestsByName)
{
    RunOptions options;
    options.filter = "second";
    const RunReport report = run("plan \"p\"\ntest \"first\"\n  ping\ntest \"second\"\n  ping\n", options);
    ASSERT_EQ(report.tests.size(), 1u);
    EXPECT_EQ(report.tests[0].name, "second");
}

TEST_F(RunPlanTest, StopOnFailureSkipsTheRest)
{
    RunOptions options;
    options.stop_on_failure = true;
    const RunReport report = run(R"(plan "p"
test "fails"
    read supply
    expect supply.value > 100
test "skipped"
    ping
)",
                                 options);
    EXPECT_EQ(report.tests[0].verdict, Verdict::Fail);
    EXPECT_EQ(report.tests[1].verdict, Verdict::Skipped);
    EXPECT_FALSE(report.all_passed());
}

TEST_F(RunPlanTest, TestsAfterADisconnectAreSkipped)
{
    const RunReport report = run(R"(plan "p"
test "crash"
    crash
    wait_disconnect within 2s
test "after"
    ping
)");
    EXPECT_EQ(report.tests[0].verdict, Verdict::Pass);
    EXPECT_EQ(report.tests[1].verdict, Verdict::Skipped);
    EXPECT_EQ(report.tests[1].error, "device link is closed");
}

}  // namespace
}  // namespace vtb
