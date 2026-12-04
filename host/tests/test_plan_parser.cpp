// Unit tests for the test-plan parser and its error messages.
#include <gtest/gtest.h>

#include <string>

#include "vtb/messages.h"
#include "vtb/plan.hpp"

namespace vtb::plan {
namespace {

using namespace std::chrono_literals;

/// Parses `text`, expects a PlanError and returns "line: message".
std::string error_of(const std::string& text)
{
    try {
        (void)parse(text, "t.vtp");
    } catch (const PlanError& e) {
        return e.what();
    }
    return "no error";
}

TEST(PlanParser, ParsesAFullPlan)
{
    const Plan plan = parse(R"(
# comment line
plan "Demo"          # trailing comment
set response_timeout 250ms
set retries 1

test "Stuck sensor"
    fault temperature stuck
    wait_status temperature STUCK within 3.5s
    expect temperature.detect_ms between 1500 and 3000
    fault temperature none

test "Counters"
    stats
    save stats.rx_crc_errors as before
    inject crc_error
    stats
    expect stats.rx_crc_errors == before + 1
    send READ_SENSOR 0x09 "ab"
    expect reply.nack == BAD_ARGUMENT
)");
    EXPECT_EQ(plan.name, "Demo");
    EXPECT_EQ(plan.settings.response_timeout, 250ms);
    EXPECT_EQ(plan.settings.retries, 1);
    ASSERT_EQ(plan.tests.size(), 2u);

    const TestCase& stuck = plan.tests[0];
    EXPECT_EQ(stuck.name, "Stuck sensor");
    EXPECT_EQ(stuck.line, 7);
    ASSERT_EQ(stuck.steps.size(), 4u);
    const auto& wait = std::get<WaitStatus>(stuck.steps[1].action);
    EXPECT_EQ(wait.sensor, VTB_SENSOR_TEMPERATURE);
    EXPECT_EQ(wait.status, VTB_STATUS_STUCK);
    EXPECT_EQ(wait.within, 3500ms);
    EXPECT_EQ(stuck.steps[1].line, 9);
    EXPECT_EQ(stuck.steps[1].text, "wait_status temperature STUCK within 3.5s");

    const auto& between = std::get<Expect>(stuck.steps[2].action);
    EXPECT_EQ(between.op, Op::Between);
    EXPECT_EQ(between.value.number, 1500);
    EXPECT_EQ(between.upper.number, 3000);

    const TestCase& counters = plan.tests[1];
    const auto& expect = std::get<Expect>(counters.steps[4].action);
    EXPECT_EQ(expect.value.kind, Operand::Kind::Variable);
    EXPECT_EQ(expect.value.name, "before");
    EXPECT_EQ(expect.value.number, 1);
    const auto& send = std::get<Send>(counters.steps[5].action);
    EXPECT_EQ(send.type, VTB_MSG_READ_SENSOR);
    EXPECT_EQ(send.payload, (std::vector<std::uint8_t>{0x09, 'a', 'b'}));
    const auto& nack = std::get<Expect>(counters.steps[6].action);
    EXPECT_EQ(nack.value.kind, Operand::Kind::Symbol);
    EXPECT_EQ(nack.value.name, "BAD_ARGUMENT");
}

TEST(PlanParser, AcceptsEveryDurationSpelling)
{
    const Plan plan = parse(R"(plan "p"
test "t"
    wait 250
    wait 250ms
    wait 250 ms
    wait 2s
    wait 1.5 s
)");
    const auto& steps = plan.tests[0].steps;
    EXPECT_EQ(std::get<Wait>(steps[0].action).duration, 250ms);
    EXPECT_EQ(std::get<Wait>(steps[1].action).duration, 250ms);
    EXPECT_EQ(std::get<Wait>(steps[2].action).duration, 250ms);
    EXPECT_EQ(std::get<Wait>(steps[3].action).duration, 2000ms);
    EXPECT_EQ(std::get<Wait>(steps[4].action).duration, 1500ms);
}

TEST(PlanParser, FaultParametersAreInDisplayUnits)
{
    const Plan plan = parse("plan \"p\"\ntest \"t\"\n  fault supply noisy 1.5\n  fault temperature forced -12.25\n");
    EXPECT_DOUBLE_EQ(std::get<SetFault>(plan.tests[0].steps[0].action).param, 1.5);
    EXPECT_DOUBLE_EQ(std::get<SetFault>(plan.tests[0].steps[1].action).param, -12.25);
}

TEST(PlanParser, StreamOffMeansPeriodZero)
{
    const Plan plan = parse("plan \"p\"\ntest \"t\"\n  stream 100ms\n  stream off\n");
    EXPECT_EQ(std::get<Stream>(plan.tests[0].steps[0].action).period, 100ms);
    EXPECT_EQ(std::get<Stream>(plan.tests[0].steps[1].action).period, 0ms);
}

// ---- Errors name the line and say what to do --------------------------------------------

TEST(PlanErrors, MissingPlanLine) { EXPECT_EQ(error_of("test \"t\"\n  info\n"), "t.vtp:1: a plan must start with: plan \"<name>\""); }

TEST(PlanErrors, StepOutsideATest)
{
    EXPECT_EQ(error_of("plan \"p\"\ninfo\n"), "t.vtp:2: 'info' must be inside a test: add a line test \"<name>\" first");
}

TEST(PlanErrors, UnknownCommandSuggestsTheClosestOne)
{
    EXPECT_EQ(error_of("plan \"p\"\ntest \"t\"\n  wait_stats temperature OK within 1s\n"),
              "t.vtp:3: unknown command 'wait_stats' (did you mean 'wait_status'?)");
}

TEST(PlanErrors, UnknownSensor)
{
    EXPECT_EQ(error_of("plan \"p\"\ntest \"t\"\n  read temprature\n"),
              "t.vtp:3: unknown sensor 'temprature' (did you mean 'temperature'?)");
}

TEST(PlanErrors, ExpectBeforeTheMeasurementExists)
{
    EXPECT_EQ(error_of("plan \"p\"\ntest \"t\"\n  expect stats.rx_frames > 0\n"),
              "t.vtp:3: 'stats.rx_frames' is not measured yet in this test: add a 'stats' step before this line");
}

TEST(PlanErrors, MeasurementsDoNotCarryOverToTheNextTest)
{
    EXPECT_NE(error_of("plan \"p\"\ntest \"a\"\n  read humidity\ntest \"b\"\n  expect humidity.value > 0\n")
                  .find("t.vtp:5: 'humidity.value' is not measured yet"),
              std::string::npos);
}

TEST(PlanErrors, UnknownMeasurementSuggestsTheClosestOne)
{
    EXPECT_EQ(error_of("plan \"p\"\ntest \"t\"\n  stats\n  expect stats.crc_errors == 0\n"),
              "t.vtp:4: unknown measurement 'stats.crc_errors' (did you mean 'stats.rx_crc_errors'?)");
}

TEST(PlanErrors, OffsetNeedsASavedVariable)
{
    EXPECT_EQ(error_of("plan \"p\"\ntest \"t\"\n  info\n  expect info.boot_count == boots + 1\n"),
              "t.vtp:4: 'boots' is not a saved variable: add 'save <measurement> as boots' first");
}

TEST(PlanErrors, WaitRebootNeedsAnEarlierInfo)
{
    EXPECT_NE(error_of("plan \"p\"\ntest \"t\"\n  reset\n  wait_reboot within 2s\n").find("t.vtp:4: 'wait_reboot' needs"),
              std::string::npos);
}

TEST(PlanErrors, MissingFaultParameter)
{
    EXPECT_EQ(error_of("plan \"p\"\ntest \"t\"\n  fault supply noisy\n"),
              "t.vtp:3: missing a noise amplitude in V");
}

TEST(PlanErrors, StreamPeriodOutOfRange)
{
    EXPECT_EQ(error_of("plan \"p\"\ntest \"t\"\n  stream 10ms\n"), "t.vtp:3: the stream period must be 50 to 10000 ms");
}

TEST(PlanErrors, UnterminatedQuote) { EXPECT_EQ(error_of("plan \"p\n"), "t.vtp:1: missing closing quote"); }

TEST(PlanErrors, TrailingGarbage)
{
    EXPECT_EQ(error_of("plan \"p\"\ntest \"t\"\n  info now\n"), "t.vtp:3: unexpected 'now' at the end of the line");
}

TEST(PlanErrors, DuplicateTestName)
{
    EXPECT_EQ(error_of("plan \"p\"\ntest \"t\"\n  info\ntest \"t\"\n  info\n"),
              "t.vtp:4: there is already a test named \"t\"");
}

TEST(PlanErrors, EmptyTest)
{
    EXPECT_EQ(error_of("plan \"p\"\ntest \"a\"\ntest \"b\"\n  info\n"), "t.vtp:3: test \"a\" has no steps");
    EXPECT_EQ(error_of("plan \"p\"\ntest \"a\"\n"), "t.vtp:2: test \"a\" has no steps");
}

TEST(PlanErrors, BetweenLimitsInTheWrongOrder)
{
    EXPECT_EQ(error_of("plan \"p\"\ntest \"t\"\n  read supply\n  expect supply.value between 3.4 and 3.2\n"),
              "t.vtp:4: the lower limit is above the upper limit");
}

// ---- The plans shipped in plans/ --------------------------------------------------------

TEST(ShippedPlans, SmokePlanParses)
{
    const Plan plan = load(std::string(VTB_PLANS_DIR) + "/smoke.vtp");
    EXPECT_FALSE(plan.tests.empty());
    EXPECT_EQ(plan.tests.back().name, "Crash: the HardFault handler stops the device")
        << "the crash test must come last: nothing can run after it";
}

TEST(Measurements, EveryProducedNameIsKnown)
{
    const auto& all = all_measurements();
    const Action actions[] = {Ping{}, Info{}, ReadSensor{2}, Stats{}, CollectTelemetry{}, WaitStatus{1, 0, {}},
                              WaitReboot{}, WaitDisconnect{}, Send{}, Inject{}};
    for (const Action& action : actions) {
        for (const std::string& name : produced_measurements(action)) {
            EXPECT_NE(std::ranges::find(all, name), all.end()) << name;
        }
    }
}

}  // namespace
}  // namespace vtb::plan
